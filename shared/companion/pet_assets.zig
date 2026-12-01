//! Bounded classic WebP pet metadata and atlas preflight.
//! Upstream: OpenPetsHQ/openpets@2f02bb04d872dec6923a47572343305235c63482.
//! No file I/O, decoder, SVG, Motion package, archive extraction or renderer.
const std = @import("std");
const activities = @import("pet_activities.zig");
const wardrobe = @import("pet_wardrobe.zig");

pub const max_metadata_bytes = 128 * 1024;
pub const max_webp_bytes = 16 * 1024 * 1024;
pub const frame_width: u32 = 192;
pub const frame_height: u32 = 208;
pub const columns: u32 = 8;

pub const Layout = enum {
    v1,
    v2,

    pub fn rows(self: Layout) u32 {
        return if (self == .v1) 9 else 11;
    }

    pub fn width(_: Layout) u32 {
        return frame_width * columns;
    }

    pub fn height(self: Layout) u32 {
        return frame_height * self.rows();
    }

    pub fn rgbaBytes(self: Layout) usize {
        return @as(usize, self.width()) * @as(usize, self.height()) * 4;
    }
};

pub const imported_timeline = @import("pet_timeline.zig");

pub const GazeAnchor = struct { x: f64 = 0.5, y: f64 = 1 };

pub const Metadata = struct {
    layout: Layout,
    display_name: [320]u8 = @splat(0),
    display_name_len: usize = 0,
    description: [2000]u8 = @splat(0),
    description_len: usize = 0,
    activities: activities.Catalog = .{},
    wardrobe: wardrobe.Wardrobe = .{},
    gaze_anchor: GazeAnchor = .{},
    timeline: imported_timeline.Timeline = .{},
};

fn normalized(value: std.json.Value) error{InvalidMetadata}!f64 {
    const number: f64 = switch (value) {
        .integer => @floatFromInt(value.integer),
        .float => value.float,
        else => return error.InvalidMetadata,
    };
    if (!std.math.isFinite(number) or number < 0 or number > 1) return error.InvalidMetadata;
    return number;
}

fn parseGazeAnchor(value: std.json.Value) error{InvalidMetadata}!GazeAnchor {
    if (value != .object) return error.InvalidMetadata;
    return .{
        .x = try normalized(value.object.get("x") orelse return error.InvalidMetadata),
        .y = try normalized(value.object.get("y") orelse return error.InvalidMetadata),
    };
}

fn safePetId(id: []const u8) bool {
    if (id.len == 0 or id.len > 64 or std.mem.eql(u8, id, "builtin")) return false;
    for (id, 0..) |c, i| {
        if ((c >= 'a' and c <= 'z') or std.ascii.isDigit(c)) continue;
        if (i != 0 and (c == '-' or c == '_')) continue;
        return false;
    }
    return true;
}

/// Discover only an identity from bounded untrusted metadata. This never
/// authorizes a package: parseMetadata and the fingerprint helper must still
/// validate the complete package against the returned ID.
pub fn discoverSourceId(allocator: std.mem.Allocator, input: []const u8, requested: []const u8, out: *[64]u8) ![]const u8 {
    if (input.len == 0 or input.len > max_metadata_bytes or !std.unicode.utf8ValidateSlice(input)) return error.InvalidMetadata;
    const parsed = std.json.parseFromSlice(std.json.Value, allocator, input, .{}) catch |err| switch (err) {
        error.OutOfMemory => return error.OutOfMemory,
        else => return error.InvalidMetadata,
    };
    defer parsed.deinit();
    if (parsed.value != .object) return error.InvalidMetadata;
    const id = parsed.value.object.get("id") orelse return error.InvalidMetadata;
    if (id != .string or !safePetId(id.string)) return error.InvalidMetadata;
    if (requested.len != 0 and !std.mem.eql(u8, requested, id.string)) return error.SourceIdMismatch;
    @memcpy(out[0..id.string.len], id.string);
    return out[0..id.string.len];
}

/// Owns the layout and validated activity metadata. Caller supplies a
/// bounded scratch allocator. Wardrobe metadata and activity variants are
/// validated; actual wardrobe rendering is a separate capability gate.
pub fn parseMetadata(allocator: std.mem.Allocator, input: []const u8, expected_id: []const u8) error{ InvalidMetadata, UnsupportedFormat, OutOfMemory }!Metadata {
    if (!safePetId(expected_id) or input.len == 0 or input.len > max_metadata_bytes or !std.unicode.utf8ValidateSlice(input)) return error.InvalidMetadata;
    const parsed = std.json.parseFromSlice(std.json.Value, allocator, input, .{}) catch |err| switch (err) {
        error.OutOfMemory => return error.OutOfMemory,
        else => return error.InvalidMetadata,
    };
    defer parsed.deinit();
    if (parsed.value != .object) return error.InvalidMetadata;
    const object = parsed.value.object;
    const id = object.get("id") orelse return error.InvalidMetadata;
    if (id != .string or !std.mem.eql(u8, id.string, expected_id)) return error.InvalidMetadata;
    const name = activities.checkedText(object.get("displayName") orelse return error.InvalidMetadata, 80) orelse return error.InvalidMetadata;
    const description = activities.checkedText(object.get("description") orelse return error.InvalidMetadata, 500) orelse return error.InvalidMetadata;
    const path = object.get("spritesheetPath") orelse return error.UnsupportedFormat;
    if (path != .string or !std.mem.eql(u8, path.string, "spritesheet.webp")) return error.UnsupportedFormat;
    var layout: Layout = .v1;
    if (object.get("spriteVersionNumber")) |version| {
        if (version != .integer or version.integer != 2) return error.UnsupportedFormat;
        layout = .v2;
    }
    // The official catalog ZIPs may include category/subcategory alongside
    // Classic metadata. They are descriptive only, never paths, commands,
    // format selectors or runtime state. Keep the supported format gate.
    var keys = object.iterator();
    while (keys.next()) |entry| {
        const key = entry.key_ptr.*;
        if (std.mem.eql(u8, key, "id") or std.mem.eql(u8, key, "displayName") or
            std.mem.eql(u8, key, "description") or std.mem.eql(u8, key, "spritesheetPath") or
            std.mem.eql(u8, key, "spriteVersionNumber") or std.mem.eql(u8, key, "activities") or
            std.mem.eql(u8, key, "wardrobe") or std.mem.eql(u8, key, "gazeAnchor") or
            std.mem.eql(u8, key, "category") or std.mem.eql(u8, key, "subcategory") or
            std.mem.eql(u8, key, "companionTimeline")) continue;
        return error.UnsupportedFormat;
    }
    const clothes = wardrobe.parse(object.get("wardrobe")) catch return error.InvalidMetadata;
    var outfit_ids: [wardrobe.max_outfits]activities.Id = undefined;
    const catalog = activities.parse(object.get("activities"), clothes.copyIds(&outfit_ids)) catch return error.InvalidMetadata;
    const anchor = if (object.get("gazeAnchor")) |value| try parseGazeAnchor(value) else GazeAnchor{};
    const track = if (object.get("companionTimeline")) |value| blk: {
        if (layout != .v1 or clothes.count != 0 or catalog.count != 0) return error.UnsupportedFormat;
        break :blk try imported_timeline.Timeline.parse(value);
    } else imported_timeline.Timeline{};
    var result: Metadata = .{ .layout = layout, .activities = catalog, .wardrobe = clothes, .gaze_anchor = anchor, .timeline = track };
    if (name.len > result.display_name.len) return error.InvalidMetadata;
    @memcpy(result.display_name[0..name.len], name);
    result.display_name_len = name.len;
    if (description.len > result.description.len) return error.InvalidMetadata;
    @memcpy(result.description[0..description.len], description);
    result.description_len = description.len;
    return result;
}

fn le16(bytes: []const u8) u32 {
    return @as(u32, bytes[0]) | (@as(u32, bytes[1]) << 8);
}

fn le24(bytes: []const u8) u32 {
    return le16(bytes) | (@as(u32, bytes[2]) << 16);
}

fn le32(bytes: []const u8) u32 {
    return le24(bytes) | (@as(u32, bytes[3]) << 24);
}

const Size = struct { width: u32, height: u32 };

fn imageSize(tag: []const u8, body: []const u8) error{InvalidAtlas}!Size {
    if (std.mem.eql(u8, tag, "VP8 ")) {
        if (body.len < 10 or body[0] & 1 != 0 or !std.mem.eql(u8, body[3..6], &.{ 0x9d, 0x01, 0x2a })) return error.InvalidAtlas;
        return .{ .width = le16(body[6..8]) & 0x3fff, .height = le16(body[8..10]) & 0x3fff };
    }
    if (body.len < 5 or body[0] != 0x2f or body[4] & 0xe0 != 0) return error.InvalidAtlas;
    const bits = le32(body[1..5]);
    return .{ .width = (bits & 0x3fff) + 1, .height = ((bits >> 14) & 0x3fff) + 1 };
}

fn matches(expected: Size, size: Size) bool {
    return size.width == expected.width and size.height == expected.height;
}

/// Reject oversized, animated, mismatched or structurally ambiguous WebP
/// before any decoder runs. Strict subset: simple VP8/VP8L or extended
/// static alpha with optional ALPH preceding VP8. Other chunks (including
/// ICC, EXIF, XMP and animation) are unsupported. This validates the RIFF
/// container and image headers only, never compressed image correctness.
pub fn preflightWebp(layout: Layout, bytes: []const u8) error{ InvalidAtlas, UnsupportedAtlas }!void {
    return preflightStatic(.{ .width = layout.width(), .height = layout.height() }, max_webp_bytes, bytes);
}

/// Activity strip is a distinct horizontal image, not a classic atlas.
pub fn preflightActivity(rep: activities.Representation, bytes: []const u8) error{ InvalidAtlas, UnsupportedAtlas }!void {
    if (!rep.valid()) return error.InvalidAtlas;
    return preflightStatic(.{ .width = rep.width(), .height = frame_height }, activities.max_file_bytes, bytes);
}

fn preflightStatic(expected: Size, limit: usize, bytes: []const u8) error{ InvalidAtlas, UnsupportedAtlas }!void {
    if (bytes.len < 12 or bytes.len > limit) return error.InvalidAtlas;
    if (!std.mem.eql(u8, bytes[0..4], "RIFF") or !std.mem.eql(u8, bytes[8..12], "WEBP")) return error.InvalidAtlas;
    if (le32(bytes[4..8]) != bytes.len - 8) return error.InvalidAtlas;
    var cursor: usize = 12;
    var extended = false;
    var alpha = false;
    var alpha_chunk = false;
    var image = false;
    while (cursor < bytes.len) {
        if (image or bytes.len - cursor < 8) return error.InvalidAtlas;
        const tag = bytes[cursor..][0..4];
        const size: usize = le32(bytes[cursor + 4 ..][0..4]);
        const start = cursor + 8;
        if (size > bytes.len - start) return error.InvalidAtlas;
        const end = start + size;
        if (size % 2 != 0 and (end == bytes.len or bytes[end] != 0)) return error.InvalidAtlas;
        const body = bytes[start..end];
        if (std.mem.eql(u8, tag, "VP8X")) {
            if (cursor != 12 or body.len != 10) return error.InvalidAtlas;
            if (body[0] & 0xef != 0) return error.UnsupportedAtlas;
            if (body[1] != 0 or body[2] != 0 or body[3] != 0) return error.InvalidAtlas;
            if (!matches(expected, .{ .width = le24(body[4..7]) + 1, .height = le24(body[7..10]) + 1 })) return error.InvalidAtlas;
            extended = true;
            alpha = body[0] & 0x10 != 0;
        } else if (std.mem.eql(u8, tag, "ALPH")) {
            if (!extended or !alpha or alpha_chunk or body.len == 0) return error.InvalidAtlas;
            alpha_chunk = true;
        } else if (std.mem.eql(u8, tag, "VP8 ") or std.mem.eql(u8, tag, "VP8L")) {
            const lossy = std.mem.eql(u8, tag, "VP8 ");
            if (lossy and alpha != alpha_chunk) return error.InvalidAtlas;
            if (!lossy and alpha_chunk) return error.InvalidAtlas;
            if (!matches(expected, try imageSize(tag, body))) return error.InvalidAtlas;
            image = true;
        } else return error.UnsupportedAtlas;
        cursor = end + size % 2;
    }
    if (!image) return error.InvalidAtlas;
}

/// A future decoder must return exactly one tightly packed RGBA8 atlas.
/// Never allocate output based on untrusted decoded dimensions.
pub fn validateDecoded(layout: Layout, width: u32, height: u32, stride: usize, len: usize) error{InvalidAtlas}!void {
    if (width != layout.width() or height != layout.height() or stride != @as(usize, width) * 4 or len != layout.rgbaBytes()) return error.InvalidAtlas;
}

const t = std.testing;
const classic = "{\"id\":\"sample-pet\",\"displayName\":\"Sample\",\"description\":\"Test fixture\",\"spritesheetPath\":\"spritesheet.webp\"}";
const classic_v2 = "{\"id\":\"sample-pet\",\"displayName\":\"Sample\",\"description\":\"Test fixture\",\"spritesheetPath\":\"spritesheet.webp\",\"spriteVersionNumber\":2}";

test "classic metadata resolves exact v1 and v2 dimensions" {
    const one = try parseMetadata(t.allocator, classic, "sample-pet");
    const two = try parseMetadata(t.allocator, classic_v2, "sample-pet");
    try t.expectEqual(Layout.v1, one.layout);
    try t.expectEqual(Layout.v2, two.layout);
    try t.expectEqual(@as(u32, 1536), one.layout.width());
    try t.expectEqual(@as(u32, 1872), one.layout.height());
    try t.expectEqual(@as(u32, 2288), two.layout.height());
    try t.expectEqual(@as(usize, 14057472), two.layout.rgbaBytes());
}

test "market classification metadata is inert for Classic V1 and V2" {
    const input = "{\"id\":\"halloween-witch-hat\",\"displayName\":\"Witch Hat\",\"description\":\"Witch Hat, a little Halloween companion.\",\"spritesheetPath\":\"spritesheet.webp\",\"spriteVersionNumber\":2,\"category\":\"western\",\"subcategory\":\"halloween\"}";
    const meta = try parseMetadata(t.allocator, input, "halloween-witch-hat");
    try t.expectEqual(Layout.v2, meta.layout);
    try t.expectEqualStrings("Witch Hat", meta.display_name[0..meta.display_name_len]);
    try t.expectEqual(@as(u8, 0), meta.wardrobe.count);
    try t.expectEqual(@as(u8, 0), meta.activities.count);
    const v1 = try parseMetadata(t.allocator, "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.webp\",\"category\":\"asian\",\"subcategory\":\"example\"}", "a");
    try t.expectEqual(Layout.v1, v1.layout);
    try t.expectError(error.UnsupportedFormat, parseMetadata(t.allocator, "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.svg\",\"category\":\"western\"}", "a"));
    try t.expectError(error.UnsupportedFormat, parseMetadata(t.allocator, "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.webp\",\"motion\":{}}", "a"));
}

test "imported timeline is validated and V1-only" {
    const prefix = "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.webp\",";
    const meta = try parseMetadata(t.allocator, prefix ++ "\"companionTimeline\":{\"plays\":2,\"durationsMs\":[50,200]}}", "a");
    try t.expectEqual(@as(u32, 2), meta.timeline.count);
    try t.expectEqual(@as(u32, 250), meta.timeline.ends_ms[1]);
    try t.expectError(error.InvalidMetadata, parseMetadata(t.allocator, prefix ++ "\"companionTimeline\":{\"plays\":0,\"durationsMs\":[0]}}", "a"));
    try t.expectError(error.UnsupportedFormat, parseMetadata(t.allocator, prefix ++ "\"spriteVersionNumber\":2,\"companionTimeline\":{\"plays\":0,\"durationsMs\":[50]}}", "a"));
}

test "metadata rejects mismatches unsupported formats and duplicate keys" {
    try t.expectError(error.InvalidMetadata, parseMetadata(t.allocator, classic, "../sample-pet"));
    try t.expectError(error.InvalidMetadata, parseMetadata(t.allocator, classic, "other"));
    try t.expectError(error.InvalidMetadata, parseMetadata(t.allocator, "{\"id\":\"a\",\"id\":\"a\"}", "a"));
    try t.expectError(error.UnsupportedFormat, parseMetadata(t.allocator, "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.svg\"}", "a"));
    try t.expectError(error.UnsupportedFormat, parseMetadata(t.allocator, "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.webp\",\"spriteVersionNumber\":null}", "a"));
    try t.expectError(error.InvalidMetadata, parseMetadata(t.allocator, "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.webp\",\"wardrobe\":{}}", "a"));
}

// Synthetic headers, deliberately not decodable compressed images.
const lossy_header = "RIFF\x16\x00\x00\x00WEBPVP8 \x0a\x00\x00\x00\x00\x00\x00\x9d\x01\x2a\x00\x06\x50\x07";
const lossless_header = "RIFF\x12\x00\x00\x00WEBPVP8L\x05\x00\x00\x00\x2f\xff\xc5\xd3\x01\x00";

test "WebP preflight checks both static header layouts and exact size" {
    try preflightWebp(.v1, lossy_header);
    try preflightWebp(.v1, lossless_header);
    try t.expectError(error.InvalidAtlas, preflightWebp(.v2, lossy_header));
    try t.expectError(error.InvalidAtlas, preflightWebp(.v1, lossy_header[0 .. lossy_header.len - 1]));
    try t.expectError(error.InvalidAtlas, preflightWebp(.v1, lossy_header ++ "x"));
    var bad = lossless_header.*;
    bad[bad.len - 1] = 1;
    try t.expectError(error.InvalidAtlas, preflightWebp(.v1, &bad));
}

test "WebP preflight refuses animated extended containers" {
    const animated = "RIFF\x16\x00\x00\x00WEBPVP8X\x0a\x00\x00\x00\x02\x00\x00\x00\xff\x05\x00\x4f\x07\x00";
    try t.expectError(error.UnsupportedAtlas, preflightWebp(.v1, animated));
}

test "decoded atlas must be tightly packed and exactly bounded" {
    try validateDecoded(.v2, 1536, 2288, 6144, 14057472);
    try t.expectError(error.InvalidAtlas, validateDecoded(.v2, 1536, 2288, 6145, 14057472));
    try t.expectError(error.InvalidAtlas, validateDecoded(.v2, 1536, 2288, 6144, 14057471));
    try t.expectError(error.InvalidAtlas, validateDecoded(.v2, 1536, 1872, 6144, 14057472));
}

test "default outfit activity metadata and strip dimensions" {
    const data = "{\"id\":\"sample-pet\",\"displayName\":\"Sample\",\"description\":\"Test\",\"spritesheetPath\":\"spritesheet.webp\",\"activities\":[{\"id\":\"nap\",\"displayName\":\"Nap\",\"outfitId\":\"default\",\"spritesheetPath\":\"activities/nap.webp\",\"frameCount\":4,\"fps\":4}]}";
    const meta = try parseMetadata(t.allocator, data, "sample-pet");
    const activity = meta.activities.items[0].resolve("default").?;
    // Synthetic VP8L header: 768x208, not a decodable image.
    const strip = "RIFF\x12\x00\x00\x00WEBPVP8L\x05\x00\x00\x00\x2f\xff\xc2\x33\x00\x00";
    try preflightActivity(activity.*, strip);
    try t.expectError(error.InvalidAtlas, preflightActivity(activity.*, lossless_header));
    try t.expectError(error.InvalidAtlas, preflightWebp(.v1, strip));
    try t.expectEqual(@as(usize, 638976), activity.rgbaBytes());
}

test "wardrobe-aware activity metadata resolves declared outfit only" {
    const data = "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.webp\",\"wardrobe\":{\"outfits\":[{\"id\":\"night\",\"displayName\":\"Night\",\"spritesheetPath\":\"outfits/night.webp\"}]},\"activities\":[{\"id\":\"nap\",\"displayName\":\"Nap\",\"outfitId\":\"night\",\"spritesheetPath\":\"activities/nap.webp\",\"frameCount\":4,\"fps\":4}]}";
    const meta = try parseMetadata(t.allocator, data, "a");
    try t.expectEqual(@as(u8, 1), meta.wardrobe.count);
    try t.expect(meta.activities.items[0].resolve("night") != null);
    try t.expect(meta.activities.items[0].resolve("default") == null);
}

test "gaze anchors require normalized finite numeric coordinates" {
    const prefix = "{\"id\":\"a\",\"displayName\":\"A\",\"description\":\"A\",\"spritesheetPath\":\"spritesheet.webp\",\"spriteVersionNumber\":2";
    const default = try parseMetadata(t.allocator, prefix ++ "}", "a");
    try t.expectEqual(@as(f64, 0.5), default.gaze_anchor.x);
    try t.expectEqual(@as(f64, 1), default.gaze_anchor.y);
    const explicit = try parseMetadata(t.allocator, prefix ++ ",\"gazeAnchor\":{\"x\":0,\"y\":0.25}}", "a");
    try t.expectEqual(@as(f64, 0), explicit.gaze_anchor.x);
    try t.expectEqual(@as(f64, 0.25), explicit.gaze_anchor.y);
    for ([_][]const u8{
        prefix ++ ",\"gazeAnchor\":null}",
        prefix ++ ",\"gazeAnchor\":{\"x\":0}}",
        prefix ++ ",\"gazeAnchor\":{\"x\":\"0.5\",\"y\":1}}",
        prefix ++ ",\"gazeAnchor\":{\"x\":-0.1,\"y\":0}}",
        prefix ++ ",\"gazeAnchor\":{\"x\":1,\"y\":1.01}}",
    }) |input| try t.expectError(error.InvalidMetadata, parseMetadata(t.allocator, input, "a"));
}

test "native source discovery does not depend on the archive filename" {
    var out: [64]u8 = undefined;
    const input = "{\"id\":\"original-cat\",\"displayName\":\"Cat\"}";
    try std.testing.expectEqualStrings("original-cat", try discoverSourceId(std.testing.allocator, input, "", &out));
    try std.testing.expectEqualStrings("original-cat", try discoverSourceId(std.testing.allocator, input, "original-cat", &out));
    try std.testing.expectError(error.SourceIdMismatch, discoverSourceId(std.testing.allocator, input, "renamed", &out));
    for ([_][]const u8{ "{}", "{\"id\":\"builtin\"}", "{\"id\":\"../cat\"}", "{\"id\":1}", "{\"id\":\"cat\",\"id\":\"other\"}" }) |invalid| {
        try std.testing.expectError(error.InvalidMetadata, discoverSourceId(std.testing.allocator, invalid, "", &out));
    }
}
