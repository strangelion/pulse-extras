//! Pure OS-independent Smart Shelf wheel and island geometry in logical DIPs.
//!
//! Paint, hit-testing, and keyboard/accessibility share this exact `Layout`.
//! Screen pixels convert once via validated `DisplayMetrics`.
//! Hysteresis applies ONLY to active hover highlight; commit hit-testing checks
//! the exact stationary drawn sector and never commits in dead zone, gap,
//! disabled slot, or outside the outer radius.
const std = @import("std");

pub const min_dpi: f32 = 48.0;
pub const max_dpi: f32 = 960.0;
pub const max_sectors: usize = 8;

// Separate dual-ring layout; the legacy single-ring gesture fixtures retain
// their existing gap and cancellation contract.
pub const dual = @import("dual_wheel.zig");

pub const Point = struct {
    x: f32,
    y: f32,

    pub fn isFinite(self: Point) bool {
        return std.math.isFinite(self.x) and std.math.isFinite(self.y);
    }
};

pub const Rect = struct {
    left: f32,
    top: f32,
    right: f32,
    bottom: f32,

    pub fn width(self: Rect) f32 {
        return self.right - self.left;
    }

    pub fn height(self: Rect) f32 {
        return self.bottom - self.top;
    }

    pub fn isValid(self: Rect) bool {
        return std.math.isFinite(self.left) and std.math.isFinite(self.top) and
            std.math.isFinite(self.right) and std.math.isFinite(self.bottom) and
            self.right > self.left and self.bottom > self.top;
    }

    pub fn contains(self: Rect, pt: Point) bool {
        return pt.x >= self.left and pt.x <= self.right and pt.y >= self.top and pt.y <= self.bottom;
    }
};

pub const DisplayMetrics = struct {
    /// Monitor work area in logical DIPs (supports negative origins).
    work_area: Rect,
    dpi: f32 = 96.0,

    pub fn isValid(self: DisplayMetrics) bool {
        return self.work_area.isValid() and std.math.isFinite(self.dpi) and
            self.dpi >= min_dpi and self.dpi <= max_dpi;
    }

    pub fn scale(self: DisplayMetrics) f32 {
        return self.dpi / 96.0;
    }

    pub fn pixelsToDip(self: DisplayMetrics, px: Point) error{InvalidGeometry}!Point {
        if (!self.isValid() or !px.isFinite()) return error.InvalidGeometry;
        const s = self.scale();
        return .{ .x = px.x / s, .y = px.y / s };
    }

    pub fn dipToPixels(self: DisplayMetrics, dip: Point) error{InvalidGeometry}!Point {
        if (!self.isValid() or !dip.isFinite()) return error.InvalidGeometry;
        const s = self.scale();
        return .{ .x = dip.x * s, .y = dip.y * s };
    }
};

pub const WheelConfig = struct {
    sector_count: usize = 6,
    outer_radius: f32 = 120.0,
    dead_zone: f32 = 36.0,
    sector_gap_deg: f32 = 4.0,
    radial_hysteresis: f32 = 4.0,
    angular_hysteresis_deg: f32 = 4.0,
    edge_margin: f32 = 8.0,
    /// Angle of sector 0 center in degrees (0 = East, -90 / 270 = North).
    start_angle_deg: f32 = 270.0,

    pub fn isValid(self: WheelConfig) bool {
        if (self.sector_count == 0 or self.sector_count > max_sectors) return false;
        if (!std.math.isFinite(self.outer_radius) or !std.math.isFinite(self.dead_zone) or
            !std.math.isFinite(self.sector_gap_deg) or !std.math.isFinite(self.radial_hysteresis) or
            !std.math.isFinite(self.angular_hysteresis_deg) or !std.math.isFinite(self.edge_margin) or
            !std.math.isFinite(self.start_angle_deg)) return false;
        if (self.dead_zone <= 0 or self.outer_radius <= self.dead_zone + 16.0) return false;
        if (self.edge_margin < 0 or self.radial_hysteresis < 0 or self.angular_hysteresis_deg < 0) return false;
        const sweep = 360.0 / @as(f32, @floatFromInt(self.sector_count));
        if (self.sector_gap_deg < 0 or self.sector_gap_deg >= sweep * 0.5) return false;
        return true;
    }
};

pub const SectorArc = struct {
    slot: u8 = 0,
    /// Half-open angular interval [start_deg, end_deg) normalized in [0, 360).
    start_deg: f32 = 0,
    end_deg: f32 = 0,
    center_deg: f32 = 0,
    sweep_deg: f32 = 0,
};

pub const HitResult = union(enum) {
    dead_zone,
    gap,
    outside,
    sector: u8,
};

pub const Presentation = union(enum) {
    wheel: WheelLayout,
    list_fallback: Rect,
};

pub fn normalizeAngle(deg: f32) f32 {
    var a = @mod(deg, 360.0);
    if (a < 0) a += 360.0;
    if (a >= 360.0) a = 0.0;
    return a;
}

/// Shortest signed angular distance (target - origin) in [-180, 180).
pub fn angularDelta(origin_deg: f32, target_deg: f32) f32 {
    var d = normalizeAngle(target_deg - origin_deg);
    if (d >= 180.0) d -= 360.0;
    return d;
}

pub const WheelLayout = struct {
    center: Point,
    invocation: Point,
    bounds: Rect,
    outer_radius: f32,
    dead_zone: f32,
    radial_hysteresis: f32,
    angular_hysteresis_deg: f32,
    sector_count: usize,
    sectors: [max_sectors]SectorArc = @splat(.{}),
    clamped: bool = false,
    /// True when work-area clamping moved the center so the initial pointer
    /// position lies outside the inner dead zone; caller must require a fresh
    /// intentional move or click before preselecting/committing.
    requires_fresh_move: bool = false,

    pub fn compute(invocation_dip: Point, display: DisplayMetrics, config: WheelConfig) error{InvalidGeometry}!Presentation {
        if (!invocation_dip.isFinite() or !display.isValid() or !config.isValid()) return error.InvalidGeometry;
        const needed = 2.0 * (config.outer_radius + config.edge_margin);
        if (display.work_area.width() < needed or display.work_area.height() < needed) {
            // Monitor work area too small for a legible ring: fall back to a
            // clamped ordinary action list inside the work area.
            const w = @min(260.0, display.work_area.width());
            const h = @min(240.0, display.work_area.height());
            const left = std.math.clamp(invocation_dip.x - w * 0.5, display.work_area.left, display.work_area.right - w);
            const top = std.math.clamp(invocation_dip.y - h * 0.5, display.work_area.top, display.work_area.bottom - h);
            return .{ .list_fallback = .{ .left = left, .top = top, .right = left + w, .bottom = top + h } };
        }

        const pad = config.outer_radius + config.edge_margin;
        const cx = std.math.clamp(invocation_dip.x, display.work_area.left + pad, display.work_area.right - pad);
        const cy = std.math.clamp(invocation_dip.y, display.work_area.top + pad, display.work_area.bottom - pad);
        const clamped = (cx != invocation_dip.x) or (cy != invocation_dip.y);
        const dx = invocation_dip.x - cx;
        const dy = invocation_dip.y - cy;
        const dist_sq = dx * dx + dy * dy;
        const requires_fresh = clamped and dist_sq >= config.dead_zone * config.dead_zone;

        var layout: WheelLayout = .{
            .center = .{ .x = cx, .y = cy },
            .invocation = invocation_dip,
            .bounds = .{
                .left = cx - config.outer_radius,
                .top = cy - config.outer_radius,
                .right = cx + config.outer_radius,
                .bottom = cy + config.outer_radius,
            },
            .outer_radius = config.outer_radius,
            .dead_zone = config.dead_zone,
            .radial_hysteresis = config.radial_hysteresis,
            .angular_hysteresis_deg = config.angular_hysteresis_deg,
            .sector_count = config.sector_count,
            .clamped = clamped,
            .requires_fresh_move = requires_fresh,
        };

        const full_step = 360.0 / @as(f32, @floatFromInt(config.sector_count));
        const usable_sweep = full_step - config.sector_gap_deg;
        const half_sweep = usable_sweep * 0.5;
        for (0..config.sector_count) |i| {
            const center_deg = normalizeAngle(config.start_angle_deg + full_step * @as(f32, @floatFromInt(i)));
            const start_deg = normalizeAngle(center_deg - half_sweep);
            const end_deg = normalizeAngle(center_deg + half_sweep);
            layout.sectors[i] = .{
                .slot = @intCast(i),
                .start_deg = start_deg,
                .end_deg = end_deg,
                .center_deg = center_deg,
                .sweep_deg = usable_sweep,
            };
        }
        return .{ .wheel = layout };
    }

    fn angleInArc(angle_deg: f32, arc: SectorArc, expand_deg: f32) bool {
        const half = arc.sweep_deg * 0.5 + expand_deg;
        const delta = angularDelta(arc.center_deg, angle_deg);
        // Half-open deterministic boundary rule: [-half, +half).
        return delta >= -half and delta < half;
    }

    /// Strict stationary hit-test used for commits and fresh hover.
    /// Returns `.sector(slot)` ONLY inside the exact drawn sector arc and
    /// radial band `[dead_zone, outer_radius]`.
    pub fn exactHit(self: *const WheelLayout, pt: Point) HitResult {
        if (!pt.isFinite()) return .outside;
        const dx = pt.x - self.center.x;
        const dy = pt.y - self.center.y;
        const dist = @sqrt(dx * dx + dy * dy);
        if (dist < self.dead_zone) return .dead_zone;
        if (dist > self.outer_radius) return .outside;
        const angle = normalizeAngle(std.math.atan2(dy, dx) * (180.0 / std.math.pi));
        for (self.sectors[0..self.sector_count]) |arc| {
            if (angleInArc(angle, arc, 0.0)) return .{ .sector = arc.slot };
        }
        return .gap;
    }

    /// Hover hit-test with radial and angular hysteresis for an already-active
    /// enabled sector. Hysteresis never extends past `outer_radius` and never
    /// turns a disabled slot or invalid region into a commit target.
    pub fn hoverHit(self: *const WheelLayout, pt: Point, active_slot: ?u8, enabled: [max_sectors]bool) HitResult {
        const exact = self.exactHit(pt);
        switch (exact) {
            .sector => |slot| return .{ .sector = slot },
            .outside => return .outside,
            .dead_zone, .gap => {
                const prev = active_slot orelse return exact;
                if (prev >= self.sector_count or !enabled[prev]) return exact;
                const dx = pt.x - self.center.x;
                const dy = pt.y - self.center.y;
                const dist = @sqrt(dx * dx + dy * dy);
                const min_r = @max(0.0, self.dead_zone - self.radial_hysteresis);
                if (dist < min_r or dist > self.outer_radius) return exact;
                const angle = normalizeAngle(std.math.atan2(dy, dx) * (180.0 / std.math.pi));
                if (angleInArc(angle, self.sectors[prev], self.angular_hysteresis_deg)) {
                    return .{ .sector = prev };
                }
                return exact;
            },
        }
    }

    /// Authoritative commit hit-test: stationary drawn geometry only, and the
    /// hit sector must be enabled.
    pub fn commitHit(self: *const WheelLayout, pt: Point, enabled: [max_sectors]bool) ?u8 {
        return switch (self.exactHit(pt)) {
            .sector => |slot| if (slot < self.sector_count and enabled[slot]) slot else null,
            else => null,
        };
    }
};

pub const IslandLayout = struct {
    compact: Rect,
    expanded: Rect,

    pub fn compute(anchor_top_center: Point, display: DisplayMetrics) error{InvalidGeometry}!IslandLayout {
        if (!anchor_top_center.isFinite() or !display.isValid()) return error.InvalidGeometry;
        const wa = display.work_area;
        const compact_w = @min(220.0, wa.width());
        const compact_h = @min(38.0, wa.height());
        const expanded_w = @min(360.0, wa.width());
        const expanded_h = @min(260.0, wa.height());

        const cl = std.math.clamp(anchor_top_center.x - compact_w * 0.5, wa.left, wa.right - compact_w);
        const ct = std.math.clamp(anchor_top_center.y, wa.top, wa.bottom - compact_h);
        const el = std.math.clamp(anchor_top_center.x - expanded_w * 0.5, wa.left, wa.right - expanded_w);
        const et = std.math.clamp(anchor_top_center.y, wa.top, wa.bottom - expanded_h);
        return .{
            .compact = .{ .left = cl, .top = ct, .right = cl + compact_w, .bottom = ct + compact_h },
            .expanded = .{ .left = el, .top = et, .right = el + expanded_w, .bottom = et + expanded_h },
        };
    }
};

test "wheel clamps to negative-origin monitor and sets requires_fresh_move near edges" {
    const display: DisplayMetrics = .{
        .work_area = .{ .left = -1920, .top = 0, .right = 0, .bottom = 1080 },
        .dpi = 144.0,
    };
    const px = try display.dipToPixels(.{ .x = -1900, .y = 10 });
    const roundtrip = try display.pixelsToDip(px);
    try std.testing.expectApproxEqAbs(@as(f32, -1900), roundtrip.x, 0.01);

    const pres = try WheelLayout.compute(.{ .x = -1915, .y = 5 }, display, .{});
    const wheel = switch (pres) {
        .wheel => |w| w,
        .list_fallback => return error.TestUnexpectedResult,
    };
    try std.testing.expect(wheel.clamped);
    try std.testing.expect(wheel.requires_fresh_move);
    try std.testing.expect(wheel.bounds.left >= display.work_area.left);
    try std.testing.expect(wheel.bounds.top >= display.work_area.top);
    try std.testing.expect(wheel.bounds.right <= display.work_area.right);
    try std.testing.expect(wheel.bounds.bottom <= display.work_area.bottom);
}

test "tiny work area degrades to clamped list_fallback and invalid DPI/NaN are rejected" {
    const tiny: DisplayMetrics = .{
        .work_area = .{ .left = 0, .top = 0, .right = 200, .bottom = 200 },
        .dpi = 192.0,
    };
    const pres = try WheelLayout.compute(.{ .x = 100, .y = 100 }, tiny, .{});
    switch (pres) {
        .list_fallback => |rect| {
            try std.testing.expect(rect.left >= 0 and rect.right <= 200);
            try std.testing.expect(rect.top >= 0 and rect.bottom <= 200);
        },
        .wheel => return error.TestUnexpectedResult,
    }
    try std.testing.expectError(error.InvalidGeometry, WheelLayout.compute(.{ .x = std.math.nan(f32), .y = 0 }, tiny, .{}));
    try std.testing.expectError(error.InvalidGeometry, WheelLayout.compute(.{ .x = 50, .y = 50 }, .{ .work_area = tiny.work_area, .dpi = 10.0 }, .{}));
}

test "dead zone, gaps, sectors, hysteresis, and stationary commit rules" {
    const display: DisplayMetrics = .{
        .work_area = .{ .left = 0, .top = 0, .right = 1920, .bottom = 1080 },
        .dpi = 96.0,
    };
    const wheel = (try WheelLayout.compute(.{ .x = 500, .y = 500 }, display, .{ .sector_count = 6 })).wheel;
    try std.testing.expect(!wheel.clamped and !wheel.requires_fresh_move);

    var enabled: [max_sectors]bool = @splat(true);
    enabled[1] = false;

    // Center dead zone never commits.
    try std.testing.expectEqual(HitResult.dead_zone, wheel.exactHit(.{ .x = 500, .y = 500 }));
    try std.testing.expect(wheel.commitHit(.{ .x = 500, .y = 500 }, enabled) == null);

    // Outside outer radius never commits.
    try std.testing.expectEqual(HitResult.outside, wheel.exactHit(.{ .x = 500, .y = 500 - 125 }));
    try std.testing.expect(wheel.commitHit(.{ .x = 500, .y = 500 - 125 }, enabled) == null);

    // Sector 0 is centered at North (270 deg => dy < 0, dx == 0).
    const north: Point = .{ .x = 500, .y = 500 - 80 };
    try std.testing.expectEqual(HitResult{ .sector = 0 }, wheel.exactHit(north));
    try std.testing.expectEqual(@as(?u8, 0), wheel.commitHit(north, enabled));

    // Gap between sector 0 (270 deg) and sector 1 (330 deg) is at 300 deg.
    const rad300 = 300.0 * (std.math.pi / 180.0);
    const in_gap: Point = .{ .x = 500 + 80 * @cos(rad300), .y = 500 + 80 * @sin(rad300) };
    try std.testing.expectEqual(HitResult.gap, wheel.exactHit(in_gap));
    try std.testing.expect(wheel.commitHit(in_gap, enabled) == null);
    // Hover hysteresis holds active sector 0 across the 2-degree half-gap, but commit still rejects the gap.
    try std.testing.expectEqual(HitResult{ .sector = 0 }, wheel.hoverHit(in_gap, 0, enabled));
    try std.testing.expect(wheel.commitHit(in_gap, enabled) == null);

    // Sector 1 (330 deg) is disabled: exactHit sees sector 1, commitHit rejects it.
    const rad330 = 330.0 * (std.math.pi / 180.0);
    const in_s1: Point = .{ .x = 500 + 80 * @cos(rad330), .y = 500 + 80 * @sin(rad330) };
    try std.testing.expectEqual(HitResult{ .sector = 1 }, wheel.exactHit(in_s1));
    try std.testing.expect(wheel.commitHit(in_s1, enabled) == null);

    // All 6 sectors are reachable at their exact centers.
    for (0..6) |i| {
        const ang = wheel.sectors[i].center_deg * (std.math.pi / 180.0);
        const pt: Point = .{ .x = 500 + 80 * @cos(ang), .y = 500 + 80 * @sin(ang) };
        try std.testing.expectEqual(HitResult{ .sector = @intCast(i) }, wheel.exactHit(pt));
    }
}

test "IslandLayout stays clamped inside work area" {
    const display: DisplayMetrics = .{ .work_area = .{ .left = 0, .top = 0, .right = 800, .bottom = 600 }, .dpi = 96.0 };
    const island = try IslandLayout.compute(.{ .x = 790, .y = 590 }, display);
    try std.testing.expect(island.compact.right <= 800 and island.compact.bottom <= 600);
    try std.testing.expect(island.expanded.right <= 800 and island.expanded.bottom <= 600);
    try std.testing.expect(island.expanded.left >= 0 and island.expanded.top >= 0);
}
