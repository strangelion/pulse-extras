//! Worker callbacks for the explicitly approved, flat writable scalar mount.
//! No Instance pointer, raw Lua callbacks or retained host-borrowed data.
const std = @import("std");
const builtin = @import("builtin");
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
const File = extern struct {
    present: u32 = 0,
    value: u32 = 0,
    name: [32]u8 = @splat(0),
};
const State = extern struct {
    revision: u64 = 0,
    current: File = .{},
    undo: File = .{},
    has_undo: u32 = 0,
};
const Cancel = *const fn (?*anyopaque) callconv(.c) u32;
extern fn shelf_vfs_writable_reserve(u32, c_int) u64;
extern fn shelf_vfs_readonly_value(u64, *u32) c_int;
extern fn shelf_vfs_writable_activate(u64) c_int;
extern fn shelf_vfs_writable_drop(u64) void;
extern fn shelf_vfs_writable_load(u64, *State) c_int;
extern fn shelf_vfs_writable_commit(u64, u64, *const File, c_int) c_int;
extern fn shelf_vfs_read_scalar([*]const u8, usize, *u32) c_int;
extern fn shelf_runtime_vfs_materialize([*]const u8, usize, [*]const u8, usize, Cancel, ?*anyopaque) c_int;

pub fn reserve(value: u32, write_enabled: bool) u64 {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return 0;
    return shelf_vfs_writable_reserve(value, @intFromBool(write_enabled));
}
pub fn activate(id: u64) bool {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
    return shelf_vfs_writable_activate(id) == 1;
}
pub fn drop(id: u64) void {
    if (comptime builtin.os.tag == .windows and !builtin.is_test) shelf_vfs_writable_drop(id);
}
pub fn readonlyValue(id: u64) ?u32 {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    var value: u32 = 0;
    return if (shelf_vfs_readonly_value(id, &value) == 1) value else null;
}
fn load(id: u64) ?State {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    var state: State = .{};
    return if (shelf_vfs_writable_load(id, &state) == 1) state else null;
}

fn mountId(mount: abi.StringView) ?u64 {
    const name = abi.slice(mount) orelse return null;
    const prefix = "shelf-write-";
    if (!std.mem.startsWith(u8, name, prefix) or name.len > prefix.len + 20) return null;
    const suffix = name[prefix.len..];
    if (suffix.len == 0 or suffix[0] == '0') return null;
    for (suffix) |ch| {
        if (!std.ascii.isDigit(ch)) return null;
    }
    const id = std.fmt.parseInt(u64, suffix, 10) catch return null;
    return if (id != 0) id else null;
}

fn validName(name: []const u8) bool {
    if (name.len < 9 or name.len >= 32 or !std.mem.startsWith(u8, name, "value") or !std.mem.endsWith(u8, name, ".txt")) return false;
    if (name.len == 9) return true;
    if (name.len < 11 or name[5] != '-') return false;
    for (name[6 .. name.len - 4]) |ch| {
        if (!((ch >= 'a' and ch <= 'z') or std.ascii.isDigit(ch) or ch == '_')) return false;
    }
    return true;
}
fn fileName(file: *const File) []const u8 {
    return file.name[0..(std.mem.indexOfScalar(u8, &file.name, 0) orelse file.name.len)];
}
fn matches(file: *const File, name: []const u8) bool {
    return file.present == 1 and std.mem.eql(u8, fileName(file), name);
}
fn newFile(name: []const u8, value: u32) ?File {
    if (!validName(name)) return null;
    var file: File = .{ .present = 1, .value = value };
    @memcpy(file.name[0..name.len], name);
    return file;
}
fn cancelled(cancel: [*c]const raw.PulseVfsCancelToken) bool {
    if (cancel == null) return true;
    const check = cancel[0].is_cancelled orelse return true;
    return check(cancel[0].context) != 0;
}
fn empty(view: abi.StringView) bool {
    return view.length == 0;
}
fn list(mount: abi.StringView, rel: abi.StringView, emit: raw.PulseVfsEmitEntryFn, ctx: ?*anyopaque, cancel: [*c]const raw.PulseVfsCancelToken, stat_only: bool) abi.Status {
    const id = mountId(mount) orelse return abi.error_argument;
    if (cancelled(cancel)) return abi.error_state;
    const state = load(id) orelse return abi.error_state;
    if (stat_only) {
        const name = abi.slice(rel) orelse return abi.error_argument;
        if (!matches(&state.current, name)) return abi.error_unavailable;
    } else if (!empty(rel)) return abi.error_argument;
    if (state.current.present == 0) return abi.ok;
    const publish = emit orelse return abi.error_argument;
    var buf: [16]u8 = undefined;
    const content = std.fmt.bufPrint(&buf, "{d}\n", .{state.current.value}) catch return abi.error_argument;
    var entry = std.mem.zeroes(raw.PulseVfsEntry);
    entry.size = @sizeOf(raw.PulseVfsEntry);
    entry.name = abi.view(fileName(&state.current));
    entry.size_bytes = content.len;
    entry.type_text = abi.view("Text");
    if (cancelled(cancel) or load(id) == null or publish(ctx, &entry) == 0) return abi.error_state;
    return abi.ok;
}
pub fn listDir(_: ?*anyopaque, mount: abi.StringView, rel: abi.StringView, emit: raw.PulseVfsEmitEntryFn, ctx: ?*anyopaque, cancel: [*c]const raw.PulseVfsCancelToken) callconv(.c) abi.Status {
    return list(mount, rel, emit, ctx, cancel, false);
}
pub fn stat(_: ?*anyopaque, mount: abi.StringView, rel: abi.StringView, emit: raw.PulseVfsEmitEntryFn, ctx: ?*anyopaque, cancel: [*c]const raw.PulseVfsCancelToken) callconv(.c) abi.Status {
    return list(mount, rel, emit, ctx, cancel, true);
}

const Export = struct {
    id: u64,
    cancel: [*c]const raw.PulseVfsCancelToken,

    fn check(user: ?*anyopaque) callconv(.c) u32 {
        const self: *const Export = @ptrCast(@alignCast(user orelse return 1));
        return @intFromBool(cancelled(self.cancel) or load(self.id) == null);
    }
};
pub fn extractFile(_: ?*anyopaque, mount: abi.StringView, rel: abi.StringView, dest: abi.StringView, cancel: [*c]const raw.PulseVfsCancelToken) callconv(.c) abi.Status {
    const id = mountId(mount) orelse return abi.error_argument;
    if (cancelled(cancel)) return abi.error_state;
    const state = load(id) orelse return abi.error_state;
    const name = abi.slice(rel) orelse return abi.error_argument;
    if (!matches(&state.current, name)) return abi.error_unavailable;
    const path = abi.slice(dest) orelse return abi.error_argument;
    if (path.len == 0 or path.len > 960) return abi.error_argument;
    var text: [16]u8 = undefined;
    const content = std.fmt.bufPrint(&text, "{d}\n", .{state.current.value}) catch return abi.error_argument;
    if (comptime builtin.os.tag != .windows or builtin.is_test) return abi.error_unavailable;
    var guard: Export = .{ .id = id, .cancel = cancel };
    return if (shelf_runtime_vfs_materialize(path.ptr, path.len, content.ptr, content.len, &Export.check, &guard) == 1) abi.ok else abi.error_state;
}
pub fn extractItems(_: ?*anyopaque, mount: abi.StringView, rel: [*c]const abi.StringView, count: u32, dest: abi.StringView, op: [*c]const raw.PulseVfsOperation) callconv(.c) abi.Status {
    if (count != 1 or rel == null or op == null or op[0].size < @sizeOf(raw.PulseVfsOperation)) return abi.error_argument;
    const name = abi.slice(rel[0]) orelse return abi.error_argument;
    if (!validName(name)) return abi.error_argument;
    const dir = abi.slice(dest) orelse return abi.error_argument;
    if (dir.len == 0 or dir.len > 920) return abi.error_argument;
    var path: [960]u8 = undefined;
    const full = std.fmt.bufPrint(&path, "{s}\\{s}", .{ dir, name }) catch return abi.error_argument;
    const result = extractFile(null, mount, rel[0], abi.view(full), op[0].cancel);
    if (result == abi.ok) {
        if (op[0].progress) |progress| {
            const done = raw.PulseVfsProgress{ .size = @sizeOf(raw.PulseVfsProgress), .completed_items = 1, .total_items = 1 };
            progress(op[0].context, &done);
        }
    }
    return result;
}

// Apply a single validated change to the local transaction; PUT data is
// copied from a host-selected ordinary file before CAS. No filesystem write.
fn stage(next: *File, change: *const raw.PulseVfsChange, value: ?u32) bool {
    if (change.size < @sizeOf(raw.PulseVfsChange)) return false;
    const name = abi.slice(change.rel_path) orelse return false;
    if (!validName(name)) return false;
    switch (change.kind) {
        raw.PULSE_VFS_CHANGE_PUT => {
            if (!empty(change.new_rel_path) or (next.present != 0 and !matches(next, name))) return false;
            next.* = newFile(name, value orelse return false) orelse return false;
        },
        raw.PULSE_VFS_CHANGE_DELETE => {
            if (!matches(next, name) or !empty(change.source_path_utf8) or !empty(change.new_rel_path)) return false;
            next.* = .{};
        },
        raw.PULSE_VFS_CHANGE_RENAME => {
            if (!matches(next, name) or !empty(change.source_path_utf8)) return false;
            const new_name = abi.slice(change.new_rel_path) orelse return false;
            next.* = newFile(new_name, next.value) orelse return false;
        },
        else => return false,
    }
    return true;
}

pub fn modify(_: ?*anyopaque, mount: abi.StringView, changes: [*c]const raw.PulseVfsChange, count: u32, op: [*c]const raw.PulseVfsOperation) callconv(.c) abi.Status {
    const id = mountId(mount) orelse return abi.error_argument;
    if (changes == null or count == 0 or count > 4 or op == null or op[0].size < @sizeOf(raw.PulseVfsOperation)) return abi.error_argument;
    const cancel = op[0].cancel;
    if (cancelled(cancel)) return abi.error_state;
    const state = load(id) orelse return abi.error_state;
    var next = state.current;
    const restore = changes[0].kind == raw.PULSE_VFS_CHANGE_RESTORE;
    if (restore) {
        if (count != 1 or changes[0].size < @sizeOf(raw.PulseVfsChange) or state.has_undo != 1 or !empty(changes[0].rel_path) or !empty(changes[0].source_path_utf8) or !empty(changes[0].new_rel_path)) return abi.error_argument;
        next = state.undo;
    } else {
        for (0..count) |i| {
            if (cancelled(cancel)) return abi.error_state;
            if (changes[i].size < @sizeOf(raw.PulseVfsChange)) return abi.error_argument;
            const change = changes[i];
            var value: ?u32 = null;
            if (change.kind == raw.PULSE_VFS_CHANGE_PUT) {
                const source = abi.slice(change.source_path_utf8) orelse return abi.error_argument;
                if (source.len == 0 or source.len > 960) return abi.error_argument;
                if (comptime builtin.os.tag != .windows or builtin.is_test) return abi.error_unavailable;
                var scalar: u32 = 0;
                if (shelf_vfs_read_scalar(source.ptr, source.len, &scalar) != 1) return abi.error_argument;
                value = scalar;
            }
            if (!stage(&next, &change, value)) return abi.error_argument;
        }
    }
    if (cancelled(cancel)) return abi.error_state;
    if (comptime builtin.os.tag != .windows or builtin.is_test) return abi.error_unavailable;
    if (shelf_vfs_writable_commit(id, state.revision, &next, @intFromBool(restore)) != 1) return abi.error_state;
    return abi.ok;
}

test "writable scalar names and transaction staging" {
    var file = newFile("value.txt", 42).?;
    var change = std.mem.zeroes(raw.PulseVfsChange);
    change.size = @sizeOf(raw.PulseVfsChange);
    change.kind = raw.PULSE_VFS_CHANGE_RENAME;
    change.rel_path = abi.view("value.txt");
    change.new_rel_path = abi.view("value-new.txt");
    try std.testing.expect(stage(&file, &change, null));
    try std.testing.expect(matches(&file, "value-new.txt"));
    try std.testing.expectEqual(@as(u32, 42), file.value);
    change.rel_path = abi.view("value-new.txt");
    change.new_rel_path = abi.view("../value.txt");
    try std.testing.expect(!stage(&file, &change, null));
    try std.testing.expect(matches(&file, "value-new.txt"));
    change.kind = raw.PULSE_VFS_CHANGE_DELETE;
    change.new_rel_path = abi.view("");
    try std.testing.expect(stage(&file, &change, null));
    try std.testing.expectEqual(@as(u32, 0), file.present);
    try std.testing.expectEqual(@as(?u64, 1), mountId(abi.view("shelf-write-1")));
    try std.testing.expect(mountId(abi.view("shelf-write-01")) == null);
}
