//! Host-managed background job for Windows GSMTC live media snapshot,
//! album art decoding, and direct playback/seek commands.
//! Never runs on the Pulse owner UI thread; cancels cleanly on shutdown.
const std = @import("std");
const builtin = @import("builtin");
const raw = @import("pulse_raw");

pub const art_size: u32 = 48;
pub const art_bytes: usize = art_size * art_size * 4;

pub const Snapshot = extern struct {
    valid: u32 = 0,
    playing: u32 = 0,
    status: u32 = 0,
    art_valid: u32 = 0,
    art_w: u32 = 0,
    art_h: u32 = 0,
    art_unchanged: u32 = 0,
    reserved: u32 = 0,
    art_hash: u64 = 0,
    pos_ms: u64 = 0,
    dur_ms: u64 = 0,
    title: [64]u16 = @splat(0),
    artist: [64]u16 = @splat(0),
    art_bgra: [art_bytes]u8 = @splat(0),
};

comptime {
    if (@offsetOf(Snapshot, "art_hash") != 32 or @offsetOf(Snapshot, "title") != 56 or @offsetOf(Snapshot, "art_bgra") != 312) {
        @compileError("ShelfMediaSnapshot ABI mismatch with media_win32.c");
    }
}

pub const Command = enum(u32) {
    poll = 0,
    toggle_play_pause = 1,
    next_track = 2,
    prev_track = 3,
    seek = 4,
};

pub fn progressFraction(pos_ms: u64, dur_ms: u64) f32 {
    if (dur_ms == 0) return 0.0;
    if (pos_ms >= dur_ms) return 1.0;
    return @as(f32, @floatFromInt(pos_ms)) / @as(f32, @floatFromInt(dur_ms));
}

pub fn seekTargetMs(fraction: f32, dur_ms: u64) u64 {
    if (dur_ms == 0) return 0;
    const clamped = std.math.clamp(fraction, 0.0, 1.0);
    return @intFromFloat(@round(@as(f64, clamped) * @as(f64, @floatFromInt(dur_ms))));
}

pub const Job = struct {
    cmd: Command = .poll,
    arg_ms: u64 = 0,
    prev_art_hash: u64 = 0,
    want_art: u32 = 1,
    cancelled: std.atomic.Value(bool) = std.atomic.Value(bool).init(false),
    ok: bool = false,
    cmd_ok: bool = false,
    snapshot: Snapshot = .{},

    pub fn preparePoll(self: *Job, prev_art_hash: u64, want_art: bool) void {
        self.cmd = .poll;
        self.arg_ms = 0;
        self.prev_art_hash = prev_art_hash;
        self.want_art = @intFromBool(want_art);
        self.cancelled.store(false, .release);
        self.ok = false;
        self.cmd_ok = false;
    }

    pub fn prepareCommand(self: *Job, cmd: Command, arg_ms: u64, prev_art_hash: u64) void {
        self.cmd = cmd;
        self.arg_ms = arg_ms;
        self.prev_art_hash = prev_art_hash;
        self.want_art = 1;
        self.cancelled.store(false, .release);
        self.ok = false;
        self.cmd_ok = false;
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

        if (self.cmd != .poll) {
            self.cmd_ok = shelf_media_command(@backingInt(self.cmd), self.arg_ms, &isCancelled, self) != 0;
            if (self.cancelled.load(.acquire)) return;
        }
        const ok = shelf_media_query(self.prev_art_hash, self.want_art, &self.snapshot, &isCancelled, self) != 0;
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

extern fn shelf_media_query(u64, u32, *Snapshot, *const fn (?*anyopaque) callconv(.c) c_int, ?*anyopaque) c_int;
extern fn shelf_media_command(u32, u64, *const fn (?*anyopaque) callconv(.c) c_int, ?*anyopaque) c_int;

test "media progress fraction and seek target clamp safely" {
    try std.testing.expectApproxEqAbs(@as(f32, 0.0), progressFraction(100, 0), 0.0001);
    try std.testing.expectApproxEqAbs(@as(f32, 0.5), progressFraction(90_000, 180_000), 0.0001);
    try std.testing.expectApproxEqAbs(@as(f32, 1.0), progressFraction(250_000, 180_000), 0.0001);
    try std.testing.expectEqual(@as(u64, 0), seekTargetMs(-0.5, 180_000));
    try std.testing.expectEqual(@as(u64, 90_000), seekTargetMs(0.5, 180_000));
    try std.testing.expectEqual(@as(u64, 180_000), seekTargetMs(1.5, 180_000));
}
