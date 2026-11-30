//! One explicitly opened native settings HWND; no separate profile or task owner.
const builtin = @import("builtin");

pub const status_index: u32 = 51;
pub const refresh_first: u32 = 580;
pub const optics_first: u32 = 7000;
pub const optics_stride: u32 = 256;
pub const liquid_toggle: u32 = 560;
pub const quality_first: u32 = 540;
pub const monitor_first: u32 = 200;
pub const palette_first: u32 = 500;
pub const style_first: u32 = 520;
pub const slider_first: u32 = 1000;
pub const slider_stride: u32 = 1024;
pub const position_first: u32 = 100;
pub const Callback = *const fn (?*anyopaque, u32) callconv(.c) void;

pub const Window = extern struct {
    window: ?*anyopaque = null,
    user: ?*anyopaque = null,
    callback: ?Callback = null,
    navigation: ?*anyopaque = null,
    heading: ?*anyopaque = null,
    status: ?*anyopaque = null,
    font: ?*anyopaque = null,
    controls: [51]?*anyopaque = @splat(null),
    group: u32 = 0,
    closing: u32 = 0,
    liquid_allowed: u32 = 0,

    pub fn open(self: *Window) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        return shelf_settings_open(self) != 0;
    }

    pub fn close(self: *Window) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return true;
        return shelf_settings_close(self) != 0;
    }

    pub fn appearance(self: *Window, visual: *const @import("profile.zig").Visual, allowed: u32) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_settings_appearance(self, visual, allowed);
    }

    pub fn label(self: *Window, index: u32, value: []const u8, enabled: bool) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_settings_label(self, index, value.ptr, value.len, @intFromBool(enabled));
    }
};

extern fn shelf_settings_open(*Window) c_int;
extern fn shelf_settings_close(*Window) c_int;
extern fn shelf_settings_label(*Window, u32, [*]const u8, usize, c_int) void;

extern fn shelf_settings_appearance(*Window, *const @import("profile.zig").Visual, u32) void;
