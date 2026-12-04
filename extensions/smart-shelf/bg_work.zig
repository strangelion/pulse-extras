//! Silent OS-threadpool one-shot work slot for internal Smart Shelf UI jobs.
//! Avoids opening Pulse host's user-visible Task Progress dialog for routine
//! weather, media, thumbnail, and photo-frame background updates while still
//! polling completion strictly on the owner timer tick (no polling threads).
const std = @import("std");
const builtin = @import("builtin");

pub const WorkFn = *const fn (?*anyopaque) callconv(.c) void;

pub const Slot = struct {
    handle: ?*anyopaque = null,
    test_pending: bool = false,

    pub fn occupied(self: *const Slot) bool {
        if (comptime builtin.os.tag != .windows or builtin.is_test) return self.test_pending;
        return self.handle != null;
    }

    pub fn start(self: *Slot, func: WorkFn, user: ?*anyopaque) bool {
        if (self.occupied()) return false;
        if (comptime builtin.os.tag != .windows or builtin.is_test) {
            func(user);
            self.test_pending = true;
            return true;
        }
        const h = shelf_bg_start(func, user) orelse return false;
        self.handle = h;
        return true;
    }

    pub fn pollFinished(self: *Slot) bool {
        if (!self.occupied()) return false;
        if (comptime builtin.os.tag != .windows or builtin.is_test) {
            self.test_pending = false;
            return true;
        }
        const h = self.handle orelse return false;
        if (shelf_bg_poll(h) == 0) return false;
        self.handle = null;
        return true;
    }

    pub fn waitAndClose(self: *Slot) void {
        if (comptime builtin.os.tag != .windows or builtin.is_test) {
            self.test_pending = false;
            return;
        }
        if (self.handle) |h| {
            self.handle = null;
            shelf_bg_wait_close(h);
        }
    }
};

extern fn shelf_bg_start(WorkFn, ?*anyopaque) ?*anyopaque;
extern fn shelf_bg_poll(?*anyopaque) c_int;
extern fn shelf_bg_wait_close(?*anyopaque) void;

test "bg_work slot runs and drains cleanly without leaks" {
    const State = struct {
        ran: bool = false,
        fn run(ptr: ?*anyopaque) callconv(.c) void {
            const s: *@This() = @ptrCast(@alignCast(ptr orelse return));
            s.ran = true;
        }
    };
    var st: State = .{};
    var slot: Slot = .{};
    try std.testing.expect(!slot.occupied());
    try std.testing.expect(slot.start(&State.run, &st));
    try std.testing.expect(st.ran);
    try std.testing.expect(slot.occupied());
    try std.testing.expect(slot.pollFinished());
    try std.testing.expect(!slot.occupied());
}
