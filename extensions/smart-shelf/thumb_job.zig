//! Host-managed background job for loading up to 4 visible Smart Shelf file
//! icons/thumbnails via Windows IShellItemImageFactory without blocking UI.
const std = @import("std");
const builtin = @import("builtin");
const raw = @import("pulse_raw");

pub const max_slots: usize = 4;
pub const thumb_size: u32 = 32;
pub const thumb_bytes: usize = thumb_size * thumb_size * 4;
pub const max_path_bytes: usize = 512;

pub const Batch = extern struct {
    valid: [max_slots]u32 = @splat(0),
    bgra: [max_slots][thumb_bytes]u8 = @splat(@splat(0)),
};

pub fn windowStart(selected_zero_based: usize, total: usize) usize {
    if (total <= max_slots) return 0;
    const clamped = @min(selected_zero_based, total - 1);
    const max_start = total - max_slots;
    return @min(clamped - (clamped % max_slots), max_start);
}

pub const Job = struct {
    count: u32 = 0,
    key_hash: u64 = 0,
    paths: [max_slots][max_path_bytes]u8 = @splat(@splat(0)),
    lens: [max_slots]usize = @splat(0),
    cancelled: std.atomic.Value(bool) = std.atomic.Value(bool).init(false),
    ok: bool = false,
    batch: Batch = .{},

    pub fn prepare(self: *Job, key_hash: u64, slices: []const []const u8) void {
        self.key_hash = key_hash;
        self.cancelled.store(false, .release);
        self.ok = false;
        self.count = @intCast(@min(slices.len, max_slots));
        for (0..max_slots) |i| {
            self.lens[i] = 0;
            self.batch.valid[i] = 0;
            if (i < self.count) {
                const s = slices[i];
                if (s.len > 0 and s.len <= max_path_bytes) {
                    @memcpy(self.paths[i][0..s.len], s);
                    self.lens[i] = s.len;
                }
            }
        }
    }

    pub fn cancel(user: ?*anyopaque, _: u64) callconv(.c) void {
        const self: *Job = @ptrCast(@alignCast(user orelse return));
        self.cancelled.store(true, .release);
    }

    fn isCancelled(user: ?*anyopaque) callconv(.c) c_int {
        const self: *const Job = @ptrCast(@alignCast(user orelse return 1));
        return @intFromBool(self.cancelled.load(.acquire));
    }

    pub fn runSilent(user: ?*anyopaque) callconv(.c) void {
        const self: *Job = @ptrCast(@alignCast(user orelse return));
        if (self.cancelled.load(.acquire)) return;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        var ptrs: [max_slots][*]const u8 = undefined;
        for (0..max_slots) |i| ptrs[i] = &self.paths[i];
        const ok = shelf_thumb_load_batch(&ptrs, &self.lens, self.count, &self.batch, &isCancelled, self) != 0;
        if (self.cancelled.load(.acquire)) return;
        self.ok = ok;
    }

    pub fn work(user: ?*anyopaque, ctx: [*c]const raw.PulseTaskContext) callconv(.c) u32 {
        const self: *Job = @ptrCast(@alignCast(user orelse return raw.PULSE_TASK_FAILED));
        if (ctx == null) return raw.PULSE_TASK_FAILED;
        if (self.cancelled.load(.acquire) or (if (ctx[0].cancelled) |check| check(ctx[0].context) != 0 else false)) {
            return raw.PULSE_TASK_CANCELLED;
        }
        runSilent(user);
        return if (self.cancelled.load(.acquire)) raw.PULSE_TASK_CANCELLED else raw.PULSE_TASK_COMPLETED;
    }
};

extern fn shelf_thumb_load_batch([*]const [*]const u8, [*]const usize, u32, *Batch, *const fn (?*anyopaque) callconv(.c) c_int, ?*anyopaque) c_int;

test "shelf window start paginates cleanly in 4-card pages" {
    try std.testing.expectEqual(@as(usize, 0), windowStart(0, 3));
    try std.testing.expectEqual(@as(usize, 0), windowStart(2, 6));
    try std.testing.expectEqual(@as(usize, 2), windowStart(4, 6));
    try std.testing.expectEqual(@as(usize, 4), windowStart(5, 10));
    try std.testing.expectEqual(@as(usize, 6), windowStart(9, 10));
}
