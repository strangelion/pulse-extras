//! Native worker-side providers. No callback runs Lua, queries the owner,
//! reads file contents, or retains host-borrowed data.
//! Preview/columns share only an atomic admission bit and immutable metadata.
//! VFS callbacks are deliberately userdata-free: upstream unregister_mount
//! cancels in-flight work but does not synchronously drain it.
const std = @import("std");
const builtin = @import("builtin");
extern fn shelf_runtime_vfs_extract_items([*]const u8, usize, u32, u32, *const fn (?*anyopaque) callconv(.c) u32, ?*anyopaque) c_int;
extern fn shelf_runtime_vfs_materialize([*]const u8, usize, [*]const u8, usize, *const fn (?*anyopaque) callconv(.c) u32, ?*anyopaque) c_int;
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");
const ui = @import("pulse_ui_model");
const writable = @import("runtime_vfs_writable.zig");

pub const Kind = enum { preview, column, badge, vfs };
pub const default_limit: u32 = 1024 * 1024;
const extension = ".shelf-action";
const Table = union(enum) {
    none,
    preview: raw.PulsePreviewV1,
    columns: raw.PulseColumnsV1,
    vfs: raw.PulseVfsV1,
};

pub const Native = struct {
    table: Table = .none,
    id: u64 = 0,
    unresolved: bool = false,
    active: std.atomic.Value(bool) = .init(false),
    value: u32 = 0,
    writable_id: u64 = 0,

    pub fn register(self: *Native, host: host_mod.Host, kind: Kind, logical: u32, title: []const u8, value: u32, write_enabled: bool) bool {
        if (self.id != 0 or self.unresolved or logical == 0) return false;
        self.value = value;
        var name_buf: [64]u8 = undefined;
        var id: u64 = 0;
        const status = switch (kind) {
            .preview => blk: {
                const t = host.sdk(.preview_v1) catch return false;
                const create = t.register_provider orelse return false;
                if (t.unregister_provider == null) return false;
                self.table = .{ .preview = t };
                var desc = std.mem.zeroes(raw.PulsePreviewProvider);
                desc.size = @sizeOf(raw.PulsePreviewProvider);
                desc.extension = abi.view(extension);
                desc.callback = &preview;
                desc.user = self;
                break :blk create(t.context, &desc, &id);
            },
            .column, .badge => blk: {
                const t = host.sdk(.columns_v1) catch return false;
                if (t.unregister == null or t.invalidate == null) return false;
                self.table = .{ .columns = t };
                const name = std.fmt.bufPrint(&name_buf, "shelf.lua.{s}.{d}", .{ @tagName(kind), logical }) catch return false;
                if (kind == .column) {
                    const create = t.register_column orelse return false;
                    var desc = std.mem.zeroes(raw.PulseColumnDesc);
                    desc.size = @sizeOf(raw.PulseColumnDesc);
                    desc.applies_to = @intCast(raw.PULSE_COLUMN_APPLIES_FILES);
                    desc.id = abi.view(name);
                    desc.title = abi.view(title);
                    desc.width_dip = 160;
                    desc.query = &column;
                    desc.user = self;
                    break :blk create(t.context, &desc, &id);
                }
                const create = t.register_badge orelse return false;
                var desc = std.mem.zeroes(raw.PulseBadgeDesc);
                desc.size = @sizeOf(raw.PulseBadgeDesc);
                desc.applies_to = @intCast(raw.PULSE_COLUMN_APPLIES_FILES);
                desc.id = abi.view(name);
                desc.title = abi.view(title);
                desc.query = &badge;
                desc.user = self;
                break :blk create(t.context, &desc, &id);
            },
            .vfs => blk: {
                const t = host.sdk(.vfs_v1) catch return false;
                const create = t.register_mount orelse return false;
                if (t.unregister_mount == null or t.invalidate_path == null or t.open_path == null) return false;
                self.writable_id = writable.reserve(value, write_enabled);
                if (self.writable_id == 0) return false;
                const name = std.fmt.bufPrint(&name_buf, "shelf-{s}-{d}", .{ if (write_enabled) "write" else "read", self.writable_id }) catch return false;
                self.table = .{ .vfs = t };
                var desc = std.mem.zeroes(raw.PulseVfsMountDesc);
                desc.size = @sizeOf(raw.PulseVfsMountDesc);
                desc.capabilities = @intCast(raw.PULSE_VFS_CAP_LIST_DIR | raw.PULSE_VFS_CAP_STAT | raw.PULSE_VFS_CAP_READONLY | raw.PULSE_VFS_CAP_EXTRACT_FILE | raw.PULSE_VFS_CAP_EXTRACT_ITEMS);
                desc.mount_id = abi.view(name);
                desc.display_name = abi.view(title);
                desc.list_dir = &listDir;
                desc.stat = &stat;
                desc.extract_file = &extractFile;
                desc.extract_items = &extractItems;
                if (write_enabled) {
                    desc.capabilities = @intCast(raw.PULSE_VFS_CAP_LIST_DIR | raw.PULSE_VFS_CAP_STAT | raw.PULSE_VFS_CAP_EXTRACT_FILE | raw.PULSE_VFS_CAP_EXTRACT_ITEMS | raw.PULSE_VFS_CAP_MODIFY);
                    desc.list_dir = &writable.listDir;
                    desc.stat = &writable.stat;
                    desc.extract_file = &writable.extractFile;
                    desc.extract_items = &writable.extractItems;
                    desc.modify = &writable.modify;
                }
                // No Instance pointer; writable callbacks resolve a nonreused
                // DLL-scoped registry key, revoked before native unregister.
                break :blk create(t.context, &desc, &id);
            },
        };
        if (status != abi.ok) return false;
        if (id == 0) {
            self.unresolved = true;
            return false;
        }
        self.id = id;
        return true;
    }

    pub fn activate(self: *Native) bool {
        if (self.id == 0 or self.unresolved) return false;
        if (self.writable_id != 0 and !writable.activate(self.writable_id)) return false;
        self.active.store(true, .release);
        return true;
    }

    pub fn pause(self: *Native) void {
        self.active.store(false, .release);
        if (self.writable_id != 0) {
            writable.drop(self.writable_id);
            self.writable_id = 0;
        }
    }

    pub fn retire(self: *Native) bool {
        self.pause();
        if (self.unresolved) return false;
        if (self.id == 0) return true;
        const status = switch (self.table) {
            .none => return false,
            .preview => |t| (t.unregister_provider orelse return false)(t.context, self.id),
            .columns => |t| (t.unregister orelse return false)(t.context, self.id),
            .vfs => |t| (t.unregister_mount orelse return false)(t.context, self.id),
        };
        // STATE from preview explicitly means a callback is still running.
        // No ambiguous result authorizes reuse of this storage.
        if (status != abi.ok) return false;
        self.id = 0;
        self.table = .none;
        return true;
    }

    pub fn refresh(self: *Native) bool {
        if (!self.active.load(.acquire) or self.id == 0) return false;
        const status = switch (self.table) {
            .columns => |t| (t.invalidate orelse return false)(t.context, self.id, abi.view("")),
            .vfs => |t| (t.invalidate_path orelse return false)(t.context, self.id, abi.view("")),
            else => return false,
        };
        return status == abi.ok;
    }

    pub fn navigate(self: *Native) bool {
        if (!self.active.load(.acquire) or self.id == 0) return false;
        const t = switch (self.table) {
            .vfs => |table| table,
            else => return false,
        };
        return (t.open_path orelse return false)(t.context, self.id, abi.view(""), @intCast(raw.PULSE_VFS_OPEN_NEW_TAB)) == abi.ok;
    }

    fn preview(user: ?*anyopaque, req: [*c]const raw.PulsePreviewRequest) callconv(.c) abi.Status {
        const self: *Native = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (!self.active.load(.acquire)) return abi.error_state;
        if (req == null or req[0].size < @sizeOf(raw.PulsePreviewRequest) or req[0].purpose != raw.PULSE_PREVIEW_PURPOSE_PREVIEW) return abi.error_argument;
        const cancelled = req[0].cancelled orelse return abi.error_argument;
        const publish = req[0].publish orelse return abi.error_argument;
        if (cancelled(req[0].context) != 0) return abi.error_state;
        var label: [96]u8 = undefined;
        const text = std.fmt.bufPrint(&label, "Smart Shelf action definition - {d} bytes. Metadata only.", .{req[0].size_bytes}) catch return abi.error_argument;
        var root = ui.node(ui.NodeKind.stack);
        root.id = abi.view("shelf.preview.root");
        var child = ui.text(text);
        child.id = abi.view("shelf.preview.metadata");
        const children = [_]ui.Node{child};
        ui.withChildren(&root, &children);
        var tree = std.mem.zeroes(ui.Tree);
        tree.size = @sizeOf(ui.Tree);
        tree.root = &root;
        var result = std.mem.zeroes(raw.PulsePreviewResult);
        result.size = @sizeOf(raw.PulsePreviewResult);
        result.kind = @intCast(raw.PULSE_PREVIEW_UI_MODEL);
        result.format = abi.view("Smart Shelf metadata");
        result.model = &tree;
        if (!self.active.load(.acquire) or cancelled(req[0].context) != 0) return abi.error_state;
        return publish(req[0].context, &result);
    }

    fn column(user: ?*anyopaque, batch: [*c]const raw.PulseColumnBatch) callconv(.c) abi.Status {
        return query(user, batch, false);
    }

    fn badge(user: ?*anyopaque, batch: [*c]const raw.PulseColumnBatch) callconv(.c) abi.Status {
        return query(user, batch, true);
    }

    fn query(user: ?*anyopaque, batch: [*c]const raw.PulseColumnBatch, is_badge: bool) abi.Status {
        const self: *Native = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (!self.active.load(.acquire)) return abi.error_state;
        if (batch == null or batch[0].size < @sizeOf(raw.PulseColumnBatch) or batch[0].count == 0 or batch[0].count > 64 or batch[0].items == null) return abi.error_argument;
        const cancelled = batch[0].is_cancelled orelse return abi.error_argument;
        if (if (is_badge) batch[0].set_badge == null else batch[0].set_text == null) return abi.error_argument;
        for (0..batch[0].count) |index| {
            if (!self.active.load(.acquire) or cancelled(batch[0].context) != 0) return abi.error_state;
            const item = batch[0].items[index];
            if (item.size < @sizeOf(raw.PulseColumnItem)) return abi.error_argument;
            if (item.flags & @as(u32, @intCast(raw.PULSE_COLUMN_ITEM_DIRECTORY)) != 0) continue;
            const above = item.size_bytes > self.value;
            if (is_badge) {
                if (!above) continue;
                var result = std.mem.zeroes(raw.PulseBadgeValue);
                result.size = @sizeOf(raw.PulseBadgeValue);
                result.tone = @intCast(raw.PULSE_COLUMN_TONE_WARNING);
                result.icon = abi.view("warn");
                const status = batch[0].set_badge.?(batch[0].context, @intCast(index), &result);
                if (status != abi.ok) return status;
            } else {
                var label: [64]u8 = undefined;
                const text = std.fmt.bufPrint(&label, "{d} / {d} B", .{ item.size_bytes, self.value }) catch return abi.error_argument;
                var result = std.mem.zeroes(raw.PulseColumnValue);
                result.size = @sizeOf(raw.PulseColumnValue);
                result.tone = @intCast(if (above) raw.PULSE_COLUMN_TONE_WARNING else raw.PULSE_COLUMN_TONE_DEFAULT);
                result.text = abi.view(text);
                const status = batch[0].set_text.?(batch[0].context, @intCast(index), &result);
                if (status != abi.ok) return status;
            }
        }
        return abi.ok;
    }
};

// Immutable, canonical scalar metadata encoded in a unique mount ID. These
// callbacks do not consult owner state or dereference userdata, even if the
// host has not drained an in-flight callback after unregister_mount.
fn readonlyId(mount: abi.StringView) ?u64 {
    const name = abi.slice(mount) orelse return null;
    const prefix = "shelf-read-";
    if (!std.mem.startsWith(u8, name, prefix) or name.len > prefix.len + 20) return null;
    const suffix = name[prefix.len..];
    if (suffix.len == 0 or suffix[0] == '0') return null;
    for (suffix) |ch| {
        if (!std.ascii.isDigit(ch)) return null;
    }
    return std.fmt.parseInt(u64, suffix, 10) catch null;
}

const ReadGuard = struct {
    id: u64,
    cancel: [*c]const raw.PulseVfsCancelToken,

    fn check(user: ?*anyopaque) callconv(.c) u32 {
        const self: *const ReadGuard = @ptrCast(@alignCast(user orelse return 1));
        if (self.cancel == null or writable.readonlyValue(self.id) == null) return 1;
        const cancelled = self.cancel[0].is_cancelled orelse return 1;
        return cancelled(self.cancel[0].context);
    }
};

fn vfsRead(mount: abi.StringView, rel: abi.StringView, emit: raw.PulseVfsEmitEntryFn, ctx: ?*anyopaque, cancel: [*c]const raw.PulseVfsCancelToken, is_stat: bool) abi.Status {
    const id = readonlyId(mount) orelse return abi.error_argument;
    const value = writable.readonlyValue(id) orelse return abi.error_state;
    return vfsReadValue(value, rel, emit, ctx, cancel, is_stat, id);
}

fn vfsReadValue(value: u32, rel: abi.StringView, emit: raw.PulseVfsEmitEntryFn, ctx: ?*anyopaque, cancel: [*c]const raw.PulseVfsCancelToken, is_stat: bool, id: u64) abi.Status {
    if (rel.length != 0 and rel.data == null) return abi.error_argument;
    const path = abi.slice(rel) orelse @as([]const u8, "");
    if (path.len > 32 or cancel == null) return abi.error_argument;
    const cancelled = cancel[0].is_cancelled orelse return abi.error_argument;
    const publish = emit orelse return abi.error_argument;
    if (cancelled(cancel[0].context) != 0 or (id != 0 and writable.readonlyValue(id) == null)) return abi.error_state;
    var buf: [32]u8 = undefined;
    const name = std.fmt.bufPrint(&buf, "value-{d}", .{value}) catch return abi.error_argument;
    const child = std.mem.eql(u8, path, name);
    const file = std.mem.eql(u8, path, "value.txt");
    if (is_stat and !child and !file) return abi.error_unavailable;
    if (!is_stat and child) return abi.ok;
    if (!is_stat and path.len != 0) return abi.error_argument;
    var entry = std.mem.zeroes(raw.PulseVfsEntry);
    entry.size = @sizeOf(raw.PulseVfsEntry);
    if (!is_stat or child) {
        entry.flags = @intCast(raw.PULSE_VFS_ENTRY_DIRECTORY | raw.PULSE_VFS_ENTRY_READONLY);
        entry.name = abi.view(name);
        entry.type_text = abi.view("Smart Shelf scalar snapshot");
        if (cancelled(cancel[0].context) != 0 or (id != 0 and writable.readonlyValue(id) == null) or publish(ctx, &entry) == 0) return abi.error_state;
    }
    if (!is_stat or file) {
        var text_buf: [16]u8 = undefined;
        const content = std.fmt.bufPrint(&text_buf, "{d}\n", .{value}) catch return abi.error_argument;
        entry.flags = @intCast(raw.PULSE_VFS_ENTRY_READONLY);
        entry.name = abi.view("value.txt");
        entry.type_text = abi.view("Text");
        entry.size_bytes = content.len;
        if (cancelled(cancel[0].context) != 0 or (id != 0 and writable.readonlyValue(id) == null) or publish(ctx, &entry) == 0) return abi.error_state;
    }
    return abi.ok;
}

fn extractFile(_: ?*anyopaque, mount: abi.StringView, rel: abi.StringView, dest: abi.StringView, cancel: [*c]const raw.PulseVfsCancelToken) callconv(.c) abi.Status {
    const id = readonlyId(mount) orelse return abi.error_argument;
    const value = writable.readonlyValue(id) orelse return abi.error_state;
    if (!std.mem.eql(u8, abi.slice(rel) orelse return abi.error_argument, "value.txt")) return abi.error_argument;
    const path = abi.slice(dest) orelse return abi.error_argument;
    if (path.len == 0 or path.len > 960 or cancel == null) return abi.error_argument;
    const cancelled = cancel[0].is_cancelled orelse return abi.error_argument;
    if (cancelled(cancel[0].context) != 0) return abi.error_state;
    var buf: [16]u8 = undefined;
    const content = std.fmt.bufPrint(&buf, "{d}\n", .{value}) catch return abi.error_argument;
    if (comptime builtin.os.tag != .windows or builtin.is_test) return abi.error_unavailable;
    var guard: ReadGuard = .{ .id = id, .cancel = cancel };
    if (shelf_runtime_vfs_materialize(path.ptr, path.len, content.ptr, content.len, &ReadGuard.check, &guard) != 1) return abi.error_state;
    return abi.ok;
}

// Entire selection is validated before creating any destination entry.
fn batchMask(value: u32, rel_paths: [*c]const abi.StringView, count: u32) ?u32 {
    if (rel_paths == null or count == 0 or count > 2) return null;
    var name_buf: [32]u8 = undefined;
    const folder = std.fmt.bufPrint(&name_buf, "value-{d}", .{value}) catch return null;
    var mask: u32 = 0;
    for (0..count) |i| {
        const path = abi.slice(rel_paths[i]) orelse return null;
        const bit: u32 = if (std.mem.eql(u8, path, "value.txt")) 1 else if (std.mem.eql(u8, path, folder)) 2 else return null;
        if (mask & bit != 0) return null;
        mask |= bit;
    }
    return mask;
}

fn extractItems(_: ?*anyopaque, mount: abi.StringView, rel_paths: [*c]const abi.StringView, count: u32, dest: abi.StringView, op: [*c]const raw.PulseVfsOperation) callconv(.c) abi.Status {
    const id = readonlyId(mount) orelse return abi.error_argument;
    const value = writable.readonlyValue(id) orelse return abi.error_state;
    const mask = batchMask(value, rel_paths, count) orelse return abi.error_argument;
    const path = abi.slice(dest) orelse return abi.error_argument;
    if (path.len == 0 or path.len > 960 or op == null or op[0].size < @sizeOf(raw.PulseVfsOperation) or op[0].cancel == null) return abi.error_argument;
    const cancel = op[0].cancel;
    const cancelled = cancel[0].is_cancelled orelse return abi.error_argument;
    if (cancelled(cancel[0].context) != 0) return abi.error_state;
    if (comptime builtin.os.tag != .windows or builtin.is_test) return abi.error_unavailable;
    var guard: ReadGuard = .{ .id = id, .cancel = cancel };
    if (shelf_runtime_vfs_extract_items(path.ptr, path.len, value, mask, &ReadGuard.check, &guard) != 1) {
        if (op[0].message) |message| message(op[0].context, abi.view("Smart Shelf extraction refused or incomplete; destination entries are never overwritten."));
        return abi.error_state;
    }
    if (op[0].progress) |progress| {
        var buf: [16]u8 = undefined;
        const content = std.fmt.bufPrint(&buf, "{d}\n", .{value}) catch unreachable;
        const bytes: u64 = if (mask & 1 != 0) content.len else 0;
        const done = raw.PulseVfsProgress{ .size = @sizeOf(raw.PulseVfsProgress), .completed_bytes = bytes, .total_bytes = bytes, .completed_items = count, .total_items = count };
        progress(op[0].context, &done);
    }
    return abi.ok;
}

fn listDir(_: ?*anyopaque, mount: abi.StringView, rel: abi.StringView, emit: raw.PulseVfsEmitEntryFn, ctx: ?*anyopaque, cancel: [*c]const raw.PulseVfsCancelToken) callconv(.c) abi.Status {
    return vfsRead(mount, rel, emit, ctx, cancel, false);
}

fn stat(_: ?*anyopaque, mount: abi.StringView, rel: abi.StringView, emit: raw.PulseVfsEmitEntryFn, ctx: ?*anyopaque, cancel: [*c]const raw.PulseVfsCancelToken) callconv(.c) abi.Status {
    return vfsRead(mount, rel, emit, ctx, cancel, true);
}

const Fixture = struct {
    cancelled: bool = false,
    busy: bool = false,
    published: u32 = 0,

    fn cancel(user: ?*anyopaque) callconv(.c) u32 {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return 1));
        return @intFromBool(self.cancelled);
    }
    fn remove(user: ?*anyopaque, id: u64) callconv(.c) abi.Status {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (id != 9) return abi.error_argument;
        return if (self.busy) abi.error_state else abi.ok;
    }
    fn publishPreview(user: ?*anyopaque, result: [*c]const raw.PulsePreviewResult) callconv(.c) abi.Status {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (result == null or result[0].kind != raw.PULSE_PREVIEW_UI_MODEL or result[0].model == null or result[0].model[0].command_count != 0) return abi.error_argument;
        self.published += 1;
        return abi.ok;
    }
    fn setText(user: ?*anyopaque, index: u32, value: [*c]const raw.PulseColumnValue) callconv(.c) abi.Status {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (index != 0 or value == null or value[0].tone != raw.PULSE_COLUMN_TONE_WARNING or !std.mem.eql(u8, abi.slice(value[0].text) orelse return abi.error_argument, "42 / 10 B")) return abi.error_argument;
        self.published += 1;
        return abi.ok;
    }
    fn setBadge(user: ?*anyopaque, index: u32, value: [*c]const raw.PulseBadgeValue) callconv(.c) abi.Status {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (index != 0 or value == null or !std.mem.eql(u8, abi.slice(value[0].icon) orelse return abi.error_argument, "warn")) return abi.error_argument;
        self.published += 1;
        return abi.ok;
    }
    fn emit(user: ?*anyopaque, entry: [*c]const raw.PulseVfsEntry) callconv(.c) u32 {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return 0));
        if (entry == null) return 0;
        const name = abi.slice(entry[0].name) orelse return 0;
        if (!std.mem.eql(u8, name, "value-42") and !(std.mem.eql(u8, name, "value.txt") and entry[0].size_bytes == 3)) return 0;
        self.published += 1;
        return 1;
    }
};

test "preview callback never publishes after cancellation or retirement; busy removal retains userdata" {
    var fixture: Fixture = .{};
    var table = std.mem.zeroes(raw.PulsePreviewV1);
    table.context = &fixture;
    table.unregister_provider = &Fixture.remove;
    var provider: Native = .{ .table = .{ .preview = table }, .id = 9 };
    try std.testing.expect(provider.activate());
    var req = std.mem.zeroes(raw.PulsePreviewRequest);
    req.size = @sizeOf(raw.PulsePreviewRequest);
    req.context = &fixture;
    req.size_bytes = 42;
    req.cancelled = &Fixture.cancel;
    req.publish = &Fixture.publishPreview;
    try std.testing.expectEqual(abi.ok, Native.preview(&provider, &req));
    fixture.cancelled = true;
    try std.testing.expectEqual(abi.error_state, Native.preview(&provider, &req));
    fixture.cancelled = false;
    fixture.busy = true;
    try std.testing.expect(!provider.retire());
    try std.testing.expectEqual(@as(u64, 9), provider.id);
    try std.testing.expectEqual(abi.error_state, Native.preview(&provider, &req));
    fixture.busy = false;
    try std.testing.expect(provider.retire());
    try std.testing.expectEqual(@as(u32, 1), fixture.published);
}

test "column and badge use only bounded host metadata" {
    var fixture: Fixture = .{};
    var provider: Native = .{ .id = 9, .value = 10 };
    try std.testing.expect(provider.activate());
    var item = std.mem.zeroes(raw.PulseColumnItem);
    item.size = @sizeOf(raw.PulseColumnItem);
    item.size_bytes = 42;
    var batch = std.mem.zeroes(raw.PulseColumnBatch);
    batch.size = @sizeOf(raw.PulseColumnBatch);
    batch.count = 1;
    batch.items = &item;
    batch.context = &fixture;
    batch.is_cancelled = &Fixture.cancel;
    batch.set_text = &Fixture.setText;
    batch.set_badge = &Fixture.setBadge;
    try std.testing.expectEqual(abi.ok, Native.column(&provider, &batch));
    try std.testing.expectEqual(abi.ok, Native.badge(&provider, &batch));
    batch.count = 65;
    try std.testing.expectEqual(abi.error_argument, Native.column(&provider, &batch));
    batch.count = 1;
    provider.pause();
    try std.testing.expectEqual(abi.error_state, Native.badge(&provider, &batch));
    try std.testing.expectEqual(@as(u32, 2), fixture.published);
}

test "read-only VFS metadata and revoked mount admission" {
    var fixture: Fixture = .{};
    const cancel = raw.PulseVfsCancelToken{ .context = &fixture, .is_cancelled = &Fixture.cancel };
    const id = abi.view("shelf-read-1");
    try std.testing.expectEqual(@as(?u64, 1), readonlyId(id));
    try std.testing.expect(readonlyId(abi.view("shelf-read-01")) == null);
    try std.testing.expect(readonlyId(abi.view("shelf-write-1")) == null);
    try std.testing.expectEqual(abi.error_state, listDir(null, id, abi.view(""), &Fixture.emit, &fixture, &cancel));
    try std.testing.expectEqual(abi.error_state, extractFile(null, id, abi.view("value.txt"), abi.view("ignored"), &cancel));
    try std.testing.expectEqual(abi.ok, vfsReadValue(42, abi.view(""), &Fixture.emit, &fixture, &cancel, false, 0));
    try std.testing.expectEqual(abi.ok, vfsReadValue(42, abi.view("value-42"), &Fixture.emit, &fixture, &cancel, false, 0));
    try std.testing.expectEqual(abi.ok, vfsReadValue(42, abi.view("value-42"), &Fixture.emit, &fixture, &cancel, true, 0));
    try std.testing.expectEqual(abi.ok, vfsReadValue(42, abi.view("value.txt"), &Fixture.emit, &fixture, &cancel, true, 0));
    try std.testing.expectEqual(abi.error_argument, vfsReadValue(42, abi.view("../value-42"), &Fixture.emit, &fixture, &cancel, false, 0));
    fixture.cancelled = true;
    try std.testing.expectEqual(abi.error_state, vfsReadValue(42, abi.view(""), &Fixture.emit, &fixture, &cancel, false, 0));
    try std.testing.expectEqual(@as(u32, 4), fixture.published);
}

test "VFS bulk selection admits only distinct existing siblings" {
    const both = [_]abi.StringView{ abi.view("value.txt"), abi.view("value-42") };
    try std.testing.expectEqual(@as(?u32, 3), batchMask(42, &both, both.len));
    try std.testing.expectEqual(@as(?u32, 1), batchMask(42, &both, 1));
    try std.testing.expect(batchMask(43, &both, both.len) == null);
    const duplicate = [_]abi.StringView{ both[0], both[0] };
    try std.testing.expect(batchMask(42, &duplicate, duplicate.len) == null);
    const traversal = [_]abi.StringView{abi.view("../value.txt")};
    try std.testing.expect(batchMask(42, &traversal, traversal.len) == null);
    try std.testing.expect(batchMask(42, null, 1) == null);
}
