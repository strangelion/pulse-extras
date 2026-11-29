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

pub const Visual = extern struct {
    motion: u32 = 1, // 0 off, 1 normal, 2 fast, 3 relaxed
    theme: u32 = 0, // 0 slate, 1 indigo, 2 jade
    opacity: u32 = 255,
    trigger: u32 = 0, // 0 explicit only, 1 middle button on island, 2 + Ctrl Alt Space
    icons: u32 = 1,

    pub fn valid(self: Visual) bool {
        return self.motion <= 3 and self.theme <= 2 and self.opacity >= 180 and self.opacity <= 255 and self.trigger <= 2 and self.icons <= 1;
    }

    pub fn durationScale(self: Visual) f32 {
        return switch (self.motion) {
            2 => 0.65,
            3 => 1.5,
            else => 1.0,
        };
    }
};

pub const Full = struct { wheel: dual.Config, visual: Visual = .{} };

pub fn encodeFull(cfg: *const dual.Config, visual: Visual, out: []u8) ![]const u8 {
    if (!visual.valid()) return error.InvalidProfile;
    const prefix = try std.fmt.bufPrint(out, "PULSE-SHELF/2\n{d},{d},{d},{d},{d}\n", .{ visual.motion, visual.theme, visual.opacity, visual.trigger, visual.icons });
    const body = try encode(cfg, out[prefix.len..]);
    return out[0 .. prefix.len + body.len];
}

pub fn decodeFull(bytes: []const u8) !Full {
    if (bytes.len > capacity) return error.InvalidProfile;
    if (std.mem.startsWith(u8, bytes, "PULSE-SHELF/1")) return .{ .wheel = try decode(bytes) };
    const first = std.mem.indexOfScalar(u8, bytes, '\n') orelse return error.InvalidProfile;
    if (!std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/2")) return error.InvalidProfile;
    const rest = bytes[first + 1 ..];
    const next = std.mem.indexOfScalar(u8, rest, '\n') orelse return error.InvalidProfile;
    var values = std.mem.splitScalar(u8, trim(rest[0..next]), ',');
    var v: Visual = .{};
    v.motion = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.theme = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.opacity = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.trigger = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.icons = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    if (values.next() != null or !v.valid()) return error.InvalidProfile;
    return .{ .wheel = try decode(rest[next + 1 ..]), .visual = v };
}

test "visual profile validates bounds and imports legacy without enabling shortcuts" {
    var cfg: dual.Config = .{};
    cfg.inner[15] = ids[1];
    var bytes: [capacity]u8 = undefined;
    const visual: Visual = .{ .motion = 3, .theme = 2, .opacity = 220, .trigger = 2, .icons = 0 };
    const restored = try decodeFull(try encodeFull(&cfg, visual, &bytes));
    try std.testing.expectEqualDeep(visual, restored.visual);
    try std.testing.expectEqualStrings(ids[1], restored.wheel.inner[15]);
    const legacy = try decodeFull(try encode(&cfg, &bytes));
    try std.testing.expectEqual(@as(u32, 0), legacy.visual.trigger);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .opacity = 1 }, &bytes));
}
