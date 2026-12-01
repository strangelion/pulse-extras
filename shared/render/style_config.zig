//! Shared reusable visual style & material configuration for Pulse extensions.
//! ABI-identical to `shared/render/style_config.h` (`PulseStyleConfig`, 40 bytes).
const std = @import("std");

pub const Preset = enum(u32) {
    default = 0,
    liquid_frost = 1,
    clear_glass = 2,
    acrylic_dark = 3,
    mica_ivory = 4,
    economy_solid = 5,
};

pub const StyleConfig = extern struct {
    palette: u32 = 0, // 0=follow, 1..7 explicit palette
    material: u32 = 0, // 0=solid, 6=system acrylic, 7=mica, 8=liquid glass, 9=mica alt
    opacity: u32 = 255, // 180..255
    radius: u32 = 18, // 0..80 DIP
    render_quality: u32 = 0, // 0=auto, 1=economy, 2=standard, 3=high, 4=ultra
    lens_refraction: u32 = 11, // 0..20 px
    lens_blur: u32 = 3, // 0..12 px
    lens_dispersion: u32 = 2, // 0..4 px
    lens_highlight: u32 = 100, // 0..200 %
    lens_refresh: u32 = 0, // 0=adaptive, 1=economy, 2=normal, 3=fast

    comptime {
        if (@sizeOf(StyleConfig) != 40) @compileError("StyleConfig ABI mismatch");
    }

    pub fn fromPreset(preset: Preset) StyleConfig {
        return switch (preset) {
            .default => .{},
            .liquid_frost => .{ .palette = 2, .material = 8, .opacity = 244, .radius = 20, .render_quality = 0, .lens_refraction = 12, .lens_blur = 5, .lens_dispersion = 2, .lens_highlight = 120, .lens_refresh = 0 },
            .clear_glass => .{ .palette = 0, .material = 8, .opacity = 232, .radius = 22, .render_quality = 3, .lens_refraction = 15, .lens_blur = 2, .lens_dispersion = 3, .lens_highlight = 150, .lens_refresh = 3 },
            .acrylic_dark => .{ .palette = 1, .material = 6, .opacity = 240, .radius = 18, .render_quality = 0 },
            .mica_ivory => .{ .palette = 7, .material = 7, .opacity = 250, .radius = 18, .render_quality = 0 },
            .economy_solid => .{ .palette = 1, .material = 0, .opacity = 255, .radius = 14, .render_quality = 1, .lens_refraction = 0, .lens_blur = 0, .lens_dispersion = 0, .lens_highlight = 0, .lens_refresh = 1 },
        };
    }

    pub fn valid(self: StyleConfig) bool {
        const mat_ok = self.material == 0 or (self.material >= 6 and self.material <= 9);
        return self.palette <= 7 and mat_ok and self.opacity >= 180 and self.opacity <= 255 and
            self.radius <= 80 and self.render_quality <= 4 and self.lens_refraction <= 20 and
            self.lens_blur <= 12 and self.lens_dispersion <= 4 and self.lens_highlight <= 200 and
            self.lens_refresh <= 3;
    }

    pub fn clamp(self: StyleConfig) StyleConfig {
        var c = self;
        if (c.palette > 7) c.palette = 0;
        if (c.material != 0 and (c.material < 6 or c.material > 9)) c.material = 0;
        c.opacity = std.math.clamp(c.opacity, 180, 255);
        c.radius = @min(c.radius, 80);
        if (c.render_quality > 4) c.render_quality = 0;
        c.lens_refraction = @min(c.lens_refraction, 20);
        c.lens_blur = @min(c.lens_blur, 12);
        c.lens_dispersion = @min(c.lens_dispersion, 4);
        c.lens_highlight = @min(c.lens_highlight, 200);
        if (c.lens_refresh > 3) c.lens_refresh = 0;
        return c;
    }

    pub fn encode(self: StyleConfig, out: []u8) ![]const u8 {
        if (!self.valid()) return error.InvalidStyle;
        return std.fmt.bufPrint(out, "PULSE-STYLE/1 {d},{d},{d},{d},{d},{d},{d},{d},{d},{d}", .{
            self.palette,         self.material,  self.opacity,         self.radius,         self.render_quality,
            self.lens_refraction, self.lens_blur, self.lens_dispersion, self.lens_highlight, self.lens_refresh,
        });
    }

    pub fn decode(text: []const u8) !StyleConfig {
        const prefix = "PULSE-STYLE/1 ";
        if (text.len <= prefix.len or text.len > 128 or !std.mem.startsWith(u8, text, prefix)) return error.InvalidStyle;
        const body = std.mem.trimEnd(u8, text[prefix.len..], " \r\n");
        var it = std.mem.splitScalar(u8, body, ',');
        var vals: [10]u32 = undefined;
        for (&vals) |*dst| {
            const tok = it.next() orelse return error.InvalidStyle;
            if (tok.len == 0 or tok.len > 4) return error.InvalidStyle;
            dst.* = std.fmt.parseInt(u32, tok, 10) catch return error.InvalidStyle;
        }
        if (it.next() != null) return error.InvalidStyle;
        const cfg: StyleConfig = .{
            .palette = vals[0],
            .material = vals[1],
            .opacity = vals[2],
            .radius = vals[3],
            .render_quality = vals[4],
            .lens_refraction = vals[5],
            .lens_blur = vals[6],
            .lens_dispersion = vals[7],
            .lens_highlight = vals[8],
            .lens_refresh = vals[9],
        };
        if (!cfg.valid()) return error.InvalidStyle;
        return cfg;
    }
};

test "shared StyleConfig presets, clamp, and portable codec roundtrip" {
    var buf: [128]u8 = undefined;
    for (std.enums.values(Preset)) |preset| {
        const cfg = StyleConfig.fromPreset(preset);
        try std.testing.expect(cfg.valid());
        const encoded = try cfg.encode(&buf);
        const decoded = try StyleConfig.decode(encoded);
        try std.testing.expectEqualDeep(cfg, decoded);
    }
    const clamped = (StyleConfig{ .palette = 99, .material = 4, .opacity = 50, .radius = 999, .lens_refraction = 99 }).clamp();
    try std.testing.expect(clamped.valid());
    try std.testing.expectEqual(@as(u32, 180), clamped.opacity);
    try std.testing.expectEqual(@as(u32, 80), clamped.radius);
    try std.testing.expectEqual(@as(u32, 20), clamped.lens_refraction);
    try std.testing.expectError(error.InvalidStyle, StyleConfig.decode("PULSE-STYLE/1 0,4,255,18,0,11,3,2,100,0"));
    try std.testing.expectError(error.InvalidStyle, StyleConfig.decode("PULSE-STYLE/1 0,0,255"));
}
