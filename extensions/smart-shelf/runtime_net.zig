//! Hostname-consented HTTPS read-only broker. The owner admits each request;
//! the existing task worker performs blocking WinHTTP I/O, never the UI thread.
const std = @import("std");
const builtin = @import("builtin");
const rpc = @import("runtime_rpc.zig");
pub const host_max = 96;
const body_max = 16 * 1024;
pub const prefix = "network.https.";
pub const Cancel = *const fn (?*anyopaque) callconv(.c) c_int;
extern fn shelf_runtime_https([*]const u8, usize, [*]u8, usize, *usize, *u32, Cancel, ?*anyopaque) c_int;

pub fn validHost(name: []const u8) bool {
    if (name.len < 3 or name.len > host_max) return false;
    var labels = std.mem.splitScalar(u8, name, '.');
    var count: usize = 0;
    var last_alpha = false;
    while (labels.next()) |label| {
        if (label.len == 0 or label.len > 63 or label[0] == '-' or label[label.len - 1] == '-') return false;
        last_alpha = false;
        for (label) |ch| {
            if (ch >= 'a' and ch <= 'z') last_alpha = true else if (!std.ascii.isDigit(ch) and ch != '-') return false;
        }
        count += 1;
    }
    return count >= 2 and last_alpha;
}

pub fn permissionHost(token: []const u8) ?[]const u8 {
    if (!std.mem.startsWith(u8, token, prefix)) return null;
    const name = token[prefix.len..];
    return if (validHost(name)) name else null;
}

pub const Snapshot = struct {
    host: [host_max]u8 = @splat(0),
    host_len: usize = 0,
    bytes: [body_max]u8 = @splat(0),
    len: usize = 0,
    status: u32 = 0,
    attempted: bool = false,
    ready: bool = false,

    pub fn clear(self: *Snapshot) void {
        @memset(&self.host, 0);
        @memset(&self.bytes, 0);
        self.host_len = 0;
        self.len = 0;
        self.status = 0;
        self.attempted = false;
        self.ready = false;
    }

    pub fn prepare(self: *Snapshot, name: []const u8) bool {
        self.clear();
        if (!validHost(name)) return false;
        @memcpy(self.host[0..name.len], name);
        self.host_len = name.len;
        return true;
    }

    // Called only by the worker after owner mailbox admission. The next owner
    // request acquires the worker's mailbox release and sees this result.
    pub fn fetch(self: *Snapshot, cancel: Cancel, user: ?*anyopaque) ?[3]u32 {
        if (self.attempted or self.host_len == 0 or cancel(user) != 0) return null;
        self.attempted = true;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
        self.ready = shelf_runtime_https(&self.host, self.host_len, &self.bytes, self.bytes.len, &self.len, &self.status, cancel, user) == 1 and self.len <= self.bytes.len;
        if (!self.ready or cancel(user) != 0) return null;
        return .{ self.status, @intCast(self.len), 0 };
    }

    pub fn call(self: *const Snapshot, request: rpc.Request) ?[3]u32 {
        if (self.host_len == 0) return null;
        if (std.mem.eql(u8, request.method, "network.fetch")) {
            if (request.arg != null or self.attempted) return null;
            return .{ 1, 0, 0 }; // admission only; worker replaces with actual result
        }
        if (!self.ready) return null;
        if (std.mem.eql(u8, request.method, "network.status")) {
            if (request.arg != null) return null;
            return .{ self.status, @intCast(self.len), 0 };
        }
        if (!std.mem.eql(u8, request.method, "network.read")) return null;
        const offset = request.arg orelse return null;
        if (offset > self.len) return null;
        const count = @min(@as(usize, 4), self.len - offset);
        var packed_value: u32 = 0;
        for (self.bytes[offset..][0..count], 0..) |ch, i| packed_value |= @as(u32, ch) << @as(u5, @intCast(i * 8));
        return .{ @intCast(count), packed_value, 0 };
    }
};

test "network permission is an exact DNS host, never raw URL or IP" {
    for ([_][]const u8{ "example.com", "a-b.example.org", "xn--bcher-kva.example" }) |name| try std.testing.expect(validHost(name));
    for ([_][]const u8{ "localhost", "127.0.0.1", "::1", "EXAMPLE.com", "example.com:443", "example.com/x", "a..b", "a.b.", "-a.b", "a.b-", "a@b.com", "example.123" }) |name| try std.testing.expect(!validHost(name));
    try std.testing.expectEqualStrings("example.com", permissionHost("network.https.example.com").?);
    try std.testing.expect(permissionHost("network.https.example.com/secret") == null);
}

test "network snapshot has one admitted attempt and bounded result reads" {
    const s = try std.testing.allocator.create(Snapshot);
    defer std.testing.allocator.destroy(s);
    s.* = .{};
    try std.testing.expect(s.prepare("example.com"));
    try std.testing.expectEqual(@as([3]u32, .{ 1, 0, 0 }), s.call(.{ .seq = 1, .method = "network.fetch" }).?);
    try std.testing.expect(s.call(.{ .seq = 2, .method = "network.fetch", .arg = 1 }) == null);
    try std.testing.expect(s.call(.{ .seq = 2, .method = "network.read", .arg = 0 }) == null);
    s.attempted = true;
    s.ready = true;
    s.status = 200;
    s.len = 3;
    @memcpy(s.bytes[0..3], "abc");
    try std.testing.expect(s.call(.{ .seq = 3, .method = "network.fetch" }) == null);
    try std.testing.expectEqual(@as([3]u32, .{ 200, 3, 0 }), s.call(.{ .seq = 4, .method = "network.status" }).?);
    try std.testing.expectEqual(@as([3]u32, .{ 3, 0x636261, 0 }), s.call(.{ .seq = 5, .method = "network.read", .arg = 0 }).?);
    try std.testing.expect(s.call(.{ .seq = 6, .method = "network.read", .arg = 4 }) == null);
}
