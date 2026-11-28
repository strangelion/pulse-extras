//! Pulse context-menu adapter. The desktop process owns UI and network tasks.
//! Optionally integrates Pulse v1.0.62 `pulse.tray` v1 and `pulse.commands` v2
//! to surface StagingTray files without breaking V1-only hosts.
const std = @import("std");
const builtin = @import("builtin");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");
const commands = @import("pulse_commands");
const context = @import("pulse_context");
const diag = @import("pulse_diagnostics");
const async_host = @import("pulse_async_host");
const raw = @import("pulse_raw");
const task_progress = @import("pulse_task_progress");
const prefs = @import("preferences.zig");
const managed = @import("managed.zig");
const handoff = @import("handoff.zig");
const desktop_digest = @import("share_desktop_digest");
const allocator = std.heap.page_allocator;

comptime {
    if (builtin.cpu.arch == .x86_64) {
        std.debug.assert(@sizeOf(raw.PulseTrayV1) == 72);
        std.debug.assert(@sizeOf(raw.PulseTraySnapshot) == 32);
        std.debug.assert(@sizeOf(raw.PulseTrayEntry) == 64);
        std.debug.assert(@sizeOf(raw.PulseCommandsV2) == 48);
        std.debug.assert(@offsetOf(raw.PulseCommandDescriptor, "detail") == commands.descriptor_v1_size);
    }
}

const tray_command_key = "strangelion.share.open-tray";
const tray_default_title = "Pulse Share: 发送暂存托盘 / Share Tray";

const Instance = struct {
    host: host_mod.Host,
    menu: commands.Table,
    commands_v2: ?raw.PulseCommandsV2 = null,
    tray: ?raw.PulseTrayV1 = null,
    tray_sub: raw.PulseTraySubscription = 0,
    tray_count: u32 = 0,
    tray_hidden: bool = true,
    legacy: prefs.Legacy,
    task: ?async_host.Task = null,
    command_id: commands.CommandId = 0,
    tray_command_id: commands.CommandId = 0,
    payload: [handoff.capacity]u8 = undefined,
    payload_len: usize = 0,
    active: bool = false,
    destroyed: bool = false,
};

fn selected(snapshot: [*c]const commands.SelectionSnapshot, buffer: []u8) handoff.Selection {
    if (snapshot == null or !context.validSelection(snapshot) or snapshot.*.entry_count == 0 or
        snapshot.*.entry_count > 64 or snapshot.*.entries == null) return .{};
    const count = snapshot.*.entry_count;
    const entries: [*]const context.SelectionEntry = @ptrCast(snapshot.*.entries);
    var len: usize = 0;
    for (entries[0..count]) |*entry| {
        if (entry.size < @sizeOf(context.SelectionEntry)) return .{};
        const path = context.entryPath(entry) orelse return .{};
        if (std.mem.indexOfScalar(u8, path, '|') != null or path.len + len + 1 >= buffer.len) return .{};
        if (len != 0) {
            buffer[len] = '|';
            len += 1;
        }
        @memcpy(buffer[len..][0..path.len], path);
        len += path.len;
    }
    return .{ .count = count, .single_file = count == 1 and entries[0].flags & context.EntryFlag.directory == 0, .paths = buffer[0..len] };
}

fn usableTrayEntry(entry: *const raw.PulseTrayEntry) ?[]const u8 {
    if ((entry.flags & (raw.PULSE_TRAY_ITEM_MISSING | raw.PULSE_TRAY_ITEM_IN_FLIGHT)) != 0) return null;
    const path = abi.slice(entry.path) orelse return null;
    if (path.len == 0) return null;
    return path;
}

fn countUsableTray(snapshot_ptr: [*c]const raw.PulseTraySnapshot) u32 {
    if (snapshot_ptr == null) return 0;
    const snap = snapshot_ptr.*;
    if (snap.size < @sizeOf(raw.PulseTraySnapshot) or snap.entry_count == 0 or snap.entries == null) return 0;
    const entries: [*]const raw.PulseTrayEntry = @ptrCast(snap.entries);
    var usable: u32 = 0;
    for (entries[0..snap.entry_count]) |*entry| {
        if (usableTrayEntry(entry) != null) usable +|= 1;
    }
    return usable;
}

fn selectFromTraySnapshot(snapshot_ptr: [*c]const raw.PulseTraySnapshot, buffer: []u8) handoff.Selection {
    if (snapshot_ptr == null) return .{};
    const snap = snapshot_ptr.*;
    if (snap.size < @sizeOf(raw.PulseTraySnapshot) or snap.entry_count == 0 or snap.entries == null) return .{};
    const entries: [*]const raw.PulseTrayEntry = @ptrCast(snap.entries);
    var len: usize = 0;
    var count: u32 = 0;
    var first_is_folder = false;
    for (entries[0..snap.entry_count]) |*entry| {
        const path = usableTrayEntry(entry) orelse continue;
        if (count >= 64) break;
        if (std.mem.indexOfScalar(u8, path, '|') != null or path.len + len + 1 >= buffer.len) continue;
        if (count == 0) first_is_folder = (entry.flags & raw.PULSE_TRAY_ITEM_FOLDER) != 0;
        if (len != 0) {
            buffer[len] = '|';
            len += 1;
        }
        @memcpy(buffer[len..][0..path.len], path);
        len += path.len;
        count += 1;
    }
    if (count == 0) return .{};
    return .{
        .count = count,
        .single_file = count == 1 and !first_is_folder,
        .paths = buffer[0..len],
    };
}

const TrayReadContext = struct {
    buffer: []u8,
    selection: handoff.Selection = .{},
};

fn onTrayReadCallback(user: ?*anyopaque, snapshot: [*c]const raw.PulseTraySnapshot) callconv(.c) void {
    const ctx: *TrayReadContext = @ptrCast(@alignCast(user orelse return));
    ctx.selection = selectFromTraySnapshot(snapshot, ctx.buffer);
}

fn readTraySelection(self: *Instance, buffer: []u8) handoff.Selection {
    const tray = self.tray orelse return .{};
    const snapshot_fn = tray.snapshot orelse return .{};
    var ctx: TrayReadContext = .{ .buffer = buffer };
    const status = snapshot_fn(tray.context, &onTrayReadCallback, &ctx);
    if (status != abi.ok) return .{};
    return ctx.selection;
}

fn trayCommandDescriptor(self: *Instance, title: []const u8) commands.Descriptor {
    var descriptor = commands.descriptor(tray_command_key, title, &invokeTray);
    descriptor.kinds = commands.Kind.files | commands.Kind.directories | commands.Kind.background;
    descriptor.min_selection = 0;
    descriptor.max_selection = 4096;
    descriptor.user = self;
    return descriptor;
}

fn syncTrayCommand(self: *Instance) void {
    const v2 = self.commands_v2 orelse return;
    if (self.tray_command_id == 0) return;
    const set_flags = v2.set_command_flags orelse return;
    const update = v2.update_command orelse return;
    if (!self.active or self.tray_count == 0) {
        if (!self.tray_hidden) {
            if (set_flags(v2.context, self.tray_command_id, raw.PULSE_COMMAND_HIDDEN) == abi.ok) {
                self.tray_hidden = true;
            }
        }
        return;
    }
    var title_buf: [128]u8 = undefined;
    const title = std.fmt.bufPrint(&title_buf, "Pulse Share: 发送暂存托盘 ({d} 项)", .{self.tray_count}) catch tray_default_title;
    var desc = trayCommandDescriptor(self, title);
    _ = update(v2.context, self.tray_command_id, &desc);
    if (self.tray_hidden) {
        if (set_flags(v2.context, self.tray_command_id, 0) == abi.ok) {
            self.tray_hidden = false;
        }
    }
}

fn onTraySnapshot(user: ?*anyopaque, snapshot: [*c]const raw.PulseTraySnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.active) return;
    self.tray_count = countUsableTray(snapshot);
    syncTrayCommand(self);
}

fn result(ctx: *const raw.PulseTaskContext, text: []const u8) void {
    if (ctx.report) |report| {
        var progress = std.mem.zeroes(raw.PulseTaskProgress);
        progress.size = task_progress.progress_v1_size;
        progress.percent = std.math.maxInt(u32);
        progress.current_item = abi.view(text);
        _ = report(ctx.context, &progress);
    }
}

fn launch(user: ?*anyopaque, value: [*c]const raw.PulseTaskContext) callconv(.c) raw.PulseTaskState {
    const self: *Instance = @ptrCast(@alignCast(user orelse return 4));
    if (value == null) return 4;
    managed.launchDesktop(desktop_digest.sha256, self.payload[0..self.payload_len], &value.*) catch |err| {
        result(&value.*, "无法打开 Share 窗口");
        diag.status("share-desktop-launch", @intFromError(err));
        return if (err == error.Cancelled) 5 else 4;
    };
    result(&value.*, "Share 窗口已启动");
    return 2;
}

fn launchWithSelection(self: *Instance, initial_selection: handoff.Selection) void {
    if (!self.active) return;
    if (self.task == null) {
        const table = async_host.taskTable(self.host) catch |err| {
            diag.status("share-desktop-task-table", @intFromError(err));
            return;
        };
        self.task = async_host.Task.init(table) catch return;
    }
    const task = &self.task.?;
    if (task.occupied()) {
        const state = task.poll() catch return;
        if (!state.terminal()) return;
        task.releaseTerminal() catch return;
    }
    var selection = initial_selection;
    var preferences: [prefs.limit]u8 = undefined;
    if (self.legacy.loaded) selection.preferences = self.legacy.saved.encode(&preferences) catch "";
    self.payload_len = (selection.encode(&self.payload) catch blk: {
        break :blk (handoff.Selection{ .preferences = selection.preferences }).encode(&self.payload) catch return;
    }).len;
    var descriptor = std.mem.zeroes(raw.PulseTaskDescriptor);
    descriptor.size = task_progress.descriptor_v1_size;
    descriptor.title = abi.view("打开 Pulse Share");
    descriptor.type = abi.view("share");
    descriptor.work = &launch;
    descriptor.user = self;
    task.start(&descriptor) catch |err| diag.status("share-desktop-start", @intFromError(err));
}

fn invoke(user: ?*anyopaque, _: commands.CommandId, snapshot: [*c]const commands.SelectionSnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.active) return;
    var paths: [2048]u8 = undefined;
    var selection = selected(snapshot, &paths);
    if (selection.count == 0 and self.tray != null) {
        selection = readTraySelection(self, &paths);
    }
    launchWithSelection(self, selection);
}

fn invokeTray(user: ?*anyopaque, _: commands.CommandId, _: [*c]const commands.SelectionSnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.active) return;
    var paths: [2048]u8 = undefined;
    const selection = readTraySelection(self, &paths);
    launchWithSelection(self, selection);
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

fn unsubscribeTray(self: *Instance) host_mod.Error!void {
    if (self.tray_sub == 0) return;
    const tray = self.tray orelse return error.State;
    const unsub = tray.unsubscribe orelse return error.Unavailable;
    host_mod.mapStatus(unsub(tray.context, self.tray_sub)) catch |err| switch (err) {
        error.State => {},
        else => return err,
    };
    self.tray_sub = 0;
    self.tray_count = 0;
}

fn activate(raw_instance: ?*anyopaque) callconv(.c) abi.Status {
    const self: *Instance = @ptrCast(@alignCast(raw_instance orelse return abi.error_argument));
    if (self.destroyed) return abi.error_state;
    self.active = true;
    self.legacy.open() catch |err| diag.status("share-legacy-preferences", @intFromError(err));
    if (self.tray == null) {
        if (self.host.queryOptional(raw.PulseTrayV1, raw.PULSE_TRAY_INTERFACE_NAME, raw.PULSE_TRAY_VERSION_1)) |optional| {
            if (optional) |table| {
                if (table.snapshot != null and table.subscribe != null and table.unsubscribe != null) {
                    self.tray = table;
                }
            }
        } else |_| {}
    }
    if (self.tray) |tray| {
        if (self.tray_sub == 0) {
            var sub: raw.PulseTraySubscription = 0;
            if (tray.subscribe.?(tray.context, &onTraySnapshot, self, &sub) == abi.ok and sub != 0) {
                self.tray_sub = sub;
            } else {
                diag.event("share-tray-subscribe-failed");
            }
        }
    }
    syncTrayCommand(self);
    return abi.ok;
}

fn deactivate(raw_instance: ?*anyopaque) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(raw_instance orelse return));
    self.active = false;
    unsubscribeTray(self) catch |err| diag.status("share-tray-unsubscribe", @intFromError(err));
    syncTrayCommand(self);
    if (self.task) |*task| task.cancel() catch |err| diag.status("share-desktop-cancel", @intFromError(err));
    self.legacy.close() catch |err| diag.status("share-legacy-close", @intFromError(err));
}

fn destroy(raw_instance: ?*anyopaque) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(raw_instance orelse return));
    self.active = false;
    self.destroyed = true;
    var retained = false;

    // Always attempt every independent teardown step so a failure in one
    // host handle never strands commands, preference requests, or tasks.
    unsubscribeTray(self) catch |err| {
        diag.status("share-tray-destroy", @intFromError(err));
        retained = true;
    };
    if (self.tray_command_id != 0) {
        if (self.menu.unregister(self.tray_command_id)) |_| {
            self.tray_command_id = 0;
        } else |err| switch (err) {
            error.State => self.tray_command_id = 0,
            else => {
                diag.status("share-tray-command-unregister", @intFromError(err));
                retained = true;
            },
        }
    }
    if (self.command_id != 0) {
        if (self.menu.unregister(self.command_id)) |_| {
            self.command_id = 0;
        } else |err| switch (err) {
            error.State => self.command_id = 0,
            else => {
                diag.status("share-command-unregister", @intFromError(err));
                retained = true;
            },
        }
    }
    self.legacy.close() catch |err| {
        diag.status("share-legacy-destroy", @intFromError(err));
        retained = true;
    };
    if (self.task) |*task| {
        task.retireAtHostDestroy();
        self.task = null;
    }
    if (retained or self.tray_sub != 0 or self.tray_command_id != 0 or self.command_id != 0 or self.legacy.hasPending()) {
        diag.event("share-destroy-retained-for-safety");
        return;
    }
    allocator.destroy(self);
}

export fn PulsePluginSdkPreview() callconv(.c) u32 {
    return abi.sdk_preview;
}

export fn PulsePluginEntryV1(host_ptr: ?*const abi.HostV1, out_ptr: ?*abi.PluginV1) callconv(.c) abi.Status {
    const host = host_ptr orelse return abi.error_abi;
    const out = out_ptr orelse return abi.error_abi;
    if (host.size < @sizeOf(abi.HostV1) or out.size < @sizeOf(abi.PluginV1)) return abi.error_abi;
    if (host.version != abi.abi_version or out.version != abi.abi_version) return abi.error_abi;
    const validated = host_mod.Host.init(host) catch |err| return statusOf(err);
    const table = commands.Table.init(validated) catch |err| return statusOf(err);
    if (table.raw.unregister_command == null) return abi.error_unavailable;
    const self = allocator.create(Instance) catch return abi.error_initialization;
    self.* = .{ .host = validated, .menu = table, .legacy = .{ .host = validated } };
    var descriptor = commands.descriptor("strangelion.share.open", "Pulse Share / 文件共享", &invoke);
    descriptor.kinds = commands.Kind.files | commands.Kind.directories;
    descriptor.min_selection = 0;
    descriptor.max_selection = 4096;
    descriptor.user = self;
    self.command_id = table.register(&descriptor) catch |err| {
        allocator.destroy(self);
        return statusOf(err);
    };
    if (self.command_id == 0) {
        allocator.destroy(self);
        return abi.error_state;
    }
    if (validated.queryOptional(raw.PulseCommandsV2, raw.PULSE_COMMANDS_INTERFACE_NAME, raw.PULSE_COMMANDS_VERSION_2)) |optional| {
        if (optional) |v2| {
            if (v2.register_command != null and v2.unregister_command != null and v2.update_command != null and v2.set_command_flags != null) {
                self.commands_v2 = v2;
                var tray_desc = trayCommandDescriptor(self, tray_default_title);
                if (table.register(&tray_desc)) |tray_id| {
                    if (tray_id != 0) {
                        self.tray_command_id = tray_id;
                        _ = v2.set_command_flags.?(v2.context, tray_id, raw.PULSE_COMMAND_HIDDEN);
                        self.tray_hidden = true;
                    }
                } else |_| {}
            }
        }
    } else |_| {}
    out.* = .{
        .size = @sizeOf(abi.PluginV1),
        .version = abi.abi_version,
        .instance = self,
        .activate = activate,
        .deactivate = deactivate,
        .destroy = destroy,
    };
    return abi.ok;
}

test "share adapter rejects null ABI inputs" {
    try std.testing.expectEqual(abi.error_abi, PulsePluginEntryV1(null, null));
    try std.testing.expectEqual(abi.sdk_preview, PulsePluginSdkPreview());
    std.testing.refAllDecls(@import("handoff.zig"));
    std.testing.refAllDecls(@import("presentation.zig"));
    std.testing.refAllDecls(@import("choices.zig"));
    std.testing.refAllDecls(@import("pair_ticket.zig"));
    std.testing.refAllDecls(@import("worker_messages.zig"));
    std.testing.refAllDecls(@import("diagnostic_history.zig"));
}

test "selectFromTraySnapshot filters missing and in-flight entries and preserves folder flag" {
    const entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 1, .batch_id = 1, .size_bytes = 10, .flags = raw.PULSE_TRAY_ITEM_MISSING, .reserved = 0, .path = abi.view("C:\\gone.txt"), .name = abi.view("gone.txt") },
        .{ .item_id = 2, .batch_id = 1, .size_bytes = 20, .flags = raw.PULSE_TRAY_ITEM_IN_FLIGHT, .reserved = 0, .path = abi.view("C:\\busy.txt"), .name = abi.view("busy.txt") },
        .{ .item_id = 3, .batch_id = 1, .size_bytes = 30, .flags = raw.PULSE_TRAY_ITEM_NONE, .reserved = 0, .path = abi.view("C:\\a.txt"), .name = abi.view("a.txt") },
    };
    const snap = raw.PulseTraySnapshot{
        .size = @sizeOf(raw.PulseTraySnapshot),
        .entry_count = entries.len,
        .revision = 1,
        .total_bytes = 60,
        .entries = &entries,
    };
    var buf: [2048]u8 = undefined;
    const sel = selectFromTraySnapshot(&snap, &buf);
    try std.testing.expectEqual(@as(u32, 1), sel.count);
    try std.testing.expect(sel.single_file);
    try std.testing.expectEqualStrings("C:\\a.txt", sel.paths);

    const dir_entry = [_]raw.PulseTrayEntry{
        .{ .item_id = 4, .batch_id = 2, .size_bytes = 0, .flags = raw.PULSE_TRAY_ITEM_FOLDER, .reserved = 0, .path = abi.view("C:\\folder"), .name = abi.view("folder") },
    };
    const dir_snap = raw.PulseTraySnapshot{
        .size = @sizeOf(raw.PulseTraySnapshot),
        .entry_count = 1,
        .revision = 2,
        .total_bytes = 0,
        .entries = &dir_entry,
    };
    const dir_sel = selectFromTraySnapshot(&dir_snap, &buf);
    try std.testing.expectEqual(@as(u32, 1), dir_sel.count);
    try std.testing.expect(!dir_sel.single_file);
    try std.testing.expectEqualStrings("C:\\folder", dir_sel.paths);
}

test "share adapter integrates PulseTrayV1 and PulseCommandsV2 and degrades on V1 hosts" {
    const MockHost = struct {
        enable_v2: bool = true,
        enable_tray: bool = true,
        fail_tray_unsub: bool = false,
        next_cmd: u64 = 100,
        registered: usize = 0,
        unregistered: usize = 0,
        updated: usize = 0,
        last_flags: u32 = 0,
        last_title: [128]u8 = undefined,
        last_title_len: usize = 0,
        tray_invoke: commands.InvokeFn = null,
        tray_invoke_user: ?*anyopaque = null,
        tray_sub_cb: raw.PulseTraySnapshotFn = null,
        tray_sub_user: ?*anyopaque = null,
        tray_subscribed: usize = 0,
        tray_unsubscribed: usize = 0,
        tray_snapshot_calls: usize = 0,
        task_started: usize = 0,

        fn regCmd(ctx: ?*anyopaque, desc: ?*const raw.PulseCommandDescriptor, out_id: ?*raw.PulseCommandId) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (desc == null or out_id == null) return abi.error_argument;
            self.next_cmd += 1;
            out_id.?.* = self.next_cmd;
            self.registered += 1;
            if (abi.slice(desc.?.id)) |id| {
                if (std.mem.eql(u8, id, tray_command_key)) {
                    self.tray_invoke = desc.?.invoke;
                    self.tray_invoke_user = desc.?.user;
                }
            }
            return abi.ok;
        }
        fn unregCmd(ctx: ?*anyopaque, id: raw.PulseCommandId) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (id == 0) return abi.error_argument;
            self.unregistered += 1;
            return abi.ok;
        }
        fn updCmd(ctx: ?*anyopaque, id: raw.PulseCommandId, desc: ?*const raw.PulseCommandDescriptor) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (id == 0 or desc == null) return abi.error_argument;
            self.updated += 1;
            if (abi.slice(desc.?.title)) |t| {
                const n = @min(t.len, self.last_title.len);
                @memcpy(self.last_title[0..n], t[0..n]);
                self.last_title_len = n;
            }
            return abi.ok;
        }
        fn setFlags(ctx: ?*anyopaque, id: raw.PulseCommandId, flags: u32) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (id == 0) return abi.error_argument;
            self.last_flags = flags;
            return abi.ok;
        }
        fn traySnapshot(ctx: ?*anyopaque, cb: raw.PulseTraySnapshotFn, user: ?*anyopaque) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            self.tray_snapshot_calls += 1;
            const entries = [_]raw.PulseTrayEntry{
                .{ .item_id = 1, .batch_id = 1, .size_bytes = 12, .flags = 0, .reserved = 0, .path = abi.view("C:\\demo\\a.bin"), .name = abi.view("a.bin") },
                .{ .item_id = 2, .batch_id = 1, .size_bytes = 24, .flags = 0, .reserved = 0, .path = abi.view("C:\\demo\\b.bin"), .name = abi.view("b.bin") },
            };
            const snap = raw.PulseTraySnapshot{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 2, .revision = 5, .total_bytes = 36, .entries = &entries };
            cb.?(user, &snap);
            return abi.ok;
        }
        fn traySub(ctx: ?*anyopaque, cb: raw.PulseTraySnapshotFn, user: ?*anyopaque, out: ?*raw.PulseTraySubscription) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            self.tray_subscribed += 1;
            self.tray_sub_cb = cb;
            self.tray_sub_user = user;
            out.?.* = 55;
            return abi.ok;
        }
        fn trayUnsub(ctx: ?*anyopaque, sub: raw.PulseTraySubscription) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (sub != 55) return abi.error_argument;
            if (self.fail_tray_unsub) return abi.error_permission;
            self.tray_unsubscribed += 1;
            return abi.ok;
        }
        fn taskCreate(ctx: ?*anyopaque, desc: ?*const raw.PulseTaskDescriptor, out_id: ?*raw.PulseTaskId) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (desc == null or out_id == null) return abi.error_argument;
            self.task_started += 1;
            out_id.?.* = 77;
            return abi.ok;
        }
        fn taskCancel(_: ?*anyopaque, _: raw.PulseTaskId) callconv(.c) abi.Status {
            return abi.ok;
        }
        fn taskGet(_: ?*anyopaque, _: raw.PulseTaskId, cb: raw.PulseTaskSnapshotFn, user: ?*anyopaque) callconv(.c) abi.Status {
            var snap = std.mem.zeroes(raw.PulseTaskSnapshot);
            snap.size = @sizeOf(raw.PulseTaskSnapshot);
            snap.state = raw.PULSE_TASK_COMPLETED;
            if (cb) |callback| callback(user, &snap);
            return abi.ok;
        }
        fn taskRelease(_: ?*anyopaque, _: raw.PulseTaskId) callconv(.c) abi.Status {
            return abi.ok;
        }
        fn query(ctx: ?*anyopaque, name: abi.StringView, version: u32, out: ?*anyopaque, size: u32) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            const n = abi.slice(name) orelse return abi.error_argument;
            if (std.mem.eql(u8, n, raw.PULSE_COMMANDS_INTERFACE_NAME)) {
                if (version == 2) {
                    if (!self.enable_v2) return abi.error_unavailable;
                    if (size < @sizeOf(raw.PulseCommandsV2)) return abi.error_abi;
                    const dst: *raw.PulseCommandsV2 = @ptrCast(@alignCast(out.?));
                    dst.* = .{ .size = @sizeOf(raw.PulseCommandsV2), .version = 2, .context = self, .register_command = &regCmd, .unregister_command = &unregCmd, .update_command = &updCmd, .set_command_flags = &setFlags };
                    return abi.ok;
                }
                if (version == 1) {
                    if (size < @sizeOf(raw.PulseCommandsV1)) return abi.error_abi;
                    const dst: *raw.PulseCommandsV1 = @ptrCast(@alignCast(out.?));
                    dst.* = .{ .size = @sizeOf(raw.PulseCommandsV1), .version = 1, .context = self, .register_command = &regCmd, .unregister_command = &unregCmd };
                    return abi.ok;
                }
            }
            if (std.mem.eql(u8, n, raw.PULSE_TRAY_INTERFACE_NAME) and version == 1) {
                if (!self.enable_tray) return abi.error_unavailable;
                if (size < @sizeOf(raw.PulseTrayV1)) return abi.error_abi;
                const dst: *raw.PulseTrayV1 = @ptrCast(@alignCast(out.?));
                dst.* = .{ .size = @sizeOf(raw.PulseTrayV1), .version = 1, .context = self, .snapshot = &traySnapshot, .subscribe = &traySub, .unsubscribe = &trayUnsub };
                return abi.ok;
            }
            if (std.mem.eql(u8, n, raw.PULSE_TASKS_INTERFACE_NAME) and version == 1) {
                if (size < @sizeOf(raw.PulseTasksV1)) return abi.error_abi;
                const dst: *raw.PulseTasksV1 = @ptrCast(@alignCast(out.?));
                dst.* = .{ .size = @sizeOf(raw.PulseTasksV1), .version = 1, .context = self, .create = &taskCreate, .cancel = &taskCancel, .get = &taskGet, .release = &taskRelease };
                return abi.ok;
            }
            return abi.error_unavailable;
        }
    };

    // 1. V1 host degrades cleanly (registers only primary command).
    var v1_mock: MockHost = .{ .enable_v2 = false, .enable_tray = false };
    const v1_host = abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = abi.abi_version, .context = &v1_mock, .query_interface = &MockHost.query };
    var v1_out = std.mem.zeroes(abi.PluginV1);
    v1_out.size = @sizeOf(abi.PluginV1);
    v1_out.version = abi.abi_version;
    try std.testing.expectEqual(abi.ok, PulsePluginEntryV1(&v1_host, &v1_out));
    try std.testing.expectEqual(@as(usize, 1), v1_mock.registered);
    try std.testing.expectEqual(abi.ok, v1_out.activate.?(v1_out.instance));
    v1_out.deactivate.?(v1_out.instance);
    v1_out.destroy.?(v1_out.instance);
    try std.testing.expectEqual(@as(usize, 1), v1_mock.unregistered);

    // 2. Full v1.0.62 host with Tray + CommandsV2 + UAF-safe destroy retry.
    var mock: MockHost = .{};
    const host = abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = abi.abi_version, .context = &mock, .query_interface = &MockHost.query };
    var out = std.mem.zeroes(abi.PluginV1);
    out.size = @sizeOf(abi.PluginV1);
    out.version = abi.abi_version;
    try std.testing.expectEqual(abi.ok, PulsePluginEntryV1(&host, &out));
    try std.testing.expectEqual(@as(usize, 2), mock.registered);
    try std.testing.expectEqual(@as(u32, raw.PULSE_COMMAND_HIDDEN), mock.last_flags);
    try std.testing.expectEqual(abi.ok, out.activate.?(out.instance));
    try std.testing.expectEqual(@as(usize, 1), mock.tray_subscribed);

    // Non-empty tray snapshot unhides command and updates title with item count.
    const entries = [_]raw.PulseTrayEntry{
        .{ .item_id = 1, .batch_id = 1, .size_bytes = 12, .flags = 0, .reserved = 0, .path = abi.view("C:\\demo\\a.bin"), .name = abi.view("a.bin") },
        .{ .item_id = 2, .batch_id = 1, .size_bytes = 24, .flags = 0, .reserved = 0, .path = abi.view("C:\\demo\\b.bin"), .name = abi.view("b.bin") },
    };
    const snap = raw.PulseTraySnapshot{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 2, .revision = 1, .total_bytes = 36, .entries = &entries };
    mock.tray_sub_cb.?(mock.tray_sub_user, &snap);
    try std.testing.expectEqual(@as(u32, 0), mock.last_flags);
    try std.testing.expect(std.mem.indexOf(u8, mock.last_title[0..mock.last_title_len], "2 项") != null);

    // Invoking tray command reads snapshot and encodes handoff payload cleanly.
    mock.tray_invoke.?(mock.tray_invoke_user, 102, null);
    try std.testing.expectEqual(@as(usize, 1), mock.tray_snapshot_calls);
    try std.testing.expectEqual(@as(usize, 1), mock.task_started);
    const inst: *Instance = @ptrCast(@alignCast(out.instance.?));
    const decoded = try handoff.Selection.decode(inst.payload[0..inst.payload_len]);
    try std.testing.expectEqual(@as(u32, 2), decoded.count);
    try std.testing.expectEqualStrings("C:\\demo\\a.bin|C:\\demo\\b.bin", decoded.paths);

    // Empty tray hides command again.
    const empty_snap = raw.PulseTraySnapshot{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 0, .revision = 2, .total_bytes = 0, .entries = null };
    mock.tray_sub_cb.?(mock.tray_sub_user, &empty_snap);
    try std.testing.expectEqual(@as(u32, raw.PULSE_COMMAND_HIDDEN), mock.last_flags);

    // UAF-safe destroy: even when tray unsubscribe fails, destroy STILL drains
    // both commands and the host task, blocks reactivation, and retains self
    // until retry succeeds without double-unregistering already freed commands.
    mock.fail_tray_unsub = true;
    out.destroy.?(out.instance);
    try std.testing.expectEqual(@as(usize, 2), mock.unregistered);
    try std.testing.expect(inst.destroyed and inst.task == null);
    try std.testing.expectEqual(abi.error_state, out.activate.?(out.instance));
    mock.fail_tray_unsub = false;
    out.destroy.?(out.instance);
    try std.testing.expectEqual(@as(usize, 1), mock.tray_unsubscribed);
    try std.testing.expectEqual(@as(usize, 2), mock.unregistered);

    // 3. Host-first teardown (PULSE_ERROR_STATE) completes cleanly without retaining.
    const StateHost = struct {
        fn reg(_: ?*anyopaque, _: ?*const raw.PulseCommandDescriptor, out_id: ?*raw.PulseCommandId) callconv(.c) abi.Status {
            out_id.?.* = 1;
            return abi.ok;
        }
        fn unregState(_: ?*anyopaque, _: raw.PulseCommandId) callconv(.c) abi.Status {
            return abi.error_state;
        }
        fn traySub(_: ?*anyopaque, _: raw.PulseTraySnapshotFn, _: ?*anyopaque, out_sub: ?*raw.PulseTraySubscription) callconv(.c) abi.Status {
            out_sub.?.* = 9;
            return abi.ok;
        }
        fn trayUnsubState(_: ?*anyopaque, _: raw.PulseTraySubscription) callconv(.c) abi.Status {
            return abi.error_state;
        }
        fn traySnap(_: ?*anyopaque, _: raw.PulseTraySnapshotFn, _: ?*anyopaque) callconv(.c) abi.Status {
            return abi.ok;
        }
        fn queryState(ctx: ?*anyopaque, name: abi.StringView, version: u32, out_tbl: ?*anyopaque, size: u32) callconv(.c) abi.Status {
            const n = abi.slice(name) orelse return abi.error_argument;
            if (std.mem.eql(u8, n, raw.PULSE_COMMANDS_INTERFACE_NAME) and version == 1 and size >= @sizeOf(raw.PulseCommandsV1)) {
                const dst: *raw.PulseCommandsV1 = @ptrCast(@alignCast(out_tbl.?));
                dst.* = .{ .size = @sizeOf(raw.PulseCommandsV1), .version = 1, .context = ctx, .register_command = &reg, .unregister_command = &unregState };
                return abi.ok;
            }
            if (std.mem.eql(u8, n, raw.PULSE_TRAY_INTERFACE_NAME) and version == 1 and size >= @sizeOf(raw.PulseTrayV1)) {
                const dst: *raw.PulseTrayV1 = @ptrCast(@alignCast(out_tbl.?));
                dst.* = .{ .size = @sizeOf(raw.PulseTrayV1), .version = 1, .context = ctx, .snapshot = &traySnap, .subscribe = &traySub, .unsubscribe = &trayUnsubState };
                return abi.ok;
            }
            return abi.error_unavailable;
        }
    };
    var dummy: u8 = 0;
    const state_host = abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = abi.abi_version, .context = &dummy, .query_interface = &StateHost.queryState };
    var state_out = std.mem.zeroes(abi.PluginV1);
    state_out.size = @sizeOf(abi.PluginV1);
    state_out.version = abi.abi_version;
    try std.testing.expectEqual(abi.ok, PulsePluginEntryV1(&state_host, &state_out));
    try std.testing.expectEqual(abi.ok, state_out.activate.?(state_out.instance));
    state_out.destroy.?(state_out.instance);
}
