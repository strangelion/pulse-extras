//! Per-invocation picker grant. Never accepts a script-supplied path. The
//! host task snapshots a single <=64 KiB local file before Lua starts;
//! the owner RPC consumes only copied bytes after mailbox synchronization.
const std = @import("std");
const builtin = @import("builtin");
const rpc = @import("runtime_rpc.zig");
const cap = 64 * 1024;
extern fn shelf_runtime_file_read([*]const u8, usize, [*]u8, usize, *usize) c_int;

pub const Snapshot = struct {
    path: [960]u8 = @splat(0),
    path_len: usize = 0,
    bytes: [cap]u8 = @splat(0),
    len: usize = 0,
    handle: u32 = 0,
    ready: bool = false,
    closed: bool = false,

    pub fn clear(self: *Snapshot) void {
        @memset(&self.path, 0);
        @memset(&self.bytes, 0);
        self.path_len = 0;
        self.len = 0;
        self.handle = 0;
        self.ready = false;
        self.closed = false;
    }

    pub fn prepare(self: *Snapshot, path: []const u8, handle: u32) bool {
        self.clear();
        if (handle == 0 or path.len == 0 or path.len > self.path.len or !std.unicode.utf8ValidateSlice(path) or std.mem.indexOfScalar(u8, path, 0) != null) return false;
        @memcpy(self.path[0..path.len], path);
        self.path_len = path.len;
        self.handle = handle;
        return true;
    }

    pub fn read(self: *Snapshot) bool {
        if (self.handle == 0) return true;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        defer {
            @memset(&self.path, 0);
            self.path_len = 0;
        }
        self.ready = shelf_runtime_file_read(&self.path, self.path_len, &self.bytes, self.bytes.len, &self.len) == 1 and self.len <= self.bytes.len;
        return self.ready;
    }

    pub fn call(self: *Snapshot, request: rpc.Request) ?[3]u32 {
        if (!self.ready or self.closed or self.handle == 0) return null;
        if (std.mem.eql(u8, request.method, "file.handle")) {
            if (request.arg != null) return null;
            return .{ self.handle, 0, 0 };
        }
        const arg = request.arg orelse return null;
        if (std.mem.eql(u8, request.method, "file.size")) {
            if (arg != self.handle) return null;
            return .{ @intCast(self.len), 0, 0 };
        }
        if (std.mem.eql(u8, request.method, "file.close")) {
            if (arg != self.handle) return null;
            self.closed = true;
            return .{ 1, 0, 0 };
        }
        const prefix = "file.read.";
        if (!std.mem.startsWith(u8, request.method, prefix)) return null;
        const digits = request.method[prefix.len..];
        if (digits.len == 0 or digits.len > 10 or digits[0] == '0') return null;
        for (digits) |ch| {
            if (ch < '0' or ch > '9') return null;
        }
        if ((std.fmt.parseInt(u32, digits, 10) catch return null) != self.handle or arg > self.len) return null;
        const n = @min(@as(usize, 4), self.len - arg);
        var value: u32 = 0;
        for (self.bytes[arg..][0..n], 0..) |byte, index| value |= @as(u32, byte) << @as(u5, @intCast(index * 8));
        return .{ @intCast(n), value, 0 };
    }
};

test "file snapshot requires its exact logical handle and bounds every read" {
    const snapshot = try std.testing.allocator.create(Snapshot);
    defer std.testing.allocator.destroy(snapshot);
    snapshot.* = .{};
    try std.testing.expect(snapshot.prepare("C:\\data\\x.txt", 9));
    try std.testing.expect(snapshot.call(.{ .seq = 1, .method = "file.handle" }) == null);
    snapshot.ready = true;
    snapshot.len = 3;
    @memcpy(snapshot.bytes[0..3], "abc");
    try std.testing.expectEqual(@as([3]u32, .{ 9, 0, 0 }), snapshot.call(.{ .seq = 1, .method = "file.handle" }).?);
    try std.testing.expectEqual(@as([3]u32, .{ 3, 0x636261, 0 }), snapshot.call(.{ .seq = 2, .method = "file.read.9", .arg = 0 }).?);
    try std.testing.expectEqual(@as([3]u32, .{ 1, 0x63, 0 }), snapshot.call(.{ .seq = 3, .method = "file.read.9", .arg = 2 }).?);
    try std.testing.expect(snapshot.call(.{ .seq = 4, .method = "file.read.8", .arg = 0 }) == null);
    try std.testing.expect(snapshot.call(.{ .seq = 5, .method = "file.read.9", .arg = 4 }) == null);
    _ = snapshot.call(.{ .seq = 6, .method = "file.close", .arg = 9 }).?;
    try std.testing.expect(snapshot.call(.{ .seq = 7, .method = "file.read.9", .arg = 0 }) == null);
    snapshot.clear();
    try std.testing.expectEqual(@as(u8, 0), snapshot.bytes[0]);
}
