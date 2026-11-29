//! Host-owned profile work; no UI calls or borrowed picker pointers on workers.
const std = @import("std");
const abi = @import("pulse_abi");
const raw = @import("pulse_raw");
const progress = @import("pulse_task_progress");
const native = @import("win32_surface.zig");
const profile = @import("profile.zig");

pub const Job = struct {
    path: [32768]u8 = undefined,
    path_len: usize = 0,
    bytes: [profile.capacity]u8 = undefined,
    len: usize = 0,
    exporting: bool = false,
    cancelled: std.atomic.Value(bool) = .init(false),

    pub fn prepare(self: *Job, path: []const u8, data: ?[]const u8) bool {
        if (path.len == 0 or path.len > self.path.len) return false;
        if (data) |value| {
            if (value.len == 0 or value.len > self.bytes.len) return false;
            @memcpy(self.bytes[0..value.len], value);
        }
        @memcpy(self.path[0..path.len], path);
        self.path_len = path.len;
        self.exporting = data != null;
        self.len = if (data) |value| value.len else self.bytes.len;
        self.cancelled.store(false, .release);
        return true;
    }

    pub fn work(user: ?*anyopaque, ctx: [*c]const raw.PulseTaskContext) callconv(.c) u32 {
        const self: *Job = @ptrCast(@alignCast(user orelse return raw.PULSE_TASK_FAILED));
        if (ctx == null) return raw.PULSE_TASK_FAILED;
        if (self.cancelled.load(.acquire) or (if (ctx[0].cancelled) |check| check(ctx[0].context) != 0 else false)) return raw.PULSE_TASK_CANCELLED;
        _ = progress.report(ctx, "Smart Shelf profile", 0, 0);
        self.len = native.fileProfile(self.path[0..self.path_len], self.bytes[0..self.len], self.exporting) orelse {
            _ = progress.reportFailure(ctx, "Profile file unavailable or invalid; existing destination not overwritten");
            return raw.PULSE_TASK_FAILED;
        };
        // A successful create is not rolled back on a late cancel.
        if (!self.exporting and self.cancelled.load(.acquire)) return raw.PULSE_TASK_CANCELLED;
        _ = progress.report(ctx, "Profile file operation completed", 0, 100);
        return raw.PULSE_TASK_COMPLETED;
    }

    pub fn cancel(user: ?*anyopaque, _: u64) callconv(.c) void {
        const self: *Job = @ptrCast(@alignCast(user orelse return));
        self.cancelled.store(true, .release);
    }
};

test "profile work owns path and bytes before picker callback returns" {
    const j = try std.testing.allocator.create(Job);
    defer std.testing.allocator.destroy(j);
    j.* = .{};
    var path = [_]u8{ 'C', ':', '\\', 'x' };
    var bytes = [_]u8{ 'a', 'b' };
    try std.testing.expect(j.prepare(&path, &bytes));
    path[3] = 'z';
    bytes[0] = 'c';
    try std.testing.expectEqualStrings("C:\\x", j.path[0..j.path_len]);
    try std.testing.expectEqualStrings("ab", j.bytes[0..j.len]);
}
