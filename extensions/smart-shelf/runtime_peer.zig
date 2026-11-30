//! Explicit same-process peer channels. Native transport verifies the host PID,
//! negotiates protocol/capabilities, and queues only scalar messages. No Lua
//! callback, native pointer, path, or arbitrary command crosses the boundary.
const std = @import("std");
const builtin = @import("builtin");
const rpc = @import("runtime_rpc.zig");
pub const Digest = [32]u8;
pub const listen_prefix = "peer.listen.";
pub const connect_prefix = "peer.connect.";
pub const channel_max = 32;
const max_listeners = 4;
const max_queue = 8;
const max_send_attempts = 4;
pub const Cancel = *const fn (?*anyopaque) callconv(.c) c_int;
pub const Gate = *const fn (*anyopaque, Digest) bool;
extern fn shelf_runtime_peer_open([*]const u8, usize) ?*anyopaque;
extern fn shelf_runtime_peer_close(*anyopaque) void;
extern fn shelf_runtime_peer_tick(*anyopaque) void;
extern fn shelf_runtime_peer_pending(*anyopaque) c_uint;
extern fn shelf_runtime_peer_peek(*anyopaque, c_uint, *u32) c_int;
extern fn shelf_runtime_peer_consume(*anyopaque, c_uint) c_int;
extern fn shelf_runtime_peer_send([*]const u8, usize, u32, Cancel, ?*anyopaque) u32;
extern fn shelf_runtime_peer_query([*]const u8, usize, u32, *u32, Cancel, ?*anyopaque) c_int;

pub fn validChannel(name: []const u8) bool {
    if (name.len == 0 or name.len > channel_max or name[0] < 'a' or name[0] > 'z') return false;
    for (name[1..]) |ch| {
        if (!((ch >= 'a' and ch <= 'z') or std.ascii.isDigit(ch) or ch == '_')) return false;
    }
    return true;
}

pub fn permissionChannel(token: []const u8, prefix: []const u8) ?[]const u8 {
    if (!std.mem.startsWith(u8, token, prefix)) return null;
    const name = token[prefix.len..];
    return if (validChannel(name)) name else null;
}

const Channel = struct {
    bytes: [channel_max]u8 = @splat(0),
    len: usize = 0,

    fn init(name: []const u8) ?Channel {
        if (!validChannel(name)) return null;
        var ch: Channel = .{};
        @memcpy(ch.bytes[0..name.len], name);
        ch.len = name.len;
        return ch;
    }
};

pub const Client = struct {
    channel: Channel = .{},
    attempts: u8 = 0,

    pub fn prepare(self: *Client, channel: []const u8) bool {
        self.* = .{ .channel = Channel.init(channel) orelse return false };
        return true;
    }
    pub fn admits(self: *const Client, request: rpc.Request) bool {
        const arg = request.arg orelse return false;
        const is_query = std.mem.eql(u8, request.method, "peer.query");
        return self.channel.len != 0 and self.attempts < max_send_attempts and (std.mem.eql(u8, request.method, "peer.send") or (is_query and arg < 8));
    }
    pub fn query(self: *Client, key: u32, cancel: Cancel, user: ?*anyopaque) ?[3]u32 {
        if (self.channel.len == 0 or self.attempts >= max_send_attempts or key >= 8 or cancel(user) != 0) return null;
        self.attempts += 1;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
        var answer: u32 = 0;
        if (shelf_runtime_peer_query(&self.channel.bytes, self.channel.len, key, &answer, cancel, user) != 1 or cancel(user) != 0) return null;
        return .{ 1, answer, 0 };
    }
    pub fn send(self: *Client, value: u32, cancel: Cancel, user: ?*anyopaque) ?[3]u32 {
        if (self.channel.len == 0 or self.attempts >= max_send_attempts or cancel(user) != 0) return null;
        self.attempts += 1;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
        const result = shelf_runtime_peer_send(&self.channel.bytes, self.channel.len, value, cancel, user);
        if (cancel(user) != 0 or (result != 1 and result != 2)) return null;
        return .{ result, 0, 0 };
    }
};

const Entry = struct {
    digest: Digest = @splat(0),
    native: ?*anyopaque = null,
    handle: u32 = 0,
    channel: Channel = .{},
};
pub const Draft = struct {
    digest: Digest,
    epoch: u64,
    generation: u64,
    channel: Channel,
    original: u32,
    desired: u32,
    consumed: u32 = 0,
};

pub const Bank = struct {
    entries: [max_listeners]Entry = @splat(.{}),
    generation: u64 = 0,
    next_handle: u32 = 0,

    fn find(self: *const Bank, digest: Digest) ?*const Entry {
        for (&self.entries) |*entry| {
            if (entry.handle != 0 and std.mem.eql(u8, &entry.digest, &digest)) return entry;
        }
        return null;
    }
    pub fn begin(self: *const Bank, digest: Digest, epoch: u64, channel: []const u8) ?Draft {
        if (self.generation == std.math.maxInt(u64)) return null;
        const name = Channel.init(channel) orelse return null;
        const existing = self.find(digest);
        if (existing) |e| {
            if (!std.meta.eql(name, e.channel)) return null;
        }
        const h = if (existing) |e| e.handle else 0;
        return .{ .digest = digest, .epoch = epoch, .generation = self.generation, .channel = name, .original = h, .desired = h };
    }
    pub fn canCommit(self: *const Bank, draft: *const Draft, epoch: u64) bool {
        if (self.generation == std.math.maxInt(u64) or draft.epoch != epoch or self.generation != draft.generation) return false;
        const current = if (self.find(draft.digest)) |e| e.handle else 0;
        return current == draft.original;
    }
    pub fn call(self: *Bank, draft: *Draft, epoch: u64, request: rpc.Request) ?[3]u32 {
        if (!self.canCommit(draft, epoch)) return null;
        if (std.mem.eql(u8, request.method, "peer.listen")) {
            if (request.arg != null) return null;
            if (draft.desired == 0) {
                if (draft.original != 0 or self.next_handle == std.math.maxInt(u32)) return null;
                self.next_handle += 1;
                draft.desired = self.next_handle;
            }
            return .{ draft.desired, 0, 0 };
        }
        if (std.mem.eql(u8, request.method, "peer.listener")) {
            if (request.arg != null) return null;
            return .{ draft.desired, 0, 0 };
        }
        if (draft.desired == 0 or request.arg != draft.desired) return null;
        if (std.mem.eql(u8, request.method, "peer.close")) {
            draft.desired = 0;
            return .{ 1, 0, 0 };
        }
        const pending = std.mem.eql(u8, request.method, "peer.pending");
        if (!pending and !std.mem.eql(u8, request.method, "peer.poll")) return null;
        const entry = self.find(draft.digest) orelse return if (pending) .{ 0, 0, 0 } else null;
        const native = entry.native orelse return null;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return null;
        const count = shelf_runtime_peer_pending(native);
        if (count > max_queue or draft.consumed > count) return null;
        if (pending) return .{ count - draft.consumed, 0, 0 };
        var value: u32 = 0;
        if (draft.consumed >= count or shelf_runtime_peer_peek(native, draft.consumed, &value) != 1) return null;
        draft.consumed += 1;
        return .{ 1, value, count - draft.consumed };
    }
    pub fn commit(self: *Bank, draft: *const Draft, epoch: u64) bool {
        if (!self.canCommit(draft, epoch)) return false;
        if (draft.original != 0) {
            for (&self.entries) |*entry| {
                if (entry.handle != draft.original or !std.mem.eql(u8, &entry.digest, &draft.digest)) continue;
                if (draft.desired == 0) {
                    closeEntry(entry);
                    return true;
                }
                if (draft.consumed == 0) return true;
                if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
                return shelf_runtime_peer_consume(entry.native orelse return false, draft.consumed) == 1;
            }
            return false;
        }
        if (draft.desired == 0) return true;
        if (comptime builtin.os.tag != .windows or builtin.is_test) return false;
        for (&self.entries) |*entry| {
            if (entry.handle != 0) continue;
            const native = shelf_runtime_peer_open(&draft.channel.bytes, draft.channel.len) orelse return false;
            entry.* = .{ .digest = draft.digest, .native = native, .handle = draft.desired, .channel = draft.channel };
            return true;
        }
        return false;
    }
    fn closeEntry(entry: *Entry) void {
        if (comptime builtin.os.tag == .windows and !builtin.is_test) {
            if (entry.native) |native| shelf_runtime_peer_close(native);
        }
        entry.* = .{};
    }
    pub fn retire(self: *Bank, digest: ?Digest) void {
        self.generation +|= 1;
        for (&self.entries) |*entry| {
            if (digest == null or std.mem.eql(u8, &entry.digest, &digest.?)) closeEntry(entry);
        }
    }
    pub fn hasListeners(self: *const Bank) bool {
        for (&self.entries) |*entry| {
            if (entry.handle != 0) return true;
        }
        return false;
    }
    pub fn tick(self: *Bank, owner: *anyopaque, gate: Gate) void {
        for (&self.entries) |*entry| {
            if (entry.handle == 0) continue;
            if (!gate(owner, entry.digest)) {
                self.generation +|= 1;
                closeEntry(entry);
                continue;
            }
            if (comptime builtin.os.tag == .windows and !builtin.is_test) {
                if (entry.native) |native| shelf_runtime_peer_tick(native);
            }
        }
    }
};

test "peer permission names are bounded and listener drafts cannot use foreign handles" {
    try std.testing.expect(validChannel("share_1"));
    try std.testing.expect(!validChannel("../share"));
    try std.testing.expect(!validChannel("SHARE"));
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 7, "share").?;
    const h = bank.call(&a, 7, .{ .seq = 1, .method = "peer.listen" }).?[0];
    try std.testing.expect(h != 0 and !bank.hasListeners());
    var b = bank.begin(@splat(2), 7, "vcs").?;
    try std.testing.expect(bank.call(&b, 7, .{ .seq = 1, .method = "peer.close", .arg = h }) == null);
    try std.testing.expect(bank.call(&b, 7, .{ .seq = 2, .method = "peer.poll", .arg = h }) == null);
    bank.retire(null);
    try std.testing.expect(!bank.canCommit(&a, 7));
}
