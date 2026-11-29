//! Owner-thread, digest-bound volatile storage and tray-event subscriptions.
//! No OS handles, allocation, raw paths or callbacks cross the worker boundary.
const std = @import("std");
const plan = @import("runtime_plan.zig");
const rpc = @import("runtime_rpc.zig");

pub const max_actions = 24;
pub const storage_slots = 16;
pub const event_capacity = 8;
const Digest = [32]u8;
const Values = [3]u32;
const Event = struct { revision: u64, count: u32 };

const State = struct {
    values: [storage_slots]u32 = @splat(0),
    present: u16 = 0,
    handle: u32 = 0,
    events: [event_capacity]Event = @splat(.{ .revision = 0, .count = 0 }),
    head: usize = 0,
    len: usize = 0,
    dropped: u32 = 0,

    fn push(self: *State, event: Event) void {
        if (self.handle == 0) return;
        if (self.len == event_capacity) {
            self.head = (self.head + 1) % event_capacity;
            self.len -= 1;
            self.dropped +|= 1;
        }
        self.events[(self.head + self.len) % event_capacity] = event;
        self.len += 1;
    }

    fn pop(self: *State) ?Values {
        if (self.len == 0) return null;
        const event = self.events[self.head];
        self.head = (self.head + 1) % event_capacity;
        self.len -= 1;
        return .{ @truncate(event.revision), @truncate(event.revision >> 32), event.count };
    }

    fn unsubscribe(self: *State) void {
        self.handle = 0;
        self.head = 0;
        self.len = 0;
        self.dropped = 0;
    }
};

const Entry = struct {
    digest: ?Digest = null,
    state: State = .{},
};

pub const Draft = struct {
    digest: Digest,
    epoch: u64,
    generation: u64,
    index: usize,
    mask: u32,
    state: State,
};

pub const Bank = struct {
    entries: [max_actions]Entry = @splat(.{}),
    generation: u64 = 0,
    next_handle: u32 = 0,

    // Never reset next_handle. Even a cancelled draft consumes a handle.
    pub fn clear(self: *Bank) void {
        for (&self.entries) |*entry| entry.* = .{};
        self.generation +|= 1;
    }

    pub fn revoke(self: *Bank, digest: Digest) void {
        for (&self.entries) |*entry| {
            if (entry.digest) |d| {
                if (std.mem.eql(u8, &d, &digest)) entry.* = .{};
            }
        }
        self.generation +|= 1;
    }

    pub fn begin(self: *const Bank, digest: Digest, epoch: u64, mask: u32) ?Draft {
        if (self.generation == std.math.maxInt(u64) or mask & plan.session_caps == 0) return null;
        var free: ?usize = null;
        for (&self.entries, 0..) |*entry, i| {
            if (entry.digest) |d| {
                if (std.mem.eql(u8, &d, &digest)) return .{ .digest = digest, .epoch = epoch, .generation = self.generation, .index = i, .mask = mask, .state = entry.state };
            } else if (free == null) free = i;
        }
        return .{ .digest = digest, .epoch = epoch, .generation = self.generation, .index = free orelse return null, .mask = mask, .state = .{} };
    }

    pub fn canCommit(self: *const Bank, draft: *const Draft, epoch: u64) bool {
        return self.current(draft, epoch);
    }

    pub fn commit(self: *Bank, draft: *const Draft, epoch: u64) bool {
        if (!self.current(draft, epoch)) return false;
        self.entries[draft.index] = .{ .digest = draft.digest, .state = draft.state };
        self.generation +|= 1;
        return true;
    }

    fn current(self: *const Bank, draft: *const Draft, epoch: u64) bool {
        if (draft.epoch != epoch or draft.generation != self.generation or self.generation == std.math.maxInt(u64) or draft.index >= self.entries.len) return false;
        if (self.entries[draft.index].digest) |digest| return std.mem.eql(u8, &digest, &draft.digest);
        return true;
    }

    pub fn publish(self: *Bank, revision: u64, count: u32) void {
        for (&self.entries) |*entry| {
            if (entry.digest != null) entry.state.push(.{ .revision = revision, .count = count });
        }
        self.generation +|= 1;
    }

    // Only called after owner epoch, definition grant, cancellation and snapshot
    // checks. State changes remain in the draft until independent plan admission.
    pub fn call(self: *Bank, draft: *Draft, epoch: u64, request: rpc.Request) ?Values {
        if (!self.current(draft, epoch)) return null;
        const method = request.method;
        const state = &draft.state;
        if (std.mem.startsWith(u8, method, "storage.")) {
            if (draft.mask & plan.storage_session == 0) return null;
            if (std.mem.eql(u8, method, "storage.get") or std.mem.eql(u8, method, "storage.clear")) {
                const slot = request.arg orelse return null;
                if (slot >= storage_slots) return null;
                const bit = @as(u16, 1) << @as(u4, @intCast(slot));
                if (std.mem.eql(u8, method, "storage.clear")) {
                    state.present &= ~bit;
                    state.values[slot] = 0;
                    return .{ 1, 0, 0 };
                }
                return .{ @intFromBool(state.present & bit != 0), state.values[slot], 0 };
            }
            const prefix = "storage.set.";
            if (!std.mem.startsWith(u8, method, prefix)) return null;
            const digits = method[prefix.len..];
            if (digits.len == 0 or digits.len > 2 or (digits.len > 1 and digits[0] == '0')) return null;
            for (digits) |ch| {
                if (ch < '0' or ch > '9') return null;
            }
            const slot = std.fmt.parseInt(u8, digits, 10) catch return null;
            if (slot >= storage_slots) return null;
            state.values[slot] = request.arg orelse return null;
            state.present |= @as(u16, 1) << @as(u4, @intCast(slot));
            return .{ 1, 0, 0 };
        }
        if (draft.mask & plan.events_tray == 0) return null;
        if (std.mem.eql(u8, method, "events.subscribe")) {
            if (request.arg != null) return null;
            if (state.handle == 0) {
                if (self.next_handle == std.math.maxInt(u32)) return null;
                self.next_handle += 1;
                state.handle = self.next_handle;
            }
            return .{ state.handle, 0, 0 };
        }
        if (std.mem.eql(u8, method, "events.handle")) {
            if (request.arg != null) return null;
            return .{ state.handle, 0, 0 };
        }
        if (state.handle == 0 or (request.arg orelse return null) != state.handle) return null;
        if (std.mem.eql(u8, method, "events.pending")) return .{ @intCast(state.len), state.dropped, 0 };
        if (std.mem.eql(u8, method, "events.poll")) return state.pop();
        if (std.mem.eql(u8, method, "events.unsubscribe")) {
            state.unsubscribe();
            return .{ 1, 0, 0 };
        }
        return null;
    }
};

fn req(method: []const u8, arg: ?u32) rpc.Request {
    return .{ .seq = 1, .method = method, .arg = arg };
}

test "storage draft is digest scoped, bounded, transactional and revocable" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 9, plan.storage_session).?;
    try std.testing.expectEqual(@as(Values, .{ 1, 0, 0 }), bank.call(&a, 9, req("storage.set.15", 0xffffffff)).?);
    try std.testing.expect(bank.call(&a, 9, req("storage.set.16", 2)) == null);
    try std.testing.expect(bank.call(&a, 9, req("storage.set.01", 2)) == null);
    try std.testing.expect(bank.call(&a, 9, req("events.subscribe", null)) == null);
    var cancelled = bank.begin(@splat(1), 9, plan.storage_session).?;
    try std.testing.expectEqual(@as(Values, .{ 0, 0, 0 }), bank.call(&cancelled, 9, req("storage.get", 15)).?);
    try std.testing.expect(bank.commit(&a, 9));
    var b = bank.begin(@splat(2), 9, plan.storage_session).?;
    try std.testing.expectEqual(@as(Values, .{ 0, 0, 0 }), bank.call(&b, 9, req("storage.get", 15)).?);
    a = bank.begin(@splat(1), 9, plan.storage_session).?;
    try std.testing.expectEqual(@as(Values, .{ 1, 0xffffffff, 0 }), bank.call(&a, 9, req("storage.get", 15)).?);
    bank.revoke(@splat(1));
    try std.testing.expect(!bank.commit(&a, 9));
    try std.testing.expect(bank.call(&a, 9, req("storage.get", 15)) == null);
    a = bank.begin(@splat(1), 9, plan.storage_session).?;
    try std.testing.expectEqual(@as(Values, .{ 0, 0, 0 }), bank.call(&a, 9, req("storage.get", 15)).?);
}

test "event queue has unique owner handles, bounded overflow, cancellation and epoch retirement" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 1, plan.events_tray).?;
    const handle = bank.call(&a, 1, req("events.subscribe", null)).?[0];
    try std.testing.expect(bank.commit(&a, 1));
    var b = bank.begin(@splat(2), 1, plan.events_tray).?;
    const other = bank.call(&b, 1, req("events.subscribe", null)).?[0];
    try std.testing.expect(handle != other);
    try std.testing.expect(bank.call(&b, 1, req("events.poll", handle)) == null);
    for (0..12) |i| bank.publish(@as(u64, 0x100000000) + @as(u64, @intCast(i)), @intCast(i));
    a = bank.begin(@splat(1), 1, plan.events_tray).?;
    try std.testing.expectEqual(@as(Values, .{ 8, 4, 0 }), bank.call(&a, 1, req("events.pending", handle)).?);
    try std.testing.expectEqual(@as(Values, .{ 4, 1, 4 }), bank.call(&a, 1, req("events.poll", handle)).?);
    // Dropping a draft must not acknowledge the queued event.
    a = bank.begin(@splat(1), 1, plan.events_tray).?;
    try std.testing.expectEqual(@as(Values, .{ 4, 1, 4 }), bank.call(&a, 1, req("events.poll", handle)).?);
    try std.testing.expect(bank.call(&a, 2, req("events.poll", handle)) == null);
    try std.testing.expect(bank.commit(&a, 1));
    bank.clear();
    try std.testing.expect(!bank.commit(&a, 1));
    a = bank.begin(@splat(1), 2, plan.events_tray).?;
    try std.testing.expect(bank.call(&a, 2, req("events.poll", handle)) == null);
    const fresh = bank.call(&a, 2, req("events.subscribe", null)).?[0];
    try std.testing.expect(fresh > other);
    _ = bank.call(&a, 2, req("events.unsubscribe", fresh)).?;
    try std.testing.expect(bank.call(&a, 2, req("events.pending", fresh)) == null);
}
