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
const get_module_handle_ex_flag_from_address: u32 = 0x00000004;

extern "kernel32" fn LoadLibraryExW([*:0]const u16, ?*anyopaque, u32) callconv(.winapi) usize;
extern "kernel32" fn GetProcAddress(usize, [*:0]const u8) callconv(.winapi) ?*const anyopaque;
extern "kernel32" fn FreeLibrary(usize) callconv(.winapi) c_int;
extern "kernel32" fn GetModuleHandleExW(u32, ?*const anyopaque, *usize) callconv(.winapi) c_int;

const Api = struct {
    user32: usize,
    comctl32: usize,
    createWindow: *const fn (u32, [*:0]const u16, ?[*:0]const u16, u32, i32, i32, i32, i32, Hwnd, ?Hwnd, ?Hwnd, ?Hwnd) callconv(.winapi) ?Hwnd,
    destroyWindow: *const fn (Hwnd) callconv(.winapi) i32,
    isWindow: *const fn (Hwnd) callconv(.winapi) i32,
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
            .isWindow = @ptrCast(GetProcAddress(user, "IsWindow") orelse return error.Unavailable),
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

pub const RetireOutcome = enum {
    /// Window destroyed (or never created), subclass detached, and system
    /// module references released. Caller may free the owning instance.
    clean,
    /// Subclass callback was detached from the HWND so Win32 cannot invoke
    /// DLL code or read timer memory, but DestroyWindow failed on a still-live
    /// HWND. System module references are released and the caller may safely
    /// free the owning instance.
    detached_window_leaked,
    /// Both RemoveWindowSubclass and DestroyWindow failed while the HWND
    /// remained valid. The timer retains its handles and acquires a single
    /// self-module reference so host FreeLibrary cannot unmap the callback;
    /// the caller must keep the owning instance alive.
    callback_retained,
};

pub const Timer = struct {
    const tick_id = 1;
    const wm_ncdestroy = 0x0082;
    const wm_timer = 0x0113;
    const interval_ms = 100;

    window: ?Hwnd = null,
    api: ?Api = null,
    armed: bool = false,
    closing: bool = false,
    subclass_installed: bool = false,
    module_retained: bool = false,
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
            if (self.window) |window| {
                if (self.api) |api| _ = api.killTimer(window, tick_id);
            }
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
            self.subclass_installed = true;
            self.window = window;
        }
        const window = self.window orelse return error.Unavailable;
        const api = self.api orelse return error.Unavailable;
        if (api.setTimer(window, tick_id, interval_ms, null) == 0) return error.Unavailable;
        self.armed = true;
    }

    const Win32Teardown = struct {
        api: Api,

        fn killTimer(self: Win32Teardown, window: Hwnd) void {
            _ = self.api.killTimer(window, tick_id);
        }

        fn removeSubclass(self: Win32Teardown, window: Hwnd) bool {
            return self.api.removeSubclass(window, &receive, tick_id) != 0;
        }

        fn destroyWindow(self: Win32Teardown, window: Hwnd) bool {
            return self.api.destroyWindow(window) != 0;
        }

        fn isWindow(self: Win32Teardown, window: Hwnd) bool {
            return self.api.isWindow(window) != 0;
        }

        fn releaseApi(self: Win32Teardown) void {
            self.api.release();
        }

        fn retainSelfModule(_: Win32Teardown) bool {
            var module: usize = 0;
            return GetModuleHandleExW(get_module_handle_ex_flag_from_address, @ptrCast(&receive), &module) != 0;
        }
    };

    fn closeWith(self: *Timer, ops: anytype) error{Unavailable}!void {
        const window = self.window orelse return;
        self.armed = false;
        ops.killTimer(window);
        self.closing = true;
        if (self.subclass_installed) {
            if (ops.removeSubclass(window)) self.subclass_installed = false;
        }
        const gone = ops.destroyWindow(window) or !ops.isWindow(window);
        if (!gone) {
            // Retain window and API references so a subsequent close on the
            // owner thread can retry destruction. subclass_installed records
            // whether Win32 can still invoke our callback.
            return error.Unavailable;
        }
        self.subclass_installed = false;
        self.closing = false;
        self.window = null;
        self.api = null;
        ops.releaseApi();
    }

    fn retireWith(self: *Timer, ops: anytype) RetireOutcome {
        if (self.window == null) return .clean;
        self.closeWith(ops) catch {
            if (!self.subclass_installed) {
                // Callback is confirmed detached from the HWND; releasing our
                // user32/comctl32 handles and allowing the caller to free the
                // instance cannot cause Win32 to touch unloaded DLL code.
                self.closing = false;
                self.window = null;
                self.api = null;
                ops.releaseApi();
                return .detached_window_leaked;
            }
            if (!self.module_retained) {
                // Emergency crash containment only: if both RemoveWindowSubclass
                // and DestroyWindow failed on a live HWND at final destroy,
                // keep the DLL mapped so host FreeLibrary cannot unmap receive.
                self.module_retained = ops.retainSelfModule();
            }
            return .callback_retained;
        };
        return .clean;
    }

    /// Close on the same owner thread, outside the callback. If window
    /// destruction fails while the HWND remains valid, retain handles for retry.
    pub fn close(self: *Timer) error{Unavailable}!void {
        if (comptime builtin.os.tag != .windows) return;
        if (self.window == null) return;
        const api = self.api orelse return error.Unavailable;
        return self.closeWith(Win32Teardown{ .api = api });
    }

    /// Final host destroy boundary only. Distinguishes clean release, detached
    /// window leak (safe to free instance and unload DLL), and retained
    /// callback (must retain instance and DLL mapping).
    pub fn retireAtHostDestroy(self: *Timer) RetireOutcome {
        if (comptime builtin.os.tag != .windows) return .clean;
        if (self.window == null) return .clean;
        const api = self.api orelse return .callback_retained;
        return self.retireWith(Win32Teardown{ .api = api });
    }

    fn receive(hwnd: Hwnd, message: u32, wparam: usize, lparam: isize, _: usize, reference: usize) callconv(.winapi) isize {
        const self: *Timer = @ptrFromInt(reference);
        if (message == wm_timer and wparam == tick_id) {
            if (self.armed and !self.closing) self.callback(self.user);
            return 0;
        }
        const api = self.api orelse return 0;
        if (message == wm_ncdestroy) {
            self.armed = false;
            self.subclass_installed = false;
            _ = api.removeSubclass(hwnd, &receive, tick_id);
        }
        return api.defSubclass(hwnd, message, wparam, lparam);
    }
};

const MockTeardown = struct {
    remove_ok: bool = true,
    destroy_ok: bool = true,
    window_exists: bool = true,
    retain_ok: bool = true,
    kill_calls: usize = 0,
    remove_calls: usize = 0,
    destroy_calls: usize = 0,
    release_calls: usize = 0,
    retain_calls: usize = 0,

    fn killTimer(self: *MockTeardown, _: Hwnd) void {
        self.kill_calls += 1;
    }

    fn removeSubclass(self: *MockTeardown, _: Hwnd) bool {
        self.remove_calls += 1;
        return self.remove_ok;
    }

    fn destroyWindow(self: *MockTeardown, _: Hwnd) bool {
        self.destroy_calls += 1;
        if (self.destroy_ok) self.window_exists = false;
        return self.destroy_ok;
    }

    fn isWindow(self: *MockTeardown, _: Hwnd) bool {
        return self.window_exists;
    }

    fn releaseApi(self: *MockTeardown) void {
        self.release_calls += 1;
    }

    fn retainSelfModule(self: *MockTeardown) bool {
        self.retain_calls += 1;
        return self.retain_ok;
    }
};

test "teardown state machine distinguishes already-gone, detached leak, retry, and retained callback" {
    const Probe = struct {
        fn tick(_: *anyopaque) void {}
    };
    var dummy_window: u8 = 0;
    var dummy_user: u8 = 0;

    // 1. Already-destroyed window (!IsWindow) releases cleanly even if DestroyWindow fails.
    var gone_ops: MockTeardown = .{ .remove_ok = false, .destroy_ok = false, .window_exists = false };
    var gone_timer: Timer = .{
        .window = @ptrCast(&dummy_window),
        .armed = true,
        .subclass_installed = true,
        .callback = &Probe.tick,
        .user = &dummy_user,
    };
    try gone_timer.closeWith(&gone_ops);
    try std.testing.expect(gone_timer.window == null and !gone_timer.closing and !gone_timer.subclass_installed);
    try std.testing.expectEqual(@as(usize, 1), gone_ops.release_calls);
    try std.testing.expectEqual(@as(usize, 0), gone_ops.retain_calls);

    // 2. RemoveWindowSubclass succeeds while DestroyWindow fails: close() keeps
    // window for retry without re-removing subclass, and retireAtHostDestroy()
    // releases system modules without pinning DLL.
    var detached_ops: MockTeardown = .{ .remove_ok = true, .destroy_ok = false, .window_exists = true };
    var detached_timer: Timer = .{
        .window = @ptrCast(&dummy_window),
        .armed = true,
        .subclass_installed = true,
        .callback = &Probe.tick,
        .user = &dummy_user,
    };
    try std.testing.expectError(error.Unavailable, detached_timer.closeWith(&detached_ops));
    try std.testing.expect(detached_timer.window != null and detached_timer.closing and !detached_timer.subclass_installed);
    try std.testing.expectEqual(@as(usize, 1), detached_ops.remove_calls);
    try std.testing.expectEqual(@as(usize, 0), detached_ops.release_calls);

    // Retry succeeds when DestroyWindow later succeeds, without calling RemoveWindowSubclass again.
    detached_ops.destroy_ok = true;
    try detached_timer.closeWith(&detached_ops);
    try std.testing.expectEqual(@as(usize, 1), detached_ops.remove_calls);
    try std.testing.expectEqual(@as(usize, 1), detached_ops.release_calls);
    try std.testing.expect(detached_timer.window == null and !detached_timer.closing);

    // At final destroy, detached window leak frees module refs without pinning self DLL.
    var retire_detached_ops: MockTeardown = .{ .remove_ok = true, .destroy_ok = false, .window_exists = true };
    var retire_detached: Timer = .{
        .window = @ptrCast(&dummy_window),
        .armed = true,
        .subclass_installed = true,
        .callback = &Probe.tick,
        .user = &dummy_user,
    };
    try std.testing.expectEqual(RetireOutcome.detached_window_leaked, retire_detached.retireWith(&retire_detached_ops));
    try std.testing.expect(retire_detached.window == null and !retire_detached.module_retained);
    try std.testing.expectEqual(@as(usize, 1), retire_detached_ops.release_calls);
    try std.testing.expectEqual(@as(usize, 0), retire_detached_ops.retain_calls);

    // 3. Both RemoveWindowSubclass and DestroyWindow fail on a live HWND:
    // keep window/API handles and acquire one idempotent self-module reference.
    var stuck_ops: MockTeardown = .{ .remove_ok = false, .destroy_ok = false, .window_exists = true };
    var stuck_timer: Timer = .{
        .window = @ptrCast(&dummy_window),
        .armed = true,
        .subclass_installed = true,
        .callback = &Probe.tick,
        .user = &dummy_user,
    };
    try std.testing.expectEqual(RetireOutcome.callback_retained, stuck_timer.retireWith(&stuck_ops));
    try std.testing.expect(stuck_timer.window != null and stuck_timer.subclass_installed and stuck_timer.module_retained);
    try std.testing.expectEqual(@as(usize, 0), stuck_ops.release_calls);
    try std.testing.expectEqual(@as(usize, 1), stuck_ops.retain_calls);
    // Repeated retire does not double-increment the module refcount.
    try std.testing.expectEqual(RetireOutcome.callback_retained, stuck_timer.retireWith(&stuck_ops));
    try std.testing.expectEqual(@as(usize, 1), stuck_ops.retain_calls);
}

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
    defer _ = timer.retireAtHostDestroy();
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
    try std.testing.expect(timer.window == null and timer.api == null and !timer.armed and !timer.subclass_installed);
    try timer.close();
    try timer.set(true);
    // Externally destroyed window must still retire cleanly via WM_NCDESTROY / !IsWindow.
    try std.testing.expect(timer.api.?.destroyWindow(timer.window.?) != 0);
    try std.testing.expect(!timer.subclass_installed);
    try std.testing.expectEqual(RetireOutcome.clean, timer.retireAtHostDestroy());
    try std.testing.expect(timer.window == null and timer.api == null and !timer.module_retained);
}
