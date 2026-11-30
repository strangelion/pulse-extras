//! Explicit opt-in endpoint for native sibling extensions. The owner thread
//! publishes only fixed scalar metadata. V1 messages are hints, never
//! executable commands; the user must explicitly consume a pending open hint.
const builtin = @import("builtin");
const std = @import("std");
extern fn shelf_runtime_peer_open([*]const u8, usize) ?*anyopaque;
extern fn shelf_runtime_peer_close(*anyopaque) void;
extern fn shelf_runtime_peer_tick(*anyopaque) void;
extern fn shelf_runtime_peer_publish(*anyopaque, u32, *const [8]u32) c_int;
extern fn shelf_runtime_peer_pending(*anyopaque) c_uint;
extern fn shelf_runtime_peer_peek(*anyopaque, c_uint, *u32) c_int;
extern fn shelf_runtime_peer_consume(*anyopaque, c_uint) c_int;

pub const Snapshot = struct {
    mask: u32 = 0,
    values: [8]u32 = @splat(0),
};

pub const Endpoint = struct {
    native: ?*anyopaque = null,
    pending_open: bool = false,

    pub fn enabled(self: *const Endpoint) bool {
        return self.native != null;
    }
    pub fn open(self: *Endpoint, name: []const u8) bool {
        if (self.enabled()) return true;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        self.native = shelf_runtime_peer_open(name.ptr, name.len) orelse return false;
        self.pending_open = false;
        return true;
    }
    pub fn close(self: *Endpoint) void {
        if (comptime builtin.os.tag == .windows and !builtin.is_test) {
            if (self.native) |p| shelf_runtime_peer_close(p);
        }
        self.* = .{};
    }
    fn admitHint(self: *Endpoint, value: u32) void {
        if (value == 1) self.pending_open = true;
    }
    pub fn takeOpen(self: *Endpoint) bool {
        if (!self.enabled() or !self.pending_open) return false;
        self.pending_open = false;
        return true;
    }
    pub fn tick(self: *Endpoint, snapshot: Snapshot) bool {
        const native = self.native orelse return false;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        if (shelf_runtime_peer_publish(native, snapshot.mask, &snapshot.values) != 1) {
            self.close();
            return false;
        }
        shelf_runtime_peer_tick(native);
        const count = shelf_runtime_peer_pending(native);
        if (count > 8) {
            self.close();
            return false;
        }
        // Consume at most one bounded batch; unknown hints are discarded.
        for (0..count) |i| {
            var value: u32 = 0;
            if (shelf_runtime_peer_peek(native, @intCast(i), &value) != 1) {
                self.close();
                return false;
            }
            self.admitHint(value);
        }
        if (count != 0 and shelf_runtime_peer_consume(native, count) != 1) {
            self.close();
            return false;
        }
        return true;
    }
};

test "only the fixed open hint is admitted; retirement drops pending state" {
    var endpoint: Endpoint = .{};
    endpoint.admitHint(0);
    endpoint.admitHint(4294967295);
    try std.testing.expect(!endpoint.pending_open);
    endpoint.admitHint(1);
    endpoint.admitHint(1);
    try std.testing.expect(endpoint.pending_open);
    // A disconnected endpoint cannot execute a stale hint.
    try std.testing.expect(!endpoint.takeOpen());
    endpoint.close();
    try std.testing.expect(!endpoint.enabled() and !endpoint.pending_open);
}
