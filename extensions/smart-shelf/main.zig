//! Provisional native Pulse extension adapter for Smart Shelf (`strangelion.smart-shelf`).
//!
//! Explicit opt-in build (`zig build smart-shelf-dev`); intentionally excluded
//! from the default production install until Win32 wheel/island rendering and
//! real installed-host acceptance are completed.
//!
//! Host-lifecycle & scope guarantees:
//! - Default OFF: registration and activation NEVER open a window/panel, scan
//!   files, install global mouse hooks, or touch the clipboard.
//! - Real owner-local actions ONLY (`shelf.copy_path`, `shelf.refresh`,
//!   `shelf.select_next`, `shelf.close`). No fake Share/VCS/Convert buttons.
//! - Optional `pulse.tray` V1 degrades gracefully on hosts that lack it.
//! - Large UI frames and state live inside heap-allocated `Instance` so owner
//!   callbacks stay well below the 16 KiB stack frame budget.
const std = @import("std");
const builtin = @import("builtin");
const abi = @import("pulse_abi");
const raw = @import("pulse_raw");
const host_mod = @import("pulse_host");
const commands = @import("pulse_commands");
const tray_mod = @import("pulse_tray");
const ui_model = @import("pulse_ui_model");
const ui_mount = @import("pulse_ui_mount");
const owner_timer = @import("pulse_owner_timer");
const diag = @import("pulse_diagnostics");
const shelf = @import("pulse_shelf");
const native = @import("win32_surface.zig");
const dual = shelf.geometry.dual;
const profile = @import("profile.zig");
const island_mod = @import("island.zig");
const action_sdk = @import("action_sdk.zig");
const action_plan = @import("action_plan.zig");
const pickers = @import("pulse_pickers");
const async_host = @import("pulse_async_host");
const file_job = @import("profile_job.zig");

const default_allocator = std.heap.page_allocator;

pub const command_open = "strangelion.smart-shelf.open";
pub const action_copy_path = "shelf.copy_path";
pub const action_refresh = "shelf.refresh";
pub const action_select_next = "shelf.select_next";
pub const action_close = "shelf.close";
const action_wheel = "shelf.wheel";
const action_inner = "shelf.inner_count";
const action_outer = "shelf.outer_count";
const action_slot = "shelf.edit_slot";
const action_bind = "shelf.bind_slot";
const action_lines = "shelf.separators";
const action_save_profile = "shelf.profile_save";
const action_load_profile = "shelf.profile_load";
const action_export_profile = "shelf.profile_export";
const action_import_profile = "shelf.profile_import";
const action_island = "shelf.island";
const action_import_plan = "shelf.action_import";
const action_file_import = "shelf.file_import";
const action_file_export = "shelf.file_export";
const action_editor = "shelf.editor";
const action_motion = "shelf.motion";
const action_theme = "shelf.theme";
const action_opacity = "shelf.opacity";
const action_trigger = "shelf.trigger";
const action_icons = "shelf.icons";
const action_record = "shelf.record_shortcut";
const action_effect = "shelf.effect";
const action_cancel_file = "shelf.cancel_file";

const panel_title = "Smart Shelf / 灵动架";
const panel_commands = [_]abi.StringView{
    abi.view(action_copy_path),
    abi.view(action_select_next),
    abi.view(action_refresh),
    abi.view(action_close),
    abi.view(action_wheel),
    abi.view(action_inner),
    abi.view(action_outer),
    abi.view(action_slot),
    abi.view(action_bind),
    abi.view(action_lines),
    abi.view(action_save_profile),
    abi.view(action_load_profile),
    abi.view(action_export_profile),
    abi.view(action_import_profile),
    abi.view(action_island),
    abi.view(action_import_plan),
    abi.view(action_file_import),
    abi.view(action_file_export),
    abi.view(action_editor),
    abi.view(action_motion),
    abi.view(action_theme),
    abi.view(action_opacity),
    abi.view(action_trigger),
    abi.view(action_icons),
    abi.view(action_record),
    abi.view(action_effect),
    abi.view(action_cancel_file),
};

const ClipboardWriterFn = *const fn (ctx: ?*anyopaque, path: []const u8) bool;

/// Heap-resident UI frame inside `Instance` so owner callbacks never place
/// large `PulseUiModelNode` arrays or text buffers on the host stack.
const PanelFrame = struct {
    root: ui_model.Node = undefined,
    nodes: [33]ui_model.Node = undefined,
    wheel_buf: [128]u8 = @splat(0),
    binding_buf: [160]u8 = @splat(0),
    shortcut_buf: [160]u8 = @splat(0),
    tree: ui_model.Tree = undefined,
    summary_buf: [256]u8 = @splat(0),
    selection_buf: [320]u8 = @splat(0),
    status_buf: [256]u8 = @splat(0),

    fn build(self: *PanelFrame, inst: *const Instance) void {
        const tray_summary = blk: {
            if (!inst.tray_available) {
                break :blk "StagingTray unavailable on this host / 当前宿主不支持暂存托盘接口";
            }
            if (inst.tray_error) {
                break :blk "Tray snapshot invalid or unavailable / 暂存托盘快照无效或暂不可用";
            }
            if (!inst.tray_snapshot_ready) {
                break :blk "Waiting for tray snapshot / 正在等待暂存托盘状态";
            }
            if (inst.tray_view.isOverflowed()) {
                break :blk std.fmt.bufPrint(
                    &self.summary_buf,
                    "Tray overflow: showing {d}/{d} usable items (whole-tray actions blocked; select one item) / 托盘超限：仅保留 {d}/{d} 项",
                    .{ inst.tray_view.items.len, inst.tray_view.usable_entry_count, inst.tray_view.items.len, inst.tray_view.usable_entry_count },
                ) catch "Tray overflow / 托盘项目超限";
            }
            break :blk std.fmt.bufPrint(
                &self.summary_buf,
                "Tray rev {d}: {d} usable ({d} skipped) / 暂存托盘版本 {d}：可用 {d} 项（跳过 {d} 项）",
                .{
                    inst.tray_view.revision,
                    inst.tray_view.items.len,
                    inst.tray_view.skipped_non_actionable,
                    inst.tray_view.revision,
                    inst.tray_view.items.len,
                    inst.tray_view.skipped_non_actionable,
                },
            ) catch "Tray ready / 托盘就绪";
        };

        const selection_text = blk: {
            if (inst.selection.count == 0) {
                break :blk "Selection: none / 当前未选中项目";
            }
            if (inst.selection.scope == .whole_tray) {
                break :blk std.fmt.bufPrint(
                    &self.selection_buf,
                    "Selection: whole tray ({d} items) / 已选：整个托盘（{d} 项）",
                    .{ inst.selection.count, inst.selection.count },
                ) catch "Selection: whole tray";
            }
            const first_id = inst.selection.selectedIds()[0];
            if (inst.tray_view.findById(first_id)) |item| {
                const name = inst.tray_view.nameOf(item.*);
                break :blk std.fmt.bufPrint(
                    &self.selection_buf,
                    "Selection: {s} (#{d}) / 已选：{s}",
                    .{ name, first_id, name },
                ) catch "Selection: explicit item";
            }
            break :blk "Selection: stale item (refresh required) / 选中项已失效，请刷新";
        };

        const status_text = if (inst.status_len == 0)
            "Ready (owner-local actions only) / 就绪"
        else
            inst.status_buf[0..inst.status_len];

        const copy_cap = inst.evaluateAction(action_copy_path);
        const select_cap = inst.evaluateAction(action_select_next);
        const refresh_cap = inst.evaluateAction(action_refresh);

        self.nodes[0] = ui_model.text("Smart Shelf / 灵动架（实验基础版）");
        self.nodes[1] = ui_model.text(tray_summary);
        self.nodes[2] = ui_model.text(selection_text);
        self.nodes[3] = ui_model.text(status_text);
        self.nodes[4] = ui_model.node(ui_model.NodeKind.divider);
        self.nodes[5] = ui_model.button("Copy selected path / 复制选中路径", action_copy_path);
        self.nodes[6] = ui_model.button("Cycle selection / 切换选中项", action_select_next);
        self.nodes[7] = ui_model.button("Refresh tray / 刷新托盘", action_refresh);
        self.nodes[8] = ui_model.button("Close / 关闭", action_close);
        const wheel_text = std.fmt.bufPrint(&self.wheel_buf, "双环：内圈 {d} · 外圈 {d}", .{ inst.wheel_config.inner_count, inst.wheel_config.outer_count }) catch "双环";
        const slot_id = inst.wheel_config.idAt(inst.edit_slot);
        const binding = std.fmt.bufPrint(&self.binding_buf, "{s} {d}: {s}", .{ if (inst.edit_slot < dual.max_slots) "内圈" else "外圈", inst.edit_slot % dual.max_slots + 1, if (slot_id.len == 0) "空槽" else slot_id }) catch "槽位";
        self.nodes[9] = ui_model.text(wheel_text);
        self.nodes[10] = ui_model.button("打开双环轮盘 / Open wheel", action_wheel);
        self.nodes[11] = ui_model.button("内圈数量 + / 循环", action_inner);
        self.nodes[12] = ui_model.button("外圈数量 + / 循环", action_outer);
        self.nodes[13] = ui_model.button(binding, action_slot);
        self.nodes[14] = ui_model.button("切换当前槽位动作 / Assign", action_bind);
        self.nodes[15] = ui_model.button(if (inst.wheel_config.separators) "隐藏分隔线" else "显示分隔线", action_lines);
        self.nodes[16] = ui_model.button("保存轮盘设置 / Save profile", action_save_profile);
        self.nodes[17] = ui_model.button("恢复已保存设置 / Load profile", action_load_profile);
        self.nodes[18] = ui_model.button("导出配置到剪贴板 / Export profile", action_export_profile);
        self.nodes[19] = ui_model.button("从剪贴板导入配置 / Import profile", action_import_profile);
        self.nodes[20] = ui_model.button(if (inst.island.window == null) "打开灵动架 / Open island" else "关闭灵动架 / Close island", action_island);
        self.nodes[21] = ui_model.button("导入 Lua 动作绑定 / Import action plan", action_import_plan);
        self.nodes[22] = ui_model.button("从文件导入配置 / Import file", action_file_import);
        self.nodes[23] = ui_model.button("导出新配置文件 / Export file", action_file_export);
        self.nodes[24] = ui_model.button("可视化槽位编辑 / Edit wheel", action_editor);
        self.nodes[25] = ui_model.button(switch (inst.visual.motion) {
            0 => "动画：关闭",
            2 => "动画：快速",
            3 => "动画：舒缓",
            else => "动画：标准",
        }, action_motion);
        self.nodes[26] = ui_model.button(switch (inst.visual.theme) {
            1 => "配色：靛紫",
            2 => "配色：青绿",
            else => "配色：石蓝",
        }, action_theme);
        self.nodes[27] = ui_model.button(switch (inst.visual.opacity) {
            180 => "不透明度：70%",
            220 => "不透明度：86%",
            else => "不透明度：100%",
        }, action_opacity);
        self.nodes[28] = ui_model.button(switch (inst.visual.trigger) {
            1 => "触发：灵动架中键",
            2 => "触发：中键与自定义全局快捷键",
            3 => "触发：Pulse 宿主内快捷键",
            else => "触发：仅显式按钮",
        }, action_trigger);
        self.nodes[29] = ui_model.button(if (inst.visual.icons != 0) "图标：开启" else "图标：关闭", action_icons);
        const key_text = std.fmt.bufPrint(&self.shortcut_buf, "录制快捷键 / Record ({s}{s}{s}VK {d})", .{ if (inst.visual.hotkey_mods & 2 != 0) "Ctrl+" else "", if (inst.visual.hotkey_mods & 1 != 0) "Alt+" else "", if (inst.visual.hotkey_mods & 4 != 0) "Shift+" else "", inst.visual.hotkey_key }) catch "录制快捷键";
        self.nodes[30] = ui_model.button(key_text, action_record);
        self.nodes[31] = ui_model.button(if (inst.visual.effect != 0) "效果：柔和回弹光效" else "效果：简洁", action_effect);
        self.nodes[32] = ui_model.button("取消配置文件任务 / Cancel file task", action_cancel_file);
        self.nodes[32].enabled = .{ .present = 1, .value = @intFromBool(inst.fileBusy()) };
        const ids = [_][]const u8{
            "shelf.heading",
            "shelf.summary",
            "shelf.selection",
            "shelf.status",
            "shelf.divider",
            action_copy_path,
            action_select_next,
            action_refresh,
            action_close,
            "shelf.wheel-config",
            action_wheel,
            action_inner,
            action_outer,
            action_slot,
            action_bind,
            action_lines,
            action_save_profile,
            action_load_profile,
            action_export_profile,
            action_import_profile,
            action_island,
            action_import_plan,
            action_file_import,
            action_file_export,
            action_editor,
            action_motion,
            action_theme,
            action_opacity,
            action_trigger,
            action_icons,
            action_record,
            action_effect,
            action_cancel_file,
        };
        for (&self.nodes, ids) |*n, id| n.id = abi.view(id);
        self.nodes[0].role = .{ .present = 1, .value = abi.view("title") };
        self.nodes[5].kind = .{ .present = 1, .value = abi.view("primary") };
        self.nodes[5].enabled = .{ .present = 1, .value = @intFromBool(copy_cap.enabled) };
        self.nodes[6].enabled = .{ .present = 1, .value = @intFromBool(select_cap.enabled) };
        self.nodes[7].enabled = .{ .present = 1, .value = @intFromBool(refresh_cap.enabled) };

        self.root = ui_model.node(ui_model.NodeKind.stack);
        self.root.id = abi.view("shelf.root");
        self.root.gap = .{ .present = 1, .value = 8 };
        ui_model.withChildren(&self.root, &self.nodes);

        self.tree = std.mem.zeroes(ui_model.Tree);
        self.tree.size = @sizeOf(ui_model.Tree);
        self.tree.root = &self.root;
        self.tree.commands = &panel_commands;
        self.tree.command_count = panel_commands.len;
    }
};

pub const Instance = struct {
    alloc: std.mem.Allocator,
    host: host_mod.Host,
    commands_table: ?commands.Table = null,
    open_command_id: commands.CommandId = 0,
    tray: ?tray_mod.Table = null,
    tray_sub: raw.PulseTraySubscription = 0,
    tray_available: bool = false,
    tray_snapshot_ready: bool = false,
    tray_error: bool = false,

    panel: ?ui_model.Panel = null,
    panel_subs: [panel_commands.len]u64 = @splat(0),
    mount: ?ui_mount.Mount = null,
    timer: owner_timer.Timer = undefined,

    owner_epoch: u64 = 0,
    active: bool = false,
    destroyed: bool = false,
    explicit_item_id: ?u64 = null,

    tray_view: shelf.model.TrayView,
    selection: shelf.model.SelectionTicket = .{},
    registry: shelf.action.Registry = .{},
    reducer: shelf.reducer.Reducer = .{},
    scheduler: shelf.motion.Scheduler = .{},
    panel_frame: PanelFrame = .{},
    wheel_config: dual.Config = .{},
    profile_buf: [profile.capacity]u8 = undefined,
    profile_loaded: bool = false,
    visual: profile.Visual = .{},
    editor_mode: bool = false,
    picker: ?pickers.Table = null,
    picker_request: u64 = 0,
    picker_export: bool = false,
    profile_task: ?async_host.Task = null,
    profile_job: file_job.Job = .{},
    profile_apply: bool = false,
    wheel_layout: ?dual.Layout = null,
    wheel_ticket: shelf.model.SelectionTicket = .{},
    native_surface: native.Surface = .{},
    island: island_mod.Island = .{},
    edit_slot: usize = 0,

    status_buf: [256]u8 = @splat(0),
    status_len: usize = 0,

    // Optional test seam for clipboard writing; null uses Win32 clipboard on Windows.
    clipboard_writer: ?ClipboardWriterFn = null,
    clipboard_ctx: ?*anyopaque = null,

    fn initInPlace(self: *Instance, alloc: std.mem.Allocator, host: host_mod.Host) !void {
        // Copy a static template instead of materializing the full Instance
        // (including the UI frame and reducer queue) on the host thread.
        @memcpy(std.mem.asBytes(self), std.mem.asBytes(&initial_instance));
        self.alloc = alloc;
        self.host = host;
        self.tray_view = shelf.model.TrayView.initEmpty(alloc, 0);
        self.timer = .{
            .callback = &onOwnerTick,
            .user = self,
        };
        self.reducer.init(.{ .sector_count = 6 });
        try self.registerLocalActions();
        _ = self.wheel_config.assign(.inner, 0, action_copy_path);
        _ = self.wheel_config.assign(.inner, 1, action_select_next);
        _ = self.wheel_config.assign(.outer, 0, action_refresh);
    }

    fn profileAction(self: *Instance, operation: u32) void {
        if (self.fileBusy()) return;
        self.closeWheel();
        switch (operation) {
            0, 2 => {
                const encoded = profile.encodeFull(&self.wheel_config, self.visual, &self.profile_buf) catch {
                    self.setStatus("配置无效，未保存");
                    self.refreshPanel();
                    return;
                };
                const ok = if (operation == 0) native.saveProfile(encoded) else self.writeClipboard(encoded);
                self.setStatus(if (ok) "配置已保存或导出" else "无法保存或导出配置");
            },
            1, 3 => {
                const len = native.loadProfile(&self.profile_buf, operation == 3) orelse {
                    self.setStatus("没有可读取的有效配置");
                    self.refreshPanel();
                    return;
                };
                const cfg = profile.decodeFull(self.profile_buf[0..len]) catch {
                    self.setStatus("配置格式或动作不受支持，保留当前设置");
                    self.refreshPanel();
                    return;
                };
                const previous = self.visual;
                self.visual = cfg.visual;
                // Imported profiles cannot silently enable a global shortcut.
                if (operation == 3) self.visual.trigger = @min(self.visual.trigger, 1);
                if ((previous.trigger == 3 or self.visual.trigger == 3) and !self.updateHostShortcut()) {
                    self.visual = previous;
                    self.setStatus("快捷键更新失败，配置保持不变");
                    self.refreshPanel();
                    return;
                }
                self.wheel_config = cfg.wheel;
                self.edit_slot = 0;
                self.setStatus("已载入配置");
            },
            else => return,
        }
        self.refreshPanel();
    }

    fn chooseProfileFile(self: *Instance, exporting: bool) void {
        if (self.picker_request != 0 or self.fileBusy()) return;
        self.closeWheel();
        const table = (self.host.queryOptional(pickers.Table, pickers.name, pickers.version) catch null) orelse {
            self.setStatus("当前宿主不支持文件选择器，请使用剪贴板");
            self.refreshPanel();
            return;
        };
        if (table.cancel == null) return;
        var request_id: u64 = 0;
        const status = if (exporting) blk: {
            const pick = table.pick_folders orelse return;
            const req = pickers.folderRequest("选择导出目录（新文件，不覆盖）", "导出");
            break :blk pick(table.context, &req, onProfilePicked, self, &request_id);
        } else blk: {
            const pick = table.open_files orelse return;
            const filters = [_]pickers.Filter{pickers.filter("Smart Shelf (*.shelf-profile)", "*.shelf-profile")};
            const req = pickers.openFileRequest("选择 Smart Shelf 配置", "导入", &filters);
            break :blk pick(table.context, &req, onProfilePicked, self, &request_id);
        };
        if (status != abi.ok or request_id == 0) {
            self.setStatus("无法打开配置文件选择器");
            self.refreshPanel();
            return;
        }
        self.picker = table;
        self.picker_request = request_id;
        self.picker_export = exporting;
    }

    fn cancelPicker(self: *Instance) void {
        if (self.picker_request == 0) return;
        const table = self.picker orelse return;
        const cancel = table.cancel orelse return;
        host_mod.mapStatus(cancel(table.context, self.picker_request)) catch |err| switch (err) {
            error.State => {},
            else => {
                diag.status("smart-shelf-picker-cancel", @intFromError(err));
                return;
            },
        };
        self.picker_request = 0;
        self.picker = null;
    }

    fn fileBusy(self: *const Instance) bool {
        return if (self.profile_task) |task| task.occupied() else false;
    }

    fn startProfileFile(self: *Instance, path: []const u8) void {
        if (self.fileBusy()) return;
        const table = async_host.taskTable(self.host) catch {
            self.setStatus("宿主任务接口不可用，请使用剪贴板");
            self.refreshPanel();
            return;
        };
        const data: ?[]const u8 = if (self.picker_export) profile.encodeFull(&self.wheel_config, self.visual, &self.profile_buf) catch return else null;
        if (!self.profile_job.prepare(path, data)) return;
        self.profile_task = async_host.Task.init(table) catch return;
        var desc = std.mem.zeroes(raw.PulseTaskDescriptor);
        desc.size = async_host.descriptor_v1_size;
        desc.title = abi.view("Smart Shelf profile file");
        desc.type = abi.view("smart-shelf.profile");
        desc.work = &file_job.Job.work;
        desc.user = &self.profile_job;
        desc.on_cancel = &file_job.Job.cancel;
        self.timer.set(true) catch {
            self.setStatus("任务计时器不可用，未启动文件操作");
            self.refreshPanel();
            return;
        };
        self.profile_task.?.start(&desc) catch {
            self.setStatus("宿主拒绝配置文件任务");
            self.refreshPanel();
            return;
        };
        self.profile_apply = true;
        self.setStatus("配置文件任务运行中");
        self.refreshPanel();
    }

    fn finishProfileFile(self: *Instance) void {
        if (self.profile_task) |*task| {
            if (!task.occupied()) return;
            const state = (task.pollReleasedTerminal() catch return) orelse return;
            const apply = self.profile_apply;
            self.profile_apply = false;
            if (!self.active or !apply) return;
            if (state == .completed) {
                if (self.profile_job.exporting) {
                    self.setStatus("已导出 SmartShelf.shelf-profile");
                } else {
                    if (profile.decodeFull(self.profile_job.bytes[0..self.profile_job.len])) |cfg| {
                        self.closeWheel();
                        const previous = self.visual;
                        self.visual = cfg.visual;
                        self.visual.trigger = @min(self.visual.trigger, 1);
                        if (previous.trigger == 3 and !self.updateHostShortcut()) {
                            self.visual = previous;
                            self.setStatus("快捷键更新失败，配置保持不变");
                            self.island.signal(3);
                            self.refreshPanel();
                            return;
                        }
                        self.wheel_config = cfg.wheel;
                        self.edit_slot = 0;
                        self.setStatus("已导入配置，保存后持久化");
                    } else |_| {
                        self.setStatus("配置文件无效，保留原设置");
                        self.island.signal(3);
                        self.refreshPanel();
                        return;
                    }
                }
                self.island.signal(2);
            } else {
                self.setStatus(if (state == .cancelled) "配置文件任务已取消" else "配置文件任务失败");
                self.island.signal(if (state == .cancelled) 4 else 3);
            }
            self.refreshPanel();
        }
    }

    fn cancelProfileFile(self: *Instance) void {
        if (self.profile_task) |*task| task.cancel() catch |err| diag.status("smart-shelf-file-cancel", @intFromError(err));
    }

    fn updateHostShortcut(self: *Instance) bool {
        if (self.open_command_id == 0) return false;
        const table = (self.host.queryOptional(raw.PulseCommandsV2, commands.interface_name, raw.PULSE_COMMANDS_VERSION_2) catch null) orelse return false;
        const update = table.update_command orelse return false;
        var desc = commands.descriptor(command_open, "Smart Shelf: 打开灵动架 / Open Smart Shelf", &onOpenCommand);
        desc.kinds = commands.Kind.files | commands.Kind.directories | commands.Kind.background;
        desc.max_selection = 4096;
        desc.user = self;
        if (self.visual.trigger == 3) {
            if (self.visual.hotkey_key == 0x20) return false;
            desc.virtual_key = self.visual.hotkey_key;
            desc.modifiers = (if (self.visual.hotkey_mods & 2 != 0) commands.Modifier.ctrl else @as(u32, 0)) |
                (if (self.visual.hotkey_mods & 1 != 0) commands.Modifier.alt else @as(u32, 0)) |
                (if (self.visual.hotkey_mods & 4 != 0) commands.Modifier.shift else @as(u32, 0));
        }
        return update(table.context, self.open_command_id, &desc) == abi.ok;
    }

    fn updateIsland(self: *Instance) void {
        self.island.task_active = @intFromBool(self.fileBusy());
        self.island.drag_ready = @intFromBool(self.evaluateAction(action_copy_path).enabled and self.selection.count == 1);
        self.island.visual = self.visual;
        self.island.count = @intCast(self.tray_view.items.len);
        self.island.selected = @intCast(self.selection.count);
        self.island.drop_ready = @intFromBool(self.active and self.tray != null and self.tray.?.collect != null);
        self.island.update();
    }

    fn toggleIsland(self: *Instance) void {
        if (self.island.window != null) {
            if (!self.island.close()) diag.event("smart-shelf-island-close-retained");
        } else {
            self.island.user = self;
            self.island.event = &onIslandEvent;
            self.island.drop = &onIslandDrop;
            self.updateIsland();
            if (!self.island.open()) self.setStatus("原生灵动架不可用");
        }
        self.refreshPanel();
    }

    fn dragSelected(self: *Instance) void {
        if (!self.active or self.destroyed or self.island.dragging != 0 or !self.evaluateAction(action_copy_path).enabled) return;
        const ids = self.selection.selectedIds();
        if (ids.len != 1) return;
        const item = self.tray_view.findById(ids[0]) orelse return;
        const path = self.tray_view.pathOf(item.*);
        if (!action_sdk.validateDrop(&.{abi.view(path)})) {
            self.setStatus("仅支持拖出普通本地文件路径");
            self.refreshPanel();
            return;
        }
        const result = self.island.dragPath(path);
        if (!self.active or self.destroyed) return;
        self.setStatus(switch (result) {
            1 => "拖放目标接受复制请求；不代表目标写入完成",
            2 => "已取消拖出",
            else => "拖出失败或目标拒绝",
        });
        self.refreshPanel();
    }

    fn dispatchLocal(self: *Instance, id: []const u8) bool {
        const action = action_sdk.Action.parse(id) orelse return false;
        if (!self.active or self.destroyed or !self.evaluateAction(id).enabled) return false;
        switch (action) {
            .copy_path => self.executeCopyPath(),
            .select_next => self.executeSelectNext(),
            .refresh => self.executeRefresh(),
        }
        return true;
    }

    fn importActionPlan(self: *Instance) void {
        self.closeWheel();
        const len = native.loadProfile(&self.profile_buf, true) orelse {
            self.setStatus("剪贴板没有动作绑定");
            self.refreshPanel();
            return;
        };
        const id = action_plan.decode(self.profile_buf[0..len]) orelse {
            self.setStatus("动作绑定无效或不受支持");
            self.refreshPanel();
            return;
        };
        const ring: dual.Ring = if (self.edit_slot < dual.max_slots) .inner else .outer;
        if (!self.wheel_config.assign(ring, self.edit_slot % dual.max_slots, id)) {
            self.setStatus("槽位无效");
        } else {
            self.setStatus("已绑定动作；按保存以持久化");
        }
        self.refreshPanel();
    }

    fn closeWheel(self: *Instance) void {
        self.wheel_layout = null;
        self.editor_mode = false;
        self.scheduler.hideAllImmediate(self.owner_epoch, self.reducer.surface_generation);
        if (!self.native_surface.close()) diag.event("smart-shelf-native-close-retained");
    }

    fn openWheel(self: *Instance) void {
        self.openWheelMode(false);
    }

    fn openWheelMode(self: *Instance, editing: bool) void {
        self.closeWheel();
        self.editor_mode = editing;
        if (self.native_surface.window != null) return;
        const m = native.Surface.metrics() orelse {
            self.setStatus("原生轮盘不可用，使用普通面板");
            self.refreshPanel();
            return;
        };
        if (m.dpi < 48 or m.dpi > 960 or m.right <= m.left or m.bottom <= m.top) return;
        const scale = @as(f32, @floatFromInt(m.dpi)) / 96.0;
        const available = @as(f32, @floatFromInt(@min(m.right - m.left, m.bottom - m.top))) / scale;
        const layout = dual.Layout.compute(&self.wheel_config, available) orelse {
            self.setStatus("当前工作区太小，使用普通面板");
            self.refreshPanel();
            return;
        };
        const size: i32 = @intFromFloat(@ceil(layout.outer_radius * 2.0 * scale));
        if (size < 1 or size > 4096 or size > m.right - m.left or size > m.bottom - m.top) return;
        const x = std.math.clamp(m.x - @divTrunc(size, 2), m.left, m.right - size);
        const y = std.math.clamp(m.y - @divTrunc(size, 2), m.top, m.bottom - size);
        self.wheel_layout = layout;
        self.wheel_ticket = self.selection;
        const f = &self.native_surface.frame;
        f.width = size;
        f.height = size;
        f.outer_radius = @as(f32, @floatFromInt(size)) * 0.5;
        const px_scale = f.outer_radius / layout.outer_radius;
        f.center_radius = layout.center_radius * px_scale;
        f.split_radius = layout.split_radius * px_scale;
        f.inner_count = layout.inner_count;
        f.outer_count = layout.outer_count;
        f.separators = @intFromBool(self.wheel_config.separators);
        for (0..dual.center_slot) |i| {
            const ring: dual.Ring = if (i < dual.max_slots) .inner else .outer;
            const index = i % dual.max_slots;
            if (index >= self.wheel_config.count(ring)) continue;
            const a = dual.arc(self.wheel_config.count(ring), index);
            const s = &f.slots[i];
            s.start_deg = a.start_deg;
            s.sweep_deg = a.sweep_deg;
            s.center_deg = a.center_deg;
            const id = self.wheel_config.idAt(i);
            s.set(self.slotLabel(id), editing or (id.len != 0 and self.evaluateAction(id).enabled));
        }
        f.slots[dual.center_slot].set(if (editing) "完成编辑" else "设置", true);
        self.native_surface.visual = self.visual;
        self.native_surface.edit_mode = @intFromBool(editing);
        self.native_surface.user = self;
        self.native_surface.callback = &onNativeWheel;
        self.scheduler.updateSettings(.{ .enabled = self.visual.motion != 0, .duration_scale = self.visual.durationScale(), .system_reduced_motion = !native.animationsEnabled() });
        self.scheduler.openWheel(native.nowMs(), self.owner_epoch, self.reducer.surface_generation);
        if (!self.native_surface.open(x, y)) {
            self.closeWheel();
            self.setStatus("无法打开原生轮盘，使用普通面板");
            self.refreshPanel();
        }
    }

    fn slotLabel(self: *const Instance, id: []const u8) []const u8 {
        if (self.visual.icons != 0) {
            if (std.mem.eql(u8, id, action_copy_path)) return "▣ 复制路径";
            if (std.mem.eql(u8, id, action_select_next)) return "↻ 切换选择";
            if (std.mem.eql(u8, id, action_refresh)) return "↺ 刷新";
        }
        return if (self.registry.find(id)) |desc| desc.label else "空槽";
    }

    fn editWheelSlot(self: *Instance, slot: usize) void {
        const ring: dual.Ring = if (slot < dual.max_slots) .inner else .outer;
        const current = self.wheel_config.idAt(slot);
        var next: usize = 0;
        for (profile.ids, 0..) |id, index| {
            if (std.mem.eql(u8, id, current)) {
                next = (index + 1) % profile.ids.len;
                break;
            }
        }
        if (!self.wheel_config.assign(ring, slot % dual.max_slots, profile.ids[next])) return;
        self.edit_slot = slot;
        self.native_surface.frame.slots[slot].set(self.slotLabel(profile.ids[next]), true);
        native.repaint(&self.native_surface);
        self.setStatus("已编辑槽位，完成后保存配置");
    }

    fn changeVisual(self: *Instance, id: []const u8) void {
        self.closeWheel();
        if (std.mem.eql(u8, id, action_motion)) self.visual.motion = (self.visual.motion + 1) % 4;
        if (std.mem.eql(u8, id, action_theme)) self.visual.theme = (self.visual.theme + 1) % 3;
        if (std.mem.eql(u8, id, action_opacity)) self.visual.opacity = switch (self.visual.opacity) {
            255 => 220,
            220 => 180,
            else => 255,
        };
        if (std.mem.eql(u8, id, action_trigger)) {
            const previous = self.visual;
            self.visual.trigger = (self.visual.trigger + 1) % 4;
            if (self.visual.trigger == 3 and self.visual.hotkey_key == 0x20) self.visual.hotkey_key = 'K';
            if ((previous.trigger == 3 or self.visual.trigger == 3) and !self.updateHostShortcut()) {
                self.visual = previous;
                self.setStatus("Pulse 快捷键更新失败或当前宿主不支持");
            }
        }
        if (std.mem.eql(u8, id, action_effect)) self.visual.effect = 1 - self.visual.effect;
        if (std.mem.eql(u8, id, action_icons)) self.visual.icons = 1 - self.visual.icons;
        self.refreshPanel();
    }

    fn changeWheelCount(self: *Instance, ring: dual.Ring) void {
        self.closeWheel();
        const current = self.wheel_config.count(ring);
        _ = self.wheel_config.setCount(ring, @intCast(if (current == dual.max_slots) 2 else current + 1));
        if (self.edit_slot % dual.max_slots >= self.wheel_config.count(if (self.edit_slot < dual.max_slots) .inner else .outer)) self.edit_slot = 0;
        self.refreshPanel();
    }

    fn nextEditSlot(self: *Instance) void {
        const ring: dual.Ring = if (self.edit_slot < dual.max_slots) .inner else .outer;
        const next = self.edit_slot % dual.max_slots + 1;
        self.edit_slot = if (next < self.wheel_config.count(ring)) self.edit_slot + 1 else if (ring == .inner) dual.max_slots else 0;
        self.refreshPanel();
    }

    fn cycleBinding(self: *Instance) void {
        self.closeWheel();
        const ids = [_][]const u8{ "", action_copy_path, action_select_next, action_refresh };
        var next: usize = 0;
        for (ids, 0..) |id, i| {
            if (std.mem.eql(u8, id, self.wheel_config.idAt(self.edit_slot))) {
                next = (i + 1) % ids.len;
                break;
            }
        }
        const ring: dual.Ring = if (self.edit_slot < dual.max_slots) .inner else .outer;
        _ = self.wheel_config.assign(ring, self.edit_slot % dual.max_slots, ids[next]);
        self.refreshPanel();
    }

    fn registerLocalActions(self: *Instance) !void {
        try self.registry.register(.{
            .id = action_copy_path,
            .label = "Copy path",
            .slot = 0,
            .level = 0,
            .risk = .clipboard,
            .selection = .{
                .allow_empty = false,
                .allow_single_file = true,
                .allow_single_folder = true,
                .allow_multiple = false,
            },
            .evaluate = &evalCopyPath,
        });
        try self.registry.register(.{
            .id = action_select_next,
            .label = "Cycle selection",
            .slot = 1,
            .level = 0,
            .risk = .read_only,
            .selection = .{ .allow_empty = true },
            .evaluate = &evalHasItems,
        });
        try self.registry.register(.{
            .id = action_refresh,
            .label = "Refresh tray",
            .slot = 2,
            .level = 0,
            .risk = .read_only,
            .selection = .{ .allow_empty = true },
            .evaluate = &evalTrayAvailable,
            .user = self,
        });
    }

    fn setStatus(self: *Instance, msg: []const u8) void {
        const n = @min(msg.len, self.status_buf.len);
        @memcpy(self.status_buf[0..n], msg[0..n]);
        self.status_len = n;
    }

    fn evaluateAction(self: *const Instance, action_id: []const u8) shelf.action.Capability {
        const desc = self.registry.find(action_id) orelse return shelf.action.Capability.deny(.provider_unavailable);
        const summary = self.selection.summarize(&self.tray_view);
        const ctx: shelf.action.EvalContext = .{
            .view = &self.tray_view,
            .ticket = &self.selection,
            .summary = summary,
            .busy = self.reducer.hasActiveTask(),
            .provider_ready = self.active,
        };
        return self.registry.evaluateAction(desc, &ctx);
    }

    fn syncSelectionFromTray(self: *Instance) void {
        if (self.tray_view.items.len == 0) {
            self.selection = .{};
            return;
        }
        if (self.explicit_item_id) |id| {
            // Never select a different file merely because the old index was
            // reused. A vanished selection stays empty until explicit cycling.
            self.selection = shelf.model.SelectionTicket.latchExplicit(self.owner_epoch, self.reducer.surface_generation, &self.tray_view, &.{id}) catch .{};
            return;
        }
        // If only 1 item is in the tray, latch it as an explicit single selection
        // so single-item actions (`shelf.copy_path`) work immediately.
        if (self.tray_view.items.len == 1 and !self.tray_view.isOverflowed()) {
            const id = self.tray_view.items[0].item_id;
            self.selection = shelf.model.SelectionTicket.latchExplicit(self.owner_epoch, self.reducer.surface_generation, &self.tray_view, &.{id}) catch .{};
            self.explicit_item_id = id;
            return;
        }
        if (!self.tray_view.isOverflowed()) {
            self.selection = shelf.model.SelectionTicket.latchWholeTray(self.owner_epoch, self.reducer.surface_generation, &self.tray_view) catch .{};
        } else {
            // Overflowed tray: refuse implicit whole-tray selection; user can cycle explicit single items.
            self.selection = .{};
        }
    }

    fn applyTraySnapshot(self: *Instance, snapshot: [*c]const raw.PulseTraySnapshot) void {
        if (!self.active or self.destroyed) return;
        self.closeWheel();
        const next_view = shelf.model.TrayView.fromRaw(self.alloc, self.owner_epoch, snapshot) catch |err| {
            self.tray_error = true;
            self.tray_snapshot_ready = false;
            self.tray_view.deinit();
            self.tray_view = shelf.model.TrayView.initEmpty(self.alloc, self.owner_epoch);
            self.selection = .{};
            self.explicit_item_id = null;
            self.setStatus(if (err == error.OutOfMemory)
                "Out of memory copying tray snapshot / 内存不足，无法复制托盘快照"
            else
                "Rejected malformed tray snapshot / 托盘快照格式无效，已拒绝");
            self.refreshPanel();
            return;
        };
        if (self.tray_snapshot_ready and next_view.revision < self.tray_view.revision) {
            var stale = next_view;
            stale.deinit();
            return;
        }
        self.tray_view.deinit();
        self.tray_view = next_view;
        self.tray_error = false;
        self.tray_snapshot_ready = true;
        _ = self.reducer.applyControl(.{ .tray_revision_changed = self.tray_view.revision }, &self.tray_view, &self.selection, &self.registry, true);
        self.syncSelectionFromTray();
        self.refreshPanel();
    }

    fn refreshPanel(self: *Instance) void {
        if (!self.active or self.destroyed) return;
        self.updateIsland();
        const panel = &(self.panel orelse return);
        self.panel_frame.build(self);
        panel.update(&self.panel_frame.tree) catch |err| {
            diag.status("smart-shelf-panel-update", @intFromError(err));
        };
    }

    fn executeCopyPath(self: *Instance) void {
        const eff = self.reducer.applyControl(.{ .explicit_action = .{ .action_id = action_copy_path, .now_ms = 0 } }, &self.tray_view, &self.selection, &self.registry, true);
        if (eff.kind != .dispatch_action) {
            self.setStatus(disabledReasonText(eff.refusal_reason));
            self.refreshPanel();
            return;
        }
        const inv_id = eff.dispatch_invocation_id;
        const ids = self.selection.selectedIds();
        if (ids.len != 1) {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .failed, 0, "Select a single item to copy its path / 请先选中单个项目再复制路径"));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus("Select a single item to copy its path / 请先选中单个项目再复制路径");
            self.refreshPanel();
            return;
        }
        const item = self.tray_view.findById(ids[0]) orelse {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .failed, 0, "Selected item is no longer present / 选中项已不存在"));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus("Selected item is no longer present / 选中项已不存在");
            self.refreshPanel();
            return;
        };
        const path = self.tray_view.pathOf(item.*);
        const ok = self.writeClipboard(path);
        self.island.signal(if (ok) 2 else 3);
        if (ok) {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .completed, 1, ""));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus("Copied selected path to clipboard / 已复制选中路径到剪贴板");
        } else {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .failed, 0, "Clipboard unavailable / 剪贴板暂不可用"));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus("Clipboard unavailable / 剪贴板暂不可用");
        }
        self.refreshPanel();
    }

    fn executeSelectNext(self: *Instance) void {
        self.closeWheel();
        if (self.tray_view.items.len == 0) {
            self.setStatus("Tray has no usable items / 暂存托盘暂无可用项目");
            self.refreshPanel();
            return;
        }
        var next: usize = 0;
        if (self.explicit_item_id) |id| {
            for (self.tray_view.items, 0..) |item, i| {
                if (item.item_id == id) {
                    next = i + 1;
                    break;
                }
            }
        }
        self.explicit_item_id = if (next < self.tray_view.items.len)
            self.tray_view.items[next].item_id
        else if (!self.tray_view.isOverflowed() and self.tray_view.items.len > 1)
            null
        else
            self.tray_view.items[0].item_id;
        self.syncSelectionFromTray();
        self.island.signal(2);
        self.setStatus("Selection updated / 已切换选中项");
        self.refreshPanel();
    }

    fn executeRefresh(self: *Instance) void {
        self.closeWheel();
        const tray = self.tray orelse {
            self.setStatus("StagingTray unavailable on this host / 当前宿主不支持暂存托盘接口");
            self.refreshPanel();
            return;
        };
        const snap_fn = tray.snapshot orelse {
            self.setStatus("StagingTray snapshot callback missing / 暂存托盘快照接口不可用");
            self.refreshPanel();
            return;
        };
        const status = snap_fn(tray.context, &onTraySnapshot, self);
        if (status != abi.ok) {
            self.tray_error = true;
            self.tray_snapshot_ready = false;
            self.tray_view.deinit();
            self.tray_view = shelf.model.TrayView.initEmpty(self.alloc, self.owner_epoch);
            self.selection = .{};
            self.island.signal(3);
            self.setStatus("Tray snapshot request failed / 读取暂存托盘快照失败");
            self.refreshPanel();
        } else if (!self.tray_error) {
            self.island.signal(2);
            self.setStatus("Tray refreshed / 已刷新托盘状态");
            self.refreshPanel();
        }
    }

    fn writeClipboard(self: *Instance, path: []const u8) bool {
        if (self.clipboard_writer) |writer| return writer(self.clipboard_ctx, path);
        return writeWin32Clipboard(path);
    }

    fn openPanel(self: *Instance) host_mod.Error!void {
        if (!self.active or self.destroyed) return error.State;
        if (self.panel != null) {
            self.refreshPanel();
            return;
        }
        if (!self.profile_loaded) {
            self.profile_loaded = true;
            if (native.loadProfile(&self.profile_buf, false)) |len| {
                if (profile.decodeFull(self.profile_buf[0..len])) |cfg| {
                    self.wheel_config = cfg.wheel;
                    self.visual = cfg.visual;
                    if (self.visual.trigger == 3 and !self.updateHostShortcut()) self.visual.trigger = 1;
                } else |_| {
                    self.setStatus("已保存配置无效，保留默认值");
                }
            }
        }
        self.panel_frame.build(self);
        var panel = try ui_model.Panel.open(self.host, panel_title, &self.panel_frame.tree);
        var subs: [panel_commands.len]u64 = @splat(0);
        errdefer {
            for (&subs) |*sub| {
                if (sub.* == 0) continue;
                if (panel.unsubscribe(sub.*)) |_| {
                    sub.* = 0;
                } else |err| {
                    diag.status("smart-shelf-open-rollback-unsub", @intFromError(err));
                }
            }
            if (panel.close()) |_| {} else |err| {
                diag.status("smart-shelf-open-rollback-close", @intFromError(err));
                self.panel = panel;
                self.panel_subs = subs;
            }
        }
        for (panel_commands, 0..) |cmd, i| {
            subs[i] = try panel.subscribeCommand(abi.slice(cmd).?, &onPanelCommand, self);
        }

        self.panel = panel;
        self.panel_subs = subs;
        self.mount = ui_mount.Mount.init(self.host) catch null;
        if (self.mount) |m| {
            m.request(panel.id, .sidebar) catch |err| diag.status("smart-shelf-mount-refused", @intFromError(err));
        }
        _ = self.reducer.applyControl(.toggle_compact, &self.tray_view, &self.selection, &self.registry, true);
        self.syncSelectionFromTray();
        self.refreshPanel();
    }

    fn closePanel(self: *Instance) host_mod.Error!void {
        self.closeWheel();
        self.cancelPicker();
        self.profile_apply = false;
        self.cancelProfileFile();
        if (!self.island.close()) diag.event("smart-shelf-island-close-retained");
        var first_err: ?host_mod.Error = null;
        if (self.panel) |*panel| {
            for (&self.panel_subs) |*sub| {
                if (sub.* == 0) continue;
                panel.unsubscribe(sub.*) catch |err| {
                    if (first_err == null) first_err = err;
                    continue;
                };
                sub.* = 0;
            }
            if (panel.close()) |_| {
                self.panel = null;
                self.panel_subs = @splat(0);
            } else |err| {
                if (first_err == null) first_err = err;
            }
        }
        _ = self.reducer.applyControl(.hide_surface, &self.tray_view, &self.selection, &self.registry, true);
        if (first_err) |err| return err;
    }

    fn cleanupHostResources(self: *Instance) void {
        self.closePanel() catch |err| diag.status("smart-shelf-close-panel", @intFromError(err));
        if (self.tray) |tray| {
            if (self.tray_sub != 0) {
                tray_mod.unsubscribe(tray, &self.tray_sub) catch |err| diag.status("smart-shelf-tray-unsub", @intFromError(err));
            }
        }
        if (self.commands_table) |*table| {
            if (self.open_command_id != 0) {
                if (table.unregister(self.open_command_id)) |_| {
                    self.open_command_id = 0;
                } else |err| switch (err) {
                    error.State => self.open_command_id = 0,
                    else => diag.status("smart-shelf-cmd-unreg", @intFromError(err)),
                }
            }
        }
    }
};

const initial_instance: Instance = .{
    .alloc = undefined,
    .host = undefined,
    .tray_view = undefined,
};

fn evalCopyPath(ctx: *const shelf.action.EvalContext) shelf.action.Capability {
    if (ctx.summary.count != 1) return shelf.action.Capability.deny(.unsupported_item_kind);
    const ids = ctx.ticket.selectedIds();
    if (ids.len != 1) return shelf.action.Capability.deny(.no_selection);
    const item = ctx.view.findById(ids[0]) orelse return shelf.action.Capability.deny(.missing_or_in_flight);
    if (!item.isActionable()) return shelf.action.Capability.deny(.missing_or_in_flight);
    return switch (item.path_kind) {
        .windows_drive, .windows_unc, .windows_extended_drive, .windows_extended_unc, .posix_absolute => shelf.action.Capability.allow(),
        else => shelf.action.Capability.deny(.policy_denied),
    };
}

fn evalHasItems(ctx: *const shelf.action.EvalContext) shelf.action.Capability {
    return if (ctx.view.items.len > 0) shelf.action.Capability.allow() else shelf.action.Capability.deny(.no_selection);
}

fn evalTrayAvailable(ctx: *const shelf.action.EvalContext) shelf.action.Capability {
    const inst: *const Instance = @ptrCast(@alignCast(ctx.user orelse return shelf.action.Capability.deny(.provider_unavailable)));
    return if (inst.tray_available) shelf.action.Capability.allow() else shelf.action.Capability.deny(.provider_unavailable);
}

fn disabledReasonText(reason: shelf.action.DisabledReason) []const u8 {
    return switch (reason) {
        .none => "Action ready",
        .no_selection => "No usable item selected / 未选中可用项目",
        .overflow_selection => "Tray overflowed: select a single item / 托盘超限，请先选中单个项目",
        .unsupported_item_kind => "Select a single item for this action / 此操作仅支持单个项目",
        .provider_unavailable => "Required host capability unavailable / 宿主能力不可用",
        .busy => "Another action is already in progress / 已有操作正在执行",
        .stale_context => "Tray changed; please refresh and retry / 托盘已变化，请刷新后重试",
        .policy_denied => "Path kind is not supported for clipboard copy / 不支持复制此类路径",
        .missing_or_in_flight => "Selected item is missing or in-flight / 选中项已缺失或正在传输",
    };
}

fn onOwnerTick(user: *anyopaque) void {
    const self: *Instance = @ptrCast(@alignCast(user));
    if (!self.active or self.destroyed) {
        self.timer.set(false) catch |err| diag.status("smart-shelf-timer-disarm", @intFromError(err));
        return;
    }
    self.finishProfileFile();
    if (!self.scheduler.needsTimer() and !self.fileBusy()) {
        self.timer.set(false) catch |err| diag.status("smart-shelf-timer-idle-stop", @intFromError(err));
    }
}

fn onTraySnapshot(user: ?*anyopaque, snapshot: [*c]const raw.PulseTraySnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.applyTraySnapshot(snapshot);
}

fn onOpenCommand(user: ?*anyopaque, _: commands.CommandId, _: [*c]const commands.SelectionSnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.active or self.destroyed) return;
    self.openPanel() catch |err| {
        diag.status("smart-shelf-open-failed", @intFromError(err));
        return;
    };
    if (self.visual.trigger == 3) self.openWheel();
}

fn onProfilePicked(user: ?*anyopaque, result: [*c]const pickers.Result) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (result == null or result[0].size < @sizeOf(pickers.Result) or self.picker_request == 0 or result[0].request_id != self.picker_request) return;
    self.picker_request = 0;
    self.picker = null;
    if (!self.active or self.destroyed or self.panel == null) return;
    if (result[0].outcome != pickers.accepted or result[0].path_count != 1 or result[0].paths == null) {
        self.setStatus("文件选择取消或失败，配置未改变");
        self.refreshPanel();
        return;
    }
    const path = abi.slice(result[0].paths[0]) orelse return;
    if (!action_sdk.validateDrop(&.{abi.view(path)})) {
        self.setStatus("仅支持普通本地路径");
        self.refreshPanel();
        return;
    }
    self.startProfileFile(path);
}

fn onIslandEvent(user: ?*anyopaque, event: u32) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.active or self.destroyed or self.panel == null) return;
    if (event == 1) self.openWheel();
    if (event == 2) self.island.signal(4);
    if (event == 4) self.dragSelected();
    if (event == 3) {
        const previous = self.visual;
        self.visual.hotkey_key = self.island.visual.hotkey_key;
        self.visual.hotkey_mods = self.island.visual.hotkey_mods;
        if (self.visual.trigger == 3 and !self.updateHostShortcut()) {
            self.visual = previous;
            self.setStatus("宿主快捷键不支持或冲突，保留旧设置");
        } else self.setStatus("快捷键已修改，保存后持久化");
        self.refreshPanel();
    }
}

fn onIslandDrop(user: ?*anyopaque, paths: [*]const abi.StringView, count: usize) callconv(.c) c_int {
    const self: *Instance = @ptrCast(@alignCast(user orelse return 0));
    if (!self.active or self.destroyed or self.island.window == null or count == 0 or count > 256) return 0;
    const tray = self.tray orelse return 0;
    if (!action_sdk.validateDrop(paths[0..count])) {
        self.setStatus("拒绝无效、网络或设备路径");
        self.refreshPanel();
        return 0;
    }
    // Explicit user drop is a reference-collection request only. The host
    // owns admission and future transfer. Never open or move these files here.
    tray_mod.collectCopy(tray, paths[0..count]) catch {
        self.setStatus("宿主拒绝暂存请求");
        self.refreshPanel();
        return 0;
    };
    self.setStatus("已向宿主提交暂存请求");
    self.refreshPanel();
    return 1;
}

fn onNativeWheel(user: ?*anyopaque, event: u32, x: i32, y: i32) callconv(.c) i32 {
    const self: *Instance = @ptrCast(@alignCast(user orelse return -1));
    if (!self.active or self.destroyed or self.panel == null or self.reducer.surface == .hidden) return -1;
    const layout = self.wheel_layout orelse return -1;
    if (event == 2) {
        const frame = self.scheduler.advance(native.nowMs());
        if (!self.scheduler.needsTimer()) return -1;
        return @intFromFloat(@round(255.0 * frame.alpha));
    }
    if (event == 0) {
        const radius = self.native_surface.frame.outer_radius;
        const scale = layout.outer_radius / radius;
        const hit = layout.hit((@as(f32, @floatFromInt(x)) - radius) * scale, (@as(f32, @floatFromInt(y)) - radius) * scale) orelse return -1;
        return @intCast(hit);
    }
    if (event != 1 or x < 0 or x > dual.center_slot) return -1;
    const slot: usize = @intCast(x);
    if (self.native_surface.frame.slots[slot].enabled == 0) return -1;
    if (self.editor_mode and slot != dual.center_slot) {
        self.editWheelSlot(slot);
        return 0;
    }
    self.closeWheel();
    if (slot == dual.center_slot) {
        self.refreshPanel();
        return 0;
    }
    const id = self.wheel_config.idAt(slot);
    if (!self.evaluateAction(id).enabled) return -1;
    if (std.mem.eql(u8, id, action_copy_path)) {
        _ = self.wheel_ticket.revalidateForSurface(self.owner_epoch, self.reducer.surface_generation, &self.tray_view) catch return -1;
        if (!std.mem.eql(u64, self.wheel_ticket.selectedIds(), self.selection.selectedIds())) return -1;
    }
    return if (self.dispatchLocal(id)) 0 else -1;
}

fn onPanelCommand(user: ?*anyopaque, panel_id: u64, command: abi.StringView) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.active or self.destroyed or self.reducer.surface == .hidden) return;
    const panel = self.panel orelse return;
    if (panel.id != panel_id) return;
    const id = abi.slice(command) orelse return;
    if (std.mem.eql(u8, id, action_copy_path)) {
        self.executeCopyPath();
    } else if (std.mem.eql(u8, id, action_select_next)) {
        self.executeSelectNext();
    } else if (std.mem.eql(u8, id, action_refresh)) {
        self.executeRefresh();
    } else if (std.mem.eql(u8, id, action_record)) {
        if (self.island.window == null) self.toggleIsland();
        if (!self.island.recordShortcut()) self.setStatus("录制不可用，请打开并聚焦灵动架");
        self.refreshPanel();
    } else if (std.mem.eql(u8, id, action_cancel_file)) {
        self.cancelProfileFile();
    } else if (std.mem.eql(u8, id, action_file_import)) {
        self.chooseProfileFile(false);
    } else if (std.mem.eql(u8, id, action_file_export)) {
        self.chooseProfileFile(true);
    } else if (std.mem.eql(u8, id, action_editor)) {
        self.openWheelMode(true);
    } else if (std.mem.eql(u8, id, action_motion) or std.mem.eql(u8, id, action_theme) or std.mem.eql(u8, id, action_opacity) or std.mem.eql(u8, id, action_trigger) or std.mem.eql(u8, id, action_icons) or std.mem.eql(u8, id, action_effect)) {
        self.changeVisual(id);
    } else if (std.mem.eql(u8, id, action_import_plan)) {
        self.importActionPlan();
    } else if (std.mem.eql(u8, id, action_island)) {
        self.toggleIsland();
    } else if (std.mem.eql(u8, id, action_wheel)) {
        self.openWheel();
    } else if (std.mem.eql(u8, id, action_inner)) {
        self.changeWheelCount(.inner);
    } else if (std.mem.eql(u8, id, action_outer)) {
        self.changeWheelCount(.outer);
    } else if (std.mem.eql(u8, id, action_slot)) {
        self.nextEditSlot();
    } else if (std.mem.eql(u8, id, action_bind)) {
        self.cycleBinding();
    } else if (std.mem.eql(u8, id, action_lines)) {
        self.closeWheel();
        self.wheel_config.separators = !self.wheel_config.separators;
        self.refreshPanel();
    } else if (std.mem.eql(u8, id, action_save_profile)) {
        self.profileAction(0);
    } else if (std.mem.eql(u8, id, action_load_profile)) {
        self.profileAction(1);
    } else if (std.mem.eql(u8, id, action_export_profile)) {
        self.profileAction(2);
    } else if (std.mem.eql(u8, id, action_import_profile)) {
        self.profileAction(3);
    } else if (std.mem.eql(u8, id, action_close)) {
        self.closePanel() catch |err| diag.status("smart-shelf-close-btn", @intFromError(err));
    }
}

fn activate(raw_ptr: ?*anyopaque) callconv(.c) abi.Status {
    const self: *Instance = @ptrCast(@alignCast(raw_ptr orelse return abi.error_argument));
    if (self.destroyed) return abi.error_state;
    if (self.active) return abi.ok;
    self.finishProfileFile();
    if (self.panel != null or self.native_surface.window != null or self.island.window != null or self.island.dragging != 0 or self.picker_request != 0 or self.fileBusy() or self.tray_sub != 0 or self.open_command_id != 0) return abi.error_state;

    // 1. Register explicit open command (default OFF: never auto-open panel here).
    if (self.commands_table == null) {
        self.commands_table = commands.Table.init(self.host) catch |err| return statusOf(err);
    }
    if (self.open_command_id == 0) {
        var desc = commands.descriptor(command_open, "Smart Shelf: 打开灵动架 / Open Smart Shelf", &onOpenCommand);
        desc.kinds = commands.Kind.files | commands.Kind.directories | commands.Kind.background;
        desc.min_selection = 0;
        desc.max_selection = 4096;
        desc.user = self;
        self.open_command_id = self.commands_table.?.register(&desc) catch |err| return statusOf(err);
    }

    self.owner_epoch += 1;
    self.active = true;
    _ = self.reducer.applyControl(.{ .activate = self.owner_epoch }, &self.tray_view, &self.selection, &self.registry, true);

    // 2. Query optional `pulse.tray` V1 gracefully (never fails activation if absent).
    self.tray = tray_mod.query(self.host) catch null;
    self.tray_available = self.tray != null;
    if (self.tray) |tray| {
        if (self.tray_sub == 0) {
            if (tray_mod.subscribe(tray, &onTraySnapshot, self)) |sub_id| {
                self.tray_sub = sub_id;
            } else |err| {
                self.tray_error = true;
                diag.status("smart-shelf-tray-sub", @intFromError(err));
            }
        }
        if (tray.snapshot) |snap_fn| {
            const st = snap_fn(tray.context, &onTraySnapshot, self);
            if (st != abi.ok) {
                self.tray_error = true;
                diag.status("smart-shelf-tray-init-snap", st);
            }
        }
    }
    return abi.ok;
}

fn deactivate(raw_ptr: ?*anyopaque) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(raw_ptr orelse return));
    if (self.destroyed) return;
    self.active = false;
    _ = self.reducer.applyControl(.begin_stop, &self.tray_view, &self.selection, &self.registry, false);
    self.timer.close() catch |err| diag.status("smart-shelf-timer-close", @intFromError(err));
    self.cleanupHostResources();
    self.tray_view.deinit();
    self.tray_view = shelf.model.TrayView.initEmpty(self.alloc, self.owner_epoch);
    self.selection = .{};
    self.explicit_item_id = null;
    self.tray_snapshot_ready = false;
    self.tray_error = false;
    self.active = false;
}

fn destroy(raw_ptr: ?*anyopaque) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(raw_ptr orelse return));
    if (self.destroyed) return;
    deactivate(raw_ptr);
    const timer_outcome = self.timer.retireAtHostDestroy();
    if (self.profile_task) |*task| task.retireAtHostDestroy();
    self.destroyed = true;
    // Free Instance only when every host callback and Win32 timer callback is proven detached.
    if (self.panel != null or self.native_surface.window != null or self.island.window != null or self.island.dragging != 0 or self.picker_request != 0 or self.tray_sub != 0 or self.open_command_id != 0 or timer_outcome == .callback_retained) {
        diag.event("smart-shelf-destroy-retained");
        return;
    }
    self.tray_view.deinit();
    const alloc = self.alloc;
    alloc.destroy(self);
}

fn statusOf(err: host_mod.Error) abi.Status {
    return switch (err) {
        error.Argument => abi.error_argument,
        error.Abi => abi.error_abi,
        error.Unavailable => abi.error_unavailable,
        error.Initialization => abi.error_initialization,
        error.State => abi.error_state,
        error.Load => abi.error_load,
        error.Entry => abi.error_entry,
        error.Permission => abi.error_permission,
        error.SdkPreview => abi.error_sdk_preview,
        error.Unknown => abi.error_state,
    };
}

fn createInstance(alloc: std.mem.Allocator, host_ptr: ?*const abi.HostV1, out_ptr: ?*abi.PluginV1) abi.Status {
    const host = host_ptr orelse return abi.error_abi;
    const out = out_ptr orelse return abi.error_abi;
    if (host.size < @sizeOf(abi.HostV1) or out.size < @sizeOf(abi.PluginV1)) return abi.error_abi;
    if (host.version != abi.abi_version or out.version != abi.abi_version) return abi.error_abi;
    const validated = host_mod.Host.init(host) catch |err| return statusOf(err);
    const inst = alloc.create(Instance) catch return abi.error_initialization;
    inst.initInPlace(alloc, validated) catch {
        alloc.destroy(inst);
        return abi.error_initialization;
    };
    out.* = .{
        .size = @sizeOf(abi.PluginV1),
        .version = abi.abi_version,
        .instance = inst,
        .activate = activate,
        .deactivate = deactivate,
        .destroy = destroy,
    };
    return abi.ok;
}

export fn PulsePluginSdkPreview() callconv(.c) u32 {
    return abi.sdk_preview;
}

export fn PulsePluginEntryV1(host_ptr: ?*const abi.HostV1, out_ptr: ?*abi.PluginV1) callconv(.c) abi.Status {
    return createInstance(default_allocator, host_ptr, out_ptr);
}

fn writeWin32Clipboard(utf8_path: []const u8) bool {
    if (comptime builtin.os.tag != .windows) return false;
    if (utf8_path.len == 0 or utf8_path.len > 32768) return false;

    const load_library_search_system32: u32 = 0x800;
    const gmem_moveable: u32 = 0x0002;
    const cf_unicodetext: u32 = 13;

    const Win32 = struct {
        extern "kernel32" fn LoadLibraryExW([*:0]const u16, ?*anyopaque, u32) callconv(.winapi) usize;
        extern "kernel32" fn GetProcAddress(usize, [*:0]const u8) callconv(.winapi) ?*const anyopaque;
        extern "kernel32" fn FreeLibrary(usize) callconv(.winapi) c_int;
        extern "kernel32" fn GlobalAlloc(u32, usize) callconv(.winapi) ?*anyopaque;
        extern "kernel32" fn GlobalLock(?*anyopaque) callconv(.winapi) ?*anyopaque;
        extern "kernel32" fn GlobalUnlock(?*anyopaque) callconv(.winapi) c_int;
        extern "kernel32" fn GlobalFree(?*anyopaque) callconv(.winapi) ?*anyopaque;
    };

    const user32 = Win32.LoadLibraryExW(std.unicode.wtf8ToWtf16LeStringLiteral("user32.dll"), null, load_library_search_system32);
    if (user32 == 0) return false;
    defer _ = Win32.FreeLibrary(user32);

    const openClipboard: *const fn (?*anyopaque) callconv(.winapi) c_int = @ptrCast(Win32.GetProcAddress(user32, "OpenClipboard") orelse return false);
    const emptyClipboard: *const fn () callconv(.winapi) c_int = @ptrCast(Win32.GetProcAddress(user32, "EmptyClipboard") orelse return false);
    const setClipboardData: *const fn (u32, ?*anyopaque) callconv(.winapi) ?*anyopaque = @ptrCast(Win32.GetProcAddress(user32, "SetClipboardData") orelse return false);
    const closeClipboard: *const fn () callconv(.winapi) c_int = @ptrCast(Win32.GetProcAddress(user32, "CloseClipboard") orelse return false);

    const utf16_len = std.unicode.calcUtf16LeLen(utf8_path) catch return false;
    const byte_len = std.math.mul(usize, utf16_len + 1, @sizeOf(u16)) catch return false;
    const hmem = Win32.GlobalAlloc(gmem_moveable, byte_len) orelse return false;
    var owned = true;
    defer if (owned) {
        _ = Win32.GlobalFree(hmem);
    };

    const locked = Win32.GlobalLock(hmem) orelse return false;
    const dst: [*]u16 = @ptrCast(@alignCast(locked));
    const written = std.unicode.utf8ToUtf16Le(dst[0..utf16_len], utf8_path) catch {
        _ = Win32.GlobalUnlock(hmem);
        return false;
    };
    dst[written] = 0;
    _ = Win32.GlobalUnlock(hmem);

    // EmptyClipboard after OpenClipboard(NULL) leaves no clipboard owner.
    // Use a short-lived, message-only system-class window, never the foreground
    // window of another application and never a visible popup.
    const createWindow: *const fn (u32, [*:0]const u16, ?[*:0]const u16, u32, i32, i32, i32, i32, *anyopaque, ?*anyopaque, ?*anyopaque, ?*anyopaque) callconv(.winapi) ?*anyopaque = @ptrCast(Win32.GetProcAddress(user32, "CreateWindowExW") orelse return false);
    const destroyWindow: *const fn (*anyopaque) callconv(.winapi) c_int = @ptrCast(Win32.GetProcAddress(user32, "DestroyWindow") orelse return false);
    const message_only: *anyopaque = @ptrFromInt(@as(usize, @bitCast(@as(isize, -3))));
    const window = createWindow(0, std.unicode.wtf8ToWtf16LeStringLiteral("STATIC"), null, 0, 0, 0, 0, 0, message_only, null, null, null) orelse return false;
    defer _ = destroyWindow(window);
    if (openClipboard(window) == 0) return false;
    defer _ = closeClipboard();
    if (emptyClipboard() == 0) return false;
    if (setClipboardData(cf_unicodetext, hmem) == null) return false;
    owned = false; // Clipboard now owns hmem.
    return true;
}

// ============================================================================
// Mock-host lifecycle, optional tray degradation, and explicit action tests
// ============================================================================

const MockHost = struct {
    provide_tray: bool = true,
    tray_entries: []const raw.PulseTrayEntry = &.{},
    tray_revision: u64 = 1,
    fail_unregister: bool = false,

    registered_commands: u32 = 0,
    unregistered_commands: u32 = 0,
    open_invoke: commands.InvokeFn = null,
    open_user: ?*anyopaque = null,

    tray_cb: ?raw.PulseTraySnapshotFn = null,
    tray_user: ?*anyopaque = null,
    tray_unsub_calls: u32 = 0,

    panel_open: bool = false,
    panel_opens: u32 = 0,
    panel_updates: u32 = 0,
    panel_closes: u32 = 0,
    cmd_cbs: [panel_commands.len]ui_model.ClickFn = @splat(null),
    cmd_users: [panel_commands.len]?*anyopaque = @splat(null),
    cmd_names: [panel_commands.len][]const u8 = @splat(""),
    cmd_count: usize = 0,

    copied_buf: [256]u8 = @splat(0),
    copied_len: usize = 0,
    copy_calls: u32 = 0,

    fn hostV1(self: *MockHost) abi.HostV1 {
        return .{
            .size = @sizeOf(abi.HostV1),
            .version = abi.abi_version,
            .context = self,
            .query_interface = &queryInterface,
        };
    }

    fn queryInterface(ctx: ?*anyopaque, name_view: abi.StringView, version: u32, out: ?*anyopaque, size: u32) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        const name = abi.slice(name_view) orelse return abi.error_argument;
        if (std.mem.eql(u8, name, commands.interface_name) and version == commands.version_1) {
            if (size < @sizeOf(commands.TableV1)) return abi.error_abi;
            const t: *commands.TableV1 = @ptrCast(@alignCast(out orelse return abi.error_abi));
            t.* = .{
                .size = @sizeOf(commands.TableV1),
                .version = commands.version_1,
                .context = self,
                .register_command = &registerCommand,
                .unregister_command = &unregisterCommand,
            };
            return abi.ok;
        }
        if (std.mem.eql(u8, name, raw.PULSE_TRAY_INTERFACE_NAME) and version == raw.PULSE_TRAY_VERSION_1) {
            if (!self.provide_tray) return abi.error_unavailable;
            if (size < @sizeOf(tray_mod.Table)) return abi.error_abi;
            const t: *tray_mod.Table = @ptrCast(@alignCast(out orelse return abi.error_abi));
            t.* = std.mem.zeroes(tray_mod.Table);
            t.size = @sizeOf(tray_mod.Table);
            t.version = raw.PULSE_TRAY_VERSION_1;
            t.context = self;
            t.snapshot = &traySnapshot;
            t.subscribe = &traySubscribe;
            t.unsubscribe = &trayUnsubscribe;
            return abi.ok;
        }
        if (std.mem.eql(u8, name, ui_model.interface_name) and version == ui_model.version_1) {
            if (size < @sizeOf(ui_model.TableV1)) return abi.error_abi;
            const t: *ui_model.TableV1 = @ptrCast(@alignCast(out orelse return abi.error_abi));
            t.* = std.mem.zeroes(ui_model.TableV1);
            t.size = @sizeOf(ui_model.TableV1);
            t.version = ui_model.version_1;
            t.context = self;
            t.create = &panelCreate;
            t.update = &panelUpdate;
            t.subscribe_command = &panelSubscribe;
            t.unsubscribe = &panelUnsubscribe;
            t.close = &panelClose;
            return abi.ok;
        }
        return abi.error_unavailable;
    }

    fn registerCommand(ctx: ?*anyopaque, desc: [*c]const commands.Descriptor, out_id: [*c]commands.CommandId) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        self.registered_commands += 1;
        self.open_invoke = desc.*.invoke;
        self.open_user = desc.*.user;
        out_id.* = self.registered_commands;
        return abi.ok;
    }

    fn unregisterCommand(ctx: ?*anyopaque, _: commands.CommandId) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        if (self.fail_unregister) return abi.error_unavailable;
        self.unregistered_commands += 1;
        return abi.ok;
    }

    fn traySnapshot(ctx: ?*anyopaque, cb: raw.PulseTraySnapshotFn, user: ?*anyopaque) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        const f = cb orelse return abi.error_argument;
        const snap: raw.PulseTraySnapshot = .{
            .size = @sizeOf(raw.PulseTraySnapshot),
            .entry_count = @intCast(self.tray_entries.len),
            .revision = self.tray_revision,
            .total_bytes = 0,
            .entries = if (self.tray_entries.len == 0) null else self.tray_entries.ptr,
        };
        f(user, &snap);
        return abi.ok;
    }

    fn traySubscribe(ctx: ?*anyopaque, cb: raw.PulseTraySnapshotFn, user: ?*anyopaque, out_id: [*c]raw.PulseTraySubscription) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        self.tray_cb = cb;
        self.tray_user = user;
        out_id.* = 1;
        return abi.ok;
    }

    fn trayUnsubscribe(ctx: ?*anyopaque, _: raw.PulseTraySubscription) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        self.tray_cb = null;
        self.tray_user = null;
        self.tray_unsub_calls += 1;
        return abi.ok;
    }

    fn panelCreate(ctx: ?*anyopaque, _: abi.StringView, _: [*c]const ui_model.Tree, out_id: [*c]u64) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        self.panel_open = true;
        self.panel_opens += 1;
        self.cmd_count = 0;
        out_id.* = self.panel_opens;
        return abi.ok;
    }

    fn panelUpdate(ctx: ?*anyopaque, _: u64, _: [*c]const ui_model.Tree) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        if (!self.panel_open) return abi.error_state;
        self.panel_updates += 1;
        return abi.ok;
    }

    fn panelSubscribe(ctx: ?*anyopaque, _: u64, cmd: abi.StringView, cb: ui_model.ClickFn, user: ?*anyopaque, out_sub: [*c]u64) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        if (self.cmd_count >= self.cmd_cbs.len) return abi.error_state;
        self.cmd_names[self.cmd_count] = abi.slice(cmd) orelse "";
        self.cmd_cbs[self.cmd_count] = cb;
        self.cmd_users[self.cmd_count] = user;
        self.cmd_count += 1;
        out_sub.* = self.cmd_count;
        return abi.ok;
    }

    fn panelUnsubscribe(_: ?*anyopaque, _: u64) callconv(.c) abi.Status {
        return abi.ok;
    }

    fn panelClose(ctx: ?*anyopaque, _: u64) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        self.panel_open = false;
        self.panel_closes += 1;
        return abi.ok;
    }

    fn clickPanelCommand(self: *MockHost, name: []const u8) void {
        for (0..self.cmd_count) |i| {
            if (std.mem.eql(u8, self.cmd_names[i], name)) {
                if (self.cmd_cbs[i]) |cb| cb(self.cmd_users[i], self.panel_opens, abi.view(name));
                return;
            }
        }
    }

    fn clipboardCapture(ctx: ?*anyopaque, path: []const u8) bool {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return false));
        const n = @min(path.len, self.copied_buf.len);
        @memcpy(self.copied_buf[0..n], path[0..n]);
        self.copied_len = n;
        self.copy_calls += 1;
        return true;
    }
};

test "Smart Shelf stays default-off on activate, degrades gracefully without tray, and cleans up across cycles" {
    var mock: MockHost = .{ .provide_tray = false };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));

    // Activation must NOT open a panel or touch clipboard.
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    try std.testing.expect(!mock.panel_open);
    try std.testing.expectEqual(@as(u32, 0), mock.panel_opens);
    try std.testing.expectEqual(@as(u32, 1), mock.registered_commands);

    // Explicit open command opens panel even when `pulse.tray` is unavailable.
    mock.open_invoke.?(mock.open_user, 1, null);
    try std.testing.expect(mock.panel_open);
    try std.testing.expectEqual(@as(u32, 1), mock.panel_opens);

    // Repeated deactivate -> activate -> destroy leaves zero leaks.
    plugin.deactivate.?(plugin.instance);
    try std.testing.expect(!mock.panel_open);
    try std.testing.expectEqual(@as(u32, 1), mock.unregistered_commands);

    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    try std.testing.expect(!mock.panel_open);
    plugin.destroy.?(plugin.instance);
    try std.testing.expectEqual(@as(u32, 2), mock.unregistered_commands);
}

fn selectionLifecycle() !void {
    const entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 10, .batch_id = 1, .size_bytes = 50, .path = abi.view("C:\\work\\alpha.txt"), .name = abi.view("alpha.txt") },
        .{ .item_id = 11, .batch_id = 1, .size_bytes = 0, .flags = raw.PULSE_TRAY_ITEM_MISSING, .path = abi.view("C:\\work\\gone.txt"), .name = abi.view("gone.txt") },
        .{ .item_id = 12, .batch_id = 1, .size_bytes = 90, .path = abi.view("C:\\work\\beta.txt"), .name = abi.view("beta.txt") },
    };
    var mock: MockHost = .{ .provide_tray = true, .tray_entries = &entries, .tray_revision = 7 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);

    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    inst.clipboard_writer = &MockHost.clipboardCapture;
    inst.clipboard_ctx = &mock;

    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    try std.testing.expect(!mock.panel_open);
    try std.testing.expectEqual(@as(usize, 2), inst.tray_view.items.len);

    // Explicit open command mounts panel.
    mock.open_invoke.?(mock.open_user, 1, null);
    try std.testing.expect(mock.panel_open);

    // Whole-tray selection has 2 items -> copy_path refuses without writing clipboard.
    mock.clickPanelCommand(action_copy_path);
    try std.testing.expectEqual(@as(u32, 0), mock.copy_calls);

    // Cycle to explicit item 0 (alpha.txt) -> copy_path writes exact path.
    mock.clickPanelCommand(action_select_next);
    mock.clickPanelCommand(action_copy_path);
    try std.testing.expectEqual(@as(u32, 1), mock.copy_calls);
    try std.testing.expectEqualStrings("C:\\work\\alpha.txt", mock.copied_buf[0..mock.copied_len]);

    // Cycle to explicit item 1 (beta.txt) -> copy_path writes beta.txt.
    mock.clickPanelCommand(action_select_next);
    mock.clickPanelCommand(action_copy_path);
    try std.testing.expectEqual(@as(u32, 2), mock.copy_calls);
    try std.testing.expectEqualStrings("C:\\work\\beta.txt", mock.copied_buf[0..mock.copied_len]);

    // Reordering the tray must retain the selected ID, not the old index.
    const reordered = [_]raw.PulseTrayEntry{ entries[2], entries[0] };
    mock.tray_entries = &reordered;
    mock.tray_revision += 1;
    inst.executeRefresh();
    mock.clickPanelCommand(action_copy_path);
    try std.testing.expectEqual(@as(u32, 3), mock.copy_calls);
    try std.testing.expectEqualStrings("C:\\work\\beta.txt", mock.copied_buf[0..mock.copied_len]);

    // Removing the selected ID must not silently select the remaining item.
    mock.tray_entries = reordered[1..];
    mock.tray_revision += 1;
    inst.executeRefresh();
    mock.clickPanelCommand(action_copy_path);
    try std.testing.expectEqual(@as(u32, 3), mock.copy_calls);

    const previous_panel = inst.panel.?.id;
    mock.clickPanelCommand(action_close);
    try std.testing.expect(!mock.panel_open);
    mock.open_invoke.?(mock.open_user, 1, null);
    mock.clickPanelCommand(action_select_next);
    onPanelCommand(inst, previous_panel, abi.view(action_copy_path));
    try std.testing.expectEqual(@as(u32, 3), mock.copy_calls);
    mock.clickPanelCommand(action_copy_path);
    try std.testing.expectEqual(@as(u32, 4), mock.copy_calls);
    mock.clickPanelCommand(action_close);
    try std.testing.expect(!mock.panel_open);
}

fn smallStackSelection(failure: *?anyerror) void {
    selectionLifecycle() catch |err| {
        failure.* = err;
    };
}

test "Smart Shelf selection and panel lifecycle on a 512 KiB owner thread" {
    var failure: ?anyerror = null;
    const thread = try std.Thread.spawn(.{ .stack_size = 512 * 1024 }, smallStackSelection, .{&failure});
    thread.join();
    if (failure) |err| return err;
}

test "Smart Shelf rejects malformed tray snapshot and retains Instance if unregister fails" {
    const bad_entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 0, .path = abi.view("C:\\work\\bad.txt"), .name = abi.view("bad.txt") },
    };
    var mock: MockHost = .{ .provide_tray = true, .tray_entries = &bad_entries, .tray_revision = 3 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));

    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    inst.clipboard_writer = &MockHost.clipboardCapture;
    inst.clipboard_ctx = &mock;

    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    try std.testing.expect(inst.tray_error);
    try std.testing.expectEqual(@as(usize, 0), inst.tray_view.items.len);

    // Open panel and try copy_path -> refused safely, no clipboard write.
    mock.open_invoke.?(mock.open_user, 1, null);
    mock.clickPanelCommand(action_copy_path);
    try std.testing.expectEqual(@as(u32, 0), mock.copy_calls);

    // Simulate failed command unregister: destroy must retain Instance instead of UAF.
    mock.fail_unregister = true;
    plugin.destroy.?(plugin.instance);
    try std.testing.expect(inst.destroyed);
    try std.testing.expect(inst.open_command_id != 0);

    // Manually clean up retained test instance so std.testing.allocator stays leak-free.
    inst.tray_view.deinit();
    std.testing.allocator.destroy(inst);
}

test "Smart Shelf profile codec is covered by the adapter test target" {
    std.testing.refAllDecls(profile);
}

test "Smart Shelf dual-ring settings bind real actions and preserve hidden slots" {
    var mock: MockHost = .{ .provide_tray = false };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);
    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    mock.open_invoke.?(mock.open_user, 1, null);
    mock.clickPanelCommand(action_inner);
    mock.clickPanelCommand(action_outer);
    try std.testing.expectEqual(@as(u8, 7), inst.wheel_config.inner_count);
    try std.testing.expectEqual(@as(u8, 11), inst.wheel_config.outer_count);
    mock.clickPanelCommand(action_bind);
    try std.testing.expectEqualStrings(action_select_next, inst.wheel_config.idAt(0));
    mock.clickPanelCommand(action_slot);
    try std.testing.expectEqual(@as(usize, 1), inst.edit_slot);
    mock.clickPanelCommand(action_lines);
    try std.testing.expect(!inst.wheel_config.separators);
    try std.testing.expect(inst.native_surface.window == null);
}

test "Smart Shelf action SDK policy is included in adapter regression" {
    std.testing.refAllDecls(action_sdk);
    std.testing.refAllDecls(action_plan);
    std.testing.refAllDecls(file_job);
}
