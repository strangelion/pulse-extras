//! One explicitly opened native settings HWND; no separate profile or task owner.
const builtin = @import("builtin");

pub const control_count: u32 = 98;
pub const manager_first: u32 = 51;
pub const status_index: u32 = control_count;
pub const close_request: u32 = 9000;
pub const binding_first: u32 = 9100;
pub const action_select_first: u32 = 9500;
pub const drop_files: u32 = 9600;
pub const refresh_first: u32 = 580;
pub const inner_count_first: u32 = 600;
pub const outer_count_first: u32 = 620;
pub const weather_city_first: u32 = 640;
pub const extra_cmd_first: u32 = 700;
pub const shortcut_first: u32 = 20000;
pub const optics_first: u32 = 7000;
pub const optics_stride: u32 = 256;
pub const liquid_toggle: u32 = 560;
pub const quality_first: u32 = 540;
pub const renderer_first: u32 = 550;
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
    controls: [control_count]?*anyopaque = @splat(null),
    group: u32 = 0,
    closing: u32 = 0,
    liquid_allowed: u32 = 0,
    recording_shortcut: u32 = 0,
    hotkey_registered: u32 = 0,
    cached_visual: @import("profile.zig").Visual = .{},

    pub fn open(self: *Window) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        return shelf_settings_open(self) != 0;
    }

    pub fn close(self: *Window) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return true;
        return shelf_settings_close(self) != 0;
    }

    pub fn appearance(self: *Window, visual: *const @import("profile.zig").Visual, allowed: u32, inner_count: u32, outer_count: u32) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_settings_appearance(self, visual, allowed, inner_count, outer_count);
    }

    pub fn resetBindings(self: *Window) void {
        if (comptime native_manager) shelf_settings_reset_bindings(self);
    }

    pub fn addBinding(self: *Window, index: u32, label_text: []const u8, selected: bool) void {
        if (comptime native_manager) shelf_settings_add_binding(self, index, label_text.ptr, label_text.len, @intFromBool(selected));
    }

    pub fn resetActions(self: *Window) void {
        if (comptime native_manager) shelf_settings_reset_actions(self);
    }

    pub fn addAction(self: *Window, index: u32, label_text: []const u8, selected: bool) void {
        if (comptime native_manager) shelf_settings_add_action(self, index, label_text.ptr, label_text.len, @intFromBool(selected));
    }

    pub fn takeDropped(self: *Window, out: []u8) usize {
        if (comptime !native_manager) return 0;
        return shelf_settings_take_dropped(self, out.ptr, out.len);
    }

    pub fn focusBinding(self: *Window) void {
        if (comptime native_manager) shelf_settings_focus_binding(self);
    }

    pub fn query(self: *Window, out: *[129]u8) ?usize {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
        const len = shelf_settings_query(self, out);
        return if (len < 0) null else @intCast(len);
    }

    pub fn setQuery(self: *Window, value: []const u8) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_settings_set_query(self, value.ptr, value.len);
    }

    pub fn label(self: *Window, index: u32, value: []const u8, enabled: bool) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return;
        shelf_settings_label(self, index, value.ptr, value.len, @intFromBool(enabled));
    }
};

extern fn shelf_settings_open(*Window) c_int;
extern fn shelf_settings_close(*Window) c_int;
extern fn shelf_settings_label(*Window, u32, [*]const u8, usize, c_int) void;
extern fn shelf_settings_appearance(*Window, *const @import("profile.zig").Visual, u32, u32, u32) void;

const native_manager = builtin.os.tag == .windows and !builtin.is_test;
extern fn shelf_settings_reset_bindings(*Window) void;
extern fn shelf_settings_add_binding(*Window, u32, [*]const u8, usize, c_int) void;
extern fn shelf_settings_reset_actions(*Window) void;
extern fn shelf_settings_add_action(*Window, u32, [*]const u8, usize, c_int) void;
extern fn shelf_settings_take_dropped(*Window, [*]u8, usize) usize;
extern fn shelf_settings_focus_binding(*Window) void;
extern fn shelf_settings_query(*Window, *[129]u8) c_int;
extern fn shelf_settings_set_query(*Window, [*]const u8, usize) void;
