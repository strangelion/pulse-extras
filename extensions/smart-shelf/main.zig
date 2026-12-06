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
const settings_mod = @import("settings_window.zig");
const action_sdk = @import("action_sdk.zig");
const action_plan = @import("action_plan.zig");
const pickers = @import("pulse_pickers");
const async_host = @import("pulse_async_host");
const file_job = @import("profile_job.zig");
const catalog_mod = @import("catalog.zig");
const catalog_job = @import("catalog_job.zig");
const sdk_actions = @import("sdk_actions.zig");
const runtime_plan = @import("runtime_plan.zig");
const lua_risk = @import("lua_risk.zig");
const runtime_job = @import("runtime_job.zig");
const runtime_rpc = @import("runtime_rpc.zig");
const runtime_session = @import("runtime_session.zig");
const runtime_persist = @import("runtime_persist.zig");
const runtime_surfaces = @import("runtime_surfaces.zig");
const runtime_provider = @import("runtime_provider.zig");
const runtime_file = @import("runtime_file.zig");
const runtime_net = @import("runtime_net.zig");
const runtime_peer = @import("runtime_peer.zig");
const weather_job = @import("weather_job.zig");
const media_job = @import("media_job.zig");
const thumb_job = @import("thumb_job.zig");
const photo_job = @import("photo_job.zig");
const bg_work = @import("bg_work.zig");

extern fn shelf_lua_worker_digest([*]u8) c_int;

const default_allocator = std.heap.page_allocator;

pub const command_open = "strangelion.smart-shelf.open";
pub const action_copy_path = "shelf.copy_path";
pub const action_copy_name = "shelf.copy_name";
pub const action_reveal = "shelf.reveal";
pub const action_search = "shelf.search";
pub const action_collect = "shelf.collect";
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
const action_confirm = "shelf.confirm";
const action_dwell = "shelf.dwell";
const action_gesture = "shelf.gesture";
const action_settings_window = "shelf.settings_window";
const native_manager = builtin.os.tag == .windows and !builtin.is_test;
const manager_nodes = [_]?usize{ 1, 2, 5, 6, 7, 10, 20, 21, 8, 47, 34, 35, 36, null, 38, 39, 40, 48, 41, 42, 43, 44, 45, 46 };
const settings_nodes = [_]usize{ 9, 11, 12, 13, 14, 15, 24, 10, 28, 30, 49, 50, 51, 25, 26, 27, 29, 31, 20, 16, 17, 18, 19, 22, 23, 32 };
const settings_commands = [_][]const u8{ "", action_inner, action_outer, action_slot, action_bind, action_lines, action_editor, action_wheel, action_trigger, action_record, action_confirm, action_dwell, action_gesture, action_motion, action_theme, action_opacity, action_icons, action_effect, action_island, action_save_profile, action_load_profile, action_export_profile, action_import_profile, action_file_import, action_file_export, action_cancel_file };
const action_cancel_file = "shelf.cancel_file";
const action_catalog_dir = "shelf.catalog_dir";
const action_catalog_reload = "shelf.catalog_reload";
const action_catalog_search = "shelf.catalog_search";
const action_catalog_next = "shelf.catalog_next";
const action_catalog_grant = "shelf.catalog_grant";
const action_catalog_enable = "shelf.catalog_enable";
const action_catalog_bind = "shelf.catalog_bind";
const action_catalog_run = "shelf.catalog_run";
const action_catalog_export = "shelf.catalog_export";
const action_catalog_forget = "shelf.catalog_forget";
const action_sdk_report = "shelf.sdk_report";

const panel_title = "Smart Shelf / 灵动架";

fn shortcutLabel(visual: profile.Visual, out: []u8) []const u8 {
    if (visual.trigger == 4) return if (visual.hotkey_key == 5)
        "轮盘快捷键  [鼠标侧键 1]  ·  点击录制"
    else
        "轮盘快捷键  [鼠标侧键 2]  ·  点击录制";
    var key_buf: [4]u8 = undefined;
    const key = visual.hotkey_key;
    const name = if (key == 0x20) "Space" else if (key >= 0x70 and key <= 0x87)
        std.fmt.bufPrint(&key_buf, "F{d}", .{key - 0x6f}) catch ""
    else
        std.fmt.bufPrint(&key_buf, "{c}", .{@as(u8, @truncate(key))}) catch "";
    return std.fmt.bufPrint(out, "轮盘快捷键  [{s}{s}{s}{s}]  ·  点击录制", .{
        if (visual.hotkey_mods & 2 != 0) "Ctrl + " else "",
        if (visual.hotkey_mods & 1 != 0) "Alt + " else "",
        if (visual.hotkey_mods & 4 != 0) "Shift + " else "",
        name,
    }) catch "轮盘快捷键 · 点击录制";
}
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
    abi.view(action_catalog_dir),
    abi.view(action_catalog_reload),
    abi.view(action_catalog_search),
    abi.view(action_catalog_next),
    abi.view(action_catalog_grant),
    abi.view(action_catalog_enable),
    abi.view(action_catalog_bind),
    abi.view(action_catalog_run),
    abi.view(action_catalog_export),
    abi.view(action_catalog_forget),
    abi.view(action_sdk_report),
    abi.view(action_confirm),
    abi.view(action_dwell),
    abi.view(action_gesture),
    abi.view(action_settings_window),
};

const ClipboardWriterFn = *const fn (ctx: ?*anyopaque, path: []const u8) bool;

/// Heap-resident UI frame inside `Instance` so owner callbacks never place
/// large `PulseUiModelNode` arrays or text buffers on the host stack.
const PanelFrame = struct {
    root: ui_model.Node = undefined,
    nodes: [53]ui_model.Node = undefined,
    visible_nodes: [30]ui_model.Node = undefined,
    wheel_buf: [128]u8 = @splat(0),
    binding_buf: [160]u8 = @splat(0),
    shortcut_buf: [160]u8 = @splat(0),
    dwell_buf: [80]u8 = @splat(0),
    gesture_buf: [80]u8 = @splat(0),
    catalog_info: [256]u8 = @splat(0),
    action_info: [512]u8 = @splat(0),
    runtime_info: [1024]u8 = @splat(0),
    risk_buf: [256]u8 = @splat(0),
    search_state: [1]ui_model.State = undefined,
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
            1 => "触发：全局鼠标中键",
            2 => "触发：全局中键与自定义全局快捷键",
            3 => "触发：Pulse 宿主内快捷键",
            4 => "触发：全局鼠标侧键",
            else => "触发：仅显式按钮",
        }, action_trigger);
        self.nodes[29] = ui_model.button(if (inst.visual.icons != 0) "图标：开启" else "图标：关闭", action_icons);
        const key_text = shortcutLabel(inst.visual, &self.shortcut_buf);
        self.nodes[30] = ui_model.button(key_text, action_record);
        self.nodes[31] = ui_model.button(if (inst.visual.effect != 0) "效果：柔和回弹光效" else "效果：简洁", action_effect);
        self.nodes[32] = ui_model.button("取消文件、目录或 Lua 任务 / Cancel task", action_cancel_file);
        self.nodes[32].enabled = .{ .present = 1, .value = @intFromBool(inst.fileBusy()) };
        self.nodes[33] = ui_model.text("自定义动作 / Custom actions · SDK 1");
        self.nodes[34] = ui_model.text(std.fmt.bufPrint(&self.catalog_info, "目录 {s} · {d} 个定义 · {s}", .{ if (inst.catalog_prefs.directory_len == 0) "未选择" else "已选择", inst.catalog.count, if (inst.catalog.ready) "已加载" else "未就绪" }) catch "动作目录");
        self.nodes[35] = ui_model.button("选择动作目录", action_catalog_dir);
        self.nodes[36] = ui_model.button("重新加载目录", action_catalog_reload);
        self.nodes[37] = ui_model.node(ui_model.NodeKind.text_input);
        self.nodes[37].text = .{ .present = 1, .value = abi.view("搜索动作 ID、名称或分类") };
        self.nodes[37].state = .{ .present = 1, .value = abi.view("shelf.catalog.query") };
        self.nodes[37].placeholder = .{ .present = 1, .value = abi.view("输入搜索词") };
        self.nodes[38] = ui_model.button("搜索", action_catalog_search);
        self.nodes[39] = ui_model.button("下一条匹配动作", action_catalog_next);
        const selected = inst.selectedAction();
        self.nodes[40] = ui_model.text(if (selected) |e| std.fmt.bufPrint(&self.action_info, "{s} · {s} · v{d}\n{s} · {s} · {s} · {s}/{s} · 权限 {s} · {s}", .{ e.titleText(), e.idText(), e.revision, e.descriptionText(), e.categoryText(), e.iconText(), @tagName(e.operation), @tagName(e.argument), @tagName(e.permission), if (inst.catalog_prefs.enabled(e.digest)) "已授权并启用" else if (inst.catalog_prefs.index(e.digest) != null) "已授权但禁用" else "未授权" }) catch "动作详情" else "请选择一条动作");
        const armed_high_risk = selected != null and inst.catalog_prefs.index(selected.?.digest) == null and inst.pending_risk_armed and std.mem.eql(u8, &inst.pending_risk_digest, &selected.?.digest);
        self.nodes[41] = ui_model.button(if (selected != null and inst.catalog_prefs.index(selected.?.digest) != null) "撤销所选动作授权" else if (armed_high_risk) "⚠ 再次点击确认高风险授权" else "批准所选定义的声明权限", action_catalog_grant);
        self.nodes[42] = ui_model.button(if (selected != null and inst.catalog_prefs.enabled(selected.?.digest)) "禁用所选动作" else "启用所选动作", action_catalog_enable);
        self.nodes[43] = ui_model.button("绑定所选动作到当前槽位", action_catalog_bind);
        self.nodes[44] = ui_model.button("执行所选动作", action_catalog_run);
        self.nodes[45] = ui_model.button("复制原始动作定义", action_catalog_export);
        self.nodes[46] = ui_model.button("移除目录及所有动作授权", action_catalog_forget);
        self.nodes[41].enabled = .{ .present = 1, .value = @intFromBool(selected != null and !inst.fileBusy()) };
        self.nodes[42].enabled = .{ .present = 1, .value = @intFromBool(selected != null and inst.catalog_prefs.index(selected.?.digest) != null and !inst.fileBusy()) };
        self.nodes[43].enabled = .{ .present = 1, .value = @intFromBool(selected != null and !inst.fileBusy()) };
        self.nodes[44].enabled = .{ .present = 1, .value = @intFromBool(selected != null and inst.evaluateAction(selected.?.idText()).enabled and !inst.fileBusy()) };
        self.nodes[45].enabled = .{ .present = 1, .value = @intFromBool(selected != null) };
        self.search_state[0] = .{ .key = abi.view("shelf.catalog.query"), .value = abi.view(inst.catalog_query[0..inst.catalog_query_len]) };
        self.nodes[47] = ui_model.button("复制宿主 SDK 接口及版本报告", action_sdk_report);
        self.nodes[48] = ui_model.text(if (selected != null and selected.?.operation == .lua_runtime) blk: {
            const report = lua_risk.scan(selected.?.luaSource(), selected.?.lua_mask, true);
            const summary = report.formatSummary(&self.risk_buf);
            break :blk std.fmt.bufPrint(&self.runtime_info, "{s}\nLua SDK {d} · {s} · 权限：{s}\nWorker SHA-256：{s}", .{ summary, @as(u32, if (selected.?.lua_rpc) 3 else 2), if (selected.?.lua_rpc) "RPC 查询；资源均独立授权" else "计划/挂件模式", std.mem.sliceTo(&selected.?.lua_allowed, 0), std.mem.sliceTo(&selected.?.lua_worker_text, 0) }) catch "Lua definition invalid";
        } else "声明式动作不启动 Lua");
        self.nodes[49] = ui_model.button(switch (inst.visual.confirm) {
            1 => "执行：按住快捷键，松开执行",
            2 => "执行：悬停延时（仅低风险动作）",
            3 => "执行：快速手势（仅低风险动作）",
            else => "执行：点击或回车",
        }, action_confirm);
        self.nodes[50] = ui_model.button(std.fmt.bufPrint(&self.dwell_buf, "悬停时间：{d} ms / 循环", .{inst.visual.dwell_ms}) catch "悬停时间", action_dwell);
        self.nodes[51] = ui_model.button(std.fmt.bufPrint(&self.gesture_buf, "手势距离：{d} DIP / 循环", .{inst.visual.gesture_dip}) catch "手势距离", action_gesture);
        self.nodes[52] = ui_model.button("打开独立设置窗口 / Settings", action_settings_window);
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
            "shelf.catalog.heading",
            "shelf.catalog.info",
            action_catalog_dir,
            action_catalog_reload,
            "shelf.catalog.query",
            action_catalog_search,
            action_catalog_next,
            "shelf.catalog.detail",
            action_catalog_grant,
            action_catalog_enable,
            action_catalog_bind,
            action_catalog_run,
            action_catalog_export,
            action_catalog_forget,
            action_sdk_report,
            "shelf.runtime.permissions",
            action_confirm,
            action_dwell,
            action_gesture,
            action_settings_window,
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
        // Keep the host surface focused on tray actions and the action catalog.
        // Settings controls are shared with the native window but not embedded.
        const visible = [_]usize{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 52, 10, 20, 21, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48 };
        for (&self.visible_nodes, visible) |*node, index| node.* = self.nodes[index];
        ui_model.withChildren(&self.root, &self.visible_nodes);

        self.tree = std.mem.zeroes(ui_model.Tree);
        self.tree.size = @sizeOf(ui_model.Tree);
        self.tree.root = &self.root;
        self.tree.commands = &panel_commands;
        self.tree.command_count = panel_commands.len;
        self.tree.states = &self.search_state;
        self.tree.state_count = self.search_state.len;
    }
};

const page_title = "Smart Shelf · 灵动架";
const page_cmd_toggle_island = "shelf.page.toggle_island";
const page_cmd_open_settings = "shelf.page.open_settings";
const page_cmd_open_wheel = "shelf.page.open_wheel";
const page_cmd_import_lua = "shelf.page.import_lua";
const page_cmd_open_scripts = "shelf.page.open_scripts";
const page_cmd_cycle_renderer = "shelf.page.cycle_renderer";
const page_commands = [_]abi.StringView{
    abi.view(page_cmd_toggle_island),
    abi.view(page_cmd_open_settings),
    abi.view(page_cmd_open_wheel),
    abi.view(page_cmd_import_lua),
    abi.view(page_cmd_open_scripts),
    abi.view(page_cmd_cycle_renderer),
};

fn rendererLabel(backend: u32) []const u8 {
    return switch (backend) {
        1 => "D3D11 + DirectComposition",
        2 => "CPU 软件渲染",
        else => "Vulkan 优先（默认）",
    };
}

/// Heap-resident passive Pulse host settings page (`pulse.settings.pages` V1).
/// Never opens independent windows during activation; gives users direct
/// one-click controls inside Pulse's Extension Settings tab.
const SettingsPageFrame = struct {
    root: ui_model.Node = undefined,
    grid: ui_model.Node = undefined,
    children: [5]ui_model.Node = undefined,
    buttons: [6]ui_model.Node = undefined,
    status_id_buf: [48]u8 = @splat(0),
    status_buf: [512]u8 = @splat(0),
    renderer_btn_buf: [96]u8 = @splat(0),
    tree: ui_model.Tree = undefined,

    fn build(self: *SettingsPageFrame, inst: *const Instance, version: u64) void {
        self.children[0] = ui_model.text("Smart Shelf · 灵动架");
        self.children[0].id = abi.view("shelf.page.title");
        self.children[0].role = .{ .present = 1, .value = abi.view("title") };

        self.children[1] = ui_model.text("可在此直接打开灵动岛、独立设置窗口、快捷轮盘、导入 Lua 脚本或切换渲染器，无需每次在右键菜单启动。");
        self.children[1].id = abi.view("shelf.page.desc");
        self.children[1].role = .{ .present = 1, .value = abi.view("caption") };

        const status_note = if (inst.status_len > 0) inst.status_buf[0..inst.status_len] else "就绪";
        const summary = std.fmt.bufPrint(
            &self.status_buf,
            "灵动岛：{s}  ·  渲染器：{s}  ·  已加载脚本：{d} 个  ·  暂存托盘：{d} 项\n当前状态：{s}",
            .{
                if (inst.island.window != null) "已开启" else "未开启",
                rendererLabel(inst.visual.render_backend),
                if (inst.catalog.ready) inst.catalog.count else 0,
                inst.tray_view.items.len,
                status_note,
            },
        ) catch "Smart Shelf 就绪";
        const status_id = std.fmt.bufPrint(&self.status_id_buf, "shelf.page.status.{d}", .{version}) catch "shelf.page.status";
        self.children[2] = ui_model.text(summary);
        self.children[2].id = abi.view(status_id);

        self.children[3] = ui_model.node(ui_model.NodeKind.divider);
        self.children[3].id = abi.view("shelf.page.divider");

        self.buttons[0] = ui_model.button(if (inst.island.window != null) "隐藏灵动岛 / Hide Island" else "打开灵动岛 / Open Island", page_cmd_toggle_island);
        self.buttons[0].id = abi.view(page_cmd_toggle_island);
        self.buttons[0].kind = .{ .present = 1, .value = abi.view("primary") };

        self.buttons[1] = ui_model.button("打开详细设置窗口 / Settings", page_cmd_open_settings);
        self.buttons[1].id = abi.view(page_cmd_open_settings);

        self.buttons[2] = ui_model.button("打开快捷轮盘 / Open Wheel", page_cmd_open_wheel);
        self.buttons[2].id = abi.view(page_cmd_open_wheel);

        self.buttons[3] = ui_model.button("导入 Lua 脚本（.lua）", page_cmd_import_lua);
        self.buttons[3].id = abi.view(page_cmd_import_lua);

        self.buttons[4] = ui_model.button("打开私有脚本目录 / Scripts Folder", page_cmd_open_scripts);
        self.buttons[4].id = abi.view(page_cmd_open_scripts);

        const rlabel = std.fmt.bufPrint(&self.renderer_btn_buf, "切换渲染器：{s}", .{rendererLabel(inst.visual.render_backend)}) catch "切换渲染器";
        self.buttons[5] = ui_model.button(rlabel, page_cmd_cycle_renderer);
        self.buttons[5].id = abi.view(page_cmd_cycle_renderer);

        self.grid = ui_model.node(ui_model.NodeKind.grid);
        self.grid.id = abi.view("shelf.page.grid");
        self.grid.columns = .{ .present = 1, .value = 2 };
        self.grid.gap = .{ .present = 1, .value = 10 };
        ui_model.withChildren(&self.grid, &self.buttons);
        self.children[4] = self.grid;

        self.root = ui_model.node(ui_model.NodeKind.stack);
        self.root.id = abi.view("shelf.page.root");
        self.root.gap = .{ .present = 1, .value = 12 };
        self.root.max_width = .{ .present = 1, .value = 960 };
        ui_model.withChildren(&self.root, &self.children);

        self.tree = std.mem.zeroes(ui_model.Tree);
        self.tree.size = @sizeOf(ui_model.Tree);
        self.tree.root = &self.root;
        self.tree.commands = &page_commands;
        self.tree.command_count = page_commands.len;
    }
};

pub const Instance = struct {
    alloc: std.mem.Allocator,
    host: host_mod.Host,
    commands_table: ?commands.Table = null,
    open_command_id: commands.CommandId = 0,
    settings_pages: ?raw.PulseSettingsPagesV1 = null,
    settings_page_id: u64 = 0,
    settings_page_panel: ?ui_model.Panel = null,
    settings_page_subs: [page_commands.len]u64 = @splat(0),
    settings_page_version: u64 = 0,
    settings_page_frame: SettingsPageFrame = .{},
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
    settings_window: settings_mod.Window = .{},
    picker: ?pickers.Table = null,
    picker_request: u64 = 0,
    picker_export: bool = false,
    profile_task: ?async_host.Task = null,
    profile_job: file_job.Job = .{},
    profile_apply: bool = false,
    running_lua: bool = false,
    runtime_committing: bool = false,
    runtime_work: runtime_job.Job = .{},
    runtime_bank: runtime_session.Bank = .{},
    runtime_draft: ?runtime_session.Draft = null,
    runtime_persistent: ?runtime_persist.Snapshot = null,
    runtime_store_ready: bool = false,
    runtime_surfaces_bank: runtime_surfaces.Bank = .{},
    runtime_surface_draft: ?runtime_surfaces.Draft = null,
    runtime_file_next: u32 = 0,
    runtime_picker_digest: ?catalog_mod.Digest = null,
    runtime_peer_bank: runtime_peer.Bank = .{},
    runtime_peer_draft: ?runtime_peer.Draft = null,
    runtime_ticket: shelf.model.SelectionTicket = .{},
    runtime_epoch: u64 = 0,
    runtime_revision: u64 = 0,
    picker_catalog: bool = false,
    scanning_catalog: bool = false,
    catalog_task: bg_work.Slot = .{},
    catalog_apply: bool = false,
    catalog_last_scan_ms: u64 = 0,
    catalog_reload_pending: bool = false,
    catalog: catalog_mod.Catalog = .{},
    catalog_prefs: catalog_mod.Prefs = .{},
    catalog_owner: catalog_job.Owner = .{},
    consent_session: bool = false,
    consent_task: ?async_host.Task = null,
    consent_starting: bool = false,
    consent_job: catalog_job.ConsentJob = .{},
    consent_attempted: bool = false,
    consent_loaded: bool = false,
    consent_close_pending: bool = false,
    consent_recovery: bool = false,
    consent_write_failed: bool = false,
    callback_depth: usize = 0,
    destroying: bool = false,
    stopping: bool = false,
    panel_refreshing: bool = false,
    manager_close_pending: bool = false,
    timer_retained_at_destroy: bool = false,
    catalog_scan: catalog_job.Job = .{},
    catalog_watch: ?*anyopaque = null,
    catalog_selected: ?catalog_mod.Digest = null,
    catalog_query: [128]u8 = undefined,
    catalog_query_len: usize = 0,
    owned_bindings: [dual.center_slot][64]u8 = undefined,
    wheel_layout: ?dual.Layout = null,
    wheel_ticket: shelf.model.SelectionTicket = .{},
    native_surface: native.Surface = .{},
    island: island_mod.Island = .{},
    edit_slot: usize = 0,
    session_open: bool = false,
    profile_dirty: bool = false,
    weather_task: bg_work.Slot = .{},
    weather_work: weather_job.Job = .{},
    weather_badge_buf: [64]u8 = @splat(0),
    weather_badge_len: usize = 0,
    weather_detail_buf: [96]u8 = @splat(0),
    weather_detail_len: usize = 0,
    weather_fetched_ms: u64 = 0,
    weather_city_fetched: u32 = 0xFFFF,
    weather_failed: bool = false,
    media_task: bg_work.Slot = .{},
    media_work: media_job.Job = .{},
    media_art_buf: [media_job.art_bytes]u8 = @splat(0),
    media_art_hash: u64 = 0,
    media_art_gen: u64 = 0,
    media_art_valid: bool = false,
    media_polled_ms: u64 = 0,
    media_pending_cmd: media_job.Command = .poll,
    media_pending_arg_ms: u64 = 0,
    media_pending_armed: bool = false,
    thumb_task: bg_work.Slot = .{},
    thumb_work: thumb_job.Job = .{},
    thumb_buf: [thumb_job.max_slots][thumb_job.thumb_bytes]u8 = @splat(@splat(0)),
    thumb_hash: u64 = 0,
    thumb_gen: u64 = 0,
    thumb_dirty: bool = false,
    photo_task: bg_work.Slot = .{},
    photo_work: ?*photo_job.Job = null,
    photo_bufs: ?*photo_job.Batch = null,
    photo_valid: [photo_job.max_photos]bool = @splat(false),
    photo_count: u32 = 0,
    photo_active_slot: u32 = 0,
    photo_gen: u64 = 0,
    slot_label_buf: [64]u8 = @splat(0),
    lua_island_id: [65]u8 = @splat(0),
    lua_refresh_sec: u32 = 0,
    lua_last_run_ms: u64 = 0,
    lua_silent_refresh: bool = false,
    settings_bindings_hash: u64 = 0,
    settings_actions_hash: u64 = 0,
    pending_risk_digest: catalog_mod.Digest = @splat(0),
    pending_risk_armed: bool = false,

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
        _ = self.wheel_config.assign(.inner, 1, action_copy_name);
        _ = self.wheel_config.assign(.inner, 2, action_select_next);
        _ = self.wheel_config.assign(.inner, 3, action_reveal);
        _ = self.wheel_config.assign(.inner, 4, action_search);
        _ = self.wheel_config.assign(.inner, 5, action_collect);
        _ = self.wheel_config.assign(.outer, 0, action_refresh);
    }

    fn markProfileEdited(self: *Instance) void {
        self.profile_dirty = true;
        if (self.visual.auto_save != 0) {
            if (profile.encodeFull(&self.wheel_config, self.visual, &self.profile_buf)) |encoded| {
                if (native.saveProfile(encoded)) self.profile_dirty = false;
            } else |_| {}
        }
    }

    fn weatherBusy(self: *const Instance) bool {
        return self.weather_task.occupied();
    }

    fn mediaBusy(self: *const Instance) bool {
        return self.media_task.occupied();
    }

    fn startMediaTask(self: *Instance, cmd: media_job.Command, arg_ms: u64) void {
        if (!self.active or self.destroyed or !self.panelActive() or self.island.window == null or self.visual.widget_media == 0) return;
        if (self.mediaBusy()) {
            if (cmd != .poll) {
                self.media_pending_cmd = cmd;
                self.media_pending_arg_ms = arg_ms;
                self.media_pending_armed = true;
            }
            return;
        }
        if (cmd == .poll) {
            self.media_work.preparePoll(self.media_art_hash, true);
        } else {
            self.media_work.prepareCommand(cmd, arg_ms, self.media_art_hash);
        }
        self.timer.set(true) catch return;
        if (!self.media_task.start(&media_job.Job.runSilent, &self.media_work)) return;
        self.media_polled_ms = native.nowMs();
    }

    fn finishMediaTask(self: *Instance) void {
        if (!self.media_task.pollFinished()) return;
        if (!self.active or self.destroyed) return;
        self.media_polled_ms = native.nowMs();
        const cancelled = self.media_work.cancelled.load(.acquire);
        if (!cancelled and self.media_work.ok and self.visual.widget_media != 0) {
            const snap = &self.media_work.snapshot;
            if (snap.valid != 0) {
                self.island.media_active = 1;
                self.island.media_playing = snap.playing;
                self.island.media_pos_ms = snap.pos_ms;
                self.island.media_dur_ms = snap.dur_ms;
                self.island.media_updated_ms = self.media_polled_ms;
                self.island.media_title = snap.title;
                self.island.media_artist = snap.artist;
                if (snap.art_valid != 0) {
                    @memcpy(&self.media_art_buf, &snap.art_bgra);
                    self.media_art_hash = snap.art_hash;
                    self.media_art_gen += 1;
                    self.media_art_valid = true;
                    self.island.media_art_bgra = &self.media_art_buf;
                    self.island.media_art_w = snap.art_w;
                    self.island.media_art_h = snap.art_h;
                    self.island.media_art_gen = self.media_art_gen;
                    self.island.media_art_valid = 1;
                } else if (snap.art_unchanged == 0) {
                    self.media_art_hash = snap.art_hash;
                    self.media_art_valid = false;
                    self.island.media_art_valid = 0;
                    self.island.media_art_bgra = null;
                } else if (self.media_art_valid) {
                    self.island.media_art_bgra = &self.media_art_buf;
                    self.island.media_art_valid = 1;
                }
            } else {
                self.media_art_hash = 0;
                self.media_art_valid = false;
                self.island.clearMedia();
            }
            self.island.update();
        }
        if (self.media_pending_armed) {
            const next_cmd = self.media_pending_cmd;
            const next_arg = self.media_pending_arg_ms;
            self.media_pending_armed = false;
            self.startMediaTask(next_cmd, next_arg);
        }
    }

    fn cancelMediaTask(self: *Instance) void {
        self.media_pending_armed = false;
        media_job.Job.cancel(&self.media_work, 0);
    }

    fn thumbBusy(self: *const Instance) bool {
        return self.thumb_task.occupied();
    }

    fn startThumbLoad(self: *Instance, hash: u64, slices: []const []const u8) void {
        if (!self.active or self.destroyed or !self.panelActive() or self.island.window == null) return;
        if (slices.len == 0) {
            self.thumb_hash = 0;
            self.thumb_dirty = false;
            self.island.clearShelfThumbs();
            return;
        }
        if (self.thumbBusy()) {
            self.thumb_dirty = true;
            return;
        }
        self.thumb_work.prepare(hash, slices);
        self.timer.set(true) catch return;
        if (!self.thumb_task.start(&thumb_job.Job.runSilent, &self.thumb_work)) return;
        self.thumb_hash = hash;
        self.thumb_dirty = false;
    }

    fn finishThumbLoad(self: *Instance) void {
        if (!self.thumb_task.pollFinished()) return;
        if (!self.active or self.destroyed) return;
        if (!self.thumb_work.cancelled.load(.acquire) and self.thumb_work.ok) {
            self.thumb_gen += 1;
            for (0..thumb_job.max_slots) |i| {
                if (self.thumb_work.batch.valid[i] != 0) {
                    @memcpy(&self.thumb_buf[i], &self.thumb_work.batch.bgra[i]);
                    self.island.shelf_thumb_valid[i] = 1;
                    self.island.shelf_thumb_gen[i] = self.thumb_gen;
                    self.island.shelf_thumb_bgra[i] = &self.thumb_buf[i];
                } else {
                    self.island.shelf_thumb_valid[i] = 0;
                    self.island.shelf_thumb_bgra[i] = null;
                }
            }
            self.island.update();
        }
        if (self.thumb_dirty) {
            self.thumb_dirty = false;
            self.updateIsland();
        }
    }

    fn cancelThumbLoad(self: *Instance) void {
        self.thumb_dirty = false;
        thumb_job.Job.cancel(&self.thumb_work, 0);
    }

    fn photoBusy(self: *const Instance) bool {
        return self.photo_task.occupied();
    }

    fn choosePhotos(self: *Instance) void {
        if (!self.active or self.destroyed or !self.panelActive() or self.picker_request != 0 or self.photoBusy()) return;
        const table = (self.host.queryOptional(pickers.Table, pickers.name, pickers.version) catch null) orelse {
            self.setStatus("宿主文件选择器不可用，无法选择相框照片");
            self.refreshPanel();
            return;
        };
        const pick = table.open_files orelse {
            self.setStatus("当前宿主不支持文件选择");
            self.refreshPanel();
            return;
        };
        if (table.cancel == null) return;
        self.closeWheel();
        const filters = [_]pickers.Filter{pickers.filter("图片 (*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif)", "*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif")};
        var req = pickers.openFileRequest("选择灵动岛相框照片（最多 4 张，仅本地内存缩放展示）", "选择照片", &filters);
        req.flags = raw.PULSE_PICKER_FLAG_MULTISELECT;
        var id: u64 = 0;
        if (pick(table.context, &req, &onPhotosPicked, self, &id) != abi.ok or id == 0) {
            self.setStatus("宿主拒绝打开照片选择器");
            self.refreshPanel();
            return;
        }
        self.picker = table;
        self.picker_request = id;
        self.setStatus("请选择最多 4 张本地照片用于灵动岛相框或 Lua 挂件");
        self.refreshPanel();
    }

    fn ensurePhotoStore(self: *Instance) bool {
        if (self.photo_work == null) {
            const job = self.alloc.create(photo_job.Job) catch return false;
            job.* = .{};
            self.photo_work = job;
        }
        if (self.photo_bufs == null) {
            const bufs = self.alloc.create(photo_job.Batch) catch return false;
            bufs.* = .{};
            self.photo_bufs = bufs;
        }
        return true;
    }

    fn startPhotoLoad(self: *Instance, paths: []const []const u8) void {
        if (!self.active or self.destroyed or !self.panelActive() or self.photoBusy()) return;
        if (!self.ensurePhotoStore()) return;
        const work = self.photo_work orelse return;
        if (!work.prepare(paths)) {
            self.setStatus("未检测到支持的图片格式（PNG/JPG/BMP/WebP/GIF）");
            self.refreshPanel();
            return;
        }
        self.timer.set(true) catch return;
        if (!self.photo_task.start(&photo_job.Job.runSilent, work)) return;
        self.setStatus("正在安全缩放加载相框照片...");
        self.refreshPanel();
    }

    fn applyPhotoSlot(self: *Instance, slot: u32) void {
        if (slot == 0 or slot > photo_job.max_photos) {
            self.photo_active_slot = 0;
            self.island.setLuaImage(null, 0, 0, 0);
            return;
        }
        const idx = slot - 1;
        const bufs = self.photo_bufs orelse return;
        if (!self.photo_valid[idx]) return;
        self.photo_active_slot = slot;
        self.photo_gen += 1;
        self.island.setLuaImage(&bufs.bgra[idx], photo_job.photo_size, photo_job.photo_size, self.photo_gen);
    }

    fn finishPhotoLoad(self: *Instance) void {
        if (!self.photo_task.pollFinished()) return;
        if (!self.active or self.destroyed) return;
        const work = self.photo_work orelse return;
        const bufs = self.photo_bufs orelse return;
        if (!work.cancelled.load(.acquire) and work.ok) {
            var loaded: u32 = 0;
            for (0..photo_job.max_photos) |i| {
                if (work.batch.valid[i] != 0) {
                    @memcpy(&bufs.bgra[loaded], &work.batch.bgra[i]);
                    bufs.valid[loaded] = 1;
                    self.photo_valid[loaded] = true;
                    loaded += 1;
                }
            }
            for (loaded..photo_job.max_photos) |i| {
                bufs.valid[i] = 0;
                self.photo_valid[i] = false;
            }
            self.photo_count = loaded;
            if (loaded > 0) {
                self.applyPhotoSlot(1);
                if (self.lua_island_id[0] == 0 and self.island.lua_badge[0] == 0) {
                    var msg: [48]u8 = undefined;
                    const detail = std.fmt.bufPrint(&msg, "已载入 {d} 张 · 点击切换", .{loaded}) catch "已载入相框照片";
                    self.island.setLuaWidget("灵动相框", detail);
                }
                self.setStatus("相框照片已安全载入（Lua 可通过 sdk.island_image(1..4) 调用）");
                self.island.signal(2);
            } else {
                self.setStatus("未能解码所选照片，请确认文件为常见图片格式");
                self.island.signal(3);
            }
        }
        self.refreshPanel();
    }

    fn cancelPhotoLoad(self: *Instance) void {
        if (self.photo_work) |work| photo_job.Job.cancel(work, 0);
    }

    fn clearPhotos(self: *Instance) void {
        self.cancelPhotoLoad();
        self.photo_valid = @splat(false);
        self.photo_count = 0;
        self.photo_active_slot = 0;
        self.island.setLuaImage(null, 0, 0, 0);
        if (self.lua_island_id[0] == 0) {
            self.island.clearLuaWidget();
        }
        self.setStatus("已清空灵动岛相框照片");
        self.refreshPanel();
    }

    fn startWeatherFetch(self: *Instance, explicit: bool) void {
        if (!self.active or self.destroyed or !self.panelActive() or self.visual.widget_weather == 0 or self.weatherBusy()) return;
        if (explicit) self.weather_failed = false;
        if (!self.weather_work.prepare(self.visual.weather_city)) return;
        self.timer.set(true) catch return;
        if (!self.weather_task.start(&weather_job.Job.runSilent, &self.weather_work)) return;
        if (explicit) {
            self.setStatus("正在后台获取天气（api.open-meteo.com）...");
            self.refreshPanel();
        }
    }

    fn finishWeatherFetch(self: *Instance) void {
        if (!self.weather_task.pollFinished()) return;
        if (!self.active or self.destroyed) return;
        const cancelled = self.weather_work.cancelled.load(.acquire);
        if (!cancelled and self.weather_work.ok and self.visual.widget_weather != 0 and self.weather_work.city_index == self.visual.weather_city) {
            const badge = weather_job.formatBadge(self.weather_work.city_index, self.weather_work.reading, &self.weather_badge_buf);
            self.weather_badge_len = badge.len;
            const detail = weather_job.formatDetail(self.weather_work.city_index, self.weather_work.reading, &self.weather_detail_buf);
            self.weather_detail_len = detail.len;
            self.weather_fetched_ms = native.nowMs();
            self.weather_city_fetched = self.weather_work.city_index;
            self.weather_failed = false;
            self.setStatus("天气已更新");
            self.island.signal(2);
        } else if (!cancelled and self.visual.widget_weather != 0) {
            self.weather_fetched_ms = native.nowMs();
            self.weather_city_fetched = self.visual.weather_city;
            self.weather_failed = true;
            self.setStatus("天气获取失败（网络或代理超时）· 点天气卡片可重试");
            self.island.signal(3);
        }
        self.refreshPanel();
    }

    fn cancelWeatherFetch(self: *Instance) void {
        weather_job.Job.cancel(&self.weather_work, 0);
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
                if (operation == 0 and ok) self.profile_dirty = false;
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
                if (operation == 3) {
                    if (self.visual.trigger != 4) self.visual.trigger = @min(self.visual.trigger, 1);
                    if (self.visual.confirm >= 2) self.visual.confirm = 1;
                }
                if ((previous.trigger == 3 or self.visual.trigger == 3) and !self.updateHostShortcut()) {
                    self.visual = previous;
                    self.setStatus("快捷键更新失败，配置保持不变");
                    self.refreshPanel();
                    return;
                }
                self.adoptWheel(&cfg.wheel);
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
        self.picker_catalog = false;
    }

    fn cancelPicker(self: *Instance) void {
        self.runtime_picker_digest = null;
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

    fn catalogBusy(self: *const Instance) bool {
        return self.catalog_task.occupied();
    }

    fn fileBusy(self: *const Instance) bool {
        return self.runtime_committing or self.consentBusy() or self.catalogBusy() or (if (self.profile_task) |task| task.occupied() else false);
    }

    fn startProfileFile(self: *Instance, path: []const u8) void {
        if (self.fileBusy()) return;
        const table = async_host.taskTable(self.host) catch {
            self.setStatus("宿主任务接口不可用，请使用剪贴板");
            self.refreshPanel();
            return;
        };
        self.scanning_catalog = false;
        self.running_lua = false;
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
            if (self.running_lua) {
                self.running_lua = false;
                self.finishRuntime(state, apply);
                return;
            }
            if (self.scanning_catalog) {
                self.scanning_catalog = false;
                self.finishCatalog(state, apply);
                return;
            }
            if (!self.active or !apply) return;
            if (state == .completed) {
                if (self.profile_job.exporting) {
                    self.setStatus("已导出 SmartShelf.shelf-profile");
                } else {
                    if (profile.decodeFull(self.profile_job.bytes[0..self.profile_job.len])) |cfg| {
                        self.closeWheel();
                        const previous = self.visual;
                        self.visual = cfg.visual;
                        if (self.visual.trigger != 4) self.visual.trigger = @min(self.visual.trigger, 1);
                        if (self.visual.confirm >= 2) self.visual.confirm = 1;
                        if (previous.trigger == 3 and !self.updateHostShortcut()) {
                            self.visual = previous;
                            self.setStatus("快捷键更新失败，配置保持不变");
                            self.island.signal(3);
                            self.refreshPanel();
                            return;
                        }
                        self.adoptWheel(&cfg.wheel);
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
        if (self.running_lua) {
            self.profile_apply = false;
            runtime_job.Job.cancel(&self.runtime_work, 0);
        }
        if (self.profile_task) |*task| task.cancel() catch |err| diag.status("smart-shelf-file-cancel", @intFromError(err));
    }

    fn adoptWheel(self: *Instance, cfg: *const dual.Config) void {
        self.wheel_config.inner_count = cfg.inner_count;
        self.wheel_config.outer_count = cfg.outer_count;
        self.wheel_config.separators = cfg.separators;
        for (0..dual.center_slot) |slot| {
            const source = if (slot < dual.max_slots) cfg.inner[slot] else cfg.outer[slot - dual.max_slots];
            self.storeBinding(slot, source);
        }
    }

    fn storeBinding(self: *Instance, slot: usize, id: []const u8) void {
        if (slot >= dual.center_slot or id.len > self.owned_bindings[slot].len) return;
        const dest = self.owned_bindings[slot][0..id.len];
        if (dest.ptr != id.ptr) @memcpy(dest, id);
        if (slot < dual.max_slots) self.wheel_config.inner[slot] = dest else self.wheel_config.outer[slot - dual.max_slots] = dest;
    }

    fn selectedAction(self: *const Instance) ?*const catalog_mod.Entry {
        const digest = self.catalog_selected orelse return null;
        if (!self.catalog.ready or catalog_job.dirty(self.catalog_watch)) return null;
        for (self.catalog.entries[0..self.catalog.count]) |*e| {
            if (std.mem.eql(u8, &e.digest, &digest)) return e;
        }
        return null;
    }

    fn nextCustom(self: *Instance) void {
        if (!self.catalog.ready or self.catalog.count == 0) {
            self.catalog_selected = null;
            return;
        }
        var start: usize = 0;
        if (self.catalog_selected) |digest| {
            for (self.catalog.entries[0..self.catalog.count], 0..) |*e, j| {
                if (std.mem.eql(u8, &e.digest, &digest)) start = j + 1;
            }
        }
        self.catalog_selected = null;
        for (0..self.catalog.count) |n| {
            const e = &self.catalog.entries[(start + n) % self.catalog.count];
            if (e.matches(self.catalog_query[0..self.catalog_query_len])) {
                self.catalog_selected = e.digest;
                break;
            }
        }
    }

    fn saveCatalogPrefs(self: *Instance) bool {
        const bytes = self.catalog_prefs.encode(&self.profile_buf) catch {
            self.consent_write_failed = true;
            return false;
        };
        const saved = catalog_job.prefsIo(self.profile_buf[0..bytes.len], true) != null;
        if (!saved) self.consent_write_failed = true;
        return saved;
    }

    fn ensureScriptsDir(self: *Instance) ?[]const u8 {
        if (self.catalog_prefs.directory_len != 0) return self.catalog_prefs.path();
        var dir_buf: [catalog_mod.max_directory]u8 = undefined;
        const priv = catalog_job.privateDir(&dir_buf) orelse return null;
        if (!self.catalog_prefs.choose(priv)) return null;
        _ = self.saveCatalogPrefs();
        return self.catalog_prefs.path();
    }

    fn openScriptsDir(self: *Instance) void {
        const dir = self.ensureScriptsDir() orelse {
            self.setStatus("无法创建或定位私有脚本目录");
            self.refreshPanel();
            return;
        };
        if (catalog_job.openDir(dir)) {
            self.setStatus("已打开私有脚本目录（放入 .lua / .shelf-action 后自动识别，需手动批准权限）");
        } else {
            self.setStatus("无法打开脚本目录");
        }
        self.refreshPanel();
    }

    fn chooseLuaImport(self: *Instance) void {
        if (!self.consent_session and !builtin.is_test) {
            self.setStatus("授权检查尚未完成，请稍后重试导入");
            self.refreshPanel();
            return;
        }
        if (self.picker_request != 0 or self.fileBusy()) return;
        self.closeWheel();
        const table = (self.host.queryOptional(pickers.Table, pickers.name, pickers.version) catch null) orelse {
            self.setStatus("当前宿主不支持文件选择器，可直接将 .lua 文件拖入设置窗口或放入私有脚本目录");
            self.refreshPanel();
            return;
        };
        const pick = table.open_files orelse return;
        if (table.cancel == null) return;
        const filters = [_]pickers.Filter{
            pickers.filter("Smart Shelf Scripts (*.lua;*.shelf-action)", "*.lua;*.shelf-action"),
        };
        var req = pickers.openFileRequest("导入 Lua 脚本到 Smart Shelf 私有目录", "导入", &filters);
        req.flags |= raw.PULSE_PICKER_FLAG_MULTISELECT;
        var id: u64 = 0;
        if (pick(table.context, &req, &onLuaImportPicked, self, &id) != abi.ok or id == 0) {
            self.setStatus("无法打开脚本文件选择器");
            self.refreshPanel();
            return;
        }
        self.picker = table;
        self.picker_request = id;
        self.picker_catalog = false;
    }

    fn importLuaPaths(self: *Instance, paths: []const []const u8) void {
        if (paths.len == 0) return;
        const dir = self.ensureScriptsDir() orelse {
            self.setStatus("无法准备私有脚本目录，导入失败");
            self.refreshPanel();
            return;
        };
        var imported: usize = 0;
        var skipped: usize = 0;
        var last_name: [96]u8 = @splat(0);
        var last_len: usize = 0;
        for (paths) |raw_path| {
            var norm_buf: [512]u8 = undefined;
            const norm = normalizeOrdinaryPath(raw_path, &norm_buf) orelse {
                skipped += 1;
                continue;
            };
            var name_buf: [96]u8 = @splat(0);
            if (catalog_job.importFile(norm, dir, &name_buf)) |copied| {
                imported += 1;
                const copy_len = @min(copied.len, last_name.len);
                @memcpy(last_name[0..copy_len], copied[0..copy_len]);
                last_len = copy_len;
            } else {
                skipped += 1;
            }
        }
        if (imported == 0) {
            self.setStatus("未导入脚本：仅支持普通本地 .lua / .shelf-action 文件（≤ 4 KiB）");
            self.refreshPanel();
            return;
        }
        var msg: [220]u8 = undefined;
        const text = if (imported == 1 and skipped == 0)
            std.fmt.bufPrint(&msg, "已导入 {s} 到私有目录 · 请在列表中选中并批准权限", .{last_name[0..last_len]}) catch "已导入脚本"
        else if (skipped == 0)
            std.fmt.bufPrint(&msg, "已导入 {d} 个脚本到私有目录 · 请在列表中审核并批准权限", .{imported}) catch "已导入脚本"
        else
            std.fmt.bufPrint(&msg, "已导入 {d} 个脚本（跳过 {d} 个无效文件）· 请审核并批准权限", .{ imported, skipped }) catch "已导入部分脚本";
        self.setStatus(text);
        self.catalog_reload_pending = true;
        if (!self.fileBusy() and self.picker_request == 0 and self.panelActive()) {
            self.startCatalog();
        } else {
            self.refreshPanel();
        }
    }

    fn handleDroppedFiles(self: *Instance) void {
        if (!self.consent_session and !builtin.is_test) {
            self.setStatus("授权检查尚未完成，请稍后重试拖入");
            self.refreshPanel();
            return;
        }
        var raw_buf: [2048]u8 = undefined;
        const total = self.settings_window.takeDropped(&raw_buf);
        if (total == 0) return;
        var slices: [16][]const u8 = undefined;
        var count: usize = 0;
        var start: usize = 0;
        while (start < total and count < slices.len) {
            const rel = std.mem.indexOfScalar(u8, raw_buf[start..total], 0) orelse (total - start);
            if (rel > 0) {
                slices[count] = raw_buf[start .. start + rel];
                count += 1;
            }
            start += rel + 1;
        }
        if (count > 0) self.importLuaPaths(slices[0..count]);
    }

    fn chooseCatalog(self: *Instance) void {
        if (!self.consent_session or self.picker_request != 0 or self.fileBusy()) return;
        self.closeWheel();
        const table = (self.host.queryOptional(pickers.Table, pickers.name, pickers.version) catch null) orelse {
            self.setStatus("当前宿主不支持动作目录选择器");
            self.refreshPanel();
            return;
        };
        const pick = table.pick_folders orelse return;
        if (table.cancel == null) return;
        const req = pickers.folderRequest("选择本地声明式动作目录", "加载");
        var id: u64 = 0;
        if (pick(table.context, &req, onProfilePicked, self, &id) != abi.ok or id == 0) {
            self.setStatus("无法打开动作目录选择器");
            self.refreshPanel();
            return;
        }
        self.picker = table;
        self.picker_request = id;
        self.picker_catalog = true;
    }

    fn startCatalog(self: *Instance) void {
        if (!self.consent_session or self.fileBusy() or self.picker_request != 0 or self.catalog_prefs.directory_len == 0 or !self.active or !self.panelActive()) return;
        self.catalog_reload_pending = false;
        self.closeWheel();
        self.runtime_bank.clear();
        self.runtime_draft = null;
        self.runtime_persistent = null;
        self.runtime_store_ready = false;
        self.runtime_surface_draft = null;
        self.catalog.ready = false;
        self.retireRuntimeSurfaces(null);
        if (!self.active or self.destroyed or !self.panelActive()) return;
        catalog_job.close(&self.catalog_watch);
        if (!self.catalog_scan.prepare(self.catalog_prefs.path())) return;
        self.timer.set(true) catch {
            self.setStatus("任务计时器不可用，动作保持禁用");
            self.refreshPanel();
            return;
        };
        self.catalog_last_scan_ms = native.nowMs();
        if (!self.catalog_task.start(&catalog_job.Job.runSilent, &self.catalog_scan)) {
            self.setStatus("后台目录扫描启动失败，动作保持禁用");
            self.refreshPanel();
            return;
        }
        self.catalog_apply = true;
        self.setStatus("正在扫描脚本目录...");
        self.refreshPanel();
    }

    fn finishCatalogSilent(self: *Instance) void {
        if (!self.catalog_task.pollFinished()) return;
        const apply = self.catalog_apply;
        self.catalog_apply = false;
        self.catalog_last_scan_ms = native.nowMs();
        self.finishCatalog(if (self.catalog_scan.ok) .completed else .failed, apply);
    }

    fn finishCatalog(self: *Instance, state: async_host.TaskState, apply: bool) void {
        if (!self.active or !apply or !self.panelActive()) {
            catalog_job.close(&self.catalog_scan.watch);
            return;
        }
        catalog_job.close(&self.catalog_watch);
        self.catalog_watch = self.catalog_scan.watch;
        self.catalog_scan.watch = null;
        self.catalog.count = 0;
        self.catalog.ready = false;
        if (state == .completed) {
            self.catalog.load(self.catalog_scan.data[0..self.catalog_scan.len]) catch {
                self.catalog_selected = null;
                self.setStatus("定义无效、版本不支持或 ID 重复；自定义动作全部禁用");
                self.refreshPanel();
                return;
            };
            const old_grants = self.catalog_prefs.count;
            self.catalog_prefs.prune(&self.catalog);
            const saved = old_grants == self.catalog_prefs.count or self.saveCatalogPrefs();
            self.pruneRuntimeStore();
            if (self.selectedAction() == null) {
                self.catalog_selected = if (self.catalog.count > 0) self.catalog.entries[0].digest else null;
            }
            self.setStatus(if (!saved) "动作已加载；本地授权状态未能保存" else if (!self.runtime_store_ready) "动作已加载；持久存储不可用，相关动作禁用" else if (self.catalog.count == 0) "脚本目录就绪（0 个脚本）· 可点击「导入 .lua」或直接拖入 .lua 文件" else if (self.catalog_watch == null) "动作已加载；目录监听不可用，请手动刷新" else "动作已加载；点击左侧列表即可审核授权或运行");
        } else {
            self.catalog_selected = null;
            self.setStatus(if (state == .cancelled) "动作加载已取消" else "动作目录不可读或超限；自定义动作禁用");
        }
        self.refreshPanel();
    }

    fn pruneRuntimeStore(self: *Instance) void {
        var keep: [catalog_mod.max_actions]catalog_mod.Digest = undefined;
        var count: usize = 0;
        for (self.catalog.entries[0..self.catalog.count]) |*entry| {
            if (entry.operation != .lua_runtime or entry.lua_mask & runtime_plan.storage_persist == 0 or !self.catalog_prefs.enabled(entry.digest)) continue;
            keep[count] = entry.digest;
            count += 1;
        }
        self.runtime_store_ready = runtime_persist.prune(keep[0..count]);
        if (!self.runtime_store_ready) self.consent_write_failed = true;
    }

    fn retireRuntimeSurfaces(self: *Instance, digest: ?catalog_mod.Digest) void {
        self.runtime_peer_bank.retire(digest);
        if (self.runtime_peer_draft) |draft| {
            if (digest == null or std.mem.eql(u8, &draft.digest, &digest.?)) self.runtime_peer_draft = null;
        }
        // A reentrant host unregister can call destroy. Keep the owner alive
        // until the native call and all callback retirement have returned.
        const previous = self.runtime_committing;
        self.runtime_committing = true;
        if (!self.runtime_surfaces_bank.retire(digest)) diag.event("smart-shelf-runtime-surface-retained");
        self.runtime_committing = previous;
    }

    fn retryRuntimeWorkerProviders(self: *Instance) void {
        if (self.destroyed or self.fileBusy()) return;
        const previous = self.runtime_committing;
        self.runtime_committing = true;
        defer self.runtime_committing = previous;
        self.runtime_surfaces_bank.retryRetiredWorkers();
    }

    fn invokeRuntimeSurface(self: *Instance, digest: catalog_mod.Digest) void {
        if (!self.active or self.destroyed or !self.panelActive() or !self.catalog.ready or self.fileBusy() or catalog_job.dirty(self.catalog_watch) or !self.catalog_prefs.enabled(digest)) return;
        for (self.catalog.entries[0..self.catalog.count]) |*entry| {
            if (entry.operation == .lua_runtime and std.mem.eql(u8, &entry.digest, &digest)) {
                _ = self.invokeAction(entry.idText());
                return;
            }
        }
    }

    fn copySdkReport(self: *Instance) void {
        self.closeWheel();
        var buffer: [4096]u8 = undefined;
        const report = self.host.sdkReport(&buffer) catch {
            self.setStatus("SDK 报告超出缓冲区");
            self.refreshPanel();
            return;
        };
        self.setStatus(if (self.writeClipboard(report)) "已复制宿主 SDK 报告；接口可查询不等于调用已授权" else "无法复制 SDK 报告");
        self.refreshPanel();
    }

    fn catalogCommand(self: *Instance, id: []const u8) void {
        if (!self.consent_session and !builtin.is_test) {
            self.setStatus("授权尚未验证；请等待任务结束，失败时重新打开灵动架重试");
            self.refreshPanel();
            return;
        }
        if (std.mem.eql(u8, id, action_catalog_dir)) {
            self.chooseCatalog();
            return;
        }
        if (std.mem.eql(u8, id, action_catalog_reload)) {
            self.startCatalog();
            return;
        }
        if (self.fileBusy() or self.picker_request != 0) return;
        self.closeWheel();
        if (!self.active or self.destroyed) return;
        if (std.mem.eql(u8, id, action_catalog_forget)) {
            catalog_job.close(&self.catalog_watch);
            self.runtime_bank.clear();
            self.runtime_draft = null;
            self.runtime_persistent = null;
            self.runtime_store_ready = runtime_persist.prune(&.{});
            if (!self.runtime_store_ready) self.consent_write_failed = true;
            self.runtime_surface_draft = null;
            self.catalog.ready = false;
            self.retireRuntimeSurfaces(null);
            if (!self.active or self.destroyed) return;
            self.catalog.count = 0;
            self.catalog_selected = null;
            self.catalog_prefs.directory_len = 0;
            self.catalog_prefs.count = 0;
            const saved = self.saveCatalogPrefs();
            self.setStatus(if (saved and self.runtime_store_ready) "目录、授权和动作存储已移除（源文件未删除）" else "已撤销授权；授权或动作存储清理失败，持久存储已禁用");
        } else if (std.mem.eql(u8, id, action_catalog_search)) {
            var query: [129]u8 = undefined;
            const needed = self.readCatalogQuery(&query) orelse query.len;
            if (needed > 128 or !catalog_mod.textValid(query[0..needed], 128, true)) {
                self.setStatus("搜索词无效");
                self.refreshPanel();
                return;
            }
            @memcpy(self.catalog_query[0..needed], query[0..needed]);
            self.catalog_query_len = needed;
            self.catalog_selected = null;
            self.nextCustom();
        } else if (std.mem.eql(u8, id, action_catalog_next)) {
            self.nextCustom();
        } else if (self.selectedAction()) |e| {
            if (std.mem.eql(u8, id, action_catalog_grant)) {
                if (self.catalog_prefs.index(e.digest) != null) {
                    self.pending_risk_armed = false;
                    self.runtime_bank.revoke(e.digest);
                    self.catalog_prefs.revoke(e.digest);
                    if (std.mem.eql(u8, std.mem.sliceTo(&self.lua_island_id, 0), e.idText())) {
                        self.island.clearLuaWidget();
                        @memset(&self.lua_island_id, 0);
                    }
                    const erased = e.lua_mask & runtime_plan.storage_persist == 0 or runtime_persist.erase(e.digest);
                    if (!erased) {
                        self.runtime_store_ready = false;
                        self.consent_write_failed = true;
                    }
                    const saved = self.saveCatalogPrefs();
                    self.setStatus(if (saved and erased) "权限及动作存储已撤销" else "本次会话权限已撤销；授权或存储清理失败");
                    self.retireRuntimeSurfaces(e.digest);
                } else if (e.lua_mask & runtime_plan.storage_persist != 0 and (!self.runtime_store_ready or !runtime_persist.erase(e.digest))) {
                    self.runtime_store_ready = false;
                    self.setStatus("无法确认旧动作存储已清理，拒绝授权");
                } else blk: {
                    const risk = lua_risk.scan(e.luaSource(), e.lua_mask, e.operation == .lua_runtime);
                    if (risk.level == .high and (!self.pending_risk_armed or !std.mem.eql(u8, &self.pending_risk_digest, &e.digest))) {
                        self.pending_risk_armed = true;
                        self.pending_risk_digest = e.digest;
                        var warn_buf: [256]u8 = undefined;
                        self.setStatus(risk.formatSummary(&warn_buf));
                        break :blk;
                    }
                    self.pending_risk_armed = false;
                    if (self.catalog_prefs.authorize(e.digest)) {
                        self.setStatus(if (self.saveCatalogPrefs()) "已批准此确切定义的权限" else "仅本次会话已授权；持久化失败");
                    }
                }
            } else if (std.mem.eql(u8, id, action_catalog_enable)) {
                if (self.catalog_prefs.index(e.digest)) |j| {
                    const enable = !self.catalog_prefs.grants[j].enabled;
                    const erased = e.lua_mask & runtime_plan.storage_persist == 0 or runtime_persist.erase(e.digest);
                    if (!erased) {
                        self.runtime_store_ready = false;
                        self.consent_write_failed = true;
                    }
                    if (enable and !erased) {
                        self.setStatus("旧动作存储无法清理，拒绝重新启用");
                    } else {
                        self.catalog_prefs.grants[j].enabled = enable;
                        if (!enable) self.runtime_bank.revoke(e.digest);
                        const saved = self.saveCatalogPrefs();
                        self.setStatus(if (saved and erased) "动作启用状态已保存" else "本次状态已更新；授权或存储清理失败");
                        if (!enable) self.retireRuntimeSurfaces(e.digest);
                    }
                } else self.setStatus("请先审核并授权此定义");
            } else if (std.mem.eql(u8, id, action_catalog_bind)) {
                self.storeBinding(self.edit_slot, e.idText());
                self.setStatus("已绑定稳定动作 ID；保存轮盘配置以持久化");
            } else if (std.mem.eql(u8, id, action_catalog_run)) {
                _ = self.dispatchLocal(e.idText());
                return;
            } else if (std.mem.eql(u8, id, action_catalog_export)) {
                self.setStatus(if (self.writeClipboard(e.raw[0..e.raw_len])) "原始动作定义已复制；不含本地授权" else "无法复制动作定义");
            }
        } else self.setStatus("请选择有效动作");
        self.refreshPanel();
    }

    fn nextBinding(self: *const Instance, current: []const u8) []const u8 {
        for (profile.ids, 0..) |id, j| {
            if (std.mem.eql(u8, current, id)) {
                if (j + 1 < profile.ids.len) return profile.ids[j + 1];
                return if (self.catalog.ready and self.catalog.count != 0) self.catalog.entries[0].idText() else "";
            }
        }
        if (self.catalog.ready) {
            for (self.catalog.entries[0..self.catalog.count], 0..) |*e, j| {
                if (std.mem.eql(u8, current, e.idText())) return if (j + 1 < self.catalog.count) self.catalog.entries[j + 1].idText() else "";
            }
        }
        return "";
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

    fn normalizeOrdinaryPath(raw_path: []const u8, out: []u8) ?[]const u8 {
        var src = raw_path;
        if (src.len >= 7 and std.mem.eql(u8, src[0..4], "\\\\?\\") and ((src[4] >= 'A' and src[4] <= 'Z') or (src[4] >= 'a' and src[4] <= 'z')) and src[5] == ':' and (src[6] == '\\' or src[6] == '/')) {
            src = src[4..];
        }
        if (src.len == 0 or src.len > out.len) return null;
        for (src, 0..) |c, i| {
            out[i] = if (c == '/') '\\' else c;
        }
        var len = src.len;
        while (len > 3 and out[len - 1] == '\\') : (len -= 1) {}
        const candidate = out[0..len];
        if (!action_sdk.validateDrop(&.{abi.view(candidate)})) return null;
        return candidate;
    }

    fn updateIsland(self: *Instance) void {
        self.island.task_active = @intFromBool(self.fileBusy() or self.weatherBusy());
        self.island.drag_ready = @intFromBool(self.evaluateAction(action_copy_path).enabled and self.tray_view.items.len > 0);
        if (self.visual.island_style != 8) self.island.liquid_allowed = 0;
        const drag_x = self.island.visual.island_x;
        const drag_y = self.island.visual.island_y;
        self.island.visual = self.visual;
        if (self.island.moving != 0) {
            self.island.visual.island_x = drag_x;
            self.island.visual.island_y = drag_y;
        }
        self.island.count = @intCast(self.tray_view.items.len);
        self.island.selected = @intCast(self.selection.count);
        self.island.drop_ready = @intFromBool(self.active and self.tray != null and self.tray.?.collect != null);
        // Populate selected item display name & 1-based index for the Island item browser.
        self.island.selected_index = 0;
        if (self.selection.count == 1) {
            const first_id = self.selection.selectedIds()[0];
            if (self.tray_view.findById(first_id)) |item| {
                self.island.setSelectedName(self.tray_view.nameOf(item.*));
                for (self.tray_view.items, 0..) |entry, idx| {
                    if (entry.item_id == first_id) {
                        self.island.selected_index = @intCast(idx + 1);
                        break;
                    }
                }
            } else self.island.setSelectedName("");
        } else if (self.selection.scope == .whole_tray and self.tray_view.items.len > 1) {
            var buf: [64]u8 = undefined;
            const label = std.fmt.bufPrint(&buf, "全部 {d} 项 · 点 ◀ ▶ 选单项", .{self.tray_view.items.len}) catch "";
            self.island.setSelectedName(label);
        } else {
            self.island.setSelectedName("");
        }
        if (self.visual.widget_weather != 0 and self.weather_badge_len > 0 and self.weather_city_fetched == self.visual.weather_city) {
            self.island.setWeatherText(self.weather_badge_buf[0..self.weather_badge_len]);
            self.island.setWeatherDetail(if (self.weather_detail_len > 0) self.weather_detail_buf[0..self.weather_detail_len] else self.weather_badge_buf[0..self.weather_badge_len]);
        } else if (self.visual.widget_weather != 0 and self.weather_failed and self.weather_city_fetched == self.visual.weather_city) {
            self.island.setWeatherText("网络异常");
            self.island.setWeatherDetail("天气获取失败（网络/代理异常）· 点此重试");
        } else {
            self.island.setWeatherText("");
            self.island.setWeatherDetail("");
        }
        // Populate up to 4 visible visual file shelf cards around current selection.
        const total = self.tray_view.items.len;
        const sel_zero: usize = if (self.island.selected_index > 0) self.island.selected_index - 1 else 0;
        const start_idx = thumb_job.windowStart(sel_zero, total);
        const visible: usize = @min(total - start_idx, thumb_job.max_slots);
        self.island.shelf_slot_count = @intCast(visible);
        self.island.shelf_slot_selected = -1;
        var norm_bufs: [thumb_job.max_slots][512]u8 = undefined;
        var path_slices: [thumb_job.max_slots][]const u8 = @splat("");
        var page_hash: u64 = 14695981039346656037;
        for (0..thumb_job.max_slots) |i| {
            if (i < visible) {
                const entry = self.tray_view.items[start_idx + i];
                const name = self.tray_view.nameOf(entry);
                const path = self.tray_view.pathOf(entry);
                self.island.setShelfSlot(i, entry.item_id, name);
                if (self.island.selected_index == start_idx + i + 1) {
                    self.island.shelf_slot_selected = @intCast(i);
                }
                if (normalizeOrdinaryPath(path, &norm_bufs[i])) |norm| {
                    path_slices[i] = norm;
                }
                page_hash = (page_hash ^ entry.item_id) *% 1099511628211;
                for (path) |b| page_hash = (page_hash ^ b) *% 1099511628211;
            } else {
                self.island.setShelfSlot(i, 0, "");
                self.island.shelf_thumb_valid[i] = 0;
                self.island.shelf_thumb_bgra[i] = null;
            }
        }
        if (visible == 0) {
            self.thumb_hash = 0;
            self.island.clearShelfThumbs();
        } else if (self.island.window != null and page_hash != self.thumb_hash) {
            self.startThumbLoad(page_hash, path_slices[0..visible]);
        }
        self.island.update();
    }

    fn toggleIsland(self: *Instance) void {
        if (self.island.window != null) {
            self.cancelMediaTask();
            self.cancelThumbLoad();
            self.island.clearMedia();
            self.island.clearShelfThumbs();
            self.thumb_hash = 0;
            if (!self.island.close()) diag.event("smart-shelf-island-close-retained");
        } else {
            self.island.user = self;
            self.island.event = &onIslandEvent;
            self.island.drop = &onIslandDrop;
            self.updateIsland();
            self.island.gpu_peer = self.native_surface.window;
            if (!self.island.open()) self.setStatus("原生灵动架不可用") else {
                self.watchPanelLifetime();
                self.thumb_hash = 0;
                self.updateIsland();
                if (self.visual.widget_weather != 0 and self.weather_badge_len == 0 and !self.weather_failed) self.startWeatherFetch(false);
                if (self.visual.widget_media != 0) self.startMediaTask(.poll, 0);
            }
        }
        self.refreshPanel();
    }

    fn dragSelected(self: *Instance) void {
        if (!self.active or self.destroyed or self.island.dragging != 0 or !self.evaluateAction(action_copy_path).enabled) return;
        const ids = self.selection.selectedIds();
        const target_id: u64 = if (ids.len == 1) ids[0] else if (self.explicit_item_id) |eid| eid else if (self.tray_view.items.len > 0) self.tray_view.items[0].item_id else return;
        const item = self.tray_view.findById(target_id) orelse return;
        const raw_path = self.tray_view.pathOf(item.*);
        var norm_buf: [1024]u8 = undefined;
        const path = normalizeOrdinaryPath(raw_path, &norm_buf) orelse {
            self.setStatus("仅支持拖出普通本地文件路径");
            self.island.signal(3);
            self.refreshPanel();
            return;
        };
        self.island.drag_ready = 1;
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
        const result = self.invokeAction(id);
        return result == .completed or result == .submitted;
    }

    fn invokeAction(self: *Instance, id: []const u8) catalog_mod.Result {
        if (!self.active or self.destroyed or self.runtime_committing or !self.evaluateAction(id).enabled) {
            self.setStatus("动作未授权、未启用或当前上下文不满足要求");
            self.refreshPanel();
            return .refused;
        }
        const ok = if (self.catalog.find(id)) |entry| switch (entry.operation) {
            .copy => self.executeCopy(entry.argument == .name),
            .select => self.selectNext(),
            .refresh => self.refreshTray(),
            .context_copy, .collect, .reveal, .search => return self.invokeHostAction(entry.operation, entry.argument),
            .lua_runtime => return self.startRuntime(entry),
        } else switch (action_sdk.Action.parse(id) orelse return .refused) {
            .copy_path => self.executeCopy(false),
            .copy_name => self.executeCopy(true),
            .select_next => self.selectNext(),
            .refresh => self.refreshTray(),
            .reveal => return self.invokeHostAction(.reveal, .path),
            .search => return self.invokeHostAction(.search, .name),
            .collect => return self.invokeHostAction(.collect, .selection_path),
        };
        return if (ok) .completed else .failed;
    }

    fn startRuntime(self: *Instance, entry: *const catalog_mod.Entry) catalog_mod.Result {
        if (entry.lua_mask & runtime_plan.file_read != 0) return self.chooseRuntimeFile(entry);
        return self.startRuntimeGranted(entry, null);
    }

    fn chooseRuntimeFile(self: *Instance, entry: *const catalog_mod.Entry) catalog_mod.Result {
        if (self.fileBusy() or self.picker_request != 0 or !self.panelActive() or !entry.lua_rpc or self.runtime_file_next == std.math.maxInt(u32)) return .refused;
        const table = (self.host.queryOptional(pickers.Table, pickers.name, pickers.version) catch null) orelse return .refused;
        const pick = table.open_files orelse return .refused;
        if (table.cancel == null) return .refused;
        self.closeWheel();
        var title: [192]u8 = undefined;
        const prompt = std.fmt.bufPrint(&title, "Grant read-only access to ONE file (64 KiB max): {s}", .{entry.titleText()}) catch return .refused;
        const req = pickers.openFileRequest(prompt, "Allow once", &.{});
        const digest = entry.digest;
        self.runtime_ticket = self.selection;
        self.runtime_epoch = self.owner_epoch;
        self.runtime_revision = self.tray_view.revision;
        var id: u64 = 0;
        if (pick(table.context, &req, &onRuntimeFilePicked, self, &id) != abi.ok or id == 0) return .refused;
        self.picker = table;
        self.picker_request = id;
        self.runtime_picker_digest = digest;
        self.setStatus("选择一个本地文件，仅允许本次 Lua 读取，最大 64 KiB");
        self.refreshPanel();
        return .submitted;
    }

    fn startRuntimeGranted(self: *Instance, entry: *const catalog_mod.Entry, file_path: ?[]const u8) catalog_mod.Result {
        var started = false;
        defer if (!started) {
            self.lua_silent_refresh = false;
        };
        if (self.fileBusy() or self.picker_request != 0 or !self.panelActive() or (entry.lua_mask & runtime_plan.file_read != 0) != (file_path != null)) return .refused;
        self.closeWheel();
        var worker_digest = entry.lua_worker;
        if (entry.lua_worker_auto) {
            if (comptime builtin.os.tag == .windows and !builtin.is_test) {
                if (shelf_lua_worker_digest(&worker_digest) == 0) {
                    self.setStatus("未找到伴生 Lua worker（pulse-shelf-lua.exe），拒绝执行");
                    self.refreshPanel();
                    return .refused;
                }
            }
        }
        if (!self.runtime_work.prepare(entry.luaSource(), entry.lua_mask, worker_digest, entry.digest, self.selection.count, self.tray_view.items.len)) {
            self.setStatus("Lua 输入或当前选择不符合限制");
            self.refreshPanel();
            return .refused;
        }
        defer if (!started) {
            self.runtime_work.file.clear();
            self.runtime_work.network.clear();
            self.runtime_work.peer_client = .{};
            self.runtime_peer_draft = null;
        };
        self.runtime_peer_draft = null;
        if (entry.lua_mask & runtime_plan.peer_connect != 0) {
            const name = runtime_plan.peerChannel(std.mem.sliceTo(&entry.lua_allowed, 0), false) orelse return .refused;
            if (!entry.lua_rpc or !self.runtime_work.peer_client.prepare(name)) return .refused;
        }
        if (entry.lua_mask & runtime_plan.peer_listen != 0) {
            const name = runtime_plan.peerChannel(std.mem.sliceTo(&entry.lua_allowed, 0), true) orelse return .refused;
            if (!entry.lua_rpc) return .refused;
            self.runtime_peer_draft = self.runtime_peer_bank.begin(entry.digest, self.owner_epoch, name) orelse return .refused;
        }
        if (entry.lua_mask & runtime_plan.network_https != 0) {
            const name = runtime_plan.networkHost(std.mem.sliceTo(&entry.lua_allowed, 0)) orelse return .refused;
            if (!entry.lua_rpc or !self.runtime_work.network.prepare(name)) return .refused;
        }
        if (file_path) |path| {
            if (self.runtime_file_next == std.math.maxInt(u32)) return .refused;
            self.runtime_file_next += 1;
            if (!self.runtime_work.file.prepare(path, self.runtime_file_next)) return .refused;
        }
        const table = async_host.taskTable(self.host) catch {
            self.setStatus("宿主任务接口不可用，Lua 不执行");
            self.refreshPanel();
            return .refused;
        };
        self.profile_task = async_host.Task.init(table) catch return .refused;
        self.runtime_draft = null;
        self.runtime_persistent = null;
        self.runtime_surface_draft = null;
        if (entry.lua_mask & runtime_plan.storage_persist != 0) {
            if (!entry.lua_rpc or !self.runtime_store_ready) return .refused;
            self.runtime_persistent = runtime_persist.load(entry.digest) orelse {
                self.setStatus("动作持久存储不可读或正被其他实例使用");
                self.refreshPanel();
                return .refused;
            };
        }
        if (entry.lua_mask & runtime_plan.session_caps != 0) {
            if (!entry.lua_rpc) return .refused;
            self.runtime_draft = self.runtime_bank.begin(entry.digest, self.owner_epoch, entry.lua_mask) orelse {
                self.runtime_persistent = null;
                self.setStatus("动作会话配额已耗尽");
                self.refreshPanel();
                return .refused;
            };
        }
        if (entry.lua_mask & runtime_plan.surface_caps != 0) {
            self.runtime_surface_draft = self.runtime_surfaces_bank.begin(entry.digest, self.owner_epoch, entry.lua_mask) orelse {
                self.runtime_draft = null;
                self.runtime_persistent = null;
                self.setStatus("动作界面资源配额已耗尽");
                self.refreshPanel();
                return .refused;
            };
        }
        self.runtime_work.rpc_enabled = entry.lua_rpc;
        self.runtime_ticket = self.selection;
        self.runtime_epoch = self.owner_epoch;
        self.runtime_revision = self.tray_view.revision;
        self.scanning_catalog = false;
        self.running_lua = true;
        self.profile_apply = false;
        var desc = std.mem.zeroes(raw.PulseTaskDescriptor);
        desc.size = async_host.descriptor_v1_size;
        desc.title = abi.view("Smart Shelf isolated Lua");
        desc.type = abi.view("smart-shelf.lua");
        desc.work = &runtime_job.Job.work;
        desc.on_cancel = &runtime_job.Job.cancel;
        desc.user = &self.runtime_work;
        self.timer.set(true) catch {
            self.running_lua = false;
            self.runtime_draft = null;
            self.runtime_persistent = null;
            self.runtime_surface_draft = null;
            self.setStatus("任务计时器不可用，Lua 不执行");
            self.refreshPanel();
            return .failed;
        };
        self.profile_task.?.start(&desc) catch {
            self.running_lua = false;
            self.runtime_draft = null;
            self.runtime_persistent = null;
            self.runtime_surface_draft = null;
            self.setStatus("宿主拒绝启动 Lua 任务");
            self.refreshPanel();
            return .failed;
        };
        started = true;
        self.profile_apply = true;
        if (!self.lua_silent_refresh) {
            self.setStatus("隔离 Lua 计算中，尚未执行任何宿主动作");
            self.refreshPanel();
        }
        return .submitted;
    }

    fn runtimeCurrent(self: *const Instance) bool {
        if (!self.active or self.destroyed or !self.panelActive() or !self.catalog.ready or catalog_job.dirty(self.catalog_watch) or
            !self.catalog_prefs.enabled(self.runtime_work.definition_digest) or self.owner_epoch != self.runtime_epoch or
            self.tray_view.revision != self.runtime_revision or !self.tray_snapshot_ready or self.tray_error or self.tray_view.isOverflowed() or
            !std.mem.eql(u64, self.runtime_ticket.selectedIds(), self.selection.selectedIds())) return false;
        if (self.runtime_ticket.count != 0) {
            _ = self.runtime_ticket.revalidate(self.owner_epoch, &self.tray_view) catch return false;
        }
        for (self.catalog.entries[0..self.catalog.count]) |*entry| {
            if (entry.operation == .lua_runtime and std.mem.eql(u8, &entry.digest, &self.runtime_work.definition_digest)) return true;
        }
        return false;
    }

    fn runtimeRpcValues(self: *Instance, request: runtime_rpc.Request) ?[3]u32 {
        const method = request.method;
        if (std.mem.eql(u8, method, "peer.send") or std.mem.eql(u8, method, "peer.query")) {
            if (self.runtime_work.mask & runtime_plan.peer_connect == 0 or !self.runtime_work.peer_client.admits(request)) return null;
            return .{ 1, 0, 0 }; // actual exchange is performed by worker after admission
        }
        if (std.mem.startsWith(u8, method, "peer.")) {
            const draft = if (self.runtime_peer_draft) |*d| d else return null;
            return self.runtime_peer_bank.call(draft, self.owner_epoch, request);
        }
        if (std.mem.startsWith(u8, method, "network.")) {
            if (self.runtime_work.mask & runtime_plan.network_https == 0) return null;
            return self.runtime_work.network.call(request);
        }
        if (std.mem.startsWith(u8, method, "file.")) {
            if (self.runtime_work.mask & runtime_plan.file_read == 0) return null;
            return self.runtime_work.file.call(request);
        }
        if (std.mem.startsWith(u8, method, "commands.") or std.mem.startsWith(u8, method, "panel.") or std.mem.startsWith(u8, method, "settings.") or std.mem.startsWith(u8, method, "statusbar.") or std.mem.startsWith(u8, method, "provider.") or std.mem.startsWith(u8, method, "preview.") or std.mem.startsWith(u8, method, "column.") or std.mem.startsWith(u8, method, "badge.") or std.mem.startsWith(u8, method, "vfs.")) {
            const draft = if (self.runtime_surface_draft) |*d| d else return null;
            return self.runtime_surfaces_bank.call(draft, self.owner_epoch, request);
        }
        if (std.mem.startsWith(u8, method, "persist.")) {
            if (!self.runtime_store_ready or self.runtime_work.mask & runtime_plan.storage_persist == 0) return null;
            const snapshot = if (self.runtime_persistent) |*s| s else return null;
            return snapshot.call(request);
        }
        if (std.mem.startsWith(u8, method, "storage.") or std.mem.startsWith(u8, method, "events.")) {
            const draft = if (self.runtime_draft) |*d| d else return null;
            if (std.mem.startsWith(u8, method, "events.") and self.tray_sub == 0) return null;
            return self.runtime_bank.call(draft, self.owner_epoch, request);
        }
        if (std.mem.eql(u8, method, "tray.item")) return sdk_actions.itemSummary(self.host, request.arg orelse return null, self.runtime_revision) catch null;
        if (request.arg != null) return null;
        if (std.mem.eql(u8, method, "tray.count")) return .{ @intCast(self.tray_view.items.len), 0, 0 };
        if (std.mem.eql(u8, method, "selection.count")) return .{ @intCast(self.selection.count), 0, 0 };
        if (std.mem.eql(u8, method, "island.photo_count")) return .{ self.photo_count, self.photo_active_slot, 0 };
        if (std.mem.eql(u8, method, "island.media")) return .{ self.island.media_active, self.island.media_playing, self.island.volume_percent };
        if (std.mem.eql(u8, method, "context.summary")) return sdk_actions.contextSummary(self.host) catch null;
        if (std.mem.eql(u8, method, "context.selection")) return sdk_actions.selectionSummary(self.host) catch null;
        if (std.mem.eql(u8, method, "tray.summary")) return sdk_actions.traySummary(self.host, self.runtime_revision) catch null;
        if (std.mem.eql(u8, method, "workbench.appearance")) return sdk_actions.appearanceSummary(self.host) catch null;
        if (std.mem.eql(u8, method, "workbench.visual")) return sdk_actions.visualSummary(self.host) catch null;
        if (std.mem.eql(u8, method, "workbench.locale")) return sdk_actions.localeSummary(self.host) catch null;
        if (std.mem.eql(u8, method, "diagnostics.last")) return sdk_actions.diagnosticSummary(self.host) catch null;
        const prefix = "sdk.probe.";
        if (!std.mem.startsWith(u8, method, prefix)) return null;
        const probe = self.host.probeSdkByTag(method[prefix.len..]) orelse return null;
        if (probe.state != .available) return null;
        return .{ probe.version, @intCast(probe.present), @intCast(probe.total) };
    }

    fn serviceRuntimeRpc(self: *Instance) void {
        if (!self.running_lua or !self.runtime_work.rpc_enabled or self.runtime_committing) return;
        const request = self.runtime_work.mailbox.take() orelse return;
        if (!self.profile_apply or self.runtime_work.cancelled.load(.acquire) or !self.runtimeCurrent()) {
            self.runtime_work.cancelled.store(true, .release);
            self.runtime_work.mailbox.respond(request, null);
            return;
        }
        // Native host query can reenter; prevent nested owner dispatch and
        // retain Instance if the host destroys it during a callback.
        self.runtime_committing = true;
        const values = self.runtimeRpcValues(request);
        self.runtime_committing = false;
        const live = self.profile_apply and !self.runtime_work.cancelled.load(.acquire) and self.runtimeCurrent();
        if (!live) self.runtime_work.cancelled.store(true, .release);
        self.runtime_work.mailbox.respond(request, if (live) values else null);
    }

    fn runtimeStepAvailable(self: *const Instance, step: runtime_plan.Step) bool {
        const base = switch (step) {
            .copy_path, .copy_name, .reveal, .search => action_copy_path,
            .select_next => action_select_next,
            .refresh => action_refresh,
        };
        if (!self.evaluateAction(base).enabled) return false;
        return switch (step) {
            .reveal => sdk_actions.revealAvailable(self.host),
            .search => sdk_actions.searchAvailable(self.host),
            else => true,
        };
    }

    fn finishRuntime(self: *Instance, state: async_host.TaskState, apply: bool) void {
        // Terminal task released: erase worker-only snapshots before any
        // host callback, and guard the entire preflight/commit against reentry.
        const silent = self.lua_silent_refresh;
        self.lua_silent_refresh = false;
        var silent_ok = false;
        self.runtime_work.file.clear();
        self.runtime_work.network.clear();
        self.runtime_work.peer_client = .{};
        const external_attempted = self.runtime_work.external_attempted;
        self.runtime_work.external_attempted = false;
        const previous_committing = self.runtime_committing;
        self.runtime_committing = true;
        defer {
            self.runtime_committing = previous_committing;
            if (!previous_committing and self.active and !self.destroyed) {
                if (external_attempted) {
                    const note = "；外部请求可能已送达，不回滚";
                    if (self.status_len + note.len <= self.status_buf.len) {
                        @memcpy(self.status_buf[self.status_len .. self.status_len + note.len], note);
                        self.status_len += note.len;
                    } else self.setStatus("外部请求可能已送达；不回滚");
                }
                if (silent_ok and !external_attempted) {
                    self.updateIsland();
                } else {
                    self.refreshPanel();
                }
            }
        }
        const pending_peer = self.runtime_peer_draft;
        self.runtime_peer_draft = null;
        const pending_session = self.runtime_draft;
        const pending_store = self.runtime_persistent;
        const pending_surface = self.runtime_surface_draft;
        self.runtime_draft = null;
        self.runtime_persistent = null;
        self.runtime_surface_draft = null;
        if (!self.active or self.destroyed or !self.panelActive()) return;
        if (!apply or state == .cancelled or self.runtime_work.cancelled.load(.acquire)) {
            self.setStatus("Lua 已取消，没有提交动作");
            self.island.signal(4);
            return;
        }
        if (state != .completed) {
            self.setStatus(switch (self.runtime_work.code) {
                2 => "Lua worker 文件缺失或 SHA-256 不匹配",
                3 => "无法建立 AppContainer 或 Job Object；拒绝执行",
                4 => "Lua 超时，已请求终止",
                7 => "Lua 输出计划未通过验证",
                8 => "隔离资源清理未确认，拒绝提交",
                9 => "所授权文件不可读、发生变化或超过 64 KiB",
                else => "Lua 运行失败，没有提交动作",
            });
            self.island.signal(3);
            return;
        }
        const p = runtime_plan.Plan.decode(self.runtime_work.output[0..self.runtime_work.output_len], self.runtime_work.mask) catch {
            self.setStatus("Lua 计划不合法，没有提交动作");
            return;
        };
        if (!self.runtimeCurrent()) {
            self.setStatus("选择、动作定义或授权已改变，丢弃 Lua 结果");
            return;
        }
        for (p.steps[0..p.len]) |step| {
            if (!self.runtimeStepAvailable(step)) {
                self.setStatus("Lua 计划包含当前不可用动作，未执行");
                return;
            }
        }
        // Session mutations are admitted only after the complete plan passes
        // preflight. They are committed before host effects (which may reenter).
        // A later host-effect failure is explicitly partial, never rolled back.
        if (!self.runtimeCurrent() or self.runtime_work.cancelled.load(.acquire)) {
            self.setStatus("动作上下文已改变，未提交 Lua 结果");
            return;
        }
        var session_committed = false;
        if (pending_peer) |*draft| {
            if (!self.runtime_peer_bank.canCommit(draft, self.owner_epoch)) {
                self.setStatus("插件通信授权已失效，未提交 Lua 结果");
                return;
            }
        }
        if (pending_surface) |*draft| {
            if (!self.runtime_surfaces_bank.canCommit(draft, self.owner_epoch)) {
                self.setStatus("动作界面资源已失效，未提交 Lua 结果");
                return;
            }
        }
        if (pending_session) |*draft| {
            if (!self.runtime_bank.canCommit(draft, self.owner_epoch)) {
                self.setStatus("动作会话已失效，未提交 Lua 结果");
                return;
            }
        }
        if (pending_store) |snapshot| {
            if (!self.runtime_store_ready or !runtime_persist.save(self.runtime_work.definition_digest, snapshot)) {
                self.setStatus("持久存储提交失败或版本冲突，未执行宿主动作");
                return;
            }
            session_committed = snapshot.dirty;
        }
        if (pending_session) |*draft| {
            if (!self.runtime_bank.commit(draft, self.owner_epoch)) {
                self.setStatus("动作会话已失效，未提交 Lua 结果");
                return;
            }
            session_committed = true;
        }
        if (pending_peer) |*draft| {
            if (!self.runtime_peer_bank.commit(draft, self.owner_epoch)) {
                self.setStatus(if (session_committed) "Lua 部分提交；通信监听提交失败" else "通信监听提交失败，未执行宿主动作");
                return;
            }
            if (draft.original != draft.desired or draft.consumed != 0) session_committed = true;
        }
        if (pending_surface) |*draft| {
            var title: [64]u8 = undefined;
            var title_len: usize = 0;
            for (self.catalog.entries[0..self.catalog.count]) |*entry| {
                if (std.mem.eql(u8, &entry.digest, &draft.digest)) {
                    const value = entry.titleText();
                    @memcpy(title[0..value.len], value);
                    title_len = value.len;
                    break;
                }
            }
            const outcome = if (title_len == 0) runtime_surfaces.Outcome.failed else self.runtime_surfaces_bank.commit(draft, self.owner_epoch, self.host, self.commands_table, title[0..title_len], self, &onRuntimeCommand, &onRuntimePanel, &onRuntimeStatus, &runtimeSurfaceGate, &runtimeProviderGate);
            if (outcome == .failed or outcome == .partial or !runtimeSurfaceGate(self)) {
                if (!self.active or self.destroyed or !self.panelActive()) return;
                self.setStatus(if (session_committed or outcome == .partial) "Lua 资源部分提交，剩余宿主动作已停止" else "Lua 界面资源提交失败，剩余动作未执行");
                return;
            }
            if (outcome == .committed) session_committed = true;
        }
        if (p.island_clear) {
            self.island.clearLuaWidget();
            @memset(&self.lua_island_id, 0);
            self.lua_refresh_sec = 0;
            self.photo_active_slot = 0;
            session_committed = true;
        } else if (p.island_set or p.island_image_set or p.island_refresh_set) {
            if (p.island_set) {
                self.island.setLuaWidget(p.islandBadge(), p.islandDetail());
                self.island.setLuaStyle(p.island_progress, p.island_accent_set, p.island_accent);
            }
            if (p.island_image_set) {
                self.applyPhotoSlot(p.island_image_slot);
            }
            if (p.island_refresh_set) {
                self.lua_refresh_sec = p.island_refresh_sec;
                self.lua_last_run_ms = native.nowMs();
                if (self.lua_refresh_sec >= 10) self.timer.set(true) catch {};
            }
            @memset(&self.lua_island_id, 0);
            for (self.catalog.entries[0..self.catalog.count]) |*entry| {
                if (std.mem.eql(u8, &entry.digest, &self.runtime_work.definition_digest)) {
                    const eid = entry.idText();
                    @memcpy(self.lua_island_id[0..eid.len], eid);
                    break;
                }
            }
            session_committed = true;
        }
        var executed: usize = 0;
        var submitted = false;
        for (p.steps[0..p.len]) |step| {
            // Reentrant host callbacks may change the context after an earlier
            // operation. Refuse the remaining plan rather than retarget it.
            if (!runtimeSurfaceGate(self) or !self.runtimeStepAvailable(step) or !runtimeSurfaceGate(self)) break;
            const result: catalog_mod.Result = switch (step) {
                .copy_path => if (self.executeCopy(false)) .completed else .failed,
                .copy_name => if (self.executeCopy(true)) .completed else .failed,
                .select_next => if (self.selectNext()) .completed else .failed,
                .refresh => if (self.refreshTray()) .completed else .failed,
                .reveal => self.invokeRuntimeNavigation(false),
                .search => self.invokeRuntimeNavigation(true),
            };
            if (result != .completed and result != .submitted) break;
            if (result == .submitted) submitted = true;
            executed += 1;
        }
        if (!self.active or self.destroyed or !self.panelActive()) return;
        if (executed != p.len) {
            self.setStatus(if (executed == 0 and !session_committed) "Lua 动作未执行：上下文变化或调用失败" else "Lua 计划部分执行；剩余动作已停止，不回滚已完成操作");
            self.island.signal(3);
        } else if (submitted) {
            self.setStatus("Lua 计划已提交；后续宿主操作结果尚未确认");
            self.island.signal(5);
        } else if (silent and p.len == 0) {
            silent_ok = true;
        } else {
            self.setStatus(if (p.len == 0 and session_committed) "Lua 会话已提交" else if (p.len == 0) "Lua 已完成，没有请求动作" else "Lua 计划已完成");
            self.island.signal(2);
        }
    }

    fn invokeRuntimeNavigation(self: *Instance, search: bool) catalog_mod.Result {
        // Never select a fresh target after a host query or native close.
        // Copy the original ticket's payload before calling any host SDK.
        if (!runtimeSurfaceGate(self)) return .refused;
        const ids = self.runtime_ticket.selectedIds();
        if (ids.len != 1) return .refused;
        const item = self.tray_view.findById(ids[0]) orelse return .refused;
        const source = if (search) self.tray_view.nameOf(item.*) else self.tray_view.pathOf(item.*);
        var snapshot: [4096]u8 = undefined;
        if (source.len == 0 or source.len > snapshot.len) return .refused;
        @memcpy(snapshot[0..source.len], source);
        const value = snapshot[0..source.len];
        self.closeWheel();
        if (!runtimeSurfaceGate(self)) return .refused;
        if (search) {
            sdk_actions.searchGuarded(self.host, value, self, &runtimeSurfaceGate) catch return .failed;
        } else {
            sdk_actions.revealGuarded(self.host, value, self, &runtimeSurfaceGate) catch return .failed;
        }
        return .submitted;
    }

    fn invokeHostAction(self: *Instance, operation: catalog_mod.Operation, argument: catalog_mod.Argument) catalog_mod.Result {
        self.closeWheel();
        const result: catalog_mod.Result = blk: {
            switch (operation) {
                .context_copy, .collect => {
                    var path: sdk_actions.Path = .{};
                    sdk_actions.readContext(self.host, argument == .selection_path, &path) catch break :blk .refused;
                    if (operation == .context_copy) break :blk if (self.writeClipboard(path.value())) .completed else .failed;
                    if (!action_sdk.validateDrop(&.{abi.view(path.value())})) break :blk .refused;
                    const tray = self.host.sdk(.tray_v1) catch break :blk .refused;
                    tray_mod.collectCopy(tray, &.{abi.view(path.value())}) catch break :blk .failed;
                    break :blk .submitted;
                },
                .reveal, .search => {
                    const ids = self.selection.selectedIds();
                    if (ids.len != 1) break :blk .refused;
                    const item = self.tray_view.findById(ids[0]) orelse break :blk .refused;
                    // Host navigation can reenter the owner; copy before invoking.
                    var path: [4096]u8 = undefined;
                    const source = if (operation == .reveal) self.tray_view.pathOf(item.*) else self.tray_view.nameOf(item.*);
                    if (source.len == 0 or source.len > path.len) break :blk .refused;
                    @memcpy(path[0..source.len], source);
                    if (operation == .reveal) {
                        sdk_actions.reveal(self.host, path[0..source.len]) catch break :blk .failed;
                    } else {
                        sdk_actions.search(self.host, path[0..source.len]) catch break :blk .failed;
                    }
                    break :blk .submitted;
                },
                else => break :blk .refused,
            }
        };
        if (!self.active or self.destroyed) return result;
        self.setStatus(switch (result) {
            .completed => "已完成宿主上下文复制",
            .submitted => "宿主接受请求；不代表后续操作已完成",
            .refused => "宿主接口、当前上下文或权限不满足要求",
            .failed => "宿主操作失败",
        });
        self.island.signal(switch (result) {
            .completed => 2,
            .submitted => 5,
            .refused, .failed => 3,
        });
        self.refreshPanel();
        return result;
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
        self.openWheelFrom(editing, 0);
    }

    fn openWheelFrom(self: *Instance, editing: bool, invocation: u32) void {
        if (self.native_surface.window != null and invocation != 0) return;
        self.closeWheel();
        if (!self.active or self.destroyed or !self.panelActive()) return;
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
        const diameter = layout.outer_radius * 2.0 * scale;
        const dimension = @min(m.right - m.left, m.bottom - m.top);
        const size: i32 = @min(dimension, @as(i32, @intFromFloat(@ceil(diameter * (if (editing) @as(f32, 1.45) else 1.0)))));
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
        var center_buf: [32]u8 = undefined;
        const center_label = if (editing)
            "完成编辑"
        else if (self.selection.count == 1 and self.tray_view.items.len > 0) blk: {
            var pos: usize = 0;
            const first_id = self.selection.selectedIds()[0];
            for (self.tray_view.items, 0..) |item, idx| {
                if (item.item_id == first_id) {
                    pos = idx + 1;
                    break;
                }
            }
            break :blk if (pos > 0)
                std.fmt.bufPrint(&center_buf, "设置 {d}/{d}", .{ pos, self.tray_view.items.len }) catch "设置"
            else
                "设置";
        } else if (self.selection.scope == .whole_tray and self.tray_view.items.len > 1)
            std.fmt.bufPrint(&center_buf, "设置 · {d}项", .{self.tray_view.items.len}) catch "设置"
        else
            "设置";
        f.slots[dual.center_slot].set(center_label, true);
        self.native_surface.visual = self.visual;
        self.native_surface.edit_mode = @intFromBool(editing);
        self.native_surface.invocation = if (editing) 0 else invocation;
        self.native_surface.user = self;
        self.native_surface.callback = &onNativeWheel;
        self.scheduler.updateSettings(.{ .enabled = self.visual.motion != 0, .duration_scale = self.visual.durationScale(), .system_reduced_motion = !native.animationsEnabled() });
        self.scheduler.openWheel(native.nowMs(), self.owner_epoch, self.reducer.surface_generation);
        self.native_surface.gpu_peer = self.island.window;
        if (!self.native_surface.open(x, y)) {
            self.closeWheel();
            self.setStatus("无法打开原生轮盘，使用普通面板");
            self.refreshPanel();
        } else self.watchPanelLifetime();
    }

    fn slotLabel(self: *Instance, id: []const u8) []const u8 {
        const icons = self.visual.icons != 0;
        if (std.mem.eql(u8, id, action_copy_path)) return if (icons) "▣ 复制路径" else "复制路径";
        if (std.mem.eql(u8, id, action_copy_name)) return if (icons) "✎ 复制名称" else "复制名称";
        if (std.mem.eql(u8, id, action_select_next)) return if (icons) "↻ 切换项目" else "切换项目";
        if (std.mem.eql(u8, id, action_refresh)) return if (icons) "↺ 刷新托盘" else "刷新托盘";
        if (std.mem.eql(u8, id, action_reveal)) return if (icons) "⌖ 定位文件" else "定位文件";
        if (std.mem.eql(u8, id, action_search)) return if (icons) "⌕ 搜索同名" else "搜索同名";
        if (std.mem.eql(u8, id, action_collect)) return if (icons) "＋ 收进托盘" else "收进托盘";
        if (self.catalog.find(id)) |entry| {
            const icon = entry.iconText();
            if (icons and icon.len > 0 and icon.len <= 8) {
                return std.fmt.bufPrint(&self.slot_label_buf, "{s} {s}", .{ icon, entry.titleText() }) catch entry.titleText();
            }
            return entry.titleText();
        }
        return if (self.registry.find(id)) |desc| desc.label else if (catalog_mod.validId(id)) "动作未加载" else "空槽";
    }

    fn editWheelSlot(self: *Instance, slot: usize) void {
        self.edit_slot = slot;
        const next = self.nextBinding(self.wheel_config.idAt(slot));
        self.storeBinding(slot, next);
        self.markProfileEdited();
        self.native_surface.frame.slots[slot].set(self.slotLabel(self.wheel_config.idAt(slot)), true);
        native.repaint(&self.native_surface);
        self.setStatus("左键循环切换绑定，右键清空该槽，点中心「完成编辑」结束");
        self.refreshPanel();
    }

    fn clearWheelSlot(self: *Instance, slot: usize) void {
        self.edit_slot = slot;
        self.storeBinding(slot, "");
        self.markProfileEdited();
        self.native_surface.frame.slots[slot].set(self.slotLabel(""), true);
        native.repaint(&self.native_surface);
        self.setStatus("已清空该扇区（左键可重新绑定，点中心完成编辑）");
        self.refreshPanel();
    }

    fn removeSelectedTrayItem(self: *Instance) void {
        const tray = self.tray orelse {
            self.setStatus("宿主暂存托盘不可用");
            self.island.signal(3);
            self.refreshPanel();
            return;
        };
        const ids = self.selection.selectedIds();
        const target_id: u64 = if (ids.len == 1)
            ids[0]
        else if (self.tray_view.items.len == 1)
            self.tray_view.items[0].item_id
        else {
            self.setStatus("请先用 ◀ ▶ 或滚轮选中单个项目后再移除");
            self.island.signal(3);
            self.refreshPanel();
            return;
        };
        tray_mod.removeItem(tray, target_id) catch {
            self.setStatus("当前宿主不支持从灵动岛移除暂存项");
            self.island.signal(3);
            self.refreshPanel();
            return;
        };
        self.setStatus("已从暂存托盘移除选中项");
        self.island.signal(2);
        self.refreshPanel();
    }

    fn selectShelfSlot(self: *Instance, slot: u32) void {
        if (slot >= 4 or slot >= self.island.shelf_slot_count) return;
        const target_id = self.island.shelf_slot_ids[slot];
        if (target_id == 0) return;
        if (self.tray_view.findById(target_id) == null) return;
        self.explicit_item_id = target_id;
        self.syncSelectionFromTray();
        self.refreshPanel();
    }

    fn clearTray(self: *Instance) void {
        const tray = self.tray orelse {
            self.setStatus("宿主暂存托盘不可用");
            self.island.signal(3);
            self.refreshPanel();
            return;
        };
        if (self.tray_view.items.len == 0) return;
        tray_mod.clearAll(tray) catch {
            self.setStatus("当前宿主不支持清空暂存托盘");
            self.island.signal(3);
            self.refreshPanel();
            return;
        };
        self.setStatus("已清空暂存托盘");
        self.island.signal(2);
        self.refreshPanel();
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
            if (previous.trigger == 4) {
                self.visual.trigger = 0;
                self.visual.hotkey_key = 0x20;
                self.visual.hotkey_mods = 3;
            } else self.visual.trigger = (self.visual.trigger + 1) % 4;
            if (self.visual.trigger == 3 and self.visual.hotkey_key == 0x20) self.visual.hotkey_key = 'K';
            if ((previous.trigger == 3 or self.visual.trigger == 3) and !self.updateHostShortcut()) {
                self.visual = previous;
                self.setStatus("Pulse 快捷键更新失败或当前宿主不支持");
            }
        }
        if (std.mem.eql(u8, id, action_effect)) self.visual.effect = 1 - self.visual.effect;
        if (std.mem.eql(u8, id, action_confirm)) self.visual.confirm = (self.visual.confirm + 1) % 4;
        if (std.mem.eql(u8, id, action_dwell)) self.visual.dwell_ms = if (self.visual.dwell_ms >= 1000) 150 else @min(1000, self.visual.dwell_ms + 50);
        if (std.mem.eql(u8, id, action_gesture)) self.visual.gesture_dip = if (self.visual.gesture_dip >= 64) 12 else @min(64, self.visual.gesture_dip + 4);
        if (std.mem.eql(u8, id, action_icons)) self.visual.icons = 1 - self.visual.icons;
        self.markProfileEdited();
        self.refreshPanel();
    }

    fn setWheelCount(self: *Instance, ring: dual.Ring, count: u8) void {
        if (count < 2 or count > dual.max_slots) return;
        self.closeWheel();
        _ = self.wheel_config.setCount(ring, count);
        if (self.edit_slot % dual.max_slots >= self.wheel_config.count(if (self.edit_slot < dual.max_slots) .inner else .outer)) self.edit_slot = 0;
        self.markProfileEdited();
        self.refreshPanel();
    }

    fn changeWheelCount(self: *Instance, ring: dual.Ring) void {
        const current = self.wheel_config.count(ring);
        self.setWheelCount(ring, @intCast(if (current == dual.max_slots) 2 else current + 1));
    }

    fn nextEditSlot(self: *Instance) void {
        const ring: dual.Ring = if (self.edit_slot < dual.max_slots) .inner else .outer;
        const next = self.edit_slot % dual.max_slots + 1;
        self.edit_slot = if (next < self.wheel_config.count(ring)) self.edit_slot + 1 else if (ring == .inner) dual.max_slots else 0;
        self.refreshPanel();
    }

    fn cycleBinding(self: *Instance) void {
        self.closeWheel();
        const next = self.nextBinding(self.wheel_config.idAt(self.edit_slot));
        self.storeBinding(self.edit_slot, next);
        self.markProfileEdited();
        self.refreshPanel();
    }

    fn registerLocalActions(self: *Instance) !void {
        const single_item: shelf.action.SelectionMask = .{
            .allow_empty = false,
            .allow_single_file = true,
            .allow_single_folder = true,
            .allow_multiple = false,
        };
        try self.registry.register(.{
            .id = action_copy_path,
            .label = "复制路径",
            .slot = 0,
            .level = 0,
            .risk = .clipboard,
            .selection = single_item,
            .evaluate = &evalCopyPath,
        });
        try self.registry.register(.{
            .id = action_select_next,
            .label = "切换项目",
            .slot = 1,
            .level = 0,
            .risk = .read_only,
            .selection = .{ .allow_empty = true },
            .evaluate = &evalHasItems,
        });
        try self.registry.register(.{
            .id = action_refresh,
            .label = "刷新托盘",
            .slot = 2,
            .level = 0,
            .risk = .read_only,
            .selection = .{ .allow_empty = true },
            .evaluate = &evalTrayAvailable,
            .user = self,
        });
        try self.registry.register(.{
            .id = action_copy_name,
            .label = "复制名称",
            .slot = 3,
            .level = 0,
            .risk = .clipboard,
            .selection = single_item,
            .evaluate = &evalCopyPath,
        });
        try self.registry.register(.{
            .id = action_reveal,
            .label = "定位文件",
            .slot = 4,
            .level = 0,
            .risk = .read_only,
            .selection = single_item,
            .evaluate = &evalCopyPath,
        });
        try self.registry.register(.{
            .id = action_search,
            .label = "搜索同名",
            .slot = 5,
            .level = 0,
            .risk = .read_only,
            .selection = single_item,
            .evaluate = &evalCopyPath,
        });
        try self.registry.register(.{
            .id = action_collect,
            .label = "收进托盘",
            .slot = 6,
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
        if (std.mem.eql(u8, action_id, action_reveal)) {
            if (!sdk_actions.revealAvailable(self.host)) return shelf.action.Capability.deny(.provider_unavailable);
        } else if (std.mem.eql(u8, action_id, action_search)) {
            if (!sdk_actions.searchAvailable(self.host)) return shelf.action.Capability.deny(.provider_unavailable);
        } else if (std.mem.eql(u8, action_id, action_collect)) {
            const table = self.host.sdk(.tray_v1) catch return shelf.action.Capability.deny(.provider_unavailable);
            return if (table.collect != null and sdk_actions.contextAvailable(self.host, true)) shelf.action.Capability.allow() else shelf.action.Capability.deny(.provider_unavailable);
        }
        const base_id = if (catalog_mod.validId(action_id)) blk: {
            const e = self.catalog.find(action_id) orelse return shelf.action.Capability.deny(.provider_unavailable);
            if (self.fileBusy() or catalog_job.dirty(self.catalog_watch) or !self.catalog_prefs.enabled(e.digest)) return shelf.action.Capability.deny(.policy_denied);
            switch (e.operation) {
                .context_copy => return if (sdk_actions.contextAvailable(self.host, e.argument == .selection_path)) shelf.action.Capability.allow() else shelf.action.Capability.deny(.provider_unavailable),
                .collect => {
                    const table = self.host.sdk(.tray_v1) catch return shelf.action.Capability.deny(.provider_unavailable);
                    return if (table.collect != null and sdk_actions.contextAvailable(self.host, true)) shelf.action.Capability.allow() else shelf.action.Capability.deny(.provider_unavailable);
                },
                .reveal => if (!sdk_actions.revealAvailable(self.host)) return shelf.action.Capability.deny(.provider_unavailable),
                .search => if (!sdk_actions.searchAvailable(self.host)) return shelf.action.Capability.deny(.provider_unavailable),
                .lua_runtime => return if (self.active and self.panelActive() and self.tray_snapshot_ready and !self.tray_error and !self.tray_view.isOverflowed()) shelf.action.Capability.allow() else shelf.action.Capability.deny(.provider_unavailable),
                else => {},
            }
            break :blk e.baseId();
        } else action_id;
        const desc = self.registry.find(base_id) orelse return shelf.action.Capability.deny(.provider_unavailable);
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
        const next_view = shelf.model.TrayView.fromRaw(self.alloc, self.owner_epoch, snapshot) catch |err| {
            self.closeWheel();
            if (!self.active or self.destroyed) return;
            self.runtime_bank.clear();
            if (self.running_lua) self.runtime_work.cancelled.store(true, .release);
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
        const changed = self.tray_snapshot_ready and next_view.revision != self.tray_view.revision;
        if (changed) {
            self.closeWheel();
            if (!self.active or self.destroyed) {
                var drop_view = next_view;
                drop_view.deinit();
                return;
            }
        }
        self.tray_view.deinit();
        self.tray_view = next_view;
        self.tray_error = false;
        self.tray_snapshot_ready = true;
        if (changed and self.panelActive() and self.catalog.ready and !catalog_job.dirty(self.catalog_watch)) {
            if (self.tray_view.isOverflowed()) {
                self.runtime_bank.clear();
            } else {
                self.runtime_bank.publish(self.tray_view.revision, @intCast(self.tray_view.items.len));
            }
        }
        if (changed and self.running_lua) self.runtime_work.cancelled.store(true, .release);
        _ = self.reducer.applyControl(.{ .tray_revision_changed = self.tray_view.revision }, &self.tray_view, &self.selection, &self.registry, true);
        self.syncSelectionFromTray();
        self.refreshPanel();
    }

    fn readCatalogQuery(self: *Instance, out: *[129]u8) ?usize {
        if (comptime native_manager) return self.settings_window.query(out);
        const panel = self.panel orelse return null;
        const get = panel.table.get_state orelse return null;
        var needed: u32 = 0;
        if (get(panel.table.context, panel.id, abi.view("shelf.catalog.query"), out, out.len, &needed) != abi.ok) return null;
        return needed;
    }

    fn panelActive(self: *const Instance) bool {
        if (comptime native_manager) return self.session_open;
        return self.panel != null;
    }

    fn updateSettingsWindow(self: *Instance) void {
        if (self.settings_window.window == null) return;
        for (settings_nodes, 0..) |index, row| {
            const node = &self.panel_frame.nodes[index];
            const text = abi.slice(node.text.value) orelse "";
            if (self.destroyed or self.settings_window.window == null) return;
            self.settings_window.label(@intCast(row), text, node.enabled.present == 0 or node.enabled.value != 0);
        }
        for (manager_nodes, settings_mod.manager_first..) |maybe_index, row| {
            const index = maybe_index orelse continue;
            const node = &self.panel_frame.nodes[index];
            if (self.destroyed or self.settings_window.window == null) return;
            self.settings_window.label(@intCast(row), abi.slice(node.text.value) orelse "", node.enabled.present == 0 or node.enabled.value != 0);
        }
        // Extra widget & quick-action controls (80..93, 96..97)
        self.settings_window.label(80, if (self.visual.widget_clock != 0) "本地时钟：开启" else "本地时钟：关闭", true);
        self.settings_window.label(81, if (self.visual.widget_media != 0) "媒体与音量控制：开启" else "媒体与音量控制：关闭", true);
        self.settings_window.label(82, if (self.visual.widget_weather != 0) "天气显示（联网）：开启" else "天气显示（联网）：关闭", true);
        self.settings_window.label(83, if (self.weatherBusy()) "天气刷新中..." else "立即刷新天气", self.visual.widget_weather != 0 and !self.weatherBusy());
        self.settings_window.label(84, if (self.visual.hide_fullscreen != 0) "全屏自动隐藏：开启" else "全屏自动隐藏：关闭", true);
        self.settings_window.label(85, if (self.visual.auto_save != 0) "自动保存：开启" else if (self.profile_dirty) "自动保存：关闭（未保存）" else "自动保存：关闭", true);
        self.settings_window.label(86, "复制选中名称 / Copy name", self.evaluateAction(action_copy_name).enabled);
        self.settings_window.label(87, "在宿主中定位 / Reveal", self.evaluateAction(action_reveal).enabled);
        self.settings_window.label(88, "收进暂存托盘 / Collect", self.evaluateAction(action_collect).enabled);
        self.settings_window.label(89, if (self.visual.hover_expand != 0) "悬停自动展开：开启" else "悬停自动展开：关闭", true);
        self.settings_window.label(90, if (self.visual.widget_timer != 0) "专注计时器（25分钟）：开启" else "专注计时器（25分钟）：关闭", true);
        self.settings_window.label(91, if (self.visual.auto_hide != 0) "顶边防遮挡隐藏：开启" else "顶边防遮挡隐藏：关闭", true);
        {
            var pbuf: [64]u8 = undefined;
            const plbl = std.fmt.bufPrint(&pbuf, "选择相框照片（已载入 {d}/4）", .{self.photo_count}) catch "选择相框照片";
            self.settings_window.label(92, if (self.photoBusy()) "相框加载中..." else plbl, !self.photoBusy() and self.picker_request == 0);
            self.settings_window.label(93, "清空相框照片", self.photo_count > 0 or self.photoBusy());
        }
        // Tab 4 concise unclipped toolbar & action buttons
        self.settings_window.label(96, "导入 .lua", (self.consent_session or builtin.is_test) and !self.fileBusy() and self.picker_request == 0);
        self.settings_window.label(97, "打开目录", true);
        self.settings_window.label(62, "切换目录", (self.consent_session or builtin.is_test) and !self.fileBusy() and self.picker_request == 0);
        self.settings_window.label(63, "刷新列表", (self.consent_session or builtin.is_test) and !self.fileBusy() and self.catalog_prefs.directory_len != 0);
        self.settings_window.label(74, "清空授权", !self.fileBusy());
        {
            var cbuf: [256]u8 = undefined;
            const info = std.fmt.bufPrint(&cbuf, "脚本目录：{s} · {d} 个定义 · {s}（支持拖入 .lua 文件）", .{
                if (self.catalog_prefs.directory_len == 0) "未初始化" else "已就绪",
                self.catalog.count,
                if (self.catalogBusy()) "扫描中" else if (self.catalog.ready) "已加载" else "待扫描",
            }) catch "脚本目录";
            self.settings_window.label(61, info, true);
        }
        {
            const sel = self.selectedAction();
            const armed = sel != null and self.catalog_prefs.index(sel.?.digest) == null and self.pending_risk_armed and std.mem.eql(u8, &self.pending_risk_digest, &sel.?.digest);
            self.settings_window.label(69, if (sel != null and self.catalog_prefs.index(sel.?.digest) != null) "撤销授权" else if (armed) "⚠ 确认高风险" else "批准权限", sel != null and !self.fileBusy());
            self.settings_window.label(70, if (sel != null and self.catalog_prefs.enabled(sel.?.digest)) "禁用动作" else "启用动作", sel != null and self.catalog_prefs.index(sel.?.digest) != null and !self.fileBusy());
            self.settings_window.label(71, "绑到槽位", sel != null and !self.fileBusy());
            self.settings_window.label(72, "立即运行", sel != null and self.evaluateAction(sel.?.idText()).enabled and !self.fileBusy());
            self.settings_window.label(73, "复制源码", sel != null);
            self.settings_window.label(66, "下一条", self.catalog.ready and self.catalog.count > 0);
        }
        // Concise Profile row labels
        self.settings_window.label(19, "保存配置", !self.fileBusy());
        self.settings_window.label(20, "恢复配置", !self.fileBusy());
        self.settings_window.label(58, "剪贴板计划", !self.fileBusy());
        self.settings_window.label(21, "导出剪贴板", !self.fileBusy());
        self.settings_window.label(22, "导入剪贴板", !self.fileBusy());
        self.settings_window.label(23, "从文件导入", !self.fileBusy() and self.picker_request == 0);
        self.settings_window.label(24, "导出到文件", !self.fileBusy() and self.picker_request == 0);
        self.settings_window.label(25, "取消任务", self.fileBusy());
        if (self.island.window != null) {
            const backend = switch (self.island.gpu_backend) {
                4 => "DWM HostBackdrop（零延迟液态玻璃）",
                5 => "D3D11 光学折射 + HostBackdrop",
                2 => "Vulkan 计算 + DirectComposition",
                1 => "D3D11 + DirectComposition",
                3 => "DWM 系统材质",
                else => "Direct2D / CPU 软件渲染",
            };
            const base_text = if (manager_nodes[1]) |idx| abi.slice(self.panel_frame.nodes[idx].text.value) orelse "" else "";
            var bbuf: [256]u8 = undefined;
            const combined = std.fmt.bufPrint(&bbuf, "{s} · 渲染：{s}", .{ base_text, backend }) catch base_text;
            self.settings_window.label(52, combined, true);
        }
        // Clarify full quit button on Overview tab
        self.settings_window.label(59, "退出灵动架（关闭岛与热键）", true);

        const status = abi.slice(self.panel_frame.nodes[3].text.value) orelse "";
        self.settings_window.label(settings_mod.status_index, status, true);
        self.settings_window.hotkey_registered = self.island.hotkey_registered;
        self.settings_window.appearance(&self.visual, self.island.liquid_allowed, self.wheel_config.inner_count, self.wheel_config.outer_count);
        self.updateBindingChoices();
        self.updateActionList();
    }

    fn fnvMix(hash: *u64, bytes: []const u8) void {
        var h = hash.*;
        for (bytes) |b| {
            h ^= b;
            h *%= 0x100000001b3;
        }
        hash.* = h;
    }

    fn updateActionList(self: *Instance) void {
        if (comptime !native_manager) return;
        if (self.settings_window.window == null) {
            self.settings_actions_hash = 0;
            return;
        }
        const ready = self.catalog.ready and !catalog_job.dirty(self.catalog_watch);
        const query = self.catalog_query[0..self.catalog_query_len];
        var hash: u64 = 0xcbf29ce484222325;
        fnvMix(&hash, std.mem.asBytes(&@intFromPtr(self.settings_window.window)));
        fnvMix(&hash, &[_]u8{if (ready) 1 else 0});
        if (ready) {
            for (self.catalog.entries[0..self.catalog.count], 0..) |*entry, idx| {
                if (!entry.matches(query)) continue;
                const state_byte: u8 = if (self.catalog_prefs.enabled(entry.digest))
                    2
                else if (self.catalog_prefs.index(entry.digest) != null)
                    1
                else
                    0;
                const is_sel: u8 = if (self.catalog_selected) |d| if (std.mem.eql(u8, &d, &entry.digest)) 1 else 0 else 0;
                const idx_u32: u32 = @intCast(idx);
                fnvMix(&hash, std.mem.asBytes(&idx_u32));
                fnvMix(&hash, &[_]u8{ state_byte, is_sel });
                fnvMix(&hash, entry.titleText());
                fnvMix(&hash, entry.idText());
            }
        }
        if (hash == 0) hash = 1;
        if (hash == self.settings_actions_hash) return;
        self.settings_actions_hash = hash;

        self.settings_window.resetActions();
        if (!ready) return;
        for (self.catalog.entries[0..self.catalog.count], 0..) |*entry, idx| {
            if (!entry.matches(query)) continue;
            const state_tag: []const u8 = if (self.catalog_prefs.enabled(entry.digest))
                "[已启用]"
            else if (self.catalog_prefs.index(entry.digest) != null)
                "[已禁用]"
            else
                "[待批准]";
            var lbuf: [160]u8 = undefined;
            const row_text = std.fmt.bufPrint(&lbuf, "{s} {s} ({s})", .{ state_tag, entry.titleText(), entry.idText() }) catch entry.titleText();
            const is_sel = if (self.catalog_selected) |d| std.mem.eql(u8, &d, &entry.digest) else false;
            self.settings_window.addAction(@intCast(idx), row_text, is_sel);
        }
    }

    fn updateBindingChoices(self: *Instance) void {
        if (comptime !native_manager) return;
        if (self.settings_window.window == null) {
            self.settings_bindings_hash = 0;
            return;
        }
        const bound = self.wheel_config.idAt(self.edit_slot);
        const ready = self.catalog.ready and !catalog_job.dirty(self.catalog_watch);
        var hash: u64 = 0xcbf29ce484222325;
        fnvMix(&hash, std.mem.asBytes(&@intFromPtr(self.settings_window.window)));
        fnvMix(&hash, std.mem.asBytes(&self.edit_slot));
        fnvMix(&hash, bound);
        fnvMix(&hash, &[_]u8{if (ready) 1 else 0});
        if (ready) {
            for (self.catalog.entries[0..self.catalog.count]) |*entry| {
                fnvMix(&hash, entry.idText());
                fnvMix(&hash, entry.titleText());
            }
        }
        if (hash == 0) hash = 1;
        if (hash == self.settings_bindings_hash) return;
        self.settings_bindings_hash = hash;

        self.settings_window.resetBindings();
        const labels = [_][]const u8{
            "清空槽位",
            "复制路径",
            "切换选中项",
            "刷新托盘",
            "复制文件名",
            "在宿主中定位",
            "在宿主中搜索",
            "收进暂存托盘",
        };
        for (profile.ids, labels, 0..) |id, label, index| {
            self.settings_window.addBinding(@intCast(index), label, std.mem.eql(u8, id, bound));
        }
        if (ready) {
            for (self.catalog.entries[0..self.catalog.count], profile.ids.len..) |*entry, index| {
                self.settings_window.addBinding(@intCast(index), entry.titleText(), std.mem.eql(u8, entry.idText(), bound));
            }
        }
    }

    fn applyBindingChoice(self: *Instance, choice: usize) void {
        const id = if (choice < profile.ids.len)
            profile.ids[choice]
        else blk: {
            const index = choice - profile.ids.len;
            if (!self.catalog.ready or catalog_job.dirty(self.catalog_watch) or index >= self.catalog.count) return;
            break :blk self.catalog.entries[index].idText();
        };
        self.storeBinding(self.edit_slot, id);
        self.markProfileEdited();
        self.setStatus(if (self.profile_dirty) "已修改轮盘槽位，记得保存配置" else "已修改并自动保存轮盘槽位");
        self.refreshPanel();
    }

    fn ensureProfileLoaded(self: *Instance) void {
        if (self.profile_loaded) return;
        self.profile_loaded = true;
        if (native.loadProfile(&self.profile_buf, false)) |len| {
            if (profile.decodeFull(self.profile_buf[0..len])) |cfg| {
                self.adoptWheel(&cfg.wheel);
                self.visual = cfg.visual;
                if (self.visual.trigger == 3 and !self.updateHostShortcut()) self.visual.trigger = 1;
            } else |_| {
                self.setStatus("已保存配置无效，保留默认值");
            }
        }
    }

    fn ensureSessionActive(self: *Instance) void {
        self.ensureProfileLoaded();
        if (comptime native_manager) {
            if (!self.session_open) {
                self.session_open = true;
                _ = self.reducer.applyControl(.toggle_compact, &self.tray_view, &self.selection, &self.registry, true);
                self.syncSelectionFromTray();
                self.consent_close_pending = false;
                self.consent_attempted = false;
                self.ensureConsent();
                if (self.consent_session and self.catalog_prefs.directory_len != 0 and !self.catalog.ready) {
                    self.catalog_reload_pending = true;
                    if (!self.fileBusy()) self.startCatalog();
                }
            }
        }
    }

    fn openSettingsPage(self: *Instance) void {
        if (self.settings_page_id != 0) return;
        const pages = (self.host.queryOptional(raw.PulseSettingsPagesV1, raw.PULSE_SETTINGS_PAGES_INTERFACE_NAME, raw.PULSE_SETTINGS_PAGES_VERSION_1) catch null) orelse return;
        const create = pages.create orelse return;
        const query = pages.query orelse return;
        if (pages.remove == null) return;
        self.settings_page_version += 1;
        self.settings_page_frame.build(self, self.settings_page_version);
        var page_id: u64 = 0;
        if (create(pages.context, abi.view(page_title), &self.settings_page_frame.tree, &page_id) != abi.ok or page_id == 0) return;
        var table = std.mem.zeroes(ui_model.TableV1);
        if (query(pages.context, page_id, abi.view(ui_model.interface_name), ui_model.version_1, &table, @sizeOf(ui_model.TableV1)) != abi.ok or
            table.size < @sizeOf(ui_model.TableV1) or table.version < ui_model.version_1 or
            table.update == null or table.subscribe_command == null)
        {
            _ = pages.remove.?(pages.context, page_id);
            return;
        }
        var panel: ui_model.Panel = .{ .table = table, .id = page_id };
        var subs: [page_commands.len]u64 = @splat(0);
        for (page_commands, 0..) |cmd, i| {
            subs[i] = panel.subscribeCommand(abi.slice(cmd).?, &onSettingsPageCommand, self) catch {
                for (&subs) |*s| {
                    if (s.* != 0) {
                        panel.unsubscribe(s.*) catch {};
                        s.* = 0;
                    }
                }
                _ = pages.remove.?(pages.context, page_id);
                return;
            };
        }
        self.settings_pages = pages;
        self.settings_page_id = page_id;
        self.settings_page_panel = panel;
        self.settings_page_subs = subs;
    }

    fn refreshSettingsPage(self: *Instance) void {
        if (!self.active or self.destroyed or self.settings_page_id == 0) return;
        var panel = self.settings_page_panel orelse return;
        self.settings_page_version += 1;
        self.settings_page_frame.build(self, self.settings_page_version);
        panel.update(&self.settings_page_frame.tree) catch |err| {
            diag.status("smart-shelf-settings-page-update", @intFromError(err));
        };
    }

    fn closeSettingsPage(self: *Instance) void {
        if (self.settings_page_panel) |*panel| {
            for (&self.settings_page_subs) |*sub| {
                if (sub.* == 0) continue;
                panel.unsubscribe(sub.*) catch {};
                sub.* = 0;
            }
        }
        if (self.settings_pages) |pages| {
            if (self.settings_page_id != 0) {
                if (pages.remove) |remove_fn| {
                    _ = remove_fn(pages.context, self.settings_page_id);
                }
            }
        }
        self.settings_page_id = 0;
        self.settings_page_panel = null;
        self.settings_pages = null;
        self.settings_page_subs = @splat(0);
    }

    fn openSettingsWindow(self: *Instance) void {
        if (!self.active or self.destroyed or !self.panelActive()) return;
        self.settings_window.user = self;
        self.settings_window.callback = &onSettingsCommand;
        if (!self.settings_window.open()) {
            self.setStatus("独立设置窗口不可用");
        } else {
            self.settings_window.setQuery(self.catalog_query[0..self.catalog_query_len]);
            self.watchPanelLifetime();
        }
        self.refreshPanel();
    }

    fn closeSettingsOnly(self: *Instance) void {
        if (!self.settings_window.close()) diag.event("smart-shelf-settings-close-retained");
        self.settings_bindings_hash = 0;
        self.settings_actions_hash = 0;
        self.setStatus("设置窗口已关闭，灵动岛继续在后台运行");
        self.refreshSettingsPage();
    }

    fn watchesPanelLifetime(self: *const Instance) bool {
        return self.mount != null and (self.island.window != null or
            self.native_surface.window != null or self.settings_window.window != null);
    }

    fn watchPanelLifetime(self: *Instance) void {
        if (self.watchesPanelLifetime()) {
            self.timer.set(true) catch |err| diag.status("smart-shelf-panel-watch", @intFromError(err));
        }
    }

    fn retireClosedHostPanel(self: *Instance) host_mod.Error!void {
        const panel = self.panel orelse return;
        const mount = self.mount orelse return;
        // Update can also return STATE for a rejected tree. Only MountGet's
        // STATE confirms that the host has removed the panel and its callbacks.
        _ = mount.get(panel.id) catch |err| {
            if (err == error.State) {
                diag.event("smart-shelf-host-panel-closed");
                try self.closePanel();
            }
        };
    }

    fn refreshPanel(self: *Instance) void {
        if (!self.active or self.destroyed or self.panel_refreshing) return;
        self.panel_refreshing = true;
        defer self.panel_refreshing = false;
        self.retireClosedHostPanel() catch |err| diag.status("smart-shelf-host-panel-close", @intFromError(err));
        self.updateIsland();
        if (!self.active or self.destroyed) return;
        self.refreshSettingsPage();
        if (!self.active or self.destroyed) return;
        if (!self.panelActive()) return;
        self.panel_frame.build(self);
        self.updateSettingsWindow();
        if (!self.active or self.destroyed) return;
        const panel = &(self.panel orelse return);
        panel.update(&self.panel_frame.tree) catch |err| {
            diag.status("smart-shelf-panel-update", @intFromError(err));
        };
    }

    fn executeCopyPath(self: *Instance) void {
        _ = self.executeCopy(false);
    }

    fn executeCopy(self: *Instance, name_only: bool) bool {
        const eff = self.reducer.applyControl(.{ .explicit_action = .{ .action_id = action_copy_path, .now_ms = 0 } }, &self.tray_view, &self.selection, &self.registry, true);
        if (eff.kind != .dispatch_action) {
            self.setStatus(disabledReasonText(eff.refusal_reason));
            self.refreshPanel();
            return false;
        }
        const inv_id = eff.dispatch_invocation_id;
        const ids = self.selection.selectedIds();
        if (ids.len != 1) {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .failed, 0, "Select a single item to copy its path / 请先选中单个项目再复制路径"));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus("Select a single item to copy its path / 请先选中单个项目再复制路径");
            self.refreshPanel();
            return false;
        }
        const item = self.tray_view.findById(ids[0]) orelse {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .failed, 0, "Selected item is no longer present / 选中项已不存在"));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus("Selected item is no longer present / 选中项已不存在");
            self.refreshPanel();
            return false;
        };
        const path = if (name_only) self.tray_view.nameOf(item.*) else self.tray_view.pathOf(item.*);
        // A host-backed clipboard callback may reenter and replace tray storage.
        var copy: [4096]u8 = undefined;
        const ok = blk: {
            if (path.len == 0 or path.len > copy.len) break :blk false;
            @memcpy(copy[0..path.len], path);
            break :blk self.writeClipboard(copy[0..path.len]);
        };
        self.island.signal(if (ok) 2 else 3);
        if (ok) {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .completed, 1, ""));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus(if (name_only) "已复制选中项显示名称" else "Copied selected path to clipboard / 已复制选中路径到剪贴板");
        } else {
            _ = self.reducer.applyTerminal(shelf.action.ActionResult.withReason(inv_id, self.reducer.activity.generation, .failed, 0, "Clipboard unavailable / 剪贴板暂不可用"));
            _ = self.reducer.applyControl(.mark_terminal_published, &self.tray_view, &self.selection, &self.registry, true);
            self.setStatus("Clipboard unavailable / 剪贴板暂不可用");
        }
        self.refreshPanel();
        return ok;
    }

    fn executeSelectNext(self: *Instance) void {
        _ = self.selectNext();
    }

    fn selectNext(self: *Instance) bool {
        self.closeWheel();
        if (self.runtime_committing and !runtimeSurfaceGate(self)) return false;
        if (self.tray_view.items.len == 0) {
            self.setStatus("Tray has no usable items / 暂存托盘暂无可用项目");
            self.refreshPanel();
            return false;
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
        return true;
    }

    fn selectPrev(self: *Instance) bool {
        self.closeWheel();
        if (self.runtime_committing and !runtimeSurfaceGate(self)) return false;
        if (self.tray_view.items.len == 0) {
            self.setStatus("Tray has no usable items / 暂存托盘暂无可用项目");
            self.refreshPanel();
            return false;
        }
        if (self.explicit_item_id) |id| {
            var idx: ?usize = null;
            for (self.tray_view.items, 0..) |item, i| {
                if (item.item_id == id) {
                    idx = i;
                    break;
                }
            }
            if (idx) |i| {
                self.explicit_item_id = if (i > 0)
                    self.tray_view.items[i - 1].item_id
                else if (!self.tray_view.isOverflowed() and self.tray_view.items.len > 1)
                    null
                else
                    self.tray_view.items[self.tray_view.items.len - 1].item_id;
            } else {
                self.explicit_item_id = self.tray_view.items[self.tray_view.items.len - 1].item_id;
            }
        } else {
            self.explicit_item_id = self.tray_view.items[self.tray_view.items.len - 1].item_id;
        }
        self.syncSelectionFromTray();
        self.island.signal(2);
        self.setStatus("Selection updated / 已切换至上一项");
        self.refreshPanel();
        return true;
    }

    fn executeRefresh(self: *Instance) void {
        _ = self.refreshTray();
    }

    fn refreshTray(self: *Instance) bool {
        self.closeWheel();
        if (self.runtime_committing and !runtimeSurfaceGate(self)) return false;
        const tray = self.tray orelse {
            self.setStatus("StagingTray unavailable on this host / 当前宿主不支持暂存托盘接口");
            self.refreshPanel();
            return false;
        };
        const snap_fn = tray.snapshot orelse {
            self.setStatus("StagingTray snapshot callback missing / 暂存托盘快照接口不可用");
            self.refreshPanel();
            return false;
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
        return status == abi.ok and !self.tray_error and self.tray_snapshot_ready;
    }

    fn writeClipboard(self: *Instance, path: []const u8) bool {
        if (self.clipboard_writer) |writer| return writer(self.clipboard_ctx, path);
        return writeWin32Clipboard(path);
    }

    fn openPanel(self: *Instance) host_mod.Error!void {
        if (!self.active or self.destroyed) return error.State;
        try self.retireClosedHostPanel();
        if (!self.active or self.destroyed) return error.State;
        if (self.panelActive()) {
            if (comptime native_manager) {
                self.settings_window.user = self;
                self.settings_window.callback = &onSettingsCommand;
                if (!self.settings_window.open()) return error.State;
                self.settings_window.setQuery(self.catalog_query[0..self.catalog_query_len]);
            }
            if (!self.consent_session and !self.consentBusy()) {
                self.consent_attempted = false;
                self.ensureConsent();
            }
            self.refreshPanel();
            return;
        }
        self.finishProfileFile();
        self.finishCatalogSilent();
        self.finishWeatherFetch();
        self.finishMediaTask();
        self.finishThumbLoad();
        if (!self.active or self.destroyed) return error.State;
        self.ensureProfileLoaded();
        if (!self.active or self.destroyed) return error.State;
        if (comptime native_manager) {
            self.settings_window.user = self;
            self.settings_window.callback = &onSettingsCommand;
            if (!self.settings_window.open()) return error.Unavailable;
            self.session_open = true;
            self.settings_window.setQuery(self.catalog_query[0..self.catalog_query_len]);
        } else {
            self.panel_frame.build(self);
            var panel = try ui_model.Panel.open(self.host, panel_title, &self.panel_frame.tree);
            var subs: [panel_commands.len]u64 = @splat(0);
            var transferred = false;
            errdefer if (!transferred and !self.destroyed) {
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
            };
            for (panel_commands, 0..) |cmd, i| {
                if (!self.active or self.destroyed) return error.State;
                subs[i] = try panel.subscribeCommand(abi.slice(cmd).?, &onPanelCommand, self);
            }
            if (!self.active or self.destroyed) return error.State;

            self.panel = panel;
            self.panel_subs = subs;
            transferred = true;
            self.mount = ui_mount.Mount.init(self.host) catch null;
            if (!self.active or self.destroyed) return error.State;
        }
        _ = self.reducer.applyControl(.toggle_compact, &self.tray_view, &self.selection, &self.registry, true);
        self.syncSelectionFromTray();
        self.refreshPanel();
        if (!self.active or self.destroyed) return error.State;
        self.consent_close_pending = false;
        self.consent_attempted = false;
        self.ensureConsent();
        if (self.consent_session and self.catalog_prefs.directory_len != 0) {
            self.catalog_reload_pending = true;
            if (!self.fileBusy()) self.startCatalog() else self.timer.set(true) catch |err| diag.status("smart-shelf-catalog-reopen", @intFromError(err));
        }
    }

    fn closePanel(self: *Instance) host_mod.Error!void {
        self.manager_close_pending = false;
        self.session_open = false;
        self.lua_silent_refresh = false;
        self.settings_bindings_hash = 0;
        self.settings_actions_hash = 0;
        if (!self.settings_window.close()) diag.event("smart-shelf-settings-close-retained");
        self.closeWheel();
        if (self.destroyed) return error.State;
        self.cancelPicker();
        if (self.destroyed) return error.State;
        self.profile_apply = false;
        self.catalog_apply = false;
        self.runtime_bank.clear();
        self.runtime_draft = null;
        self.runtime_persistent = null;
        self.runtime_store_ready = false;
        self.runtime_surface_draft = null;
        self.catalog.ready = false;
        self.retireRuntimeSurfaces(null);
        if (self.destroyed) return error.State;
        self.catalog.count = 0;
        self.catalog_selected = null;
        self.catalog_reload_pending = false;
        catalog_job.close(&self.catalog_watch);
        self.cancelProfileFile();
        self.cancelWeatherFetch();
        self.cancelMediaTask();
        self.cancelThumbLoad();
        self.cancelPhotoLoad();
        self.lua_refresh_sec = 0;
        if (self.destroyed) return error.State;
        if (!self.island.close()) diag.event("smart-shelf-island-close-retained");
        if (self.destroyed) return error.State;
        var first_err: ?host_mod.Error = null;
        if (self.panel) |*panel| {
            for (&self.panel_subs) |*sub| {
                if (self.destroyed) return error.State;
                if (sub.* == 0) continue;
                panel.unsubscribe(sub.*) catch |err| {
                    if (first_err == null) first_err = err;
                    continue;
                };
                sub.* = 0;
            }
            if (self.destroyed) return error.State;
            if (panel.close()) |_| {
                self.panel = null;
                self.panel_subs = @splat(0);
                self.mount = null;
            } else |err| {
                if (first_err == null) first_err = err;
            }
        }
        if (self.destroyed) return error.State;
        _ = self.reducer.applyControl(.hide_surface, &self.tray_view, &self.selection, &self.registry, true);
        self.refreshSettingsPage();
        if (first_err) |err| return err;
        if (self.active and !self.stopping and !self.destroying) {
            self.consent_close_pending = true;
            self.advanceConsentClose();
        }
    }

    fn canFreeDestroyed(self: *const Instance) bool {
        return self.destroyed and self.callback_depth == 0 and !self.consentBusy() and !self.catalogBusy() and !self.weatherBusy() and !self.mediaBusy() and !self.thumbBusy() and !self.photoBusy() and !self.runtime_committing and !self.timer_retained_at_destroy and
            !self.timer.delivering and !self.runtime_surfaces_bank.retained() and !self.panelActive() and self.native_surface.window == null and
            self.island.window == null and self.settings_window.window == null and self.island.dragging == 0 and self.picker_request == 0 and self.tray_sub == 0 and self.open_command_id == 0 and self.settings_page_id == 0;
    }

    fn freeDestroyed(self: *Instance) void {
        self.tray_view.deinit();
        self.finishConsentSession();
        self.catalog_owner.release();
        const alloc = self.alloc;
        if (self.photo_work) |w| alloc.destroy(w);
        if (self.photo_bufs) |b| alloc.destroy(b);
        alloc.destroy(self);
    }

    fn leaveCallback(self: *Instance, host_owned: bool) void {
        self.callback_depth -= 1;
        // A host-owned callback can release after its final return boundary.
        // Native Win32 callers can still access their embedded state after
        // returning from this callback; never free from their stack.
        if (host_owned and self.canFreeDestroyed()) self.freeDestroyed();
    }

    fn consentBusy(self: *const Instance) bool {
        return self.consent_starting or (if (self.consent_task) |task| task.occupied() else false);
    }

    fn startConsentTask(self: *Instance, mode: catalog_job.ConsentJob.Mode) bool {
        if (!self.active or self.destroyed or self.stopping or self.consentBusy()) return false;
        self.consent_starting = true;
        defer self.consent_starting = false;
        const table = async_host.taskTable(self.host) catch return false;
        if (!self.active or self.destroyed or self.stopping) return false;
        self.consent_task = async_host.Task.init(table) catch return false;
        self.consent_job = .{ .mode = mode };
        var desc = std.mem.zeroes(raw.PulseTaskDescriptor);
        desc.size = async_host.descriptor_v1_size;
        desc.title = abi.view("Smart Shelf consent durability");
        desc.type = abi.view("smart-shelf.consent");
        desc.work = &catalog_job.ConsentJob.work;
        desc.user = &self.consent_job;
        self.timer.set(true) catch return false;
        self.consent_task.?.start(&desc) catch return false;
        return self.active and !self.destroyed and !self.stopping;
    }

    fn loadConsent(self: *Instance) void {
        if (self.consent_loaded) return;
        self.consent_loaded = true;
        if (catalog_job.prefsIo(&self.profile_buf, false)) |len| {
            self.catalog_prefs.decode(self.profile_buf[0..len]) catch {
                self.catalog_prefs = .{};
                self.consent_write_failed = true;
            };
            if (self.catalog_prefs.directory_len != 0 and !action_sdk.validateDrop(&.{abi.view(self.catalog_prefs.path())})) {
                self.catalog_prefs.directory_len = 0;
                self.catalog_prefs.count = 0;
            }
        }
        if (self.consent_recovery) {
            self.catalog_prefs.count = 0;
            self.setStatus("上次授权会话异常结束；请重新审核动作权限");
            if (!runtime_persist.prune(&.{})) self.consent_write_failed = true;
            _ = self.saveCatalogPrefs();
            self.consent_recovery = false;
        }
        // Automatically bind the managed private scripts directory if none is configured yet.
        if (self.catalog_prefs.directory_len == 0) {
            _ = self.ensureScriptsDir();
        }
        if (self.catalog_prefs.directory_len != 0) self.catalog_reload_pending = true;
    }

    fn ensureConsent(self: *Instance) void {
        if (!self.active or self.destroyed or !self.panelActive() or self.consentBusy()) return;
        if (self.consent_session) {
            self.loadConsent();
            return;
        }
        if (self.consent_attempted) return;
        self.consent_attempted = true;
        if (comptime builtin.is_test) {
            self.consent_session = true;
            self.consent_loaded = true;
            return;
        }
        if (!self.catalog_owner.acquire()) {
            self.setStatus("另一个实例正在使用动作授权；自定义动作禁用");
            self.refreshPanel();
            return;
        }
        if (!self.startConsentTask(.begin)) {
            if (!self.consentBusy()) self.catalog_owner.release();
            self.setStatus("无法启动授权持久化任务；自定义动作禁用");
        } else self.setStatus("正在验证授权持久化；自定义动作暂不可用");
        self.refreshPanel();
    }

    fn finishConsentTask(self: *Instance) void {
        if (self.consent_starting) return;
        const state = if (self.consent_task) |*task| blk: {
            if (!task.occupied()) return;
            break :blk (task.pollReleasedTerminal() catch return) orelse return;
        } else return;
        if (self.destroyed) return;
        const mode = self.consent_job.mode;
        const result = self.consent_job.result;
        self.consent_task = null;
        if (mode == .end) {
            if (state != .completed or result != .clean) diag.event("smart-shelf-consent-session-dirty");
            self.finishConsentSession();
            self.consent_attempted = false;
            if (self.active and self.panelActive()) self.ensureConsent();
            return;
        }
        if (state != .completed or result == .unavailable) {
            self.finishConsentSession();
            self.setStatus("授权持久化失败；自定义动作禁用");
        } else {
            self.consent_session = true;
            self.consent_recovery = result == .recovery;
            self.consent_write_failed = false;
            if (self.active and self.panelActive()) {
                self.setStatus("动作授权检查完成");
                self.loadConsent();
            }
        }
        self.refreshPanel();
    }

    fn advanceConsentClose(self: *Instance) void {
        if (!self.consent_close_pending or self.panelActive() or self.fileBusy() or self.runtime_surfaces_bank.retained() or self.picker_request != 0) return;
        self.consent_close_pending = false;
        if (!self.consent_session or self.consent_write_failed or self.consent_recovery) {
            self.finishConsentSession();
            return;
        }
        if (comptime builtin.is_test) {
            self.finishConsentSession();
            return;
        }
        self.consent_session = false;
        if (!self.startConsentTask(.end) and !self.consentBusy()) {
            diag.event("smart-shelf-consent-session-dirty");
            self.finishConsentSession();
        }
    }

    // Stop/destroy never waits for a flush or creates a host task.
    // An unfinished clean checkpoint intentionally leaves the marker dirty.
    fn finishConsentSession(self: *Instance) void {
        if (self.consentBusy()) return;
        self.consent_session = false;
        self.consent_loaded = false;
        self.consent_recovery = false;
        self.consent_close_pending = false;
        self.catalog_owner.release();
        self.catalog_prefs = .{};
    }

    fn cleanupHostResources(self: *Instance) void {
        self.closeSettingsPage();
        self.closePanel() catch |err| diag.status("smart-shelf-close-panel", @intFromError(err));
        if (self.destroyed) return;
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
    self.callback_depth += 1;
    defer self.leaveCallback(false);
    if (self.callback_depth != 1) return;
    if (!self.active or self.destroyed) {
        self.timer.set(false) catch |err| diag.status("smart-shelf-timer-disarm", @intFromError(err));
        return;
    }
    if (self.manager_close_pending) {
        self.manager_close_pending = false;
        if (self.island.window != null) {
            self.closeSettingsOnly();
        } else {
            self.closePanel() catch |err| diag.status("smart-shelf-close-window", @intFromError(err));
        }
        if (!self.active or self.destroyed) return;
    }
    if (self.watchesPanelLifetime()) {
        self.retireClosedHostPanel() catch |err| diag.status("smart-shelf-host-panel-close", @intFromError(err));
        if (!self.active or self.destroyed) return;
    }
    self.runtime_peer_bank.tick(self, &runtimePeerGate);
    self.serviceRuntimeRpc();
    if (self.destroyed or !self.active) return;
    self.finishProfileFile();
    self.finishCatalogSilent();
    self.finishWeatherFetch();
    self.finishMediaTask();
    self.finishThumbLoad();
    self.finishPhotoLoad();
    self.finishConsentTask();
    if (self.destroyed or !self.active) return;
    if (self.island.window != null and self.visual.widget_weather != 0 and !self.weatherBusy()) {
        const now = native.nowMs();
        const city_changed = self.weather_city_fetched != self.visual.weather_city;
        if (city_changed or (!self.weather_failed and (self.weather_fetched_ms == 0 or (now > self.weather_fetched_ms and now - self.weather_fetched_ms >= 1800_000)))) {
            self.startWeatherFetch(false);
        }
    }
    if (self.island.window != null and self.visual.widget_media != 0 and !self.mediaBusy()) {
        const now = native.nowMs();
        const cadence: u64 = if (self.island.media_playing != 0 or self.island.expanded != 0) 1500 else 3500;
        if (self.media_polled_ms == 0 or (now > self.media_polled_ms and now - self.media_polled_ms >= cadence)) {
            self.startMediaTask(.poll, 0);
        }
    }
    if (self.island.window != null and self.island.lua_active != 0 and self.lua_refresh_sec >= 10 and self.lua_island_id[0] != 0 and !self.fileBusy() and !self.running_lua and self.picker_request == 0) {
        const now = native.nowMs();
        const interval_ms: u64 = @as(u64, self.lua_refresh_sec) * 1000;
        if (self.lua_last_run_ms == 0 or (now > self.lua_last_run_ms and now - self.lua_last_run_ms >= interval_ms)) {
            self.lua_last_run_ms = now;
            self.lua_silent_refresh = true;
            if (!self.dispatchLocal(std.mem.sliceTo(&self.lua_island_id, 0))) {
                self.lua_silent_refresh = false;
                self.lua_refresh_sec = 0;
            }
        }
    }
    self.retryRuntimeWorkerProviders();
    self.advanceConsentClose();
    if (self.destroyed or !self.active) return;
    if (self.panelActive() and !self.fileBusy() and self.picker_request == 0) {
        const now_cat = native.nowMs();
        const cooldown_ok = self.catalog_last_scan_ms == 0 or now_cat < self.catalog_last_scan_ms or now_cat - self.catalog_last_scan_ms >= 1000;
        if (self.catalog_reload_pending or (cooldown_ok and catalog_job.dirty(self.catalog_watch))) {
            self.startCatalog();
        }
    }
    const keep_media_poll = self.island.window != null and self.visual.widget_media != 0;
    const keep_lua_refresh = self.island.window != null and self.island.lua_active != 0 and self.lua_refresh_sec >= 10 and self.lua_island_id[0] != 0;
    if (!self.scheduler.needsTimer() and !self.fileBusy() and !self.weatherBusy() and !self.mediaBusy() and !self.thumbBusy() and !self.photoBusy() and !keep_media_poll and !keep_lua_refresh and !self.consent_close_pending and self.catalog_watch == null and !self.catalog_reload_pending and !self.runtime_peer_bank.hasListeners() and !self.watchesPanelLifetime()) {
        self.timer.set(false) catch |err| diag.status("smart-shelf-timer-idle-stop", @intFromError(err));
    }
}

fn onTraySnapshot(user: ?*anyopaque, snapshot: [*c]const raw.PulseTraySnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    self.applyTraySnapshot(snapshot);
}

fn runtimeSurfaceGate(user: *anyopaque) bool {
    const self: *Instance = @ptrCast(@alignCast(user));
    return self.runtimeCurrent() and !self.runtime_work.cancelled.load(.acquire);
}

fn runtimePeerGate(user: *anyopaque, digest: catalog_mod.Digest) bool {
    const self: *Instance = @ptrCast(@alignCast(user));
    if (!self.active or self.destroyed or !self.panelActive() or !self.catalog.ready or catalog_job.dirty(self.catalog_watch) or !self.catalog_prefs.enabled(digest)) return false;
    for (self.catalog.entries[0..self.catalog.count]) |*entry| {
        if (entry.operation == .lua_runtime and entry.lua_mask & runtime_plan.peer_listen != 0 and std.mem.eql(u8, &entry.digest, &digest)) return true;
    }
    return false;
}

fn runtimeProviderGate(user: *anyopaque, digest: catalog_mod.Digest) bool {
    const self: *Instance = @ptrCast(@alignCast(user));
    if (!self.active or self.destroyed or !self.panelActive() or !self.catalog.ready or catalog_job.dirty(self.catalog_watch) or !self.catalog_prefs.enabled(digest)) return false;
    for (self.catalog.entries[0..self.catalog.count]) |*entry| {
        if (entry.operation == .lua_runtime and entry.lua_mask & runtime_plan.ui_data != 0 and std.mem.eql(u8, &entry.digest, &digest)) return true;
    }
    return false;
}

fn onRuntimeCommand(user: ?*anyopaque, id: commands.CommandId, _: [*c]const commands.SelectionSnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    const digest = self.runtime_surfaces_bank.commandDigest(id) orelse return;
    self.invokeRuntimeSurface(digest);
}

fn onRuntimeStatus(user: ?*anyopaque, id: raw.PulseStatusItemHandle) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    const digest = self.runtime_surfaces_bank.statusDigest(id) orelse return;
    self.invokeRuntimeSurface(digest);
}

fn onRuntimePanel(user: ?*anyopaque, id: u64, cmd: abi.StringView) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (!std.mem.eql(u8, abi.slice(cmd) orelse return, runtime_surfaces.run_command)) return;
    const digest = self.runtime_surfaces_bank.panelDigest(id) orelse return;
    self.invokeRuntimeSurface(digest);
}

fn onOpenCommand(user: ?*anyopaque, _: commands.CommandId, _: [*c]const commands.SelectionSnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (!self.active or self.destroyed or self.callback_depth != 1) return;
    self.openPanel() catch |err| {
        diag.status("smart-shelf-open-failed", @intFromError(err));
        return;
    };
    if (self.active and !self.destroyed and self.visual.trigger == 3) self.openWheelFrom(false, 1);
}

fn onRuntimeFilePicked(user: ?*anyopaque, result: [*c]const pickers.Result) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (result == null or result[0].size < @sizeOf(pickers.Result) or self.picker_request == 0 or result[0].request_id != self.picker_request) return;
    self.picker_request = 0;
    self.picker = null;
    const digest = self.runtime_picker_digest orelse return;
    self.runtime_picker_digest = null;
    if (!self.active or self.destroyed or !self.panelActive() or !self.catalog.ready or catalog_job.dirty(self.catalog_watch) or !self.catalog_prefs.enabled(digest) or self.owner_epoch != self.runtime_epoch or self.tray_view.revision != self.runtime_revision or !std.mem.eql(u64, self.runtime_ticket.selectedIds(), self.selection.selectedIds())) return;
    if (result[0].outcome != pickers.accepted or result[0].path_count != 1 or result[0].paths == null) {
        self.setStatus("未授权文件读取，Lua 未执行");
        self.refreshPanel();
        return;
    }
    const path = abi.slice(result[0].paths[0]) orelse return;
    if (!action_sdk.validateDrop(&.{abi.view(path)})) return;
    for (self.catalog.entries[0..self.catalog.count]) |*entry| {
        if (entry.operation == .lua_runtime and entry.lua_mask & runtime_plan.file_read != 0 and std.mem.eql(u8, &entry.digest, &digest) and self.evaluateAction(entry.idText()).enabled) {
            _ = self.startRuntimeGranted(entry, path);
            return;
        }
    }
}

fn onProfilePicked(user: ?*anyopaque, result: [*c]const pickers.Result) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (result == null or result[0].size < @sizeOf(pickers.Result) or self.picker_request == 0 or result[0].request_id != self.picker_request) return;
    self.picker_request = 0;
    self.picker = null;
    if (!self.active or self.destroyed or !self.panelActive()) return;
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
    if (self.picker_catalog) {
        self.picker_catalog = false;
        if (self.fileBusy()) {
            self.setStatus("已有任务，请稍后重新选择动作目录");
            self.refreshPanel();
            return;
        }
        if (!self.catalog_prefs.choose(path)) {
            self.setStatus("动作目录路径过长或无效");
            self.refreshPanel();
            return;
        }
        self.catalog_selected = null;
        _ = self.saveCatalogPrefs();
        self.startCatalog();
    } else self.startProfileFile(path);
}

fn onPhotosPicked(user: ?*anyopaque, result: [*c]const pickers.Result) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (result == null or result[0].size < @sizeOf(pickers.Result) or self.picker_request == 0 or result[0].request_id != self.picker_request) return;
    self.picker_request = 0;
    self.picker = null;
    if (!self.active or self.destroyed or !self.panelActive()) return;
    if (result[0].outcome != pickers.accepted or result[0].path_count == 0 or result[0].paths == null) {
        self.setStatus("已取消选择相框照片");
        self.refreshPanel();
        return;
    }
    var norm_bufs: [photo_job.max_photos][512]u8 = undefined;
    var slices: [photo_job.max_photos][]const u8 = @splat("");
    var count: usize = 0;
    const total: usize = @min(@as(usize, result[0].path_count), photo_job.max_photos);
    for (0..total) |i| {
        const raw_path = abi.slice(result[0].paths[i]) orelse continue;
        if (Instance.normalizeOrdinaryPath(raw_path, &norm_bufs[count])) |norm| {
            if (photo_job.hasImageExtension(norm)) {
                slices[count] = norm;
                count += 1;
            }
        }
    }
    if (count == 0) {
        self.setStatus("仅支持普通本地图片文件（PNG/JPG/BMP/WebP/GIF）");
        self.refreshPanel();
        return;
    }
    self.startPhotoLoad(slices[0..count]);
}

fn onIslandEvent(user: ?*anyopaque, event: u32) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(false);
    if (!self.active or self.destroyed or self.runtime_committing or !self.panelActive()) return;
    if (event == 1) self.openWheel();
    if (event == 5) self.openWheelFrom(false, 1);
    if (event == 6) self.openWheelFrom(false, 2);
    if (event == 2) self.island.signal(4);
    if (event == 4) self.dragSelected();
    if (event == 8) _ = self.selectPrev();
    if (event == 9) _ = self.selectNext();
    if (event == 10) self.openSettingsWindow();
    if (event == 11) self.startWeatherFetch(true);
    if (event == 12) self.removeSelectedTrayItem();
    if (event == 13) {
        if (self.lua_island_id[0] != 0) {
            _ = self.dispatchLocal(std.mem.sliceTo(&self.lua_island_id, 0));
        } else if (self.photo_count > 1) {
            const next_slot = (self.photo_active_slot % self.photo_count) + 1;
            self.applyPhotoSlot(next_slot);
            var msg: [48]u8 = undefined;
            const detail = std.fmt.bufPrint(&msg, "第 {d}/{d} 张 · 点击切换", .{ next_slot, self.photo_count }) catch "已切换相框照片";
            self.island.setLuaWidget("灵动相框", detail);
            self.island.update();
        }
    }
    if (event == 14) {
        self.island.clearLuaWidget();
        @memset(&self.lua_island_id, 0);
        self.lua_refresh_sec = 0;
        self.photo_active_slot = 0;
        self.setStatus("已清除灵动岛 Lua/相框挂件");
        self.refreshPanel();
    }
    if (event == 15) self.startMediaTask(.prev_track, 0);
    if (event == 16) self.startMediaTask(.toggle_play_pause, 0);
    if (event == 17) self.startMediaTask(.next_track, 0);
    if (event == 18) self.startMediaTask(.seek, self.island.media_seek_target_ms);
    if (event >= 20 and event <= 23) self.selectShelfSlot(event - 20);
    if (event == 24) self.clearTray();
    if (event == 7) {
        self.visual.island_x = self.island.visual.island_x;
        self.visual.island_y = self.island.visual.island_y;
        self.markProfileEdited();
        self.setStatus(if (self.profile_dirty) "灵动岛位置已调整，保存配置后持久化" else "灵动岛位置已自动保存");
        self.refreshPanel();
    }
    if (event == 3) {
        const previous = self.visual;
        self.visual.trigger = self.island.visual.trigger;
        self.visual.hotkey_key = self.island.visual.hotkey_key;
        self.visual.hotkey_mods = self.island.visual.hotkey_mods;
        if ((previous.trigger == 3 or self.visual.trigger == 3) and !self.updateHostShortcut()) {
            self.visual = previous;
            self.setStatus("宿主快捷键不支持或冲突，保留旧设置");
        } else {
            self.markProfileEdited();
            self.setStatus(if (self.profile_dirty) "快捷键已修改，保存后持久化" else "快捷键已修改并自动保存");
        }
        self.refreshPanel();
    }
}

fn onIslandDrop(user: ?*anyopaque, paths: [*]const abi.StringView, count: usize) callconv(.c) c_int {
    const self: *Instance = @ptrCast(@alignCast(user orelse return 0));
    self.callback_depth += 1;
    defer self.leaveCallback(false);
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
    self.callback_depth += 1;
    defer self.leaveCallback(false);
    if (!self.active or self.destroyed or self.runtime_committing or !self.panelActive() or self.reducer.surface == .hidden) return -1;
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
    if (event == 4) {
        if (!self.editor_mode or x < 0 or x >= dual.center_slot) return -1;
        self.clearWheelSlot(@intCast(x));
        return 0;
    }
    // Dwell and gesture never invoke an arbitrary script or host navigation/collection.
    if (event == 3) {
        if (self.editor_mode or x < 0 or x >= dual.center_slot) return -1;
        const id = self.wheel_config.idAt(@intCast(x));
        if (self.catalog.find(id)) |entry| {
            return if (entry.operation == .copy or entry.operation == .select or entry.operation == .refresh) 1 else 0;
        }
        return if (action_sdk.Action.parse(id)) |act| switch (act) {
            .copy_path, .copy_name, .select_next, .refresh => 1,
            else => 0,
        } else 0;
    }
    if (event != 1 or x < 0 or x > dual.center_slot) return -1;
    const slot: usize = @intCast(x);
    if (self.native_surface.frame.slots[slot].enabled == 0) return -1;
    if (self.editor_mode and slot != dual.center_slot) {
        self.editWheelSlot(slot);
        return 0;
    }
    if (y != 0) {
        _ = self.wheel_ticket.revalidateForSurface(self.owner_epoch, self.reducer.surface_generation, &self.tray_view) catch {
            self.closeWheel();
            return -1;
        };
        if (!std.mem.eql(u64, self.wheel_ticket.selectedIds(), self.selection.selectedIds())) {
            self.closeWheel();
            return -1;
        }
    }
    const was_editing = self.editor_mode;
    self.closeWheel();
    if (slot == dual.center_slot) {
        if (!was_editing) self.openSettingsWindow() else self.refreshPanel();
        return 0;
    }
    const id = self.wheel_config.idAt(slot);
    if (!self.evaluateAction(id).enabled) return -1;
    const needs_selection = if (self.catalog.find(id)) |entry|
        (entry.operation == .copy or entry.operation == .reveal or entry.operation == .search or (entry.operation == .lua_runtime and self.selection.count != 0))
    else
        (std.mem.eql(u8, id, action_copy_path) or std.mem.eql(u8, id, action_copy_name) or std.mem.eql(u8, id, action_reveal) or std.mem.eql(u8, id, action_search));
    if (self.catalog.find(id)) |entry| {
        if (entry.operation == .lua_runtime and !std.mem.eql(u64, self.wheel_ticket.selectedIds(), self.selection.selectedIds())) return -1;
    }
    if (needs_selection) {
        _ = self.wheel_ticket.revalidateForSurface(self.owner_epoch, self.reducer.surface_generation, &self.tray_view) catch return -1;
        if (!std.mem.eql(u64, self.wheel_ticket.selectedIds(), self.selection.selectedIds())) return -1;
    }
    return if (self.dispatchLocal(id)) 0 else -1;
}

fn onPanelCommand(user: ?*anyopaque, panel_id: u64, command: abi.StringView) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (!self.active or self.destroyed or self.callback_depth != 1 or self.runtime_committing or self.reducer.surface == .hidden) return;
    const panel = self.panel orelse return;
    if (panel.id != panel_id) return;
    const id = abi.slice(command) orelse return;
    handlePanelCommand(self, id);
}

fn onLuaImportPicked(user: ?*anyopaque, result: [*c]const pickers.Result) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (result == null or result[0].size < @sizeOf(pickers.Result) or self.picker_request == 0 or result[0].request_id != self.picker_request) return;
    self.picker_request = 0;
    self.picker = null;
    if (!self.active or self.destroyed) return;
    if (result[0].outcome != pickers.accepted or result[0].path_count == 0 or result[0].paths == null) {
        self.setStatus("已取消导入 Lua 脚本");
        self.refreshPanel();
        return;
    }
    var slices: [16][]const u8 = undefined;
    var count: usize = 0;
    const total: usize = @min(@as(usize, result[0].path_count), slices.len);
    for (0..total) |i| {
        const raw_path = abi.slice(result[0].paths[i]) orelse continue;
        if (raw_path.len > 0) {
            slices[count] = raw_path;
            count += 1;
        }
    }
    if (count > 0) self.importLuaPaths(slices[0..count]);
}

fn onSettingsPageCommand(user: ?*anyopaque, page_id: u64, command: abi.StringView) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (!self.active or self.destroyed or self.callback_depth != 1 or self.runtime_committing) return;
    if (self.settings_page_id == 0 or self.settings_page_id != page_id) return;
    const id = abi.slice(command) orelse return;
    if (std.mem.eql(u8, id, page_cmd_toggle_island)) {
        self.ensureSessionActive();
        self.toggleIsland();
    } else if (std.mem.eql(u8, id, page_cmd_open_settings)) {
        self.openPanel() catch |err| {
            diag.status("smart-shelf-page-open-settings", @intFromError(err));
            self.setStatus("无法打开独立设置窗口");
            self.refreshSettingsPage();
        };
    } else if (std.mem.eql(u8, id, page_cmd_open_wheel)) {
        self.ensureSessionActive();
        self.openWheel();
    } else if (std.mem.eql(u8, id, page_cmd_import_lua)) {
        self.ensureSessionActive();
        self.chooseLuaImport();
    } else if (std.mem.eql(u8, id, page_cmd_open_scripts)) {
        self.ensureSessionActive();
        self.openScriptsDir();
    } else if (std.mem.eql(u8, id, page_cmd_cycle_renderer)) {
        self.ensureProfileLoaded();
        self.visual.render_backend = (self.visual.render_backend + 1) % 3;
        if (self.visual.render_backend == 2) self.island.liquid_allowed = 0;
        self.markProfileEdited();
        var rbuf: [128]u8 = undefined;
        const msg = std.fmt.bufPrint(&rbuf, "已切换渲染器：{s}", .{rendererLabel(self.visual.render_backend)}) catch "已切换渲染器";
        self.setStatus(msg);
        self.refreshPanel();
    }
}

fn onSettingsCommand(user: ?*anyopaque, index: u32) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    self.callback_depth += 1;
    defer self.leaveCallback(false);
    if (!self.active or self.destroyed or !self.panelActive()) return;
    if (index == settings_mod.close_request) {
        // Decoupled lifecycle: closing the Settings window keeps Island/Wheel/Hotkey
        // alive whenever the Island is open. Use the explicit Quit button to stop all.
        if (self.callback_depth == 1 and !self.runtime_committing) {
            if (self.island.window != null) {
                self.closeSettingsOnly();
            } else {
                self.closePanel() catch |err| diag.status("smart-shelf-close-window", @intFromError(err));
            }
        } else {
            self.manager_close_pending = true;
            self.timer.set(true) catch |err| diag.status("smart-shelf-close-deferred", @intFromError(err));
        }
        return;
    }
    if (self.callback_depth != 1 or self.runtime_committing) return;
    if (index == settings_mod.drop_files) {
        self.handleDroppedFiles();
        return;
    }
    if (index >= settings_mod.action_select_first and index < settings_mod.action_select_first + catalog_mod.max_actions) {
        const idx = index - settings_mod.action_select_first;
        if (self.catalog.ready and idx < self.catalog.count) {
            self.catalog_selected = self.catalog.entries[idx].digest;
            self.pending_risk_armed = false;
            self.refreshPanel();
        }
        return;
    }
    if (index >= settings_mod.shortcut_first and index < settings_mod.shortcut_first + 32768) {
        const encoded = index - settings_mod.shortcut_first;
        const trig = (encoded >> 12) & 7;
        const mods = (encoded >> 8) & 7;
        const key = encoded & 0xFF;
        const valid_mouse_side = trig == 4 and (key == 5 or key == 6) and mods == 0;
        const valid_mouse_mid = trig == 1 and mods == 0;
        const valid_kbd = (trig == 2 or trig == 3) and mods <= 7 and (mods & 3) != 0 and
            (key == 0x20 or (key >= 'A' and key <= 'Z') or (key >= '0' and key <= '9') or (key >= 0x70 and key <= 0x87));
        if (!valid_mouse_side and !valid_mouse_mid and !valid_kbd) return;
        const previous = self.visual;
        self.visual.trigger = trig;
        self.visual.hotkey_key = if (valid_mouse_mid) previous.hotkey_key else key;
        self.visual.hotkey_mods = if (valid_mouse_mid or valid_mouse_side) 0 else mods;
        if ((previous.trigger == 3 or self.visual.trigger == 3) and !self.updateHostShortcut()) {
            self.visual = previous;
            self.setStatus("宿主快捷键不支持或冲突，保留旧设置");
        } else {
            self.markProfileEdited();
            self.setStatus(if (valid_mouse_side) "已录入鼠标侧键触发" else if (valid_mouse_mid) "已录入鼠标中键触发" else "已录入新快捷键");
        }
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.binding_first and index - settings_mod.binding_first < profile.ids.len + catalog_mod.max_actions) {
        self.applyBindingChoice(index - settings_mod.binding_first);
        return;
    }
    if (index >= settings_mod.inner_count_first + 2 and index <= settings_mod.inner_count_first + dual.max_slots) {
        self.setWheelCount(.inner, @intCast(index - settings_mod.inner_count_first));
        return;
    }
    if (index >= settings_mod.outer_count_first + 2 and index <= settings_mod.outer_count_first + dual.max_slots) {
        self.setWheelCount(.outer, @intCast(index - settings_mod.outer_count_first));
        return;
    }
    if (index >= settings_mod.weather_city_first and index < settings_mod.weather_city_first + profile.weather_city_count) {
        self.visual.weather_city = index - settings_mod.weather_city_first;
        self.weather_badge_len = 0;
        self.weather_detail_len = 0;
        self.weather_fetched_ms = 0;
        self.weather_failed = false;
        self.markProfileEdited();
        if (self.visual.widget_weather != 0) self.startWeatherFetch(true) else self.refreshPanel();
        return;
    }
    if (index >= settings_mod.extra_cmd_first and index < settings_mod.extra_cmd_first + 16) {
        switch (index - settings_mod.extra_cmd_first) {
            0 => {
                self.visual.widget_clock = 1 - self.visual.widget_clock;
                self.markProfileEdited();
                self.refreshPanel();
            },
            1 => {
                self.visual.widget_media = 1 - self.visual.widget_media;
                self.markProfileEdited();
                if (self.visual.widget_media != 0) {
                    self.startMediaTask(.poll, 0);
                } else {
                    self.cancelMediaTask();
                    self.island.clearMedia();
                }
                self.refreshPanel();
            },
            2 => {
                self.visual.widget_weather = 1 - self.visual.widget_weather;
                self.weather_failed = false;
                self.markProfileEdited();
                if (self.visual.widget_weather != 0) {
                    self.startWeatherFetch(true);
                } else {
                    self.cancelWeatherFetch();
                    self.weather_badge_len = 0;
                    self.weather_detail_len = 0;
                    self.setStatus("已关闭天气联网显示");
                    self.refreshPanel();
                }
            },
            3 => self.startWeatherFetch(true),
            4 => {
                self.visual.hide_fullscreen = 1 - self.visual.hide_fullscreen;
                self.markProfileEdited();
                self.refreshPanel();
            },
            5 => {
                self.visual.auto_save = 1 - self.visual.auto_save;
                if (self.visual.auto_save != 0) {
                    self.markProfileEdited();
                    self.setStatus("已开启自动保存配置");
                } else {
                    self.setStatus("已关闭自动保存（需手动点保存配置）");
                }
                self.refreshPanel();
            },
            6 => _ = self.dispatchLocal(action_copy_name),
            7 => _ = self.dispatchLocal(action_reveal),
            8 => _ = self.dispatchLocal(action_collect),
            9 => {
                self.visual.hover_expand = 1 - self.visual.hover_expand;
                self.markProfileEdited();
                self.setStatus(if (self.visual.hover_expand != 0) "已开启悬停自动展开（移入展开，移出收起）" else "已关闭悬停自动展开（点击展开）");
                self.refreshPanel();
            },
            10 => {
                self.visual.widget_timer = 1 - self.visual.widget_timer;
                self.markProfileEdited();
                self.setStatus(if (self.visual.widget_timer != 0) "已开启专注计时器（左键启停，右键切 25/5 分钟）" else "已关闭专注计时器");
                self.refreshPanel();
            },
            11 => {
                self.visual.auto_hide = 1 - self.visual.auto_hide;
                self.markProfileEdited();
                self.setStatus(if (self.visual.auto_hide != 0) "已开启顶边防遮挡隐藏（顶部居中空闲时收为细条，移入或拖文件自动弹出）" else "已关闭顶边防遮挡隐藏（常驻显示）");
                self.refreshPanel();
            },
            12 => self.choosePhotos(),
            13 => self.clearPhotos(),
            14 => self.chooseLuaImport(),
            15 => self.openScriptsDir(),
            else => {},
        }
        return;
    }
    if (index >= settings_mod.manager_first and index - settings_mod.manager_first < manager_nodes.len) {
        const node = manager_nodes[index - settings_mod.manager_first] orelse return;
        const id = abi.slice(self.panel_frame.nodes[node].command.value) orelse return;
        handlePanelCommand(self, id);
        return;
    }
    if (index >= settings_mod.position_first and index < settings_mod.position_first + 10) {
        self.visual.island_position = index - settings_mod.position_first;
        self.markProfileEdited();
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.monitor_first and index <= settings_mod.monitor_first + profile.monitor_follow_cursor) {
        self.visual.island_monitor = index - settings_mod.monitor_first;
        self.markProfileEdited();
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.palette_first and index < settings_mod.palette_first + 8) {
        self.visual.island_palette = index - settings_mod.palette_first;
        self.markProfileEdited();
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.style_first and index < settings_mod.style_first + 10) {
        const style = index - settings_mod.style_first;
        if (style != 0 and style < 6) return;
        self.visual.island_style = style;
        self.markProfileEdited();
        if (self.visual.island_style == 8) self.setStatus("已切换液态玻璃：默认采用 Windows DWM 零延迟磨砂背景 + 菲涅尔高光边（无闪烁、零录屏采样）。");
        self.refreshPanel();
        return;
    }
    if (index == settings_mod.liquid_toggle and self.visual.island_style == 8) {
        self.island.liquid_allowed = @intFromBool(self.island.liquid_allowed == 0);
        self.setStatus(if (self.island.liquid_allowed != 0) "已开启实验性光学折射采样（GPU 局部纹理，不保存、不上传）。" else "已关闭实验性光学折射，切回零延迟 DWM 液态玻璃。");
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.quality_first and index < settings_mod.quality_first + 5) {
        self.visual.render_quality = index - settings_mod.quality_first;
        self.closeWheel();
        self.markProfileEdited();
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.renderer_first and index < settings_mod.renderer_first + 3) {
        self.visual.render_backend = index - settings_mod.renderer_first;
        if (self.visual.render_backend == 2) self.island.liquid_allowed = 0;
        self.closeWheel();
        self.markProfileEdited();
        var rbuf: [128]u8 = undefined;
        const msg = std.fmt.bufPrint(&rbuf, "渲染器已切换为：{s}", .{rendererLabel(self.visual.render_backend)}) catch "渲染器已切换";
        self.setStatus(msg);
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.refresh_first and index < settings_mod.refresh_first + 4) {
        self.visual.lens_refresh = index - settings_mod.refresh_first;
        self.markProfileEdited();
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.optics_first and index < settings_mod.optics_first + 4 * settings_mod.optics_stride) {
        const encoded = index - settings_mod.optics_first;
        const value = encoded % settings_mod.optics_stride;
        switch (encoded / settings_mod.optics_stride) {
            0 => if (value <= 20) {
                self.visual.lens_refraction = value;
            },
            1 => if (value <= 12) {
                self.visual.lens_blur = value;
            },
            2 => if (value <= 4) {
                self.visual.lens_dispersion = value;
            },
            3 => if (value <= 200) {
                self.visual.lens_highlight = value;
            },
            else => return,
        }
        self.markProfileEdited();
        self.refreshPanel();
        return;
    }
    if (index >= settings_mod.slider_first and index < settings_mod.slider_first + 5 * settings_mod.slider_stride) {
        const encoded = index - settings_mod.slider_first;
        const value = encoded % settings_mod.slider_stride;
        switch (encoded / settings_mod.slider_stride) {
            0 => if (value <= 1000 and self.visual.island_position == 9) {
                self.visual.island_x = value;
            },
            1 => if (value <= 1000 and self.visual.island_position == 9) {
                self.visual.island_y = value;
            },
            2 => if (value >= 75 and value <= 150) {
                self.visual.island_width = value;
            },
            3 => if (value >= 75 and value <= 150) {
                self.visual.island_height = value;
            },
            4 => if (value <= 80) {
                self.visual.island_radius = value;
            },
            else => return,
        }
        self.markProfileEdited();
        self.refreshPanel();
        return;
    }
    if (index == 0 or index >= settings_commands.len) return;
    handlePanelCommand(self, settings_commands[index]);
}

fn handlePanelCommand(self: *Instance, id: []const u8) void {
    if (std.mem.eql(u8, id, action_settings_window)) {
        self.openSettingsWindow();
    } else if (std.mem.eql(u8, id, action_sdk_report)) {
        self.copySdkReport();
    } else if (std.mem.startsWith(u8, id, "shelf.catalog_")) {
        self.catalogCommand(id);
    } else if (std.mem.eql(u8, id, action_copy_path)) {
        self.executeCopyPath();
    } else if (std.mem.eql(u8, id, action_copy_name)) {
        _ = self.dispatchLocal(action_copy_name);
    } else if (std.mem.eql(u8, id, action_reveal)) {
        _ = self.dispatchLocal(action_reveal);
    } else if (std.mem.eql(u8, id, action_search)) {
        _ = self.dispatchLocal(action_search);
    } else if (std.mem.eql(u8, id, action_collect)) {
        _ = self.dispatchLocal(action_collect);
    } else if (std.mem.eql(u8, id, action_select_next)) {
        self.executeSelectNext();
    } else if (std.mem.eql(u8, id, action_refresh)) {
        self.executeRefresh();
    } else if (std.mem.eql(u8, id, action_record)) {
        if (self.island.window == null) self.toggleIsland();
        self.setStatus(if (self.island.recordShortcut())
            "请在灵动岛按 Ctrl/Alt 组合键或鼠标侧键，Esc 取消"
        else
            "录制不可用，请打开并聚焦灵动架");
        self.refreshPanel();
    } else if (std.mem.eql(u8, id, action_cancel_file)) {
        self.cancelProfileFile();
        self.cancelWeatherFetch();
        self.cancelMediaTask();
        self.cancelThumbLoad();
        self.cancelPhotoLoad();
    } else if (std.mem.eql(u8, id, action_file_import)) {
        self.chooseProfileFile(false);
    } else if (std.mem.eql(u8, id, action_file_export)) {
        self.chooseProfileFile(true);
    } else if (std.mem.eql(u8, id, action_editor)) {
        self.openWheelMode(true);
    } else if (std.mem.eql(u8, id, action_motion) or std.mem.eql(u8, id, action_theme) or std.mem.eql(u8, id, action_opacity) or std.mem.eql(u8, id, action_trigger) or std.mem.eql(u8, id, action_icons) or std.mem.eql(u8, id, action_effect) or std.mem.eql(u8, id, action_confirm) or std.mem.eql(u8, id, action_dwell) or std.mem.eql(u8, id, action_gesture)) {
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
        self.markProfileEdited();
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
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (self.destroyed or self.destroying or self.callback_depth != 1) return abi.error_state;
    if (self.active) return abi.ok;
    self.finishProfileFile();
    self.finishCatalogSilent();
    self.finishWeatherFetch();
    self.finishMediaTask();
    self.finishThumbLoad();
    self.finishPhotoLoad();
    self.finishConsentTask();
    self.retryRuntimeWorkerProviders();
    if (self.destroyed) return abi.error_state;
    if (self.runtime_surfaces_bank.retained() or self.panelActive() or self.native_surface.window != null or self.island.window != null or self.settings_window.window != null or self.island.dragging != 0 or self.picker_request != 0 or self.fileBusy() or self.weatherBusy() or self.mediaBusy() or self.thumbBusy() or self.photoBusy() or self.tray_sub != 0 or self.open_command_id != 0 or self.settings_page_id != 0) return abi.error_state;

    self.finishConsentSession();

    // 1. Register explicit open command (default OFF: never auto-open independent window here).
    if (self.commands_table == null) {
        self.commands_table = commands.Table.init(self.host) catch |err| return statusOf(err);
        if (self.destroyed or self.destroying) return abi.error_state;
    }
    if (self.open_command_id == 0) {
        var desc = commands.descriptor(command_open, "Smart Shelf: 打开灵动架 / Open Smart Shelf", &onOpenCommand);
        desc.kinds = commands.Kind.files | commands.Kind.directories | commands.Kind.background;
        desc.min_selection = 0;
        desc.max_selection = 4096;
        desc.user = self;
        self.open_command_id = self.commands_table.?.register(&desc) catch |err| return statusOf(err);
    }

    if (self.destroyed or self.destroying) return abi.error_state;
    self.owner_epoch += 1;
    self.active = true;
    _ = self.reducer.applyControl(.{ .activate = self.owner_epoch }, &self.tray_view, &self.selection, &self.registry, true);

    // 2. Register passive Pulse Settings Page (`pulse.settings.pages` V1) if host supports it.
    //    Never opens an independent floating window or runs discovery during activation.
    self.openSettingsPage();
    if (self.destroyed or !self.active) return abi.error_state;

    // 3. Query optional `pulse.tray` V1 gracefully (never fails activation if absent).
    self.tray = tray_mod.query(self.host) catch null;
    if (self.destroyed or !self.active) return abi.error_state;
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
        if (self.destroyed or !self.active) return abi.error_state;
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
    self.callback_depth += 1;
    defer self.leaveCallback(true);
    if (self.destroyed or self.stopping) return;
    self.stopping = true;
    defer self.stopping = false;
    self.active = false;
    self.consent_close_pending = false;
    if (self.consent_task) |*task| task.cancel() catch |err| diag.status("smart-shelf-consent-cancel", @intFromError(err));
    _ = self.reducer.applyControl(.begin_stop, &self.tray_view, &self.selection, &self.registry, false);
    self.timer.close() catch |err| diag.status("smart-shelf-timer-close", @intFromError(err));
    self.cleanupHostResources();
    if (self.destroyed) return;
    self.tray_view.deinit();
    self.tray_view = shelf.model.TrayView.initEmpty(self.alloc, self.owner_epoch);
    self.selection = .{};
    self.explicit_item_id = null;
    self.tray_snapshot_ready = false;
    self.tray_error = false;
    self.active = false;
    if (!self.destroying and self.callback_depth == 1 and !self.fileBusy() and !self.weatherBusy() and !self.mediaBusy() and !self.thumbBusy() and !self.photoBusy() and !self.runtime_surfaces_bank.retained() and !self.panelActive() and self.native_surface.window == null and self.island.window == null and self.settings_window.window == null and self.island.dragging == 0 and self.picker_request == 0 and self.tray_sub == 0 and self.open_command_id == 0 and self.settings_page_id == 0 and !self.timer.delivering) self.finishConsentSession();
}

fn destroy(raw_ptr: ?*anyopaque) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(raw_ptr orelse return));
    if (self.destroyed or self.destroying) return;
    self.destroying = true;
    // Destruction itself owns a frame until its cleanup completes.
    self.callback_depth += 1;
    deactivate(raw_ptr);
    const timer_outcome = self.timer.retireAtHostDestroy();
    self.timer_retained_at_destroy = timer_outcome == .callback_retained;
    if (self.profile_task) |*task| task.retireAtHostDestroy();
    self.catalog_task.waitAndClose();
    self.weather_task.waitAndClose();
    self.media_task.waitAndClose();
    self.thumb_task.waitAndClose();
    self.photo_task.waitAndClose();
    if (self.consent_task) |*task| task.retireAtHostDestroy();
    catalog_job.close(&self.catalog_scan.watch);
    catalog_job.close(&self.catalog_watch);
    self.destroyed = true;
    self.callback_depth -= 1;
    if (!self.canFreeDestroyed()) {
        diag.event("smart-shelf-destroy-retained");
        return;
    }
    self.freeDestroyed();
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
    provide_mount: bool = false,
    provide_settings_pages: bool = false,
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

    page_open: bool = false,
    page_creates: u32 = 0,
    page_updates: u32 = 0,
    page_removes: u32 = 0,
    page_cmd_cbs: [page_commands.len]ui_model.ClickFn = @splat(null),
    page_cmd_users: [page_commands.len]?*anyopaque = @splat(null),
    page_cmd_names: [page_commands.len][]const u8 = @splat(""),
    page_cmd_count: usize = 0,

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
        if (self.provide_settings_pages and std.mem.eql(u8, name, raw.PULSE_SETTINGS_PAGES_INTERFACE_NAME) and version == raw.PULSE_SETTINGS_PAGES_VERSION_1) {
            if (size < @sizeOf(raw.PulseSettingsPagesV1)) return abi.error_abi;
            const t: *raw.PulseSettingsPagesV1 = @ptrCast(@alignCast(out orelse return abi.error_abi));
            t.* = std.mem.zeroes(raw.PulseSettingsPagesV1);
            t.size = @sizeOf(raw.PulseSettingsPagesV1);
            t.version = raw.PULSE_SETTINGS_PAGES_VERSION_1;
            t.context = self;
            t.create = &pageCreate;
            t.query = &pageQuery;
            t.remove = &pageRemove;
            return abi.ok;
        }
        if (self.provide_mount and std.mem.eql(u8, name, ui_mount.interface_name) and version == ui_mount.version_1) {
            if (size < @sizeOf(ui_mount.TableV1)) return abi.error_abi;
            const t: *ui_mount.TableV1 = @ptrCast(@alignCast(out orelse return abi.error_abi));
            t.* = std.mem.zeroes(ui_mount.TableV1);
            t.size = @sizeOf(ui_mount.TableV1);
            t.version = ui_mount.version_1;
            t.context = self;
            t.get = &panelMountGet;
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

    fn pageCreate(ctx: ?*anyopaque, _: abi.StringView, _: [*c]const ui_model.Tree, out_id: [*c]u64) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        self.page_open = true;
        self.page_creates += 1;
        self.page_cmd_count = 0;
        out_id.* = 100 + self.page_creates;
        return abi.ok;
    }

    fn pageQuery(ctx: ?*anyopaque, page: u64, name_view: abi.StringView, version: u32, out: ?*anyopaque, size: u32) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        if (!self.page_open or page != 100 + self.page_creates) return abi.error_state;
        const name = abi.slice(name_view) orelse return abi.error_argument;
        if (!std.mem.eql(u8, name, ui_model.interface_name) or version != ui_model.version_1) return abi.error_unavailable;
        if (size < @sizeOf(ui_model.TableV1)) return abi.error_abi;
        const t: *ui_model.TableV1 = @ptrCast(@alignCast(out orelse return abi.error_abi));
        t.* = std.mem.zeroes(ui_model.TableV1);
        t.size = @sizeOf(ui_model.TableV1);
        t.version = ui_model.version_1;
        t.context = self;
        t.update = &pageUpdate;
        t.subscribe_command = &pageSubscribe;
        t.unsubscribe = &panelUnsubscribe;
        return abi.ok;
    }

    fn pageUpdate(ctx: ?*anyopaque, _: u64, _: [*c]const ui_model.Tree) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        if (!self.page_open) return abi.error_state;
        self.page_updates += 1;
        return abi.ok;
    }

    fn pageSubscribe(ctx: ?*anyopaque, _: u64, cmd: abi.StringView, cb: ui_model.ClickFn, user: ?*anyopaque, out_sub: [*c]u64) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        if (self.page_cmd_count >= self.page_cmd_cbs.len) return abi.error_state;
        self.page_cmd_names[self.page_cmd_count] = abi.slice(cmd) orelse "";
        self.page_cmd_cbs[self.page_cmd_count] = cb;
        self.page_cmd_users[self.page_cmd_count] = user;
        self.page_cmd_count += 1;
        out_sub.* = self.page_cmd_count;
        return abi.ok;
    }

    fn pageRemove(ctx: ?*anyopaque, _: u64) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        self.page_open = false;
        self.page_removes += 1;
        return abi.ok;
    }

    fn clickSettingsPageCommand(self: *MockHost, name: []const u8) void {
        for (0..self.page_cmd_count) |i| {
            if (std.mem.eql(u8, self.page_cmd_names[i], name)) {
                if (self.page_cmd_cbs[i]) |cb| cb(self.page_cmd_users[i], 100 + self.page_creates, abi.view(name));
                return;
            }
        }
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

    fn panelMountGet(ctx: ?*anyopaque, id: u64, info: [*c]ui_mount.Info) callconv(.c) abi.Status {
        const self: *MockHost = @ptrCast(@alignCast(ctx orelse return abi.error_argument));
        if (!self.panel_open or id != self.panel_opens) return abi.error_state;
        if (info == null or info.*.size != @sizeOf(ui_mount.Info)) return abi.error_argument;
        info.*.placement = @backingInt(ui_mount.Placement.sidebar);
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

test "Smart Shelf reopens after the host removes its sidebar and subscriptions" {
    var mock: MockHost = .{ .provide_mount = true };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);

    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    mock.open_invoke.?(mock.open_user, 1, null);
    const previous = inst.panel.?.id;
    // The host X clears its own panel and callbacks without calling the plugin.
    mock.panel_open = false;
    mock.cmd_count = 0;
    mock.open_invoke.?(mock.open_user, 1, null);
    try std.testing.expect(mock.panel_open);
    try std.testing.expect(previous != inst.panel.?.id);
    try std.testing.expectEqual(@as(u32, 2), mock.panel_opens);
    mock.clickPanelCommand(action_close);
    try std.testing.expect(!mock.panel_open);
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
    std.testing.refAllDecls(catalog_mod);
    std.testing.refAllDecls(catalog_job);
    std.testing.refAllDecls(sdk_actions);
    std.testing.refAllDecls(runtime_plan);
    std.testing.refAllDecls(runtime_job);
    std.testing.refAllDecls(runtime_rpc);
    std.testing.refAllDecls(runtime_session);
    std.testing.refAllDecls(runtime_persist);
    std.testing.refAllDecls(runtime_surfaces);
    std.testing.refAllDecls(runtime_provider);
    std.testing.refAllDecls(runtime_file);
    std.testing.refAllDecls(runtime_net);
    std.testing.refAllDecls(runtime_peer);
}

test "custom action requires exact grant, uses real clipboard provider and preserves independent slot bytes" {
    const entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 10, .batch_id = 1, .size_bytes = 50, .path = abi.view("C:\\work\\alpha.txt"), .name = abi.view("alpha.txt") },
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
    mock.open_invoke.?(mock.open_user, 1, null);
    const definition = "PULSE-SHELF-CUSTOM/1\nuser.copy-name\n1\nCopy name\nCopy display name\nTray\ncopy\ncopy\nname\nclipboard_write\n";
    try inst.catalog.load("\x01" ++ definition ++ "\x00");
    try std.testing.expect(inst.catalog_prefs.choose("C:\\actions"));
    const e = inst.catalog.find("user.copy-name").?;
    inst.storeBinding(15, e.idText());
    try std.testing.expectEqual(catalog_mod.Result.refused, inst.invokeAction("user.copy-name"));
    try std.testing.expectEqual(@as(u32, 0), mock.copy_calls);
    try std.testing.expect(inst.catalog_prefs.authorize(e.digest));
    try std.testing.expectEqual(catalog_mod.Result.completed, inst.invokeAction("user.copy-name"));
    try std.testing.expectEqualStrings("alpha.txt", mock.copied_buf[0..mock.copied_len]);
    inst.catalog_prefs.revoke(e.digest);
    try std.testing.expectEqual(catalog_mod.Result.refused, inst.invokeAction("user.copy-name"));
    try inst.catalog.load("\x01");
    try std.testing.expectEqualStrings("user.copy-name", inst.wheel_config.inner[15]);
    try std.testing.expectEqual(catalog_mod.Result.refused, inst.invokeAction("user.copy-name"));
    try std.testing.expectEqual(@as(u32, 1), mock.copy_calls);
}

test "released Lua plans recheck digest, selection revision, permissions and cancellation before actual host calls" {
    const entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 10, .batch_id = 1, .size_bytes = 50, .path = abi.view("C:\\work\\alpha.txt"), .name = abi.view("alpha.txt") },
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
    mock.open_invoke.?(mock.open_user, 1, null);
    const definition = "PULSE-SHELF-LUA/1\nuser.lua-demo\n1\nLua copy\nCopy display name\nTray\ncopy\ncopy.name\n" ++ "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" ++ "\nreturn sdk.plan('copy.name')";
    try inst.catalog.load("\x01" ++ definition ++ "\x00");
    try std.testing.expect(inst.catalog_prefs.choose("C:\\actions"));
    const entry = inst.catalog.find("user.lua-demo").?;
    const digest = entry.digest;
    try std.testing.expect(inst.catalog_prefs.authorize(digest));
    try std.testing.expect(inst.runtime_work.prepare(entry.luaSource(), entry.lua_mask, entry.lua_worker, digest, inst.selection.count, inst.tray_view.items.len));
    inst.runtime_ticket = inst.selection;
    inst.runtime_epoch = inst.owner_epoch;
    inst.runtime_revision = inst.tray_view.revision;
    const denied = "PULSE-SHELF-RUNTIME-RESULT/1\ncopy.path\n";
    @memcpy(inst.runtime_work.output[0..denied.len], denied);
    inst.runtime_work.output_len = denied.len;
    inst.finishRuntime(.completed, true);
    try std.testing.expectEqual(@as(u32, 0), mock.copy_calls);
    const output = "PULSE-SHELF-RUNTIME-RESULT/1\ncopy.name\n";
    @memcpy(inst.runtime_work.output[0..output.len], output);
    inst.runtime_work.output_len = output.len;
    inst.finishRuntime(.completed, false);
    try std.testing.expectEqual(@as(u32, 0), mock.copy_calls);
    inst.runtime_revision += 1;
    inst.finishRuntime(.completed, true);
    try std.testing.expectEqual(@as(u32, 0), mock.copy_calls);
    inst.runtime_revision = inst.tray_view.revision;
    inst.catalog_prefs.revoke(digest);
    inst.finishRuntime(.completed, true);
    try std.testing.expectEqual(@as(u32, 0), mock.copy_calls);
    try std.testing.expect(inst.catalog_prefs.authorize(digest));
    inst.finishRuntime(.completed, true);
    try std.testing.expectEqual(@as(u32, 1), mock.copy_calls);
    try std.testing.expectEqualStrings("alpha.txt", mock.copied_buf[0..mock.copied_len]);
}

test "SDK 3 session commits and actual mock tray callback enqueue only authorized owner data" {
    const entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 10, .batch_id = 1, .size_bytes = 50, .path = abi.view("C:\\work\\alpha.txt"), .name = abi.view("alpha.txt") },
    };
    var mock: MockHost = .{ .provide_tray = true, .tray_entries = &entries, .tray_revision = 7 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);
    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    mock.open_invoke.?(mock.open_user, 1, null);
    const definition = "PULSE-SHELF-LUA/2\nuser.session\n1\nSession\nState and events\nTray\nnone\nstorage.session,events.tray\n" ++ "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" ++ "\nreturn sdk.plan()";
    try inst.catalog.load("\x01" ++ definition ++ "\x00");
    try std.testing.expect(inst.catalog_prefs.choose("C:\\actions"));
    const entry = inst.catalog.find("user.session").?;
    const digest = entry.digest;
    try std.testing.expect(inst.catalog_prefs.authorize(digest));
    try std.testing.expect(inst.runtime_work.prepare(entry.luaSource(), entry.lua_mask, entry.lua_worker, digest, inst.selection.count, inst.tray_view.items.len));
    inst.runtime_work.rpc_enabled = true;
    inst.runtime_ticket = inst.selection;
    inst.runtime_epoch = inst.owner_epoch;
    inst.runtime_revision = inst.tray_view.revision;
    const output = "PULSE-SHELF-RUNTIME-RESULT/1\n";
    @memcpy(inst.runtime_work.output[0..output.len], output);
    inst.runtime_work.output_len = output.len;
    inst.runtime_draft = inst.runtime_bank.begin(digest, inst.owner_epoch, runtime_plan.session_caps);
    try std.testing.expectEqual(@as([3]u32, .{ 1, 0, 0 }), inst.runtimeRpcValues(.{ .seq = 1, .method = "storage.set.0", .arg = 42 }).?);
    const handle = inst.runtimeRpcValues(.{ .seq = 2, .method = "events.subscribe" }).?[0];
    inst.finishRuntime(.completed, true);
    mock.tray_revision = 8;
    try std.testing.expectEqual(abi.ok, MockHost.traySnapshot(&mock, mock.tray_cb.?, mock.tray_user));
    inst.runtime_ticket = inst.selection;
    inst.runtime_revision = inst.tray_view.revision;
    inst.runtime_draft = inst.runtime_bank.begin(digest, inst.owner_epoch, runtime_plan.session_caps);
    try std.testing.expectEqual(@as([3]u32, .{ 1, 42, 0 }), inst.runtimeRpcValues(.{ .seq = 1, .method = "storage.get", .arg = 0 }).?);
    try std.testing.expectEqual(@as([3]u32, .{ 8, 0, 1 }), inst.runtimeRpcValues(.{ .seq = 2, .method = "events.poll", .arg = handle }).?);
    inst.finishRuntime(.completed, false);
    inst.runtime_draft = inst.runtime_bank.begin(digest, inst.owner_epoch, runtime_plan.session_caps);
    try std.testing.expectEqual(@as([3]u32, .{ 8, 0, 1 }), inst.runtimeRpcValues(.{ .seq = 1, .method = "events.poll", .arg = handle }).?);
    inst.finishRuntime(.completed, true);
    try inst.closePanel();
    var retired = inst.runtime_bank.begin(digest, inst.owner_epoch, runtime_plan.session_caps).?;
    try std.testing.expectEqual(@as([3]u32, .{ 0, 0, 0 }), inst.runtime_bank.call(&retired, inst.owner_epoch, .{ .seq = 1, .method = "storage.get", .arg = 0 }).?);
    try std.testing.expect(inst.runtime_bank.call(&retired, inst.owner_epoch, .{ .seq = 2, .method = "events.poll", .arg = handle }) == null);
}

test "Smart Shelf built-in actions, Island item browser, UTF-16 CJK labels, and weather parser work end-to-end" {
    std.testing.refAllDecls(weather_job);
    std.testing.refAllDecls(media_job);
    std.testing.refAllDecls(thumb_job);

    // UTF-16 slot label preserves >10 CJK characters instead of truncating at 31 UTF-8 bytes
    var slot: native.Slot = .{};
    const cjk = "这是一个超过十个汉字的动作名称测试";
    slot.set(cjk, true);
    try std.testing.expect(slot.label[16] != 0 and slot.label[17] == 0);

    const entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 10, .batch_id = 1, .size_bytes = 50, .path = abi.view("C:\\work\\alpha.txt"), .name = abi.view("alpha.txt") },
        .{ .item_id = 20, .batch_id = 1, .size_bytes = 80, .path = abi.view("C:\\work\\beta.pdf"), .name = abi.view("beta.pdf") },
    };
    var mock: MockHost = .{ .provide_tray = true, .tray_entries = &entries, .tray_revision = 3 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);
    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    inst.clipboard_writer = &MockHost.clipboardCapture;
    inst.clipboard_ctx = &mock;
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    mock.open_invoke.?(mock.open_user, 1, null);

    // Default inner ring is populated with 6 real built-in actions
    try std.testing.expectEqualStrings(action_copy_path, inst.wheel_config.idAt(0));
    try std.testing.expectEqualStrings(action_copy_name, inst.wheel_config.idAt(1));
    try std.testing.expectEqualStrings(action_select_next, inst.wheel_config.idAt(2));
    try std.testing.expectEqualStrings(action_reveal, inst.wheel_config.idAt(3));
    try std.testing.expectEqualStrings(action_search, inst.wheel_config.idAt(4));
    try std.testing.expectEqualStrings(action_collect, inst.wheel_config.idAt(5));

    // Multi-item tray starts whole_tray; selectPrev picks last item ("beta.pdf") cleanly
    try std.testing.expectEqual(@as(u32, 0), inst.island.selected_index);
    try std.testing.expect(inst.selectPrev());
    try std.testing.expectEqual(@as(u32, 2), inst.island.selected_index);
    try std.testing.expectEqual(@as(u32, 2), inst.island.shelf_slot_count);
    try std.testing.expectEqual(@as(i32, 1), inst.island.shelf_slot_selected);
    try std.testing.expectEqual(catalog_mod.Result.completed, inst.invokeAction(action_copy_name));
    try std.testing.expectEqualStrings("beta.pdf", mock.copied_buf[0..mock.copied_len]);

    // Visual shelf slot click selects slot 0 ("alpha.txt") directly
    inst.selectShelfSlot(0);
    try std.testing.expectEqual(@as(u32, 1), inst.island.selected_index);
    try std.testing.expectEqual(@as(i32, 0), inst.island.shelf_slot_selected);
    try std.testing.expectEqual(catalog_mod.Result.completed, inst.invokeAction(action_copy_name));
    try std.testing.expectEqualStrings("alpha.txt", mock.copied_buf[0..mock.copied_len]);
}

test "Wave 2: Lua risk two-step authorization, Dynamic Island Lua widget, and in-place shortcut recording" {
    std.testing.refAllDecls(lua_risk);

    var mock: MockHost = .{ .provide_tray = true, .tray_revision = 1 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);
    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    mock.open_invoke.?(mock.open_user, 1, null);

    // 1. Direct in-place Settings shortcut recording (mouse side button XBUTTON2, middle button, Ctrl+Alt+K)
    onSettingsCommand(inst, settings_mod.shortcut_first + (4 << 12) + 6);
    try std.testing.expectEqual(@as(u32, 4), inst.visual.trigger);
    try std.testing.expectEqual(@as(u32, 6), inst.visual.hotkey_key);
    onSettingsCommand(inst, settings_mod.shortcut_first + (2 << 12) + (3 << 8) + 'K');
    try std.testing.expectEqual(@as(u32, 2), inst.visual.trigger);
    try std.testing.expectEqual(@as(u32, 3), inst.visual.hotkey_mods);
    try std.testing.expectEqual(@as(u32, 'K'), inst.visual.hotkey_key);

    // 2. Hover-expand, Focus timer, Top-edge auto-hide, Follow-cursor monitor, 24 cities, and wheel slot clear
    onSettingsCommand(inst, settings_mod.extra_cmd_first + 9);
    try std.testing.expectEqual(@as(u32, 1), inst.visual.hover_expand);
    onSettingsCommand(inst, settings_mod.extra_cmd_first + 10);
    try std.testing.expectEqual(@as(u32, 1), inst.visual.widget_timer);
    onSettingsCommand(inst, settings_mod.extra_cmd_first + 11);
    try std.testing.expectEqual(@as(u32, 1), inst.visual.auto_hide);
    onSettingsCommand(inst, settings_mod.monitor_first + profile.monitor_follow_cursor);
    try std.testing.expectEqual(profile.monitor_follow_cursor, inst.visual.island_monitor);
    onSettingsCommand(inst, settings_mod.weather_city_first + 23);
    try std.testing.expectEqual(@as(u32, 23), inst.visual.weather_city);
    inst.clearWheelSlot(0);
    try std.testing.expectEqualStrings("", inst.wheel_config.idAt(0));

    // 3. High-risk Lua definition requires two-step confirmation before authorization
    const worker_hex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const risky_def = "PULSE-SHELF-LUA/1\nuser.risky\n1\nRisky\nTest\nTray\nnone\nisland.widget\n" ++ worker_hex ++ "\nos.execute('calc')\nsdk.island_set('Hi','Detail')\nreturn sdk.plan()";
    var scan_buf: [1 + risky_def.len + 1]u8 = undefined;
    scan_buf[0] = 1;
    @memcpy(scan_buf[1 .. 1 + risky_def.len], risky_def);
    scan_buf[1 + risky_def.len] = 0;
    try inst.catalog.load(&scan_buf);
    inst.catalog_selected = inst.catalog.entries[0].digest;
    const entry = inst.selectedAction().?;

    // First click warns and arms confirmation, does NOT authorize yet
    handlePanelCommand(inst, action_catalog_grant);
    try std.testing.expect(inst.catalog_prefs.index(entry.digest) == null);
    try std.testing.expect(inst.pending_risk_armed);
    // Second click confirms authorization
    handlePanelCommand(inst, action_catalog_grant);
    try std.testing.expect(inst.catalog_prefs.index(entry.digest) != null);
    try std.testing.expect(!inst.pending_risk_armed);

    // 4. Lua island.widget output updates Dynamic Island and event 14 clears it
    inst.runtime_work.definition_digest = entry.digest;
    inst.runtime_work.mask = runtime_plan.island_widget;
    const wire = "PULSE-SHELF-RUNTIME-RESULT/1\nisland.badge=Focus\nisland.detail=Coding 25m\n";
    @memcpy(inst.runtime_work.output[0..wire.len], wire);
    inst.runtime_work.output_len = wire.len;
    inst.runtime_epoch = inst.owner_epoch;
    inst.runtime_revision = inst.tray_view.revision;
    inst.runtime_ticket = inst.selection;
    inst.finishRuntime(.completed, true);
    try std.testing.expectEqual(@as(u32, 1), inst.island.lua_active);
    try std.testing.expectEqualStrings("user.risky", std.mem.sliceTo(&inst.lua_island_id, 0));

    onIslandEvent(inst, 14);
    try std.testing.expectEqual(@as(u32, 0), inst.island.lua_active);
    try std.testing.expectEqualStrings("", std.mem.sliceTo(&inst.lua_island_id, 0));
}

test "Hotfix wave: drag-out path normalization and weather failure backoff" {
    var buf: [256]u8 = undefined;
    try std.testing.expectEqualStrings("C:\\work\\alpha.txt", Instance.normalizeOrdinaryPath("C:/work/alpha.txt", &buf).?);
    try std.testing.expectEqualStrings("C:\\work\\folder", Instance.normalizeOrdinaryPath("\\\\?\\C:\\work\\folder\\", &buf).?);
    try std.testing.expect(Instance.normalizeOrdinaryPath("\\\\server\\share\\file.txt", &buf) == null);
    try std.testing.expect(Instance.normalizeOrdinaryPath("C:\\work\\..\\secret.txt", &buf) == null);

    var mock: MockHost = .{ .provide_tray = true, .tray_revision = 1 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);
    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    mock.open_invoke.?(mock.open_user, 1, null);

    // Enable weather and simulate a failed completion: must record weather_failed & fetched timestamp
    // so subsequent ticks do NOT loop.
    inst.visual.widget_weather = 1;
    inst.visual.weather_city = 2;
    inst.weather_failed = true;
    inst.weather_city_fetched = 2;
    inst.weather_fetched_ms = native.nowMs();
    inst.updateIsland();
    try std.testing.expect(inst.island.weather_text[0] != 0);
    // Changing city clears weather_failed so user can retry cleanly
    onSettingsCommand(inst, settings_mod.weather_city_first + 3);
    try std.testing.expect(!inst.weather_failed);
    try std.testing.expectEqual(@as(u32, 3), inst.visual.weather_city);
}

test "Lua 2.0: simplified .lua header import, safe photo frame slots, rich widget progress/accent/refresh, and island RPC" {
    std.testing.refAllDecls(photo_job);

    var mock: MockHost = .{ .provide_tray = true, .tray_revision = 1 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);
    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    mock.open_invoke.?(mock.open_user, 1, null);

    // 1. Simplified `.lua` script with `-- @pulse-shelf` header and auto worker binding
    const lua_script =
        "-- @pulse-shelf id=user.photo_frame title=\"桌面相框\" desc=\"轮播照片\" perm=island.widget,island.image\n" ++
        "local ctx = sdk.context()\n" ++
        "sdk.island_image(1)\n" ++
        "sdk.island_set(\"相框\", \"第 1 张\", 80, \"#4FC3F7\")\n" ++
        "sdk.island_refresh(30)\n" ++
        "return sdk.plan()\n";
    var scan_buf: [1 + lua_script.len + 1]u8 = undefined;
    scan_buf[0] = 1;
    @memcpy(scan_buf[1 .. 1 + lua_script.len], lua_script);
    scan_buf[1 + lua_script.len] = 0;
    try inst.catalog.load(&scan_buf);
    try std.testing.expectEqual(@as(usize, 1), inst.catalog.count);
    const entry = &inst.catalog.entries[0];
    try std.testing.expectEqualStrings("user.photo_frame", entry.idText());
    try std.testing.expectEqualStrings("桌面相框", entry.titleText());
    try std.testing.expect(entry.lua_worker_auto);
    try std.testing.expectEqual(runtime_plan.island_widget | runtime_plan.island_image, entry.lua_mask);

    // Risk scan classifies island.image as medium (single-click consent)
    const risk = lua_risk.scan(entry.luaSource(), entry.lua_mask, true);
    try std.testing.expectEqual(lua_risk.Level.medium, risk.level);
    try std.testing.expect(risk.flags & lua_risk.Flag.island_image_cap != 0);
    try std.testing.expect(inst.catalog_prefs.authorize(entry.digest));

    // 2. Load 2 safe host-side 64x64 photo slots and verify read-only island RPC
    try std.testing.expect(inst.ensurePhotoStore());
    inst.photo_valid[0] = true;
    inst.photo_valid[1] = true;
    inst.photo_count = 2;
    inst.photo_bufs.?.bgra[0][0] = 0xAA;
    inst.photo_bufs.?.bgra[1][0] = 0xBB;
    const rpc_photos = inst.runtimeRpcValues(.{ .seq = 1, .method = "island.photo_count" }).?;
    try std.testing.expectEqual(@as(u32, 2), rpc_photos[0]);

    // 3. Apply rich Lua 2.0 widget output (badge + detail + progress + accent + image slot + periodic refresh)
    inst.runtime_work.definition_digest = entry.digest;
    inst.runtime_work.mask = entry.lua_mask;
    const wire = "PULSE-SHELF-RUNTIME-RESULT/1\nisland.badge=相框\nisland.detail=第 1 张\nisland.progress=80\nisland.accent=4FC3F7\nisland.image=1\nisland.refresh=30\n";
    @memcpy(inst.runtime_work.output[0..wire.len], wire);
    inst.runtime_work.output_len = wire.len;
    inst.runtime_epoch = inst.owner_epoch;
    inst.runtime_revision = inst.tray_view.revision;
    inst.runtime_ticket = inst.selection;
    inst.finishRuntime(.completed, true);

    try std.testing.expectEqual(@as(u32, 1), inst.island.lua_active);
    try std.testing.expectEqual(@as(i32, 80), inst.island.lua_progress);
    try std.testing.expectEqual(@as(u32, 0x014FC3F7), inst.island.lua_accent);
    try std.testing.expectEqual(@as(u32, 1), inst.island.lua_img_valid);
    try std.testing.expectEqual(@as(u32, 64), inst.island.lua_img_w);
    try std.testing.expectEqual(@as(u32, 1), inst.photo_active_slot);
    try std.testing.expectEqual(@as(u32, 30), inst.lua_refresh_sec);

    // 3b. Silent periodic refresh updates Island widget without overwriting status or re-rendering panel
    inst.setStatus("keep-status");
    const updates_before = mock.panel_updates;
    const wire2 = "PULSE-SHELF-RUNTIME-RESULT/1\nisland.badge=相框\nisland.detail=第 2 张\nisland.progress=95\nisland.image=2\nisland.refresh=30\n";
    @memcpy(inst.runtime_work.output[0..wire2.len], wire2);
    inst.runtime_work.output_len = wire2.len;
    inst.lua_silent_refresh = true;
    inst.finishRuntime(.completed, true);
    try std.testing.expect(!inst.lua_silent_refresh);
    try std.testing.expectEqual(@as(i32, 95), inst.island.lua_progress);
    try std.testing.expectEqual(@as(u32, 2), inst.photo_active_slot);
    try std.testing.expectEqualStrings("keep-status", inst.status_buf[0..inst.status_len]);
    try std.testing.expectEqual(updates_before, mock.panel_updates);

    // 4. Clearing photo frame resets image cleanly
    onSettingsCommand(inst, settings_mod.extra_cmd_first + 13);
    try std.testing.expectEqual(@as(u32, 0), inst.photo_count);
    try std.testing.expectEqual(@as(u32, 0), inst.island.lua_img_valid);
}

test "Pulse host settings page, renderer selector, clickable action listbox, and silent catalog load" {
    var mock: MockHost = .{ .provide_tray = true, .provide_settings_pages = true, .tray_revision = 1 };
    const host_v1 = mock.hostV1();
    var plugin: abi.PluginV1 = .{ .size = @sizeOf(abi.PluginV1), .version = abi.abi_version };
    try std.testing.expectEqual(abi.ok, createInstance(std.testing.allocator, &host_v1, &plugin));
    defer plugin.destroy.?(plugin.instance);
    const inst: *Instance = @ptrCast(@alignCast(plugin.instance.?));

    // Activation registers passive settings page without opening any panel or independent window
    try std.testing.expectEqual(abi.ok, plugin.activate.?(plugin.instance));
    try std.testing.expect(mock.page_open);
    try std.testing.expectEqual(@as(u32, 1), mock.page_creates);
    try std.testing.expectEqual(@as(usize, page_commands.len), mock.page_cmd_count);
    try std.testing.expect(!mock.panel_open);
    try std.testing.expectEqual(@as(u32, 0), mock.panel_opens);
    try std.testing.expectEqual(@as(u32, 0), inst.visual.render_backend);

    // Clicking renderer cycle on the Pulse settings page cycles 0 -> 1 -> 2 -> 0 and updates page
    mock.clickSettingsPageCommand(page_cmd_cycle_renderer);
    try std.testing.expectEqual(@as(u32, 1), inst.visual.render_backend);
    mock.clickSettingsPageCommand(page_cmd_cycle_renderer);
    try std.testing.expectEqual(@as(u32, 2), inst.visual.render_backend);
    mock.clickSettingsPageCommand(page_cmd_cycle_renderer);
    try std.testing.expectEqual(@as(u32, 0), inst.visual.render_backend);
    try std.testing.expect(mock.page_updates >= 3);

    // Open panel via explicit host command and test Settings Tab 3 renderer combobox + Tab 4 action listbox
    mock.open_invoke.?(mock.open_user, 1, null);
    onSettingsCommand(inst, settings_mod.renderer_first + 1);
    try std.testing.expectEqual(@as(u32, 1), inst.visual.render_backend);
    onSettingsCommand(inst, settings_mod.renderer_first + 2);
    try std.testing.expectEqual(@as(u32, 2), inst.visual.render_backend);
    onSettingsCommand(inst, settings_mod.renderer_first + 0);
    try std.testing.expectEqual(@as(u32, 0), inst.visual.render_backend);

    // Silent catalog scan finishes without host task UI and auto-selects entry 0
    const lua_a = "-- @pulse-shelf id=user.alpha title=\"Alpha\" perm=copy.name\nreturn sdk.plan('copy.name')\n";
    const lua_b = "-- @pulse-shelf id=user.beta title=\"Beta\" perm=copy.path\nreturn sdk.plan('copy.path')\n";
    inst.catalog_scan.data[0] = 1;
    @memcpy(inst.catalog_scan.data[1 .. 1 + lua_a.len], lua_a);
    inst.catalog_scan.data[1 + lua_a.len] = 0;
    @memcpy(inst.catalog_scan.data[2 + lua_a.len .. 2 + lua_a.len + lua_b.len], lua_b);
    inst.catalog_scan.data[2 + lua_a.len + lua_b.len] = 0;
    inst.catalog_scan.len = 3 + lua_a.len + lua_b.len;
    inst.catalog_scan.ok = true;
    inst.finishCatalog(.completed, true);
    try std.testing.expectEqual(@as(usize, 2), inst.catalog.count);
    try std.testing.expect(inst.selectedAction() != null);
    try std.testing.expectEqualStrings("user.alpha", inst.selectedAction().?.idText());

    // Clicking row 1 in Settings Tab 4 ListBox selects "user.beta"
    onSettingsCommand(inst, settings_mod.action_select_first + 1);
    try std.testing.expectEqualStrings("user.beta", inst.selectedAction().?.idText());

    // Deactivation removes the Pulse settings page cleanly
    plugin.deactivate.?(plugin.instance);
    try std.testing.expect(!mock.page_open);
    try std.testing.expectEqual(@as(u32, 1), mock.page_removes);
    try std.testing.expectEqual(@as(u64, 0), inst.settings_page_id);
}
