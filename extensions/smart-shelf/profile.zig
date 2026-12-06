//! Bounded versioned profile; imported identifiers resolve only to registered,
//! provider-owned IDs. Hidden slots are preserved across count changes.
const std = @import("std");
const dual = @import("pulse_shelf").geometry.dual;
const catalog = @import("catalog.zig");

pub const capacity = 4096;
const header = "PULSE-SHELF/1";
pub const ids = [_][]const u8{
    "",
    "shelf.copy_path",
    "shelf.select_next",
    "shelf.refresh",
    "shelf.copy_name",
    "shelf.reveal",
    "shelf.search",
    "shelf.collect",
};

fn known(id: []const u8) ?[]const u8 {
    for (ids) |candidate| {
        if (std.mem.eql(u8, candidate, id)) return candidate;
    }
    // Custom IDs are borrowed from input; the caller copies them into owned slots.
    return if (catalog.validId(id)) id else null;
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

pub const weather_city_count: u32 = 24;
pub const monitor_follow_cursor: u32 = 258;

pub const Visual = extern struct {
    motion: u32 = 1, // 0 off, 1 normal, 2 fast, 3 relaxed
    theme: u32 = 0, // 0 slate, 1 indigo, 2 jade
    opacity: u32 = 255,
    trigger: u32 = 0, // 0 explicit, 1 middle, 2 global chord, 3 Pulse chord, 4 island side button
    icons: u32 = 1,
    hotkey_key: u32 = 0x20,
    hotkey_mods: u32 = 3, // Win32 ALT=1 CTRL=2 SHIFT=4
    effect: u32 = 1, // 0 cubic, 1 bounded spring
    confirm: u32 = 1, // 0 click, 1 release, 2 dwell, 3 gesture
    dwell_ms: u32 = 300,
    gesture_dip: u32 = 24,
    island_position: u32 = 0, // 0 top center, 1..8 fixed, 9 free
    island_monitor: u32 = 0,
    island_x: u32 = 500,
    island_y: u32 = 0,
    island_palette: u32 = 0,
    island_style: u32 = 0,
    island_width: u32 = 100,
    island_height: u32 = 100,
    island_radius: u32 = 18,
    render_quality: u32 = 0,
    lens_refraction: u32 = 11,
    lens_blur: u32 = 3,
    lens_dispersion: u32 = 2,
    lens_highlight: u32 = 100,
    lens_refresh: u32 = 0,
    widget_clock: u32 = 1, // 0 off, 1 local clock on island
    widget_media: u32 = 1, // 0 off, 1 explicit-click media keys on expanded island
    widget_weather: u32 = 0, // 0 off (default privacy-first), 1 opt-in weather widget
    weather_city: u32 = 0, // 0..23 fixed coordinate city presets
    hide_fullscreen: u32 = 1, // 0 always show, 1 auto-hide during fullscreen apps/games
    auto_save: u32 = 0, // 0 manual save, 1 auto-save profile edits
    hover_expand: u32 = 0, // 0 click to expand, 1 hover-peek auto-expand/collapse
    widget_timer: u32 = 0, // 0 off, 1 built-in local focus timer (Pomodoro)
    auto_hide: u32 = 0, // 0 always visible, 1 tuck to thin top-edge handle when idle
    render_backend: u32 = 0, // 0 Vulkan first (default), 1 D3D11 + DirectComposition, 2 CPU layered

    pub fn valid(self: Visual) bool {
        return self.motion <= 3 and self.theme <= 2 and self.opacity >= 180 and self.opacity <= 255 and self.trigger <= 4 and self.icons <= 1 and self.effect <= 1 and self.confirm <= 3 and self.dwell_ms >= 150 and self.dwell_ms <= 1000 and self.gesture_dip >= 12 and self.gesture_dip <= 64 and self.island_position <= 9 and self.island_monitor <= monitor_follow_cursor and self.island_x <= 1000 and self.island_y <= 1000 and self.island_palette <= 7 and (self.island_style == 0 or (self.island_style >= 6 and self.island_style <= 9)) and self.render_quality <= 4 and self.lens_refraction <= 20 and self.lens_blur <= 12 and self.lens_dispersion <= 4 and self.lens_highlight <= 200 and self.lens_refresh <= 3 and self.island_width <= 150 and self.island_height <= 150 and self.island_radius <= 80 and self.island_width >= 75 and self.island_height >= 75 and self.widget_clock <= 1 and self.widget_media <= 1 and self.widget_weather <= 1 and self.weather_city < weather_city_count and self.hide_fullscreen <= 1 and self.auto_save <= 1 and self.hover_expand <= 1 and self.widget_timer <= 1 and self.auto_hide <= 1 and self.render_backend <= 2 and (if (self.trigger == 4) self.hotkey_mods == 0 and (self.hotkey_key == 5 or self.hotkey_key == 6) else validChord(self.hotkey_key, self.hotkey_mods));
    }

    pub fn validChord(key: u32, mods: u32) bool {
        const supported = key == 0x20 or (key >= 'A' and key <= 'Z') or (key >= '0' and key <= '9') or (key >= 0x70 and key <= 0x87);
        return supported and mods <= 7 and (mods & 3) != 0;
    }

    pub fn durationScale(self: Visual) f32 {
        return switch (self.motion) {
            2 => 0.65,
            3 => 1.5,
            else => 1.0,
        };
    }

    pub fn toStyleConfig(self: Visual) @import("render_style").StyleConfig {
        return .{
            .palette = self.island_palette,
            .material = self.island_style,
            .opacity = self.opacity,
            .radius = self.island_radius,
            .render_quality = self.render_quality,
            .lens_refraction = self.lens_refraction,
            .lens_blur = self.lens_blur,
            .lens_dispersion = self.lens_dispersion,
            .lens_highlight = self.lens_highlight,
            .lens_refresh = self.lens_refresh,
        };
    }

    pub fn applyStyleConfig(self: *Visual, cfg: @import("render_style").StyleConfig) void {
        const c = cfg.clamp();
        self.island_palette = c.palette;
        self.island_style = c.material;
        self.opacity = c.opacity;
        self.island_radius = c.radius;
        self.render_quality = c.render_quality;
        self.lens_refraction = c.lens_refraction;
        self.lens_blur = c.lens_blur;
        self.lens_dispersion = c.lens_dispersion;
        self.lens_highlight = c.lens_highlight;
        self.lens_refresh = c.lens_refresh;
    }

    fn needsV14(self: Visual) bool {
        return self.render_backend != 0;
    }

    fn needsV13(self: Visual) bool {
        return self.auto_hide != 0 or self.island_monitor == monitor_follow_cursor or self.weather_city >= 12;
    }

    fn needsV12(self: Visual) bool {
        return self.hover_expand != 0 or self.widget_timer != 0;
    }

    fn needsV11(self: Visual) bool {
        return self.widget_clock != 1 or self.widget_media != 1 or self.widget_weather != 0 or self.weather_city != 0 or self.hide_fullscreen != 1 or self.auto_save != 0;
    }
};

pub const Full = struct { wheel: dual.Config, visual: Visual = .{} };

pub fn encodeFull(cfg: *const dual.Config, visual: Visual, out: []u8) ![]const u8 {
    if (!visual.valid()) return error.InvalidProfile;
    const ver: u32 = if (visual.needsV14()) 14 else if (visual.needsV13()) 13 else if (visual.needsV12()) 12 else if (visual.needsV11()) 11 else if (visual.island_style == 9) 10 else if (visual.trigger == 4) 9 else 8;
    const head = try std.fmt.bufPrint(out, "PULSE-SHELF/{d}\n{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d},{d}", .{ ver, visual.motion, visual.theme, visual.opacity, visual.trigger, visual.icons, visual.hotkey_key, visual.hotkey_mods, visual.effect, visual.confirm, visual.dwell_ms, visual.gesture_dip, visual.island_position, visual.island_monitor, visual.island_x, visual.island_y, visual.island_palette, visual.island_style, visual.island_width, visual.island_height, visual.island_radius, visual.render_quality, visual.lens_refraction, visual.lens_blur, visual.lens_dispersion, visual.lens_highlight, visual.lens_refresh });
    const tail = if (ver == 14)
        try std.fmt.bufPrint(out[head.len..], ",{d},{d},{d},{d},{d},{d},{d},{d},{d},{d}\n", .{ visual.widget_clock, visual.widget_media, visual.widget_weather, visual.weather_city, visual.hide_fullscreen, visual.auto_save, visual.hover_expand, visual.widget_timer, visual.auto_hide, visual.render_backend })
    else if (ver == 13)
        try std.fmt.bufPrint(out[head.len..], ",{d},{d},{d},{d},{d},{d},{d},{d},{d}\n", .{ visual.widget_clock, visual.widget_media, visual.widget_weather, visual.weather_city, visual.hide_fullscreen, visual.auto_save, visual.hover_expand, visual.widget_timer, visual.auto_hide })
    else if (ver == 12)
        try std.fmt.bufPrint(out[head.len..], ",{d},{d},{d},{d},{d},{d},{d},{d}\n", .{ visual.widget_clock, visual.widget_media, visual.widget_weather, visual.weather_city, visual.hide_fullscreen, visual.auto_save, visual.hover_expand, visual.widget_timer })
    else if (ver == 11)
        try std.fmt.bufPrint(out[head.len..], ",{d},{d},{d},{d},{d},{d}\n", .{ visual.widget_clock, visual.widget_media, visual.widget_weather, visual.weather_city, visual.hide_fullscreen, visual.auto_save })
    else
        try std.fmt.bufPrint(out[head.len..], "\n", .{});
    const prefix_len = head.len + tail.len;
    const body = try encode(cfg, out[prefix_len..]);
    return out[0 .. prefix_len + body.len];
}

pub fn decodeFull(bytes: []const u8) !Full {
    if (bytes.len > capacity) return error.InvalidProfile;
    if (std.mem.startsWith(u8, bytes, "PULSE-SHELF/1\n") or std.mem.startsWith(u8, bytes, "PULSE-SHELF/1\r\n")) return .{ .wheel = try decode(bytes) };
    const first = std.mem.indexOfScalar(u8, bytes, '\n') orelse return error.InvalidProfile;
    const version3 = std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/3");
    const version4 = std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/4");
    const version5 = std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/5");
    const version6 = std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/6");
    const version7 = std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/7");
    const version14 = std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/14");
    const version13 = version14 or std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/13");
    const version12 = version13 or std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/12");
    const version11 = version12 or std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/11");
    const version10 = version11 or std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/10");
    const version9 = version10 or std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/9");
    const version8 = version9 or std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/8");
    if (!version3 and !version4 and !version5 and !version6 and !version7 and !version8 and !std.mem.eql(u8, trim(bytes[0..first]), "PULSE-SHELF/2")) return error.InvalidProfile;
    const rest = bytes[first + 1 ..];
    const next = std.mem.indexOfScalar(u8, rest, '\n') orelse return error.InvalidProfile;
    var values = std.mem.splitScalar(u8, trim(rest[0..next]), ',');
    var v: Visual = .{};
    v.motion = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.theme = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.opacity = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.trigger = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    v.icons = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    if (version3 or version4 or version5 or version6 or version7 or version8) {
        v.hotkey_key = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.hotkey_mods = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.effect = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    } else if (v.trigger > 2) return error.InvalidProfile;
    if (version4 or version5 or version6 or version7 or version8) {
        v.confirm = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.dwell_ms = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.gesture_dip = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    }
    if (version5 or version6 or version7 or version8) v.island_position = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    if (version6 or version7 or version8) {
        v.island_monitor = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.island_x = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.island_y = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.island_palette = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.island_style = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.island_width = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.island_height = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.island_radius = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    }
    if (version7 or version8) v.render_quality = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    if (version8) {
        v.lens_refraction = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.lens_blur = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.lens_dispersion = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.lens_highlight = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.lens_refresh = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    }
    if (version11) {
        v.widget_clock = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.widget_media = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.widget_weather = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.weather_city = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.hide_fullscreen = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.auto_save = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    }
    if (version12) {
        v.hover_expand = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
        v.widget_timer = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    }
    if (version13) {
        v.auto_hide = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    }
    if (version14) {
        v.render_backend = std.fmt.parseInt(u32, values.next() orelse return error.InvalidProfile, 10) catch return error.InvalidProfile;
    }
    if (!version10 and v.island_style == 9) return error.InvalidProfile;
    if (v.island_style >= 1 and v.island_style <= 5) v.island_style = 0;
    if (values.next() != null or (v.trigger == 4 and !version9) or !v.valid()) return error.InvalidProfile;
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

test "shortcut chords require Ctrl or Alt and reject Windows modifier and arbitrary VKs" {
    try std.testing.expect(Visual.validChord('K', 3));
    try std.testing.expect(Visual.validChord(0x87, 6));
    try std.testing.expect(!Visual.validChord('K', 4));
    try std.testing.expect(!Visual.validChord('K', 9));
    try std.testing.expect(!Visual.validChord(0x1b, 3));
}

test "missing custom binding remains an inert ID even in hidden slot" {
    var cfg: dual.Config = .{};
    cfg.inner[15] = "user.copy-name";
    var bytes: [capacity]u8 = undefined;
    const restored = try decode(try encode(&cfg, &bytes));
    try std.testing.expectEqualStrings("user.copy-name", restored.inner[15]);
}

test "V4 confirmation controls roundtrip and reject unsafe bounds" {
    var cfg: dual.Config = .{};
    var bytes: [capacity]u8 = undefined;
    const visual: Visual = .{ .confirm = 3, .dwell_ms = 500, .gesture_dip = 48 };
    const restored = try decodeFull(try encodeFull(&cfg, visual, &bytes));
    try std.testing.expectEqualDeep(visual, restored.visual);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .confirm = 4 }, &bytes));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .dwell_ms = 0 }, &bytes));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .gesture_dip = 65 }, &bytes));
    const old = "PULSE-SHELF/3\n1,0,255,0,1,32,3,1\n";
    @memcpy(bytes[0..old.len], old);
    const body = try encode(&cfg, bytes[old.len..]);
    const legacy = try decodeFull(bytes[0 .. old.len + body.len]);
    try std.testing.expectEqual(@as(u32, 1), legacy.visual.confirm);
}

test "V5 island anchor roundtrip and legacy default" {
    const cfg: dual.Config = .{};
    var bytes: [capacity]u8 = undefined;
    for (0..10) |anchor| {
        const visual: Visual = .{ .island_position = @intCast(anchor) };
        const restored = try decodeFull(try encodeFull(&cfg, visual, &bytes));
        try std.testing.expectEqualDeep(visual, restored.visual);
    }
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .island_position = 10 }, &bytes));
    const old = "PULSE-SHELF/4\n1,0,255,0,1,32,3,1,1,300,24\n";
    @memcpy(bytes[0..old.len], old);
    const body = try encode(&cfg, bytes[old.len..]);
    const legacy = try decodeFull(bytes[0 .. old.len + body.len]);
    try std.testing.expectEqual(@as(u32, 0), legacy.visual.island_position);
}

test "V6 island appearance and placement roundtrip" {
    const cfg: dual.Config = .{};
    var bytes: [capacity]u8 = undefined;
    const v: Visual = .{ .island_position = 9, .island_monitor = 3, .island_x = 740, .island_y = 840, .island_palette = 7, .island_style = 6, .island_width = 135, .island_height = 85, .island_radius = 0 };
    try std.testing.expectEqualDeep(v, (try decodeFull(try encodeFull(&cfg, v, &bytes))).visual);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .island_x = 1001 }, &bytes));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .island_width = 0 }, &bytes));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .island_radius = 81 }, &bytes));
    const old = "PULSE-SHELF/5\n1,0,255,0,1,32,3,1,1,300,24,8\n";
    @memcpy(bytes[0..old.len], old);
    const body = try encode(&cfg, bytes[old.len..]);
    const legacy = try decodeFull(bytes[0 .. old.len + body.len]);
    try std.testing.expectEqual(@as(u32, 8), legacy.visual.island_position);
    try std.testing.expectEqual(@as(u32, 100), legacy.visual.island_height);
    try std.testing.expectEqual(@as(u32, 18), legacy.visual.island_radius);
}

test "V7 rendering quality and system materials" {
    const cfg: dual.Config = .{};
    var bytes: [capacity]u8 = undefined;
    const v: Visual = .{ .island_style = 7, .render_quality = 4 };
    try std.testing.expectEqualDeep(v, (try decodeFull(try encodeFull(&cfg, v, &bytes))).visual);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .render_quality = 5 }, &bytes));
}

test "V8 optical options persist and remain bounded" {
    const cfg: dual.Config = .{};
    var bytes: [capacity]u8 = undefined;
    const v: Visual = .{ .island_style = 8, .lens_refraction = 20, .lens_blur = 12, .lens_dispersion = 4, .lens_highlight = 200, .lens_refresh = 3 };
    try std.testing.expectEqualDeep(v, (try decodeFull(try encodeFull(&cfg, v, &bytes))).visual);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .lens_refraction = 21 }, &bytes));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .lens_refresh = 4 }, &bytes));
    const old = "PULSE-SHELF/7\n1,0,255,0,1,32,3,1,1,300,24,0,0,500,0,0,8,100,100,18,0\n";
    @memcpy(bytes[0..old.len], old);
    const body = try encode(&cfg, bytes[old.len..]);
    const legacy = try decodeFull(bytes[0 .. old.len + body.len]);
    try std.testing.expectEqual(@as(u32, 11), legacy.visual.lens_refraction);
    try std.testing.expectEqual(@as(u32, 0), legacy.visual.lens_refresh);
}

test "V9 side buttons roundtrip only as window-local triggers" {
    const cfg: dual.Config = .{};
    var bytes: [capacity]u8 = undefined;
    const side: Visual = .{ .trigger = 4, .hotkey_key = 6, .hotkey_mods = 0 };
    const encoded = try encodeFull(&cfg, side, &bytes);
    try std.testing.expect(std.mem.startsWith(u8, encoded, "PULSE-SHELF/9\n"));
    try std.testing.expectEqualDeep(side, (try decodeFull(encoded)).visual);
    bytes["PULSE-SHELF/".len] = '8';
    try std.testing.expectError(error.InvalidProfile, decodeFull(encoded));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .trigger = 2, .hotkey_key = 6 }, &bytes));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .trigger = 4, .hotkey_key = 6 }, &bytes));
}

test "retired simulated materials migrate to solid and Mica Alt roundtrips" {
    const cfg: dual.Config = .{};
    var buf: [capacity]u8 = undefined;
    const legacy = "PULSE-SHELF/7\n1,0,255,0,1,32,3,1,1,300,24,0,0,500,0,0,4,100,100,18,0\n";
    @memcpy(buf[0..legacy.len], legacy);
    const body = try encode(&cfg, buf[legacy.len..]);
    try std.testing.expectEqual(@as(u32, 0), (try decodeFull(buf[0 .. legacy.len + body.len])).visual.island_style);
    const style: Visual = .{ .island_style = 9 };
    const encoded = try encodeFull(&cfg, style, &buf);
    try std.testing.expect(std.mem.startsWith(u8, encoded, "PULSE-SHELF/10\n"));
    try std.testing.expectEqualDeep(style, (try decodeFull(encoded)).visual);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .island_style = 4 }, &buf));
}

test "V11 island widgets, fullscreen auto-hide, and auto-save roundtrip and validate bounds" {
    var cfg: dual.Config = .{};
    cfg.inner[0] = "shelf.copy_name";
    cfg.inner[1] = "shelf.reveal";
    cfg.inner[2] = "shelf.search";
    cfg.inner[3] = "shelf.collect";
    var buf: [capacity]u8 = undefined;
    const v: Visual = .{ .widget_clock = 0, .widget_media = 1, .widget_weather = 1, .weather_city = 5, .hide_fullscreen = 0, .auto_save = 1 };
    const encoded = try encodeFull(&cfg, v, &buf);
    try std.testing.expect(std.mem.startsWith(u8, encoded, "PULSE-SHELF/11\n"));
    const restored = try decodeFull(encoded);
    try std.testing.expectEqualDeep(v, restored.visual);
    try std.testing.expectEqualStrings("shelf.collect", restored.wheel.inner[3]);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .weather_city = weather_city_count }, &buf));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .widget_weather = 2 }, &buf));
}

test "V12 hover-peek and focus timer roundtrip and reject out-of-range values" {
    const cfg: dual.Config = .{};
    var buf: [capacity]u8 = undefined;
    const v: Visual = .{ .hover_expand = 1, .widget_timer = 1 };
    const encoded = try encodeFull(&cfg, v, &buf);
    try std.testing.expect(std.mem.startsWith(u8, encoded, "PULSE-SHELF/12\n"));
    const restored = try decodeFull(encoded);
    try std.testing.expectEqualDeep(v, restored.visual);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .hover_expand = 2 }, &buf));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .widget_timer = 2 }, &buf));
}

test "V13 top-edge auto-hide, follow-cursor monitor, and 24 cities roundtrip cleanly" {
    const cfg: dual.Config = .{};
    var buf: [capacity]u8 = undefined;
    const v: Visual = .{ .auto_hide = 1, .island_monitor = monitor_follow_cursor, .weather_city = 23 };
    const encoded = try encodeFull(&cfg, v, &buf);
    try std.testing.expect(std.mem.startsWith(u8, encoded, "PULSE-SHELF/13\n"));
    const restored = try decodeFull(encoded);
    try std.testing.expectEqualDeep(v, restored.visual);
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .auto_hide = 2 }, &buf));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .island_monitor = monitor_follow_cursor + 1 }, &buf));
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .weather_city = weather_city_count }, &buf));
}

test "V14 render_backend roundtrips and rejects invalid backend values" {
    const cfg: dual.Config = .{};
    var buf: [capacity]u8 = undefined;
    for ([_]u32{ 1, 2 }) |backend| {
        const v: Visual = .{ .render_backend = backend };
        const encoded = try encodeFull(&cfg, v, &buf);
        try std.testing.expect(std.mem.startsWith(u8, encoded, "PULSE-SHELF/14\n"));
        const restored = try decodeFull(encoded);
        try std.testing.expectEqualDeep(v, restored.visual);
    }
    try std.testing.expectError(error.InvalidProfile, encodeFull(&cfg, .{ .render_backend = 3 }, &buf));
}
