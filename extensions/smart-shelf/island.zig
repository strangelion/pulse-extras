//! Native island owns one HWND and one optional OLE drop target. The Zig
//! provider callback is borrowed until synchronous close; no idle polling.
const std = @import("std");
const builtin = @import("builtin");
const abi = @import("pulse_abi");
const MotionTrack = @import("win32_surface.zig").MotionTrack;

pub const Event = *const fn (?*anyopaque, u32) callconv(.c) void;
pub const Drop = *const fn (?*anyopaque, [*]const abi.StringView, usize) callconv(.c) c_int;

const MaterialVisual = extern struct {
    base: u32 = 0,
    accent: u32 = 0,
    ink: u32 = 0,
    top: f32 = 0,
    bottom: f32 = 0,
    edge: f32 = 0,
    highlight: f32 = 0,
    opacity: f32 = 0,
    glow: f32 = 0,
};

const MaterialTransition = extern struct {
    from: MaterialVisual = .{},
    to: MaterialVisual = .{},
    start: u64 = 0,
    duration: u32 = 0,
    initialized: u32 = 0,
};

comptime {
    if (@sizeOf(MaterialVisual) != 36 or @sizeOf(MaterialTransition) != 88) @compileError("native material ABI mismatch");
}

pub const Island = extern struct {
    window: ?*anyopaque = null,
    target: ?*anyopaque = null,
    user: ?*anyopaque = null,
    event: ?Event = null,
    drop: ?Drop = null,
    count: u32 = 0,
    selected: u32 = 0,
    expanded: u32 = 0,
    drop_ready: u32 = 0,
    expansion: MotionTrack = .{},
    opacity: MotionTrack = .{},
    visual: @import("profile.zig").Visual = .{},
    feedback: u32 = 0,
    feedback_track: MotionTrack = .{},
    hotkey_registered: u32 = 0,
    drag_active: u32 = 0,
    focus_part: u32 = 0,
    recording: u32 = 0,
    registered_key: u32 = 0,
    registered_mods: u32 = 0,
    closing: u32 = 0,
    task_active: u32 = 0,
    task_phase: MotionTrack = .{},
    drag_ready: u32 = 0,
    drag_armed: u32 = 0,
    dragging: u32 = 0,
    drag_start: [2]i32 = @splat(0),
    access: ?*anyopaque = null,
    hover_track: MotionTrack = .{},
    drop_track: MotionTrack = .{},
    count_track: MotionTrack = .{},
    wheel_track: MotionTrack = .{},
    hovered: u32 = 0,
    shown_count: u32 = 0,
    shown_selected: u32 = 0,
    previous_count: u32 = 0,
    previous_selected: u32 = 0,
    layer_mode: u32 = 0,
    layer_alpha: u32 = 0,
    moving: u32 = 0,
    region_diameter: u32 = 0,
    resizing: u32 = 0,
    backdrop_requested: u32 = 0,
    liquid_allowed: u32 = 0, // session-only, never serialized
    move_start: [2]i32 = @splat(0),
    gpu_peer: ?*anyopaque = null,
    material: MaterialTransition = .{},
    selected_index: u32 = 0, // 0 = none/whole tray, 1..N = 1-based selected item index
    hover_btn: u32 = 0,
    press_btn: u32 = 0,
    fullscreen_hidden: u32 = 0,
    clock_minute: u32 = 0xFFFF,
    volume_valid: u32 = 0,
    volume_percent: u32 = 0,
    volume_muted: u32 = 0,
    timer_running: u32 = 0,
    timer_mode: u32 = 0,
    timer_seconds: u32 = 1500,
    hover_pinned: u32 = 0,
    hover_intent: u32 = 0,
    lua_active: u32 = 0,
    raw_mouse_registered: u32 = 0,
    last_move_ms: u64 = 0,
    last_raw_trigger_ms: u64 = 0,
    menu_window: ?*anyopaque = null,
    selected_name: [64]u16 = @splat(0),
    weather_text: [32]u16 = @splat(0),
    lua_badge: [32]u16 = @splat(0),
    lua_detail: [64]u16 = @splat(0),
    // Stage 1: Windows GSMTC Live Media + Audio Spectrum + Live System HUD
    media_active: u32 = 0,
    media_playing: u32 = 0,
    media_art_valid: u32 = 0,
    media_art_w: u32 = 0,
    media_art_h: u32 = 0,
    spectrum_phase: u32 = 0,
    media_art_gen: u64 = 0,
    media_pos_ms: u64 = 0,
    media_dur_ms: u64 = 0,
    media_seek_target_ms: u64 = 0,
    media_updated_ms: u64 = 0,
    media_art_bgra: ?[*]const u8 = null,
    media_title: [64]u16 = @splat(0),
    media_artist: [64]u16 = @splat(0),
    audio_peak: f32 = 0,
    spectrum: [5]f32 = @splat(0),
    hud_kind: u32 = 0,
    hud_value: u32 = 0,
    hud_aux: u32 = 0,
    prev_ac_line: u32 = 0,
    prev_bat_pct: u32 = 0,
    power_init: u32 = 0,
    hud_until_ms: u64 = 0,
    hud_text: [48]u16 = @splat(0),
    // Stage 2: Multi-Tab Expanded View + 4-Card Visual File Shelf with Shell Thumbnails
    active_tab: u32 = 0,
    shelf_slot_count: u32 = 0,
    shelf_slot_selected: i32 = -1,
    shelf_slot_reserved: u32 = 0,
    shelf_slot_ids: [4]u64 = @splat(0),
    shelf_thumb_valid: [4]u32 = @splat(0),
    shelf_thumb_gen: [4]u64 = @splat(0),
    shelf_thumb_bgra: [4]?[*]const u8 = @splat(null),
    shelf_slot_names: [4][40]u16 = @splat(@splat(0)),
    // Stage 3: Top-Edge Auto-Hide, Multi-Monitor Follow Cursor, Weather Detail, Active GPU Backend
    tucked: u32 = 0,
    gpu_backend: u32 = 0, // 0=D2D/CPU, 1=D3D11, 2=Vulkan+D3D11, 3=DWM System
    tuck_track: MotionTrack = .{},
    follow_since_ms: u64 = 0,
    follow_monitor: ?*anyopaque = null,
    weather_detail: [48]u16 = @splat(0),
    // Lua 2.0: Rich Widget (Progress Bar, Custom Accent, Safe 64x64 Photo Frame Texture)
    lua_progress: i32 = -1,
    lua_accent: u32 = 0, // bit 24 = valid, low 24 bits = 0xRRGGBB
    lua_img_valid: u32 = 0,
    lua_img_w: u32 = 0,
    lua_img_h: u32 = 0,
    lua_img_reserved: u32 = 0,
    lua_img_gen: u64 = 0,
    lua_img_bgra: ?[*]const u8 = null,

    fn encodeUtf16(dest: []u16, text: []const u8) void {
        @memset(dest, 0);
        if (dest.len <= 1) return;
        const limit = dest.len - 1;
        var pos: usize = 0;
        if (std.unicode.Utf8View.init(text)) |view| {
            var it = view.iterator();
            while (it.nextCodepoint()) |cp| {
                if (cp <= 0xFFFF) {
                    if (pos + 1 > limit) break;
                    dest[pos] = std.mem.nativeToLittle(u16, @intCast(cp));
                    pos += 1;
                } else {
                    if (pos + 2 > limit) break;
                    const adj = cp - 0x10000;
                    dest[pos] = std.mem.nativeToLittle(u16, @intCast(0xD800 + (adj >> 10)));
                    dest[pos + 1] = std.mem.nativeToLittle(u16, @intCast(0xDC00 + (adj & 0x3FF)));
                    pos += 2;
                }
            }
        } else |_| {}
    }

    pub fn setSelectedName(self: *Island, text: []const u8) void {
        encodeUtf16(&self.selected_name, text);
    }

    pub fn setWeatherText(self: *Island, text: []const u8) void {
        encodeUtf16(&self.weather_text, text);
    }

    pub fn setWeatherDetail(self: *Island, text: []const u8) void {
        encodeUtf16(&self.weather_detail, text);
    }

    pub fn setShelfSlot(self: *Island, idx: usize, item_id: u64, name: []const u8) void {
        if (idx >= 4) return;
        self.shelf_slot_ids[idx] = item_id;
        encodeUtf16(&self.shelf_slot_names[idx], name);
    }

    pub fn clearShelfThumbs(self: *Island) void {
        self.shelf_thumb_valid = @splat(0);
        self.shelf_thumb_bgra = @splat(null);
    }

    pub fn setLuaWidget(self: *Island, badge: []const u8, detail: []const u8) void {
        encodeUtf16(&self.lua_badge, badge);
        encodeUtf16(&self.lua_detail, detail);
        self.lua_active = @intFromBool(badge.len > 0 or detail.len > 0 or self.lua_img_valid != 0);
    }

    pub fn setLuaStyle(self: *Island, progress: i32, accent_set: bool, accent_rgb: u32) void {
        self.lua_progress = if (progress >= 0 and progress <= 100) progress else -1;
        self.lua_accent = if (accent_set) (0x01000000 | (accent_rgb & 0x00FFFFFF)) else 0;
    }

    pub fn setLuaImage(self: *Island, bgra: ?[*]const u8, w: u32, h: u32, gen: u64) void {
        if (bgra != null and w > 0 and h > 0) {
            self.lua_img_bgra = bgra;
            self.lua_img_w = w;
            self.lua_img_h = h;
            self.lua_img_gen = gen;
            self.lua_img_valid = 1;
            self.lua_active = 1;
        } else {
            self.lua_img_bgra = null;
            self.lua_img_w = 0;
            self.lua_img_h = 0;
            self.lua_img_valid = 0;
            self.lua_active = @intFromBool(self.lua_badge[0] != 0 or self.lua_detail[0] != 0);
        }
    }

    pub fn clearLuaWidget(self: *Island) void {
        @memset(&self.lua_badge, 0);
        @memset(&self.lua_detail, 0);
        self.lua_progress = -1;
        self.lua_accent = 0;
        self.lua_img_valid = 0;
        self.lua_img_w = 0;
        self.lua_img_h = 0;
        self.lua_img_bgra = null;
        self.lua_active = 0;
    }

    pub fn clearMedia(self: *Island) void {
        self.media_active = 0;
        self.media_playing = 0;
        self.media_art_valid = 0;
        self.media_art_w = 0;
        self.media_art_h = 0;
        self.media_pos_ms = 0;
        self.media_dur_ms = 0;
        self.media_updated_ms = 0;
        self.media_art_bgra = null;
        @memset(&self.media_title, 0);
        @memset(&self.media_artist, 0);
    }

    pub fn open(self: *Island) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        return shelf_island_open(self) != 0;
    }

    pub fn close(self: *Island) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return true;
        return shelf_island_close(self) != 0;
    }

    pub fn dragPath(self: *Island, path: []const u8) u32 {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return 0;
        return shelf_island_drag(self, path.ptr, path.len);
    }

    pub fn recordShortcut(self: *Island) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        return shelf_island_record(self) != 0;
    }

    pub fn signal(self: *Island, kind: u32) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_island_signal(self, kind);
    }

    pub fn update(self: *Island) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_island_update(self);
    }
};

extern fn shelf_island_open(*Island) c_int;
extern fn shelf_island_close(*Island) c_int;
extern fn shelf_island_update(*Island) void;

extern fn shelf_island_signal(*Island, u32) void;

extern fn shelf_island_record(*Island) c_int;

extern fn shelf_island_drag(*Island, [*]const u8, usize) u32;
