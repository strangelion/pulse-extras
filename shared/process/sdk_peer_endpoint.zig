//! Explicit opt-in endpoint for native sibling extensions. Pure Zig/Win32
//! to preserve the MSVC DLL cross-build without a C runtime dependency.
//! Wire-compatible with sdk_peer_protocol.h; all work is owner-thread,
//! nonblocking and bounded. A received hint never executes a command.
const builtin = @import("builtin");
const std = @import("std");
const wire = @import("sdk_peer_wire.zig");
const Handle = *anyopaque;
const invalid_handle: Handle = @ptrFromInt(std.math.maxInt(usize));
extern "kernel32" fn CreateNamedPipeW([*:0]const u16, u32, u32, u32, u32, u32, u32, ?*anyopaque) callconv(.winapi) ?Handle;
extern "kernel32" fn ConnectNamedPipe(Handle, ?*anyopaque) callconv(.winapi) i32;
extern "kernel32" fn DisconnectNamedPipe(Handle) callconv(.winapi) i32;
extern "kernel32" fn CloseHandle(Handle) callconv(.winapi) i32;
extern "kernel32" fn GetNamedPipeClientProcessId(Handle, *u32) callconv(.winapi) i32;
extern "kernel32" fn GetCurrentProcessId() callconv(.winapi) u32;
extern "kernel32" fn GetLastError() callconv(.winapi) u32;
extern "kernel32" fn GetTickCount64() callconv(.winapi) u64;
extern "kernel32" fn ReadFile(Handle, [*]u8, u32, *u32, ?*anyopaque) callconv(.winapi) i32;
extern "kernel32" fn WriteFile(Handle, [*]const u8, u32, *u32, ?*anyopaque) callconv(.winapi) i32;
extern "kernel32" fn PeekNamedPipe(Handle, ?*anyopaque, u32, ?*u32, ?*u32, ?*u32) callconv(.winapi) i32;

const prefix = std.unicode.wtf8ToWtf16LeStringLiteral("\\\\.\\pipe\\PulseExtras.SdkPeer.");
const Frame = [wire.bytes]u8;
const Version = enum(u32) { scalar = wire.version, query = wire.query_version };
const hello: u32 = wire.hello;
const negotiated: u32 = wire.negotiated;
const value_message: u32 = wire.value;
const result_message: u32 = wire.result;
const query_message: u32 = wire.query;
const answer_message: u32 = wire.answer;
const pipe_access_duplex_first: u32 = 0x00080003;
const pipe_message_nowait_local: u32 = 0x0000000f;

fn encode(version: Version, kind: u32, value: u32) Frame {
    var frame: Frame = undefined;
    @memcpy(frame[0..4], "PSP1");
    const v: u32 = if (version == .scalar) wire.version else wire.query_version;
    const capability: u32 = if (version == .scalar) wire.cap_scalar else wire.cap_query;
    std.mem.writeInt(u32, frame[4..8], v, .little);
    std.mem.writeInt(u32, frame[8..12], kind, .little);
    std.mem.writeInt(u32, frame[12..16], capability, .little);
    std.mem.writeInt(u32, frame[16..20], value, .little);
    return frame;
}

fn decode(frame: *const Frame, version: Version, kind: u32) ?u32 {
    const v: u32 = if (version == .scalar) wire.version else wire.query_version;
    const capability: u32 = if (version == .scalar) wire.cap_scalar else wire.cap_query;
    if (!std.mem.eql(u8, frame[0..4], "PSP1") or std.mem.readInt(u32, frame[4..8], .little) != v or std.mem.readInt(u32, frame[8..12], .little) != kind or std.mem.readInt(u32, frame[12..16], .little) != capability) return null;
    const value = std.mem.readInt(u32, frame[16..20], .little);
    if ((kind == hello or kind == negotiated) and value != 0) return null;
    if (version == .scalar) {
        if (kind < hello or kind > result_message) return null;
        if (kind == result_message and value != wire.accepted and value != wire.full) return null;
    } else {
        if (kind != hello and kind != negotiated and kind != query_message and kind != answer_message) return null;
        if (kind == query_message and value >= wire.query_count) return null;
    }
    return value;
}

fn validChannel(name: []const u8) bool {
    if (name.len == 0 or name.len > wire.channel_max or name[0] < 'a' or name[0] > 'z') return false;
    for (name[1..]) |ch| {
        if (!((ch >= 'a' and ch <= 'z') or std.ascii.isDigit(ch) or ch == '_')) return false;
    }
    return true;
}

pub const Snapshot = struct {
    mask: u32 = 0,
    values: [wire.query_count]u32 = @splat(0),
};

pub const Endpoint = struct {
    native: ?Handle = null,
    pending_open: bool = false,
    phase: enum { idle, handshake, request, replied } = .idle,
    version: Version = .scalar,
    deadline: u64 = 0,

    pub fn enabled(self: *const Endpoint) bool {
        return self.native != null;
    }

    pub fn open(self: *Endpoint, name: []const u8) bool {
        if (self.enabled()) return true;
        if (!validChannel(name)) return false;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        var path: [96:0]u16 = @splat(0);
        @memcpy(path[0..prefix.len], prefix);
        for (name, 0..) |ch, i| path[prefix.len + i] = ch;
        const pipe = CreateNamedPipeW(&path, pipe_access_duplex_first, pipe_message_nowait_local, 1, 256, 256, 0, null) orelse return false;
        if (pipe == invalid_handle) return false;
        self.* = .{ .native = pipe };
        return true;
    }

    fn reset(self: *Endpoint, pipe: Handle) void {
        _ = DisconnectNamedPipe(pipe);
        self.phase = .idle;
        self.version = .scalar;
        self.deadline = 0;
    }

    pub fn close(self: *Endpoint) void {
        if (comptime builtin.os.tag == .windows and !builtin.is_test) {
            if (self.native) |pipe| {
                self.reset(pipe);
                _ = CloseHandle(pipe);
            }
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

    fn answer(self: *Endpoint, frame: *const Frame, snapshot: Snapshot) ?Frame {
        switch (self.phase) {
            .handshake => {
                if (decode(frame, .scalar, hello) != null) {
                    self.version = .scalar;
                } else if (snapshot.mask != 0 and decode(frame, .query, hello) != null) {
                    self.version = .query;
                } else return null;
                self.phase = .request;
                return encode(self.version, negotiated, 0);
            },
            .request => {
                if (self.version == .query) {
                    const key = decode(frame, .query, query_message) orelse return null;
                    if (snapshot.mask & (@as(u32, 1) << @as(u5, @intCast(key))) == 0) return null;
                    self.phase = .replied;
                    return encode(.query, answer_message, snapshot.values[key]);
                }
                const value = decode(frame, .scalar, value_message) orelse return null;
                self.admitHint(value);
                self.phase = .replied;
                return encode(.scalar, result_message, wire.accepted);
            },
            else => return null,
        }
    }

    pub fn tick(self: *Endpoint, snapshot: Snapshot) bool {
        const pipe = self.native orelse return false;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        if (snapshot.mask & ~@as(u32, 255) != 0) {
            self.close();
            return false;
        }
        const now = GetTickCount64();
        if (self.phase != .idle and now >= self.deadline) {
            self.reset(pipe);
            return true;
        }
        if (self.phase == .idle) {
            if (ConnectNamedPipe(pipe, null) == 0) {
                const err = GetLastError();
                if (err == 536) return true; // ERROR_PIPE_LISTENING
                if (err != 535) {
                    self.reset(pipe);
                    return true;
                }
            }
            var pid: u32 = 0;
            if (GetNamedPipeClientProcessId(pipe, &pid) == 0 or pid != GetCurrentProcessId()) {
                self.reset(pipe);
                return true;
            }
            self.phase = .handshake;
            self.deadline = now +| 1500;
            return true;
        }
        if (self.phase == .replied) {
            if (PeekNamedPipe(pipe, null, 0, null, null, null) == 0) self.reset(pipe);
            return true;
        }
        var frame: Frame = undefined;
        var got: u32 = 0;
        if (ReadFile(pipe, &frame, frame.len, &got, null) == 0) {
            if (GetLastError() != 232) self.reset(pipe); // ERROR_NO_DATA
            return true;
        }
        if (got != frame.len) {
            self.reset(pipe);
            return true;
        }
        const response = self.answer(&frame, snapshot) orelse {
            self.reset(pipe);
            return true;
        };
        var written: u32 = 0;
        if (WriteFile(pipe, &response, response.len, &written, null) == 0 or written != response.len) self.reset(pipe);
        return true;
    }
};

test "wire compatibility and separate version admission" {
    const snapshot: Snapshot = .{ .mask = 3, .values = .{ 0, 42, 0, 0, 0, 0, 0, 0 } };
    var endpoint: Endpoint = .{ .phase = .handshake };
    const greeting = encode(.query, hello, 0);
    try std.testing.expectEqualSlices(u8, &.{ 80, 83, 80, 49, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0 }, &greeting);
    const response = endpoint.answer(&greeting, snapshot).?;
    try std.testing.expectEqual(@as(?u32, 0), decode(&response, .query, negotiated));
    try std.testing.expect(endpoint.answer(&encode(.scalar, value_message, 1), snapshot) == null);
    try std.testing.expect(endpoint.answer(&encode(.query, query_message, 7), snapshot) == null);
    const answer = endpoint.answer(&encode(.query, query_message, 1), snapshot).?;
    try std.testing.expectEqual(@as(?u32, 42), decode(&answer, .query, answer_message));
    try std.testing.expect(!endpoint.pending_open);
    endpoint.phase = .handshake;
    _ = endpoint.answer(&encode(.scalar, hello, 0), snapshot).?;
    _ = endpoint.answer(&encode(.scalar, value_message, 1), snapshot).?;
    try std.testing.expect(endpoint.pending_open);
    try std.testing.expect(!endpoint.takeOpen());
    endpoint.close();
    try std.testing.expect(!endpoint.enabled() and !endpoint.pending_open);
}

test "channel validation and unknown hints" {
    try std.testing.expect(validChannel("share"));
    try std.testing.expect(!validChannel("../share"));
    try std.testing.expect(!validChannel("Share"));
    var endpoint: Endpoint = .{};
    endpoint.admitHint(0);
    endpoint.admitHint(4294967295);
    try std.testing.expect(!endpoint.pending_open);
}
