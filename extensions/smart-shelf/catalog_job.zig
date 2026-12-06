//! Host-owned scan job; result and notification handle retained until terminal release.
const builtin = @import("builtin");
const std = @import("std");
const raw = @import("pulse_raw");
const progress = @import("pulse_task_progress");
const catalog = @import("catalog.zig");

extern fn shelf_catalog_scan([*]const u8, usize, [*]u8, usize, *?*anyopaque) usize;
extern fn shelf_catalog_dirty(?*anyopaque) c_int;
extern fn shelf_catalog_close(?*anyopaque) void;
extern fn shelf_catalog_prefs([*]u8, usize, c_int) usize;
extern fn shelf_catalog_private_dir([*]u8, usize) usize;
extern fn shelf_catalog_open_dir([*]const u8, usize) c_int;
extern fn shelf_catalog_import_file([*]const u8, usize, [*]const u8, usize, [*]u8, usize) c_int;
extern fn shelf_catalog_owner_acquire() ?*anyopaque;
extern fn shelf_catalog_owner_release(*anyopaque) void;
extern fn shelf_catalog_session_begin() c_int;
extern fn shelf_catalog_session_end() c_int;

pub const Session = enum { unavailable, clean, recovery };
fn beginSession() Session {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return .clean;
    return switch (shelf_catalog_session_begin()) {
        1 => .clean,
        2 => .recovery,
        else => .unavailable,
    };
}
fn endSession() bool {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return true;
    return shelf_catalog_session_end() == 1;
}

// Stable host-task userdata. Only this worker performs durable marker flushes.
pub const ConsentJob = struct {
    pub const Mode = enum { begin, end };
    mode: Mode = .begin,
    result: Session = .unavailable,

    pub fn work(user: ?*anyopaque, ctx: [*c]const raw.PulseTaskContext) callconv(.c) u32 {
        const self: *ConsentJob = @ptrCast(@alignCast(user orelse return raw.PULSE_TASK_FAILED));
        if (ctx == null) return raw.PULSE_TASK_FAILED;
        if (ctx[0].cancelled) |check| {
            if (check(ctx[0].context) != 0) return raw.PULSE_TASK_CANCELLED;
        }
        self.result = switch (self.mode) {
            .begin => beginSession(),
            .end => if (endSession()) .clean else .unavailable,
        };
        return if (self.result == .unavailable) raw.PULSE_TASK_FAILED else raw.PULSE_TASK_COMPLETED;
    }
};

pub const Owner = struct {
    handle: ?*anyopaque = null,

    pub fn acquire(self: *Owner) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return true;
        if (self.handle != null) return true;
        self.handle = shelf_catalog_owner_acquire();
        return self.handle != null;
    }
    pub fn release(self: *Owner) void {
        if (comptime builtin.os.tag == .windows and !builtin.is_test) {
            if (self.handle) |handle| shelf_catalog_owner_release(handle);
        }
        self.handle = null;
    }
};

pub fn dirty(watch: ?*anyopaque) bool {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
    return shelf_catalog_dirty(watch) != 0;
}
pub fn close(watch: *?*anyopaque) void {
    if (comptime builtin.os.tag == .windows and !builtin.is_test) {
        shelf_catalog_close(watch.*);
    }
    watch.* = null;
}
pub fn prefsIo(bytes: []u8, write: bool) ?usize {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    const n = shelf_catalog_prefs(bytes.ptr, bytes.len, @intFromBool(write));
    return if (n == 0 or n > bytes.len) null else n;
}
pub fn privateDir(out: []u8) ?[]const u8 {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    const n = shelf_catalog_private_dir(out.ptr, out.len);
    return if (n == 0 or n > out.len) null else out[0..n];
}
pub fn openDir(path: []const u8) bool {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
    if (path.len == 0) return false;
    return shelf_catalog_open_dir(path.ptr, path.len) != 0;
}
pub fn importFile(src: []const u8, dir: []const u8, name_out: []u8) ?[]const u8 {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    if (src.len == 0 or dir.len == 0 or name_out.len < 2) return null;
    name_out[0] = 0;
    if (shelf_catalog_import_file(src.ptr, src.len, dir.ptr, dir.len, name_out.ptr, name_out.len) == 0) return null;
    return std.mem.sliceTo(name_out, 0);
}
pub const Job = struct {
    path: [catalog.max_directory]u8 = undefined,
    path_len: usize = 0,
    data: [catalog.scan_capacity]u8 = undefined,
    len: usize = 0,
    watch: ?*anyopaque = null,
    ok: bool = false,

    pub fn prepare(self: *Job, path: []const u8) bool {
        if (path.len == 0 or path.len > self.path.len or self.watch != null) return false;
        @memcpy(self.path[0..path.len], path);
        self.path_len = path.len;
        self.len = 0;
        self.ok = false;
        return true;
    }
    pub fn runSilent(user: ?*anyopaque) callconv(.c) void {
        const self: *Job = @ptrCast(@alignCast(user orelse return));
        if (comptime builtin.os.tag == .windows and !builtin.is_test) {
            self.len = shelf_catalog_scan(self.path[0..self.path_len].ptr, self.path_len, &self.data, self.data.len, &self.watch);
            self.ok = self.len > 0 and self.len <= self.data.len;
        } else {
            self.data[0] = 1;
            self.len = 1;
            self.ok = true;
        }
    }
    pub fn work(user: ?*anyopaque, ctx: [*c]const raw.PulseTaskContext) callconv(.c) u32 {
        const self: *Job = @ptrCast(@alignCast(user orelse return raw.PULSE_TASK_FAILED));
        if (ctx == null) return raw.PULSE_TASK_FAILED;
        if (ctx[0].cancelled) |check| {
            if (check(ctx[0].context) != 0) return raw.PULSE_TASK_CANCELLED;
        }
        _ = progress.report(ctx, "Discovering action definitions", 0, 0);
        if (comptime builtin.os.tag == .windows and !builtin.is_test) {
            self.len = shelf_catalog_scan(self.path[0..self.path_len].ptr, self.path_len, &self.data, self.data.len, &self.watch);
        }
        if (ctx[0].cancelled) |check| {
            if (check(ctx[0].context) != 0) {
                close(&self.watch);
                return raw.PULSE_TASK_CANCELLED;
            }
        }
        if (self.len == 0 or self.len > self.data.len) {
            _ = progress.reportFailure(ctx, "Action directory invalid, unavailable or exceeds limits");
            return raw.PULSE_TASK_FAILED;
        }
        _ = progress.report(ctx, "Action definitions read", 0, 100);
        return raw.PULSE_TASK_COMPLETED;
    }
};

test "consent worker distinguishes cancellation from completed durability" {
    const Cancel = struct {
        fn check(_: ?*anyopaque) callconv(.c) u32 {
            return 1;
        }
    };
    var job: ConsentJob = .{};
    var ctx = std.mem.zeroes(raw.PulseTaskContext);
    ctx.cancelled = &Cancel.check;
    try std.testing.expectEqual(@as(u32, raw.PULSE_TASK_CANCELLED), ConsentJob.work(&job, &ctx));
    try std.testing.expectEqual(Session.unavailable, job.result);
    ctx.cancelled = null;
    try std.testing.expectEqual(@as(u32, raw.PULSE_TASK_COMPLETED), ConsentJob.work(&job, &ctx));
    try std.testing.expectEqual(Session.clean, job.result);
    job = .{ .mode = .end };
    try std.testing.expectEqual(@as(u32, raw.PULSE_TASK_COMPLETED), ConsentJob.work(&job, &ctx));
    try std.testing.expectEqual(Session.clean, job.result);
}
