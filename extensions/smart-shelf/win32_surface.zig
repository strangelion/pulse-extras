//! Owner-thread Win32 surface ABI, with no host callback or process-wide
//! hooks. Native code borrows the frame until the window is destroyed.
const builtin = @import("builtin");
const std = @import("std");
const dual = @import("pulse_shelf").geometry.dual;
const Visual = @import("profile.zig").Visual;

pub const MotionTrack = extern struct {
    start_ms: u64 = 0,
    from: f32 = 0,
    current: f32 = 0,
    target: f32 = 0,
    active: u32 = 0,
    velocity: f32 = 0,
    initial_velocity: f32 = 0,
    spring: u32 = 0,
    duration_ms: u32 = 0,
};

comptime {
    if (@sizeOf(Visual) != 144) @compileError("native visual ABI mismatch");
    if (@sizeOf(MotionTrack) != 40 or @offsetOf(MotionTrack, "velocity") != 24) @compileError("native motion ABI mismatch");
}

pub const Metrics = extern struct {
    x: i32 = 0,
    y: i32 = 0,
    left: i32 = 0,
    top: i32 = 0,
    right: i32 = 0,
    bottom: i32 = 0,
    dpi: u32 = 96,
};

pub const Slot = extern struct {
    start_deg: f32 = 0,
    sweep_deg: f32 = 0,
    center_deg: f32 = 0,
    enabled: u32 = 0,
    label: [32]u16 = @splat(0),

    pub fn set(self: *Slot, text: []const u8, enabled: bool) void {
        @memset(&self.label, 0);
        // Encode up to 31 UTF-16 code units at full Unicode codepoint boundaries
        // so CJK labels are not prematurely truncated at 31 UTF-8 bytes (~10 chars).
        var pos: usize = 0;
        if (std.unicode.Utf8View.init(text)) |view| {
            var it = view.iterator();
            while (it.nextCodepoint()) |cp| {
                if (cp <= 0xFFFF) {
                    if (pos + 1 > 31) break;
                    self.label[pos] = std.mem.nativeToLittle(u16, @intCast(cp));
                    pos += 1;
                } else {
                    if (pos + 2 > 31) break;
                    const adj = cp - 0x10000;
                    self.label[pos] = std.mem.nativeToLittle(u16, @intCast(0xD800 + (adj >> 10)));
                    self.label[pos + 1] = std.mem.nativeToLittle(u16, @intCast(0xDC00 + (adj & 0x3FF)));
                    pos += 2;
                }
            }
        } else |_| {}
        self.enabled = @intFromBool(enabled);
    }
};

pub const Frame = extern struct {
    width: i32 = 0,
    height: i32 = 0,
    center_radius: f32 = 0,
    split_radius: f32 = 0,
    outer_radius: f32 = 0,
    inner_count: u32 = 0,
    outer_count: u32 = 0,
    separators: u32 = 1,
    slots: [dual.slot_count]Slot = @splat(.{}),
};

pub const Callback = *const fn (?*anyopaque, u32, i32, i32) callconv(.c) i32;

pub const AutoState = extern struct {
    started: u64 = 0,
    hover_since: u64 = 0,
    origin: [2]i32 = @splat(0),
    candidate: i32 = -1,
    armed: u32 = 0,
    moved: u32 = 0,
    committed: u32 = 0,
};

pub const Surface = extern struct {
    window: ?*anyopaque = null,
    user: ?*anyopaque = null,
    callback: ?Callback = null,
    frame: Frame = .{},
    hover: i32 = -1,
    pressed: i32 = -1,
    hover_track: MotionTrack = .{},
    hover_from: [dual.slot_count]f32 = @splat(0),
    hover_weights: [dual.slot_count]f32 = @splat(0),
    visual: Visual = .{},
    edit_mode: u32 = 0,
    closing: u32 = 0,
    exit_track: MotionTrack = .{},
    access: ?*anyopaque = null,
    invocation: u32 = 0, // explicit, hotkey, middle button
    auto_state: AutoState = .{},
    layer_mode: u32 = 0,
    layer_alpha: u32 = 0,
    gpu_peer: ?*anyopaque = null,

    pub fn metrics() ?Metrics {
        if (comptime builtin.os.tag != .windows) return null;
        var out: Metrics = .{};
        if (shelf_native_metrics(&out) == 0) return null;
        return out;
    }

    pub fn open(self: *Surface, x: i32, y: i32) bool {
        if (comptime builtin.os.tag != .windows) return false;
        return shelf_native_open(self, x, y) != 0;
    }

    pub fn close(self: *Surface) bool {
        if (comptime builtin.os.tag != .windows) return true;
        return shelf_native_close(self) != 0;
    }
};

extern fn shelf_native_metrics(*Metrics) c_int;
extern fn shelf_native_open(*Surface, i32, i32) c_int;
extern fn shelf_native_close(*Surface) c_int;

pub fn saveProfile(bytes: []const u8) bool {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
    return shelf_profile_save(bytes.ptr, bytes.len) != 0;
}

pub fn loadProfile(out: []u8, clipboard: bool) ?usize {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    const n = shelf_profile_load(out.ptr, out.len, @intFromBool(clipboard));
    return if (n == 0 or n > out.len) null else n;
}

extern fn shelf_profile_save([*]const u8, usize) c_int;
extern fn shelf_profile_load([*]u8, usize, c_int) usize;

pub fn nowMs() u64 {
    if (comptime builtin.os.tag != .windows) return 0;
    return shelf_native_now();
}

pub fn animationsEnabled() bool {
    if (comptime builtin.os.tag != .windows) return false;
    return shelf_native_animations() != 0;
}

extern fn shelf_native_now() u64;
extern fn shelf_native_animations() c_int;

pub fn fileProfile(path: []const u8, bytes: []u8, write: bool) ?usize {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    const n = shelf_profile_file(path.ptr, path.len, bytes.ptr, bytes.len, @intFromBool(write));
    return if (n == 0 or n > bytes.len) null else n;
}

pub fn repaint(surface: *Surface) void {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return;
    shelf_native_repaint(surface);
}

extern fn shelf_profile_file([*]const u8, usize, [*]u8, usize, c_int) usize;
extern fn shelf_native_repaint(*Surface) void;
