//! Host-managed async photo frame decoder for Smart Shelf Lua 2.0 `island.image`.
//! Decodes user-picked local photos (PNG/JPG/BMP/WebP/GIF) on a background host task
//! into bounded 64x64 premultiplied PBGRA slots. Lua scripts never receive raw paths
//! or untrusted file bytes; they only address opaque slot indices 1..4.
const std = @import("std");
const builtin = @import("builtin");
const raw = @import("pulse_raw");

pub const max_photos: usize = 4;
pub const photo_size: usize = 64;
pub const photo_bytes: usize = photo_size * photo_size * 4;

pub const Batch = extern struct {
    valid: [max_photos]u32 = @splat(0),
    bgra: [max_photos][photo_bytes]u8 = undefined,
};

pub fn hasImageExtension(path: []const u8) bool {
    const dot = std.mem.lastIndexOfScalar(u8, path, '.') orelse return false;
    const ext = path[dot + 1 ..];
    if (ext.len < 3 or ext.len > 4) return false;
    var low: [4]u8 = undefined;
    for (ext, 0..) |c, i| low[i] = std.ascii.toLower(c);
    const s = low[0..ext.len];
    return std.mem.eql(u8, s, "png") or
        std.mem.eql(u8, s, "jpg") or
        std.mem.eql(u8, s, "jpeg") or
        std.mem.eql(u8, s, "bmp") or
        std.mem.eql(u8, s, "webp") or
        std.mem.eql(u8, s, "gif");
}

pub const Job = struct {
    cancelled: std.atomic.Value(bool) = .init(false),
    ok: bool = false,
    count: u32 = 0,
    paths: [max_photos][1024]u8 = undefined,
    lens: [max_photos]usize = @splat(0),
    batch: Batch = .{},

    pub fn prepare(self: *Job, path_slices: []const []const u8) bool {
        self.cancelled.store(false, .release);
        self.ok = false;
        self.count = 0;
        self.lens = @splat(0);
        self.batch.valid = @splat(0);
        for (path_slices) |p| {
            if (self.count >= max_photos) break;
            if (p.len == 0 or p.len > 1024 or !hasImageExtension(p)) continue;
            const idx = self.count;
            @memcpy(self.paths[idx][0..p.len], p);
            self.lens[idx] = p.len;
            self.count += 1;
        }
        return self.count > 0;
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
        var ptrs: [max_photos][*]const u8 = undefined;
        for (0..max_photos) |i| ptrs[i] = &self.paths[i];
        const ok = shelf_photo_load_batch(&ptrs, &self.lens, self.count, &self.batch, &isCancelled, self) != 0;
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

extern fn shelf_photo_load_batch([*]const [*]const u8, [*]const usize, u32, *Batch, *const fn (?*anyopaque) callconv(.c) c_int, ?*anyopaque) c_int;

test "photo job validates image extensions and bounds up to 4 slots" {
    try std.testing.expect(hasImageExtension("C:\\pics\\cat.PNG"));
    try std.testing.expect(hasImageExtension("C:\\pics\\dog.jpeg"));
    try std.testing.expect(hasImageExtension("C:\\pics\\hero.webp"));
    try std.testing.expect(!hasImageExtension("C:\\pics\\script.exe"));
    try std.testing.expect(!hasImageExtension("C:\\pics\\notes"));

    const job = try std.testing.allocator.create(Job);
    defer std.testing.allocator.destroy(job);
    job.* = .{};
    try std.testing.expect(!job.prepare(&.{"C:\\pics\\notes.txt"}));
    try std.testing.expect(job.prepare(&.{ "C:\\pics\\1.png", "C:\\pics\\skip.txt", "C:\\pics\\2.jpg" }));
    try std.testing.expectEqual(@as(u32, 2), job.count);
    try std.testing.expectEqualStrings("C:\\pics\\2.jpg", job.paths[1][0..job.lens[1]]);
}
