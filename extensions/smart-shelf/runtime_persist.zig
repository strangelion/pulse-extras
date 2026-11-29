//! Fixed-size per-digest persistent values. No arbitrary key or path is exposed.
const builtin = @import("builtin");
const std = @import("std");
const rpc = @import("runtime_rpc.zig");
const Digest = [32]u8;
pub const slots = 16;
extern fn shelf_runtime_store(c_uint, [*]const u8, usize, ?*u64, ?*u32, ?[*]u32) c_int;

pub const Snapshot = struct {
    version: u64 = 0,
    present: u32 = 0,
    values: [slots]u32 = @splat(0),
    dirty: bool = false,

    pub fn call(self: *Snapshot, request: rpc.Request) ?[3]u32 {
        const method = request.method;
        if (std.mem.eql(u8, method, "persist.get") or std.mem.eql(u8, method, "persist.clear")) {
            const slot = request.arg orelse return null;
            if (slot >= slots) return null;
            const bit = @as(u32, 1) << @as(u5, @intCast(slot));
            if (std.mem.eql(u8, method, "persist.clear")) {
                self.present &= ~bit;
                self.values[slot] = 0;
                self.dirty = true;
                return .{ 1, 0, 0 };
            }
            return .{ @intFromBool(self.present & bit != 0), self.values[slot], 0 };
        }
        const prefix = "persist.set.";
        if (!std.mem.startsWith(u8, method, prefix)) return null;
        const digits = method[prefix.len..];
        if (digits.len == 0 or digits.len > 2 or (digits.len > 1 and digits[0] == '0')) return null;
        for (digits) |ch| {
            if (ch < '0' or ch > '9') return null;
        }
        const slot = std.fmt.parseInt(u8, digits, 10) catch return null;
        if (slot >= slots) return null;
        self.values[slot] = request.arg orelse return null;
        self.present |= @as(u32, 1) << @as(u5, @intCast(slot));
        self.dirty = true;
        return .{ 1, 0, 0 };
    }
};

pub fn load(digest: Digest) ?Snapshot {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
    var s: Snapshot = .{};
    if (shelf_runtime_store(0, &digest, 1, &s.version, &s.present, &s.values) != 1) return null;
    return s;
}

pub fn save(digest: Digest, snapshot: Snapshot) bool {
    if (!snapshot.dirty) {
        const current = load(digest) orelse return false;
        return current.version == snapshot.version;
    }
    if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
    var s = snapshot;
    return shelf_runtime_store(1, &digest, 1, &s.version, &s.present, &s.values) == 1;
}

pub fn erase(digest: Digest) bool {
    if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
    return shelf_runtime_store(2, &digest, 1, null, null, null) == 1;
}

pub fn prune(digests: []const Digest) bool {
    if (digests.len > 24) return false;
    if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
    const bytes = std.mem.sliceAsBytes(digests);
    return shelf_runtime_store(3, bytes.ptr, digests.len, null, null, null) == 1;
}

test "persistent draft distinguishes absent and zero, validates bounds and delays writes" {
    var s: Snapshot = .{};
    try std.testing.expectEqual(@as([3]u32, .{ 0, 0, 0 }), s.call(.{ .seq = 1, .method = "persist.get", .arg = 0 }).?);
    _ = s.call(.{ .seq = 2, .method = "persist.set.0", .arg = 0 }).?;
    try std.testing.expect(s.dirty);
    try std.testing.expectEqual(@as([3]u32, .{ 1, 0, 0 }), s.call(.{ .seq = 3, .method = "persist.get", .arg = 0 }).?);
    try std.testing.expect(s.call(.{ .seq = 4, .method = "persist.set.16", .arg = 1 }) == null);
    try std.testing.expect(s.call(.{ .seq = 5, .method = "persist.set.00", .arg = 1 }) == null);
    _ = s.call(.{ .seq = 6, .method = "persist.clear", .arg = 0 }).?;
    try std.testing.expectEqual(@as([3]u32, .{ 0, 0, 0 }), s.call(.{ .seq = 7, .method = "persist.get", .arg = 0 }).?);
    try std.testing.expect(!save(@splat(1), s));
}
