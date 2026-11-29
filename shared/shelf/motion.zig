//! Bounded monotonic motion scheduler for Smart Shelf wheel and island views.
//!
//! Logical state is authoritative: opening and highlight never delay input,
//! actionable hit geometry stays stationary while decorative fill/opacity
//! animates, reduced motion snaps immediately, frame delta is capped at 33 ms
//! with no catch-up burst, and timers stop completely once settled or hidden.
const std = @import("std");

pub const max_delta_ms: u64 = 33;
pub const min_frame_interval_ms: u64 = 16; // <= 60 FPS
pub const min_duration_scale: f32 = 0.5;
pub const max_duration_scale: f32 = 1.5;
pub const max_highlight_scale: f32 = 1.04;

pub const MotionMode = enum {
    system,
    reduced,
    off,
};

pub const MotionSettings = struct {
    enabled: bool = true,
    mode: MotionMode = .system,
    duration_scale: f32 = 1.0,
    system_reduced_motion: bool = false,

    pub fn isReduced(self: MotionSettings) bool {
        if (!self.enabled) return true;
        return switch (self.mode) {
            .off, .reduced => true,
            .system => self.system_reduced_motion,
        };
    }

    pub fn effectiveDurationMs(self: MotionSettings, base_ms: u32) u32 {
        if (self.isReduced() or base_ms == 0) return 0;
        const scale = if (std.math.isFinite(self.duration_scale))
            std.math.clamp(self.duration_scale, min_duration_scale, max_duration_scale)
        else
            1.0;
        const scaled = @round(@as(f32, @floatFromInt(base_ms)) * scale);
        return @max(@as(u32, 1), @as(u32, @intFromFloat(scaled)));
    }
};

pub const Easing = enum {
    linear,
    ease_out_cubic,
    ease_in_cubic,

    pub fn sample(self: Easing, t_raw: f32) f32 {
        const t = std.math.clamp(t_raw, 0.0, 1.0);
        return switch (self) {
            .linear => t,
            .ease_out_cubic => blk: {
                const inv = 1.0 - t;
                break :blk 1.0 - inv * inv * inv;
            },
            .ease_in_cubic => t * t * t,
        };
    }
};

pub const MotionPreset = struct {
    duration_ms: u32,
    easing: Easing,

    pub const wheel_open: MotionPreset = .{ .duration_ms = 150, .easing = .ease_out_cubic };
    pub const sector_highlight: MotionPreset = .{ .duration_ms = 80, .easing = .ease_out_cubic };
    pub const submenu: MotionPreset = .{ .duration_ms = 140, .easing = .ease_out_cubic };
    pub const confirm: MotionPreset = .{ .duration_ms = 100, .easing = .ease_out_cubic };
    pub const close: MotionPreset = .{ .duration_ms = 110, .easing = .ease_in_cubic };
    pub const island_toggle: MotionPreset = .{ .duration_ms = 210, .easing = .ease_out_cubic };
};

pub const MotionTrack = struct {
    start: f32 = 0.0,
    current: f32 = 0.0,
    target: f32 = 0.0,
    start_ms: u64 = 0,
    elapsed_ms: u64 = 0,
    duration_ms: u32 = 0,
    easing: Easing = .ease_out_cubic,
    epoch: u64 = 0,
    generation: u64 = 0,
    active: bool = false,

    pub fn retarget(
        self: *MotionTrack,
        target: f32,
        now_ms: u64,
        preset: MotionPreset,
        settings: MotionSettings,
        epoch: u64,
        generation: u64,
    ) void {
        const safe_target = if (std.math.isFinite(target)) target else 0.0;
        const dur = settings.effectiveDurationMs(preset.duration_ms);
        self.epoch = epoch;
        self.generation = generation;
        self.target = safe_target;
        self.easing = preset.easing;
        self.start_ms = now_ms;
        self.elapsed_ms = 0;
        if (dur == 0 or self.current == safe_target) {
            self.start = safe_target;
            self.current = safe_target;
            self.duration_ms = 0;
            self.active = false;
            return;
        }
        self.start = self.current;
        self.duration_ms = dur;
        self.active = true;
    }

    pub fn snapToTarget(self: *MotionTrack) void {
        self.start = self.target;
        self.current = self.target;
        self.elapsed_ms = self.duration_ms;
        self.active = false;
    }

    /// Advance using monotonic wall clock. Caps each visual step to 33 ms
    /// while still honoring the finite deadline (`now_ms - start_ms >= duration_ms`)
    /// so a long scheduling stall settles cleanly in one frame without catch-up bursts.
    pub fn step(self: *MotionTrack, now_ms: u64, step_delta_ms: u64) bool {
        if (!self.active) return false;
        const wall_elapsed = if (now_ms >= self.start_ms) now_ms - self.start_ms else 0;
        if (wall_elapsed >= self.duration_ms) {
            self.snapToTarget();
            return true;
        }
        self.elapsed_ms = @min(@as(u64, self.duration_ms), self.elapsed_ms + @min(step_delta_ms, max_delta_ms));
        if (self.elapsed_ms >= self.duration_ms) {
            self.snapToTarget();
            return true;
        }
        const progress = @as(f32, @floatFromInt(self.elapsed_ms)) / @as(f32, @floatFromInt(self.duration_ms));
        const eased = self.easing.sample(progress);
        self.current = self.start + (self.target - self.start) * eased;
        return true;
    }
};

pub const MotionFrame = struct {
    /// Visual opacity [0, 1].
    alpha: f32 = 0.0,
    /// Decorative reveal scale [0.86, 1.0]; actionable hit geometry stays fixed.
    reveal_scale: f32 = 0.86,
    /// Decorative inner highlight scale [1.0, 1.04].
    highlight_scale: f32 = 1.0,
    /// Subtle confirmation accent pulse [0, 1].
    confirm_pulse: f32 = 0.0,
    /// Island expand interpolation [0, 1].
    island_expand: f32 = 0.0,
    dirty: bool = false,
    settled: bool = true,
    /// True once a close fade-out reached alpha == 0 for the current generation.
    close_completed: bool = false,
    generation: u64 = 0,
};

pub const Scheduler = struct {
    settings: MotionSettings = .{},
    epoch: u64 = 0,
    generation: u64 = 0,
    visible: bool = false,
    closing: bool = false,
    pending_close_completed: bool = false,
    last_tick_ms: ?u64 = null,
    dirty: bool = false,

    alpha: MotionTrack = .{},
    reveal: MotionTrack = .{ .start = 0.86, .current = 0.86, .target = 0.86 },
    highlight: MotionTrack = .{ .start = 1.0, .current = 1.0, .target = 1.0 },
    confirm: MotionTrack = .{},
    island: MotionTrack = .{},

    pub fn updateSettings(self: *Scheduler, settings: MotionSettings) void {
        self.settings = settings;
        if (settings.isReduced()) {
            self.alpha.snapToTarget();
            self.reveal.snapToTarget();
            self.highlight.snapToTarget();
            self.confirm.snapToTarget();
            self.island.snapToTarget();
            if (self.closing) {
                self.visible = false;
                self.closing = false;
                self.pending_close_completed = true;
            }
            self.dirty = true;
        }
    }

    pub fn openWheel(self: *Scheduler, now_ms: u64, epoch: u64, generation: u64) void {
        // Reopen cancels any in-flight close fade-out and retargets from current visual values.
        self.epoch = epoch;
        self.generation = generation;
        self.visible = true;
        self.closing = false;
        self.pending_close_completed = false;
        self.last_tick_ms = now_ms;
        self.alpha.retarget(1.0, now_ms, MotionPreset.wheel_open, self.settings, epoch, generation);
        self.reveal.retarget(1.0, now_ms, MotionPreset.wheel_open, self.settings, epoch, generation);
        self.confirm.snapToTarget();
        self.confirm.current = 0.0;
        self.confirm.target = 0.0;
        self.dirty = true;
    }

    pub fn setHighlight(self: *Scheduler, active: bool, now_ms: u64, epoch: u64, generation: u64) void {
        if (!self.visible or self.closing or epoch != self.epoch or generation != self.generation) return;
        const target: f32 = if (active and !self.settings.isReduced()) max_highlight_scale else 1.0;
        self.highlight.retarget(target, now_ms, MotionPreset.sector_highlight, self.settings, epoch, generation);
        self.dirty = true;
    }

    pub fn pulseConfirm(self: *Scheduler, now_ms: u64, epoch: u64, generation: u64) void {
        if (epoch != self.epoch or generation != self.generation) return;
        if (self.settings.isReduced()) {
            self.confirm.current = 0.0;
            self.confirm.target = 0.0;
            self.confirm.active = false;
            self.dirty = true;
            return;
        }
        self.confirm.current = 1.0;
        self.confirm.retarget(0.0, now_ms, MotionPreset.confirm, self.settings, epoch, generation);
        self.dirty = true;
    }

    pub fn closeWheel(self: *Scheduler, now_ms: u64, epoch: u64, generation: u64) void {
        if (epoch != self.epoch or generation < self.generation) return;
        self.generation = generation;
        self.closing = true;
        self.pending_close_completed = false;
        self.last_tick_ms = now_ms;
        self.alpha.retarget(0.0, now_ms, MotionPreset.close, self.settings, epoch, generation);
        self.reveal.retarget(0.86, now_ms, MotionPreset.close, self.settings, epoch, generation);
        self.highlight.retarget(1.0, now_ms, MotionPreset.close, self.settings, epoch, generation);
        if (!self.alpha.active) {
            self.visible = false;
            self.closing = false;
            self.pending_close_completed = true;
        }
        self.dirty = true;
    }

    pub fn setIslandExpanded(self: *Scheduler, expanded: bool, now_ms: u64, epoch: u64, generation: u64) void {
        self.epoch = epoch;
        self.visible = true;
        self.last_tick_ms = now_ms;
        self.island.retarget(if (expanded) 1.0 else 0.0, now_ms, MotionPreset.island_toggle, self.settings, epoch, generation);
        self.dirty = true;
    }

    pub fn hideAllImmediate(self: *Scheduler, epoch: u64, generation: u64) void {
        self.epoch = epoch;
        self.generation = generation;
        self.visible = false;
        self.closing = false;
        self.pending_close_completed = false;
        self.last_tick_ms = null;
        self.alpha.target = 0.0;
        self.alpha.snapToTarget();
        self.reveal.target = 0.86;
        self.reveal.snapToTarget();
        self.highlight.target = 1.0;
        self.highlight.snapToTarget();
        self.confirm.target = 0.0;
        self.confirm.snapToTarget();
        self.island.target = 0.0;
        self.island.snapToTarget();
        self.dirty = true;
    }

    pub fn hasActiveTrack(self: *const Scheduler) bool {
        return self.alpha.active or self.reveal.active or self.highlight.active or self.confirm.active or self.island.active;
    }

    /// True only while visible and unsettled. Returns false when idle or hidden
    /// so zero idle animation frames are scheduled.
    pub fn needsTimer(self: *const Scheduler) bool {
        return (self.visible or self.closing) and self.hasActiveTrack();
    }

    pub fn advance(self: *Scheduler, now_ms: u64) MotionFrame {
        var stepped = false;
        if (self.hasActiveTrack()) {
            const prev = self.last_tick_ms orelse now_ms;
            const raw_delta = if (now_ms >= prev) now_ms - prev else 0;
            if (raw_delta >= min_frame_interval_ms or raw_delta == 0 or
                (now_ms >= self.alpha.start_ms and now_ms - self.alpha.start_ms >= self.alpha.duration_ms))
            {
                const capped = @min(raw_delta, max_delta_ms);
                self.last_tick_ms = now_ms;
                stepped = self.alpha.step(now_ms, capped) or stepped;
                stepped = self.reveal.step(now_ms, capped) or stepped;
                stepped = self.highlight.step(now_ms, capped) or stepped;
                stepped = self.confirm.step(now_ms, capped) or stepped;
                stepped = self.island.step(now_ms, capped) or stepped;
            }
        }
        var close_completed = self.pending_close_completed;
        self.pending_close_completed = false;
        if (self.closing and !self.alpha.active and self.alpha.current == 0.0) {
            self.visible = false;
            self.closing = false;
            close_completed = true;
            stepped = true;
        }
        const was_dirty = self.dirty or stepped;
        self.dirty = false;
        return .{
            .alpha = std.math.clamp(self.alpha.current, 0.0, 1.0),
            .reveal_scale = std.math.clamp(self.reveal.current, 0.86, 1.0),
            .highlight_scale = std.math.clamp(self.highlight.current, 1.0, max_highlight_scale),
            .confirm_pulse = std.math.clamp(self.confirm.current, 0.0, 1.0),
            .island_expand = std.math.clamp(self.island.current, 0.0, 1.0),
            .dirty = was_dirty,
            .settled = !self.hasActiveTrack(),
            .close_completed = close_completed,
            .generation = self.generation,
        };
    }
};

test "close then fast reopen retargets smoothly without hiding reopened surface" {
    var sched: Scheduler = .{};
    sched.openWheel(1000, 1, 1);
    try std.testing.expect(sched.needsTimer());
    const mid = sched.advance(1032);
    try std.testing.expect(mid.alpha > 0.0 and mid.alpha < 1.0);
    try std.testing.expect(mid.reveal_scale >= 0.86 and mid.reveal_scale <= 1.0);

    // Close starts fade-out; reopen before fade ends cancels stale close.
    sched.closeWheel(1048, 1, 1);
    const fading = sched.advance(1064);
    try std.testing.expect(!fading.close_completed);

    sched.openWheel(1080, 1, 2);
    try std.testing.expect(sched.visible and !sched.closing);
    const settled = sched.advance(1300);
    try std.testing.expect(settled.settled and !settled.close_completed);
    try std.testing.expectEqual(@as(f32, 1.0), settled.alpha);
    try std.testing.expect(!sched.needsTimer());
}

test "long scheduling stall settles in one step without catch-up burst and reduced motion snaps immediately" {
    var sched: Scheduler = .{};
    sched.openWheel(100, 1, 1);
    // Simulate a 2-second UI stall: settles cleanly in a single advance().
    const after_stall = sched.advance(2100);
    try std.testing.expect(after_stall.settled);
    try std.testing.expectEqual(@as(f32, 1.0), after_stall.alpha);
    try std.testing.expect(!sched.needsTimer());

    // Enabling reduced motion mid-flight snaps immediately and stops timer.
    sched.closeWheel(2200, 1, 1);
    try std.testing.expect(sched.needsTimer());
    sched.updateSettings(.{ .mode = .reduced });
    try std.testing.expect(!sched.needsTimer());
    try std.testing.expect(!sched.visible);
    const snapped = sched.advance(2200);
    try std.testing.expectEqual(@as(f32, 0.0), snapped.alpha);
}
