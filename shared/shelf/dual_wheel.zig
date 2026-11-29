//! Two complete concentric annuli with stable action slots and exact hit tests.
//! The renderer uses these same sector angles and radii. No angular/radial gaps.
const std = @import("std");

pub const max_slots: usize = 16;
pub const center_slot: usize = max_slots * 2;
pub const slot_count: usize = center_slot + 1;
pub const Ring = enum { inner, outer };

pub const Config = struct {
    inner_count: u8 = 6,
    outer_count: u8 = 10,
    separators: bool = true,
    inner: [max_slots][]const u8 = @splat(""),
    outer: [max_slots][]const u8 = @splat(""),

    pub fn valid(self: *const Config) bool {
        return self.inner_count >= 2 and self.inner_count <= max_slots and
            self.outer_count >= 2 and self.outer_count <= max_slots;
    }

    pub fn count(self: *const Config, ring: Ring) usize {
        return if (ring == .inner) self.inner_count else self.outer_count;
    }

    pub fn setCount(self: *Config, ring: Ring, n: u8) bool {
        if (n < 2 or n > max_slots) return false;
        switch (ring) {
            .inner => self.inner_count = n,
            .outer => self.outer_count = n,
        }
        return true;
    }

    // IDs must be stable, provider-owned strings. This stores a borrowed
    // reference, not user script source or transient host data.
    pub fn assign(self: *Config, ring: Ring, index: usize, id: []const u8) bool {
        if (index >= self.count(ring) or id.len > 96) return false;
        switch (ring) {
            .inner => self.inner[index] = id,
            .outer => self.outer[index] = id,
        }
        return true;
    }

    pub fn idAt(self: *const Config, slot: usize) []const u8 {
        if (slot < self.inner_count) return self.inner[slot];
        if (slot >= max_slots and slot - max_slots < self.outer_count) return self.outer[slot - max_slots];
        return "";
    }
};

pub const Arc = struct {
    start_deg: f32,
    sweep_deg: f32,
    center_deg: f32,
};

pub fn arc(n: usize, slot: usize) Arc {
    const sweep = 360.0 / @as(f32, @floatFromInt(n));
    const center = 270.0 + sweep * @as(f32, @floatFromInt(slot));
    return .{ .start_deg = center - sweep * 0.5, .sweep_deg = sweep, .center_deg = center };
}

pub const Layout = struct {
    center_radius: f32,
    split_radius: f32,
    outer_radius: f32,
    inner_count: u8,
    outer_count: u8,

    // Radius is chosen in physical-independent logical units. Keep a minimum
    // usable arc length at the midline of each ring. If it cannot fit, refuse
    // the wheel and let the host retain its ordinary action panel.
    pub fn compute(config: *const Config, available_dip: f32) ?Layout {
        if (!config.valid() or !std.math.isFinite(available_dip)) return null;
        const inner_n: f32 = @floatFromInt(config.inner_count);
        const outer_n: f32 = @floatFromInt(config.outer_count);
        const desired = @max(156.0, @max(inner_n * 15.0, outer_n * 10.0));
        const minimum = @max(110.0, @max(inner_n * 11.0, outer_n * 7.0));
        const radius = @min(desired, (available_dip - 16.0) * 0.5);
        if (radius < minimum) return null;
        return .{
            .center_radius = radius * 0.24,
            .split_radius = radius * 0.58,
            .outer_radius = radius,
            .inner_count = config.inner_count,
            .outer_count = config.outer_count,
        };
    }

    // Local coordinates relative to the shared center, in DIPs. Boundaries
    // belong to exactly one sector. At split_radius the outer ring wins.
    pub fn hit(self: Layout, x: f32, y: f32) ?usize {
        if (!std.math.isFinite(x) or !std.math.isFinite(y)) return null;
        const r2 = x * x + y * y;
        if (r2 > self.outer_radius * self.outer_radius) return null;
        if (r2 < self.center_radius * self.center_radius) return center_slot;
        const outer = r2 >= self.split_radius * self.split_radius;
        const n: usize = if (outer) self.outer_count else self.inner_count;
        const sweep = 360.0 / @as(f32, @floatFromInt(n));
        const deg = std.math.atan2(y, x) * (180.0 / std.math.pi);
        const offset = @mod(deg - 270.0 + sweep * 0.5, 360.0);
        const i: usize = @min(n - 1, @as(usize, @intFromFloat(@floor(offset / sweep))));
        return (if (outer) max_slots else @as(usize, 0)) + i;
    }
};

test "full inner and outer circles hit at every angle, independent counts and resize" {
    var cfg: Config = .{};
    try std.testing.expect(cfg.setCount(.inner, 5));
    try std.testing.expect(cfg.setCount(.outer, 13));
    try std.testing.expect(!cfg.setCount(.outer, 17));
    try std.testing.expect(cfg.assign(.outer, 12, "custom.sample"));
    try std.testing.expectEqualStrings("custom.sample", cfg.idAt(max_slots + 12));
    const layout = Layout.compute(&cfg, 1000).?;
    const smaller = Layout.compute(&cfg, 260).?;
    try std.testing.expect(smaller.outer_radius < layout.outer_radius);
    try std.testing.expect(Layout.compute(&cfg, 100) == null);
    try std.testing.expectEqual(@as(?usize, center_slot), layout.hit(0, 0));
    try std.testing.expectEqual(@as(?usize, max_slots + 3), layout.hit(layout.split_radius, 0));
    try std.testing.expect(layout.hit(layout.outer_radius + 1, 0) == null);
    for (0..720) |i| {
        const rad = @as(f32, @floatFromInt(i)) * (std.math.pi / 360.0);
        const r1 = (layout.center_radius + layout.split_radius) * 0.5;
        const r2 = (layout.split_radius + layout.outer_radius) * 0.5;
        try std.testing.expect(layout.hit(@cos(rad) * r1, @sin(rad) * r1).? < 5);
        const outer = layout.hit(@cos(rad) * r2, @sin(rad) * r2).?;
        try std.testing.expect(outer >= max_slots and outer < max_slots + 13);
    }
    for (0..cfg.count(.outer)) |i| {
        const rad = arc(cfg.count(.outer), i).center_deg * (std.math.pi / 180.0);
        const r = (layout.split_radius + layout.outer_radius) * 0.5;
        try std.testing.expectEqual(@as(?usize, max_slots + i), layout.hit(@cos(rad) * r, @sin(rad) * r));
    }
}
