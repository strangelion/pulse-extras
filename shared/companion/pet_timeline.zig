//! Imported bitmap playback; bounded cumulative frame deadlines.
const std = @import("std");

pub const max_frames = 64;
pub const min_ms: u32 = 10;
pub const max_ms: u32 = 600_000;

pub const Timeline = extern struct {
    count: u32 = 0,
    plays: u32 = 0,
    ends_ms: [max_frames]u32 = @splat(0),

    pub fn parse(value: std.json.Value) error{InvalidMetadata}!Timeline {
        if (value != .object or value.object.count() != 2) return error.InvalidMetadata;
        const plays = value.object.get("plays") orelse return error.InvalidMetadata;
        const durations = value.object.get("durationsMs") orelse return error.InvalidMetadata;
        if (plays != .integer or plays.integer < 0 or plays.integer > std.math.maxInt(u32)) return error.InvalidMetadata;
        if (durations != .array or durations.array.items.len == 0 or durations.array.items.len > max_frames) return error.InvalidMetadata;
        var result: Timeline = .{ .count = @intCast(durations.array.items.len), .plays = @intCast(plays.integer) };
        var end: u32 = 0;
        for (durations.array.items, 0..) |item, i| {
            if (item != .integer or item.integer < min_ms or item.integer > max_ms) return error.InvalidMetadata;
            end += @intCast(item.integer);
            result.ends_ms[i] = end;
        }
        return result;
    }

    pub const Sample = struct { index: u32, wait_ms: u32 };

    pub fn sample(self: *const Timeline, elapsed: u64, reduced: bool) Sample {
        if (self.count == 0 or self.count > max_frames or reduced) return .{ .index = 0, .wait_ms = 0 };
        const total: u64 = self.ends_ms[self.count - 1];
        if (total == 0) return .{ .index = 0, .wait_ms = 0 };
        if (self.plays != 0 and elapsed >= total * self.plays) return .{ .index = self.count - 1, .wait_ms = 0 };
        const phase: u32 = @intCast(elapsed % total);
        var lo: u32 = 0;
        var hi = self.count;
        while (lo < hi) {
            const mid = lo + (hi - lo) / 2;
            if (phase < self.ends_ms[mid]) hi = mid else lo = mid + 1;
        }
        if (lo == self.count) return .{ .index = 0, .wait_ms = 0 };
        return .{ .index = lo, .wait_ms = self.ends_ms[lo] - phase };
    }
};

comptime {
    if (@sizeOf(Timeline) != 264) @compileError("Imported timeline ABI mismatch");
}

test "variable deadlines, finite loops and long suspension" {
    var track: Timeline = .{ .count = 3, .plays = 2 };
    track.ends_ms[0..3].* = .{ 50, 250, 350 };
    try std.testing.expectEqual(Timeline.Sample{ .index = 0, .wait_ms = 1 }, track.sample(49, false));
    try std.testing.expectEqual(Timeline.Sample{ .index = 1, .wait_ms = 200 }, track.sample(50, false));
    try std.testing.expectEqual(Timeline.Sample{ .index = 0, .wait_ms = 50 }, track.sample(350, false));
    try std.testing.expectEqual(Timeline.Sample{ .index = 2, .wait_ms = 0 }, track.sample(700, false));
    try std.testing.expectEqual(Timeline.Sample{ .index = 0, .wait_ms = 0 }, track.sample(700, true));
    track.plays = 0;
    try std.testing.expectEqual(Timeline.Sample{ .index = 1, .wait_ms = 200 }, track.sample(350 * @as(u64, 1_000_000_000) + 50, false));
}
