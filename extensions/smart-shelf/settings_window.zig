//! One explicitly opened native settings HWND; no separate profile or task owner.
const builtin = @import("builtin");

pub const status_index: u32 = 27;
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
    controls: [27]?*anyopaque = @splat(null),
    group: u32 = 0,
    closing: u32 = 0,

    pub fn open(self: *Window) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        return shelf_settings_open(self) != 0;
    }

    pub fn close(self: *Window) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return true;
        return shelf_settings_close(self) != 0;
    }

    pub fn position(self: *Window, anchor: u32) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_settings_position(self, anchor);
    }

    pub fn label(self: *Window, index: u32, value: []const u8, enabled: bool) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_settings_label(self, index, value.ptr, value.len, @intFromBool(enabled));
    }
};

extern fn shelf_settings_open(*Window) c_int;
extern fn shelf_settings_close(*Window) c_int;
extern fn shelf_settings_label(*Window, u32, [*]const u8, usize, c_int) void;

extern fn shelf_settings_position(*Window, u32) void;
