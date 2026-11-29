//! Runtime wire contract; independent of Lua and native process APIs.
const std = @import("std");
pub const max_steps = 4;
pub const max_output = 256;
pub const max_source = 4096;
pub const Step = enum(u3) { copy_path, copy_name, select_next, refresh, reveal, search };
pub const names = [_][]const u8{ "copy.path", "copy.name", "select.next", "refresh.none", "reveal.path", "search.name" };

pub fn token(s: []const u8) ?Step {
    for (names, 0..) |name, i| {
        if (std.mem.eql(u8, name, s)) return @enumFromInt(i);
    }
    return null;
}
pub fn bit(step: Step) u32 {
    return @as(u32, 1) << @as(u5, @intCast(@intFromEnum(step)));
}
pub fn validMask(mask: u32) bool {
    return mask > 0 and mask < (@as(u32, 1) << names.len);
}
pub fn maskFromText(s: []const u8) !u32 {
    var it = std.mem.splitScalar(u8, s, ',');
    var mask: u32 = 0;
    while (it.next()) |item| {
        const step = token(item) orelse return error.InvalidPlan;
        if (mask & bit(step) != 0) return error.InvalidPlan;
        mask |= bit(step);
    }
    if (!validMask(mask)) return error.InvalidPlan;
    return mask;
}
pub fn parseDigest(s: []const u8) ![32]u8 {
    if (s.len != 64) return error.InvalidDigest;
    var out: [32]u8 = undefined;
    for (&out, 0..) |*b, j| {
        const pair = s[j * 2 ..][0..2];
        for (pair) |ch| {
            if (!((ch >= '0' and ch <= '9') or (ch >= 'a' and ch <= 'f'))) return error.InvalidDigest;
        }
        b.* = std.fmt.parseInt(u8, pair, 16) catch return error.InvalidDigest;
    }
    return out;
}
pub const Plan = struct {
    steps: [max_steps]Step = undefined,
    len: usize = 0,

    pub fn decode(bytes: []const u8, mask: u32) !Plan {
        if (bytes.len > max_output or !validMask(mask) or !std.mem.endsWith(u8, bytes, "\n")) return error.InvalidPlan;
        var lines = std.mem.splitScalar(u8, bytes, '\n');
        if (!std.mem.eql(u8, lines.next() orelse return error.InvalidPlan, "PULSE-SHELF-RUNTIME-RESULT/1")) return error.InvalidPlan;
        var p: Plan = .{};
        var used: u32 = 0;
        var last_only = false;
        while (lines.next()) |line| {
            if (line.len == 0) {
                if (lines.next() != null) return error.InvalidPlan;
                return p;
            }
            const step = token(line) orelse return error.InvalidPlan;
            if (last_only or p.len >= max_steps or (mask & bit(step)) == 0 or (used & bit(step)) != 0) return error.InvalidPlan;
            used |= bit(step);
            p.steps[p.len] = step;
            p.len += 1;
            // Context-changing or submitted operations must be last.
            last_only = step != .copy_path and step != .copy_name;
        }
        return error.InvalidPlan;
    }
};

test "owner independently rejects escalation, repeats, trailing bytes and context changes" {
    const header = "PULSE-SHELF-RUNTIME-RESULT/1\n";
    const mask = try maskFromText("copy.path,copy.name,refresh.none");
    const valid = try Plan.decode(header ++ "copy.name\nrefresh.none\n", mask);
    try std.testing.expectEqual(@as(usize, 2), valid.len);
    try std.testing.expectEqual(Step.copy_name, valid.steps[0]);
    try std.testing.expectEqual(@as(usize, 0), (try Plan.decode(header, mask)).len);
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "select.next\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "copy.path\ncopy.path\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "refresh.none\ncopy.name\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "copy.name\n\n", mask));
    try std.testing.expectError(error.InvalidPlan, maskFromText("copy.path,copy.path"));
    try std.testing.expectError(error.InvalidDigest, parseDigest("0000"));
}
