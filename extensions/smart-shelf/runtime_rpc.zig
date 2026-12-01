//! Single-producer/single-consumer mailbox. The worker polls; only the owner
//! may execute host callbacks. No host pointer or raw method reaches Lua.
const std = @import("std");
pub const max_calls = 32;
pub const max_request = 128;
pub const Reply = [5]u32;
const Phase = enum(u8) { idle, pending, owner, ready };

pub const Request = struct {
    seq: u32,
    method: []const u8,
    arg: ?u32 = null,

    pub fn parse(bytes: []const u8) ?Request {
        const prefix = "PULSE-RPC/1 ";
        if (bytes.len > max_request or !std.mem.startsWith(u8, bytes, prefix) or !std.mem.endsWith(u8, bytes, "\n")) return null;
        const content = bytes[prefix.len .. bytes.len - 1];
        const space = std.mem.indexOfScalar(u8, content, ' ') orelse return null;
        const seq_text = content[0..space];
        if (seq_text.len == 0 or seq_text.len > 2 or seq_text[0] == '0') return null;
        for (seq_text) |ch| {
            if (ch < '0' or ch > '9') return null;
        }
        const seq = std.fmt.parseInt(u32, seq_text, 10) catch return null;
        if (seq == 0 or seq > max_calls) return null;
        const body = content[space + 1 ..];
        const separator = std.mem.indexOfScalar(u8, body, ' ');
        const method = if (separator) |pos| body[0..pos] else body;
        if (method.len == 0 or method.len > 64) return null;
        for (method) |ch| {
            if (!((ch >= 'a' and ch <= 'z') or (ch >= '0' and ch <= '9') or ch == '_' or ch == '.')) return null;
        }
        var arg: ?u32 = null;
        if (separator) |pos| {
            const digits = body[pos + 1 ..];
            if (digits.len == 0 or digits.len > 10 or (digits.len > 1 and digits[0] == '0')) return null;
            for (digits) |ch| {
                if (ch < '0' or ch > '9') return null;
            }
            arg = std.fmt.parseInt(u32, digits, 10) catch return null;
        }
        return .{ .seq = seq, .method = method, .arg = arg };
    }
};

pub const Mailbox = struct {
    phase: std.atomic.Value(u8) = .init(@backingInt(Phase.idle)),
    bytes: [max_request]u8 = undefined,
    len: usize = 0,
    sequence: u32 = 0,
    reply: Reply = undefined,

    // Only reset after terminal release, never while a worker owns this object.
    pub fn reset(self: *Mailbox) void {
        self.sequence = 0;
        self.len = 0;
        self.phase.store(@backingInt(Phase.idle), .release);
    }

    // Worker only: 0 pending, 1 response ready, -1 malformed.
    pub fn poll(self: *Mailbox, bytes: []const u8, reply: *Reply) c_int {
        const request = Request.parse(bytes) orelse return -1;
        const phase: Phase = @fromBackingInt(@intCast(self.phase.load(.acquire)));
        if (phase == .idle) {
            if (request.seq != self.sequence + 1) return -1;
            self.sequence = request.seq;
            self.len = bytes.len;
            @memcpy(self.bytes[0..bytes.len], bytes);
            self.phase.store(@backingInt(Phase.pending), .release);
            return 0;
        }
        if (!std.mem.eql(u8, bytes, self.bytes[0..self.len])) return -1;
        if (phase != .ready) return 0;
        reply.* = self.reply;
        self.phase.store(@backingInt(Phase.idle), .release);
        return 1;
    }

    // Owner only; returned method slice stays stable until respond.
    pub fn take(self: *Mailbox) ?Request {
        if (self.phase.load(.acquire) != @backingInt(Phase.pending)) return null;
        self.phase.store(@backingInt(Phase.owner), .release);
        return Request.parse(self.bytes[0..self.len]);
    }

    pub fn respond(self: *Mailbox, request: Request, values: ?[3]u32) void {
        if (self.phase.load(.acquire) != @backingInt(Phase.owner)) return;
        self.reply = if (values) |v| .{ request.seq, 0, v[0], v[1], v[2] } else .{ request.seq, 1, 0, 0, 0 };
        self.phase.store(@backingInt(Phase.ready), .release);
    }
};

test "mailbox enforces one request, sequence, typed reply and strict grammar" {
    var box: Mailbox = .{};
    var reply: Reply = undefined;
    const first = "PULSE-RPC/1 1 sdk.probe.context_v1\n";
    try std.testing.expectEqual(@as(c_int, -1), box.poll("PULSE-RPC/1 2 tray.count\n", &reply));
    try std.testing.expectEqual(@as(c_int, 0), box.poll(first, &reply));
    try std.testing.expectEqual(@as(c_int, -1), box.poll("PULSE-RPC/1 1 tray.count\n", &reply));
    const req = box.take().?;
    try std.testing.expectEqualStrings("sdk.probe.context_v1", req.method);
    try std.testing.expect(box.take() == null);
    try std.testing.expectEqual(@as(c_int, 0), box.poll(first, &reply));
    box.respond(req, .{ 1, 4, 4 });
    try std.testing.expectEqual(@as(c_int, 1), box.poll(first, &reply));
    try std.testing.expectEqualSlices(u32, &.{ 1, 0, 1, 4, 4 }, &reply);
    try std.testing.expectEqual(@as(c_int, -1), box.poll(first, &reply));
    const second = "PULSE-RPC/1 2 tray.count\n";
    try std.testing.expectEqual(@as(c_int, 0), box.poll(second, &reply));
    box.respond(box.take().?, null);
    try std.testing.expectEqual(@as(c_int, 1), box.poll(second, &reply));
    try std.testing.expectEqualSlices(u32, &.{ 2, 1, 0, 0, 0 }, &reply);
    for ([_][]const u8{ "PULSE-RPC/1 01 a\n", "PULSE-RPC/1 33 a\n", "PULSE-RPC/1 1 a b\n", "PULSE-RPC/1 1 a\r\n", "PULSE-RPC/1 1 a\x00\n" }) |bad| {
        try std.testing.expect(Request.parse(bad) == null);
    }
    box.reset();
    try std.testing.expectEqual(@as(c_int, 0), box.poll(first, &reply));
}

test "RPC scalar arguments are canonical uint32 and cannot smuggle additional fields" {
    const req = Request.parse("PULSE-RPC/1 1 tray.item 4294967295\n").?;
    try std.testing.expectEqualStrings("tray.item", req.method);
    try std.testing.expectEqual(@as(?u32, 4294967295), req.arg);
    try std.testing.expectEqual(@as(?u32, 0), Request.parse("PULSE-RPC/1 1 tray.item 0\n").?.arg);
    try std.testing.expect(Request.parse("PULSE-RPC/1 1 tray.count\n").?.arg == null);
    for ([_][]const u8{ "", "00", "-1", "+1", "1.0", "4294967296", "1 2", " 1", "1 ", "1\t" }) |bad| {
        var buffer: [128]u8 = undefined;
        const line = try std.fmt.bufPrint(&buffer, "PULSE-RPC/1 1 tray.item {s}\n", .{bad});
        try std.testing.expect(Request.parse(line) == null);
    }
}

test "RPC parser and mailbox repeated malformed input and reset" {
    var box: Mailbox = .{};
    var reply: Reply = undefined;
    var seed: u32 = 0x6a09e667;
    for (0..4096) |_| {
        seed = seed *% 1664525 +% 1013904223;
        var bytes: [128]u8 = @splat(0);
        const len: usize = @intCast(seed % @as(u32, bytes.len));
        for (bytes[0..len]) |*byte| {
            seed = seed *% 1664525 +% 1013904223;
            byte.* = @truncate(seed >> 24);
        }
        // Every malformed input has a forbidden NUL prefix.
        bytes[0] = 0;
        try std.testing.expect(Request.parse(bytes[0..len]) == null);
        try std.testing.expectEqual(@as(c_int, -1), box.poll(bytes[0..len], &reply));
        const valid = "PULSE-RPC/1 1 tray.count\n";
        try std.testing.expectEqual(@as(c_int, 0), box.poll(valid, &reply));
        box.respond(box.take().?, .{ seed, 0, 0 });
        try std.testing.expectEqual(@as(c_int, 1), box.poll(valid, &reply));
        try std.testing.expectEqual(seed, reply[2]);
        box.reset();
    }
}
