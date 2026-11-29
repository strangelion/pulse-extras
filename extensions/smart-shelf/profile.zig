//! Bounded versioned profile; imported identifiers resolve only to registered,
//! provider-owned IDs. Hidden slots are preserved across count changes.
const std = @import("std");
const dual = @import("pulse_shelf").geometry.dual;

pub const capacity = 4096;
const header = "PULSE-SHELF/1";
pub const ids = [_][]const u8{ "", "shelf.copy_path", "shelf.select_next", "shelf.refresh" };

fn known(id: []const u8) ?[]const u8 {
    for (ids) |candidate| {
        if (std.mem.eql(u8, candidate, id)) return candidate;
    }
    return null;
}

pub fn encode(cfg: *const dual.Config, out: []u8) ![]const u8 {
    if (!cfg.valid()) return error.InvalidProfile;
    var pos = (try std.fmt.bufPrint(out, "{s}\n{d}\n{d}\n{d}\n", .{ header, cfg.inner_count, cfg.outer_count, @intFromBool(cfg.separators) })).len;
    for ([_]dual.Ring{ .inner, .outer }) |ring| {
        const slots = if (ring == .inner) &cfg.inner else &cfg.outer;
        for (slots) |id| {
            _ = known(id) orelse return error.InvalidProfile;
            pos += (try std.fmt.bufPrint(out[pos..], "{s}\n", .{id})).len;
        }
    }
    return out[0..pos];
}

pub fn decode(input: []const u8) !dual.Config {
    if (input.len == 0 or input.len > capacity) return error.InvalidProfile;
    var lines = std.mem.splitScalar(u8, input, '\n');
    if (!std.mem.eql(u8, trim(lines.next() orelse return error.InvalidProfile), header)) return error.InvalidProfile;
    var cfg: dual.Config = .{};
    cfg.inner_count = std.fmt.parseInt(u8, trim(lines.next() orelse return error.InvalidProfile), 10) catch return error.InvalidProfile;
    cfg.outer_count = std.fmt.parseInt(u8, trim(lines.next() orelse return error.InvalidProfile), 10) catch return error.InvalidProfile;
    const separators = trim(lines.next() orelse return error.InvalidProfile);
    if (std.mem.eql(u8, separators, "0")) {
        cfg.separators = false;
    } else if (std.mem.eql(u8, separators, "1")) {
        cfg.separators = true;
    } else return error.InvalidProfile;
    if (!cfg.valid()) return error.InvalidProfile;
    for ([_]dual.Ring{ .inner, .outer }) |ring| {
        const slots = if (ring == .inner) &cfg.inner else &cfg.outer;
        for (slots) |*id| id.* = known(trim(lines.next() orelse return error.InvalidProfile)) orelse return error.InvalidProfile;
    }
    if (lines.next()) |last| {
        if (last.len != 0 or lines.next() != null) return error.InvalidProfile;
    }
    return cfg;
}

fn trim(line: []const u8) []const u8 {
    return if (std.mem.endsWith(u8, line, "\r")) line[0 .. line.len - 1] else line;
}

test "profile roundtrip preserves hidden bindings and rejects unknown IDs and truncation" {
    var cfg: dual.Config = .{};
    cfg.inner[15] = ids[1];
    cfg.outer[4] = ids[3];
    cfg.separators = false;
    var bytes: [capacity]u8 = undefined;
    const encoded = try encode(&cfg, &bytes);
    const restored = try decode(encoded);
    try std.testing.expectEqualStrings(ids[1], restored.inner[15]);
    try std.testing.expectEqualStrings(ids[3], restored.outer[4]);
    try std.testing.expect(!restored.separators);
    try std.testing.expectError(error.InvalidProfile, decode(encoded[0..12]));
    cfg.outer[0] = "shell.run";
    try std.testing.expectError(error.InvalidProfile, encode(&cfg, &bytes));
}
