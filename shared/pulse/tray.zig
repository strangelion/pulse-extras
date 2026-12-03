//! Optional public Pulse tray V1 adapter. Owner UI thread only.
//! Snapshot entries and strings are borrowed until callback return.
//! Products own their copied selections and filesystem authorization.
const std = @import("std");
const abi = @import("pulse_abi");
const raw = @import("pulse_raw");
const host_mod = @import("pulse_host");

pub const Table = raw.PulseTrayV1;
pub const max_entries: u32 = 4096;

comptime {
    if (@import("builtin").cpu.arch == .x86_64) {
        std.debug.assert(@sizeOf(Table) == 72);
        std.debug.assert(@sizeOf(raw.PulseTraySnapshot) == 32);
        std.debug.assert(@sizeOf(raw.PulseTrayEntry) == 64);
    }
}

pub fn query(host: host_mod.Host) host_mod.Error!?Table {
    const table = (try host.queryOptional(Table, raw.PULSE_TRAY_INTERFACE_NAME, raw.PULSE_TRAY_VERSION_1)) orelse return null;
    if (table.snapshot == null or table.subscribe == null or table.unsubscribe == null) return null;
    return table;
}

pub fn entries(snapshot: [*c]const raw.PulseTraySnapshot) error{InvalidSnapshot}![]const raw.PulseTrayEntry {
    if (snapshot == null) return error.InvalidSnapshot;
    const snap = snapshot.*;
    if (snap.size < @sizeOf(raw.PulseTraySnapshot) or snap.entry_count > max_entries) return error.InvalidSnapshot;
    if (snap.entry_count == 0) return &.{};
    if (snap.entries == null) return error.InvalidSnapshot;
    const ptr: [*]const raw.PulseTrayEntry = @ptrCast(snap.entries);
    return ptr[0..snap.entry_count];
}

pub fn usablePath(entry: *const raw.PulseTrayEntry) error{InvalidSnapshot}!?[]const u8 {
    if ((entry.flags & (raw.PULSE_TRAY_ITEM_MISSING | raw.PULSE_TRAY_ITEM_IN_FLIGHT)) != 0) return null;
    const path = abi.slice(entry.path) orelse return error.InvalidSnapshot;
    if (path.len == 0 or path.len > 32768 or !std.unicode.utf8ValidateSlice(path)) return error.InvalidSnapshot;
    return path;
}

pub fn countUsable(snapshot: [*c]const raw.PulseTraySnapshot) error{InvalidSnapshot}!u32 {
    var count: u32 = 0;
    for (try entries(snapshot)) |*entry| {
        if (try usablePath(entry) != null) count += 1;
    }
    return count;
}

pub fn subscribe(table: Table, callback: raw.PulseTraySnapshotFn, user: ?*anyopaque) host_mod.Error!raw.PulseTraySubscription {
    const f = table.subscribe orelse return error.Unavailable;
    var id: raw.PulseTraySubscription = 0;
    try host_mod.mapStatus(f(table.context, callback, user, &id));
    if (id == 0) return error.State;
    return id;
}

pub fn unsubscribe(table: Table, id: *raw.PulseTraySubscription) host_mod.Error!void {
    if (id.* == 0) return;
    const f = table.unsubscribe orelse return error.Unavailable;
    host_mod.mapStatus(f(table.context, id.*)) catch |err| switch (err) {
        error.State => {},
        else => return err,
    };
    id.* = 0;
}

// Copy intent only. Caller must supply explicitly approved, durable,
// verified local paths. Host collection does not transfer file ownership.
pub fn collectCopy(table: Table, paths: []const abi.StringView) host_mod.Error!void {
    if (paths.len == 0 or paths.len > 256) return error.Argument;
    for (paths) |item| {
        const path = abi.slice(item) orelse return error.Argument;
        if (path.len == 0 or path.len > 32768 or !std.unicode.utf8ValidateSlice(path)) return error.Argument;
        for (path) |ch| {
            if (ch < 32 or ch == 127) return error.Argument;
        }
    }
    const f = table.collect orelse return error.Unavailable;
    try host_mod.mapStatus(f(table.context, paths.ptr, @intCast(paths.len), 0));
}

pub fn removeItem(table: Table, item_id: u64) host_mod.Error!void {
    if (item_id == 0) return error.Argument;
    const f = table.remove_item orelse return error.Unavailable;
    try host_mod.mapStatus(f(table.context, item_id));
}

pub fn clearAll(table: Table) host_mod.Error!void {
    const f = table.clear orelse return error.Unavailable;
    try host_mod.mapStatus(f(table.context));
}

test "tray rejects malformed and over-budget snapshots" {
    try std.testing.expectError(error.InvalidSnapshot, entries(null));
    var snap: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 1 };
    try std.testing.expectError(error.InvalidSnapshot, entries(&snap));
    snap.entry_count = max_entries + 1;
    try std.testing.expectError(error.InvalidSnapshot, entries(&snap));
    snap.entry_count = 0;
    try std.testing.expectEqual(@as(u32, 0), try countUsable(&snap));
}

test "tray usable entries exclude missing and in-flight" {
    const items = [_]raw.PulseTrayEntry{
        .{ .path = abi.view("C:\\a") },
        .{ .path = abi.view("C:\\b"), .flags = raw.PULSE_TRAY_ITEM_MISSING },
        .{ .path = abi.view("C:\\c"), .flags = raw.PULSE_TRAY_ITEM_IN_FLIGHT },
    };
    const snap: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = items.len, .entries = &items };
    try std.testing.expectEqual(@as(u32, 1), try countUsable(&snap));
}

test "tray removeItem validates zero ID and optional method availability" {
    const empty: Table = .{};
    try std.testing.expectError(error.Argument, removeItem(empty, 0));
    try std.testing.expectError(error.Unavailable, removeItem(empty, 42));
}
