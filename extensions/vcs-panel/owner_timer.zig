const builtin = @import("builtin");
const std = @import("std");

const Hwnd = *anyopaque;
const Subclass = *const fn (Hwnd, u32, usize, isize, usize, usize) callconv(.winapi) isize;
const window_class = std.unicode.wtf8ToWtf16LeStringLiteral("STATIC");
const message_only: Hwnd = @ptrFromInt(@as(usize, @bitCast(@as(isize, -3))));

extern "user32" fn CreateWindowExW(u32, [*:0]const u16, ?[*:0]const u16, u32, i32, i32, i32, i32, Hwnd, ?Hwnd, ?Hwnd, ?Hwnd) callconv(.winapi) ?Hwnd;
extern "user32" fn DestroyWindow(Hwnd) callconv(.winapi) i32;
extern "user32" fn SetTimer(Hwnd, usize, u32, ?Hwnd) callconv(.winapi) usize;
extern "user32" fn KillTimer(Hwnd, usize) callconv(.winapi) i32;
extern "comctl32" fn SetWindowSubclass(Hwnd, Subclass, usize, usize) callconv(.winapi) i32;
extern "comctl32" fn RemoveWindowSubclass(Hwnd, Subclass, usize) callconv(.winapi) i32;
extern "comctl32" fn DefSubclassProc(Hwnd, u32, usize, isize) callconv(.winapi) isize;

// PulseTasksV1 has no completion callback. Its worker can post a wake before
// the host publishes the terminal snapshot. Only poll while a task is owned.
pub const Timer = struct {
    const tick_id = 1;
    const wm_timer = 0x0113;
    const interval_ms = 100;

    window: ?Hwnd = null,
    armed: bool = false,
    callback: *const fn (*anyopaque) void,
    user: *anyopaque,

    pub fn set(self: *Timer, needed: bool) error{Unavailable}!void {
        if (comptime builtin.os.tag != .windows) return;
        if (self.armed == needed) return;
        if (!needed) {
            self.armed = false;
            _ = KillTimer(self.window.?, tick_id);
            return;
        }
        if (self.window == null) {
            const window = CreateWindowExW(0, window_class, null, 0, 0, 0, 0, 0, message_only, null, null, null) orelse return error.Unavailable;
            if (SetWindowSubclass(window, &receive, tick_id, @intFromPtr(self)) == 0) {
                _ = DestroyWindow(window);
                return error.Unavailable;
            }
            self.window = window;
        }
        if (SetTimer(self.window.?, tick_id, interval_ms, null) == 0) return error.Unavailable;
        self.armed = true;
    }

    pub fn close(self: *Timer) void {
        if (comptime builtin.os.tag != .windows) return;
        const window = self.window orelse return;
        self.armed = false;
        _ = KillTimer(window, tick_id);
        _ = RemoveWindowSubclass(window, &receive, tick_id);
        _ = DestroyWindow(window);
        self.window = null;
    }

    fn receive(hwnd: Hwnd, message: u32, wparam: usize, lparam: isize, _: usize, reference: usize) callconv(.winapi) isize {
        const self: *Timer = @ptrFromInt(reference);
        if (message == wm_timer and wparam == tick_id) {
            if (self.armed) self.callback(self.user);
            return 0;
        }
        return DefSubclassProc(hwnd, message, wparam, lparam);
    }
};
