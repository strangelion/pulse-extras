//! Wire format for the independent Lua action authoring worker.
//! Imported plans are inert: they only bind a known action to a slot.
const std = @import("std");
const profile = @import("profile.zig");

pub fn decode(bytes: []const u8) ?[]const u8 {
    if (bytes.len > 128) return null;
    var lines = std.mem.splitScalar(u8, bytes, '\n');
    if (!std.mem.eql(u8, std.mem.trimEnd(u8, lines.next() orelse return null, "\r"), "PULSE-SHELF-ACTION/1")) return null;
    const id = std.mem.trimEnd(u8, lines.next() orelse return null, "\r");
    if (lines.next()) |tail| {
        if (tail.len != 0 or lines.next() != null) return null;
    }
    for (profile.ids[1..]) |known| {
        if (std.mem.eql(u8, known, id)) return known;
    }
    return null;
}

test "Lua plan binds one known action only; never executes on import" {
    try std.testing.expectEqualStrings("shelf.copy_path", decode("PULSE-SHELF-ACTION/1\r\nshelf.copy_path\r\n").?);
    try std.testing.expect(decode("PULSE-SHELF-ACTION/1\nshell.execute\n") == null);
    try std.testing.expect(decode("PULSE-SHELF-ACTION/1\nshelf.refresh\nshelf.copy_path\n") == null);
}
