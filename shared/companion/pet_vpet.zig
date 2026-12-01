//! Data-only VPet-style PNG frame naming. No LPS interpreter or mod code.
const std = @import("std");
const timeline = @import("pet_timeline.zig");

pub const Frame = struct {
    group: []const u8, // includes parent path and frame prefix
    index: u32,
    duration_ms: u32,
};

fn decimal(text: []const u8) ?u32 {
    if (text.len == 0 or text.len > 10) return null;
    for (text) |ch| if (!std.ascii.isDigit(ch)) return null;
    return std.fmt.parseInt(u32, text, 10) catch null;
}

/// VPet's renamer emits <prefix>_<index:D3>_<duration-ms>.png.
/// An empty prefix is valid. Parent paths must not be split into frames.
pub fn parse(name: []const u8) ?Frame {
    if (!std.ascii.endsWithIgnoreCase(name, ".png")) return null;
    const stem = name[0 .. name.len - 4];
    const leaf_start = if (std.mem.lastIndexOfAny(u8, stem, "/\\")) |sep| sep + 1 else 0;
    const leaf = stem[leaf_start..];
    const delay_sep = std.mem.lastIndexOfScalar(u8, leaf, '_') orelse return null;
    const index_sep = std.mem.lastIndexOfScalar(u8, leaf[0..delay_sep], '_') orelse return null;
    const index_text = leaf[index_sep + 1 .. delay_sep];
    if (index_text.len < 3) return null;
    const index = decimal(index_text) orelse return null;
    const duration = decimal(leaf[delay_sep + 1 ..]) orelse return null;
    return .{ .group = stem[0 .. leaf_start + index_sep], .index = index, .duration_ms = std.math.clamp(duration, timeline.min_ms, timeline.max_ms) };
}

test "VPet naming preserves parent group, order and millisecond delays" {
    const a = parse("Default/Nomal/1/_005_250.png").?;
    try std.testing.expectEqualStrings("Default/Nomal/1/", a.group);
    try std.testing.expectEqual(@as(u32, 5), a.index);
    try std.testing.expectEqual(@as(u32, 250), a.duration_ms);
    const b = parse("Default/Happy/1/循环A_010_125.PNG").?;
    try std.testing.expectEqualStrings("Default/Happy/1/循环A", b.group);
    try std.testing.expectEqual(@as(u32, 10), b.index);
    try std.testing.expectEqual(@as(u32, 125), b.duration_ms);
    try std.testing.expectEqual(@as(u32, 10), parse("_000_0.png").?.duration_ms);
    try std.testing.expect(parse("frame_1.png") == null);
    try std.testing.expect(parse("frame_001_-2.png") == null);
    try std.testing.expect(parse("frame_001_125.png.exe") == null);
    try std.testing.expect(parse("Default_000/125.png") == null);
}
