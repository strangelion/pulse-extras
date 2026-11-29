//! Owner-thread-only fallback polling for host tasks whose wake can precede
//! terminal publication. Stable storage until close, no polling worker,
//! visible window or dependency on a host-specific UI tree.
const builtin = @import("builtin");
const std = @import("std");

const Hwnd = *anyopaque;
const Subclass = *const fn (Hwnd, u32, usize, isize, usize, usize) callconv(.winapi) isize;
const window_class = std.unicode.wtf8ToWtf16LeStringLiteral("STATIC");
const message_only: Hwnd = @ptrFromInt(@as(usize, @bitCast(@as(isize, -3))));
const load_library_search_system32: u32 = 0x800;

extern "kernel32" fn LoadLibraryExW([*:0]const u16, ?*anyopaque, u32) callconv(.winapi) usize;
extern "kernel32" fn GetProcAddress(usize, [*:0]const u8) callconv(.winapi) ?*const anyopaque;
extern "kernel32" fn FreeLibrary(usize) callconv(.winapi) c_int;

const Api = struct {
    user32: usize,
    comctl32: usize,
    createWindow: *const fn (u32, [*:0]const u16, ?[*:0]const u16, u32, i32, i32, i32, i32, Hwnd, ?Hwnd, ?Hwnd, ?Hwnd) callconv(.winapi) ?Hwnd,
    destroyWindow: *const fn (Hwnd) callconv(.winapi) i32,
    setTimer: *const fn (Hwnd, usize, u32, ?Hwnd) callconv(.winapi) usize,
    killTimer: *const fn (Hwnd, usize) callconv(.winapi) i32,
    setSubclass: *const fn (Hwnd, Subclass, usize, usize) callconv(.winapi) i32,
    removeSubclass: *const fn (Hwnd, Subclass, usize) callconv(.winapi) i32,
    defSubclass: *const fn (Hwnd, u32, usize, isize) callconv(.winapi) isize,

    fn load() error{Unavailable}!Api {
        const user = LoadLibraryExW(std.unicode.wtf8ToWtf16LeStringLiteral("user32.dll"), null, load_library_search_system32);
        if (user == 0) return error.Unavailable;
        errdefer _ = FreeLibrary(user);
        const controls = LoadLibraryExW(std.unicode.wtf8ToWtf16LeStringLiteral("comctl32.dll"), null, load_library_search_system32);
        if (controls == 0) return error.Unavailable;
        errdefer _ = FreeLibrary(controls);
        return .{
            .user32 = user,
            .comctl32 = controls,
            .createWindow = @ptrCast(GetProcAddress(user, "CreateWindowExW") orelse return error.Unavailable),
            .destroyWindow = @ptrCast(GetProcAddress(user, "DestroyWindow") orelse return error.Unavailable),
            .setTimer = @ptrCast(GetProcAddress(user, "SetTimer") orelse return error.Unavailable),
            .killTimer = @ptrCast(GetProcAddress(user, "KillTimer") orelse return error.Unavailable),
            .setSubclass = @ptrCast(GetProcAddress(controls, "SetWindowSubclass") orelse return error.Unavailable),
            .removeSubclass = @ptrCast(GetProcAddress(controls, "RemoveWindowSubclass") orelse return error.Unavailable),
            .defSubclass = @ptrCast(GetProcAddress(controls, "DefSubclassProc") orelse return error.Unavailable),
        };
    }

    fn release(self: Api) void {
        _ = FreeLibrary(self.comctl32);
        _ = FreeLibrary(self.user32);
    }
};

pub const Timer = struct {
    const tick_id = 1;
    const wm_timer = 0x0113;
    const interval_ms = 100;

    window: ?Hwnd = null,
    api: ?Api = null,
    armed: bool = false,
    closing: bool = false,
    callback: *const fn (*anyopaque) void,
    user: *anyopaque,

    /// Non-Windows builds retain the original no-op behavior. No module is
    /// loaded until the first actual request for a timer.
    pub fn set(self: *Timer, needed: bool) error{Unavailable}!void {
        if (comptime builtin.os.tag != .windows) return;
        if (self.closing) return error.Unavailable;
        if (self.armed == needed) return;
        if (!needed) {
            self.armed = false;
            _ = self.api.?.killTimer(self.window.?, tick_id);
            return;
        }
        if (self.window == null) {
            const api = try Api.load();
            errdefer api.release();
            const window = api.createWindow(0, window_class, null, 0, 0, 0, 0, 0, message_only, null, null, null) orelse return error.Unavailable;
            self.api = api;
            if (api.setSubclass(window, &receive, tick_id, @intFromPtr(self)) == 0) {
                self.api = null;
                _ = api.destroyWindow(window);
                return error.Unavailable;
            }
            self.window = window;
        }
        if (self.api.?.setTimer(self.window.?, tick_id, interval_ms, null) == 0) return error.Unavailable;
        self.armed = true;
    }

    /// Close on the same owner thread, outside the callback. If neither
    /// removal nor window destruction succeeds, keep ownership for retry.
    pub fn close(self: *Timer) error{Unavailable}!void {
        if (comptime builtin.os.tag != .windows) return;
        const window = self.window orelse return;
        const api = self.api.?;
        self.armed = false;
        _ = api.killTimer(window, tick_id);
        self.closing = true;
        _ = api.removeSubclass(window, &receive, tick_id);
        const destroyed = api.destroyWindow(window) != 0;
        if (!destroyed) {
            // Even when the callback was removed, the window is still owned.
            // Retain the handles so a subsequent close can retry destruction.
            return error.Unavailable;
        }
        self.closing = false;
        self.window = null;
        self.api = null;
        api.release();
    }

    fn receive(hwnd: Hwnd, message: u32, wparam: usize, lparam: isize, _: usize, reference: usize) callconv(.winapi) isize {
        const self: *Timer = @ptrFromInt(reference);
        if (message == wm_timer and wparam == tick_id) {
            if (self.armed and !self.closing) self.callback(self.user);
            return 0;
        }
        const api = self.api orelse return 0;
        return api.defSubclass(hwnd, message, wparam, lparam);
    }
};

test "owner timer loads system APIs and suppresses disarmed delivery" {
    if (comptime builtin.os.tag != .windows) return error.SkipZigTest;
    const Probe = struct {
        fn tick(user: *anyopaque) void {
            const count: *usize = @ptrCast(@alignCast(user));
            count.* += 1;
        }
    };
    var count: usize = 0;
    var timer: Timer = .{ .callback = &Probe.tick, .user = &count };
    defer timer.close() catch unreachable;
    try timer.set(false);
    try std.testing.expect(timer.window == null and timer.api == null);
    try timer.set(true);
    const window = timer.window.?;
    const SendMessage = *const fn (Hwnd, u32, usize, isize) callconv(.winapi) isize;
    const send: SendMessage = @ptrCast(GetProcAddress(timer.api.?.user32, "SendMessageW") orelse return error.Unavailable);
    _ = send(window, Timer.wm_timer, Timer.tick_id, 0);
    try std.testing.expectEqual(@as(usize, 1), count);
    try timer.set(false);
    _ = send(window, Timer.wm_timer, Timer.tick_id, 0);
    try std.testing.expectEqual(@as(usize, 1), count);
    try timer.set(true);
    try timer.close();
    try std.testing.expect(timer.window == null and timer.api == null and !timer.armed);
    try timer.close();
    try timer.set(true);
    try timer.close();
}
