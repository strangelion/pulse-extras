//! Bounded owner-thread action adapters. No pointers or callbacks exposed to scripts.
const std = @import("std");
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");
const action_sdk = @import("action_sdk.zig");

const max_path = 4096;
pub const Path = struct {
    buffer: [max_path]u8 = undefined,
    len: usize = 0,

    pub fn value(self: *const Path) []const u8 {
        return self.buffer[0..self.len];
    }

    fn store(self: *Path, view: abi.StringView) void {
        self.len = 0;
        const value_bytes = abi.slice(view) orelse return;
        if (value_bytes.len == 0 or value_bytes.len > self.buffer.len or !std.unicode.utf8ValidateSlice(value_bytes)) return;
        for (value_bytes) |ch| {
            if (ch < 32 or ch == 127) return;
        }
        // Root directories are valid for copy; collection rejects them separately.
        if (!(value_bytes.len == 3 and std.ascii.isAlphabetic(value_bytes[0]) and value_bytes[1] == ':' and value_bytes[2] == '\\') and !action_sdk.validateDrop(&.{view})) return;
        @memcpy(self.buffer[0..value_bytes.len], value_bytes);
        self.len = value_bytes.len;
    }

    fn directory(user: ?*anyopaque, snapshot: [*c]const raw.PulseContextSnapshot) callconv(.c) void {
        const self: *Path = @ptrCast(@alignCast(user orelse return));
        self.len = 0;
        if (snapshot == null or snapshot[0].size < @sizeOf(raw.PulseContextSnapshot) or snapshot[0].loading != 0) return;
        self.store(snapshot[0].directory);
    }

    fn selection(user: ?*anyopaque, snapshot: [*c]const raw.PulseContextSelectionSnapshot) callconv(.c) void {
        const self: *Path = @ptrCast(@alignCast(user orelse return));
        self.len = 0;
        if (snapshot == null or snapshot[0].size < @sizeOf(raw.PulseContextSelectionSnapshot) or snapshot[0].entry_count != 1 or snapshot[0].entries == null) return;
        const item = &snapshot[0].entries[0];
        if (item.size < @sizeOf(raw.PulseContextSelectionEntry)) return;
        self.store(item.path);
    }
};

pub fn readContext(host: host_mod.Host, selection: bool, out: *Path) host_mod.Error!void {
    out.len = 0;
    const table = try host.sdk(.context_v1);
    const status = if (selection) blk: {
        const get = table.get_selection orelse return error.Unavailable;
        break :blk get(table.context, &Path.selection, out);
    } else blk: {
        const get = table.get orelse return error.Unavailable;
        break :blk get(table.context, &Path.directory, out);
    };
    try host_mod.mapStatus(status);
    if (out.len == 0) return error.State;
}

const ContextSummary = struct {
    values: ?[3]u32 = null,

    fn capture(user: ?*anyopaque, snapshot: [*c]const raw.PulseContextSnapshot) callconv(.c) void {
        const self: *ContextSummary = @ptrCast(@alignCast(user orelse return));
        self.values = null;
        if (snapshot == null or snapshot[0].size < @sizeOf(raw.PulseContextSnapshot) or snapshot[0].selection_count > 1000000) return;
        self.values = .{ @intCast(snapshot[0].selection_count), @intFromBool(snapshot[0].loading != 0), @intFromBool((abi.slice(snapshot[0].directory) orelse @as([]const u8, "")).len != 0) };
    }
};

pub fn contextSummary(host: host_mod.Host) host_mod.Error![3]u32 {
    const table = try host.sdk(.context_v1);
    const get = table.get orelse return error.Unavailable;
    var summary: ContextSummary = .{};
    try host_mod.mapStatus(get(table.context, &ContextSummary.capture, &summary));
    return summary.values orelse error.State;
}

pub fn appearanceSummary(host: host_mod.Host) host_mod.Error![3]u32 {
    const table = try host.sdk(.workbench_v2);
    const query = table.query_appearance orelse return error.Unavailable;
    var appearance = std.mem.zeroes(raw.PulseHostAppearance);
    appearance.size = @sizeOf(raw.PulseHostAppearance);
    try host_mod.mapStatus(query(table.context, &appearance));
    if (appearance.size < @sizeOf(raw.PulseHostAppearance)) return error.Abi;
    return .{ appearance.flags, appearance.opacity_percent, appearance.font_scale_milli };
}

// Borrowed snapshots are reduced to value-only metadata on the owner thread.
// Never copy native pointers or paths to the Lua process.
const SelectionSummary = struct {
    values: ?[3]u32 = null,

    fn capture(user: ?*anyopaque, snapshot: [*c]const raw.PulseContextSelectionSnapshot) callconv(.c) void {
        const self: *SelectionSummary = @ptrCast(@alignCast(user orelse return));
        self.values = null;
        if (snapshot == null or snapshot[0].size < @sizeOf(raw.PulseContextSelectionSnapshot)) return;
        const count = snapshot[0].entry_count;
        if (count > 256 or (count != 0 and snapshot[0].entries == null)) return;
        for (0..count) |i| {
            if (snapshot[0].entries[i].size < @sizeOf(raw.PulseContextSelectionEntry)) return;
        }
        const revision = snapshot[0].selection_revision;
        self.values = .{ count, @truncate(revision), @truncate(revision >> 32) };
    }
};

pub fn selectionSummary(host: host_mod.Host) host_mod.Error![3]u32 {
    const table = try host.sdk(.context_v1);
    const get = table.get_selection orelse return error.Unavailable;
    var summary: SelectionSummary = .{};
    try host_mod.mapStatus(get(table.context, &SelectionSummary.capture, &summary));
    return summary.values orelse error.State;
}

const TraySummary = struct {
    revision: u64,
    values: ?[3]u32 = null,

    fn capture(user: ?*anyopaque, snapshot: [*c]const raw.PulseTraySnapshot) callconv(.c) void {
        const self: *TraySummary = @ptrCast(@alignCast(user orelse return));
        self.values = null;
        if (snapshot == null or snapshot[0].size < @sizeOf(raw.PulseTraySnapshot)) return;
        const count = snapshot[0].entry_count;
        if (snapshot[0].revision != self.revision or count > 256 or (count != 0 and snapshot[0].entries == null)) return;
        const bytes = snapshot[0].total_bytes;
        self.values = .{ count, @truncate(bytes), @truncate(bytes >> 32) };
    }
};

pub fn traySummary(host: host_mod.Host, revision: u64) host_mod.Error![3]u32 {
    const table = try host.sdk(.tray_v1);
    const snapshot = table.snapshot orelse return error.Unavailable;
    var summary: TraySummary = .{ .revision = revision };
    try host_mod.mapStatus(snapshot(table.context, &TraySummary.capture, &summary));
    return summary.values orelse error.State;
}

const ItemSummary = struct {
    index: u32,
    revision: u64,
    values: ?[3]u32 = null,

    fn capture(user: ?*anyopaque, snapshot: [*c]const raw.PulseTraySnapshot) callconv(.c) void {
        const self: *ItemSummary = @ptrCast(@alignCast(user orelse return));
        self.values = null;
        if (snapshot == null or snapshot[0].size < @sizeOf(raw.PulseTraySnapshot)) return;
        if (snapshot[0].revision != self.revision or snapshot[0].entry_count > 256 or self.index >= snapshot[0].entry_count or snapshot[0].entries == null) return;
        const item = &snapshot[0].entries[self.index];
        self.values = .{ item.flags, @truncate(item.size_bytes), @truncate(item.size_bytes >> 32) };
    }
};

pub fn itemSummary(host: host_mod.Host, index: u32, revision: u64) host_mod.Error![3]u32 {
    if (index >= 256) return error.Argument;
    const table = try host.sdk(.tray_v1);
    const snapshot = table.snapshot orelse return error.Unavailable;
    var summary: ItemSummary = .{ .index = index, .revision = revision };
    try host_mod.mapStatus(snapshot(table.context, &ItemSummary.capture, &summary));
    return summary.values orelse error.State;
}

pub fn visualSummary(host: host_mod.Host) host_mod.Error![3]u32 {
    const table = try host.sdk(.workbench_v2);
    const query = table.query_appearance orelse return error.Unavailable;
    var appearance = std.mem.zeroes(raw.PulseHostAppearance);
    appearance.size = @sizeOf(raw.PulseHostAppearance);
    try host_mod.mapStatus(query(table.context, &appearance));
    if (appearance.size < @sizeOf(raw.PulseHostAppearance)) return error.Abi;
    return .{ appearance.window_effect, appearance.accent_argb, appearance.flags };
}

pub fn contextAvailable(host: host_mod.Host, selection: bool) bool {
    const table = host.sdk(.context_v1) catch return false;
    return if (selection) table.get_selection != null else table.get != null;
}

pub fn revealAvailable(host: host_mod.Host) bool {
    const table = host.sdk(.workbench_v1) catch return false;
    return table.reveal_path != null;
}

pub fn searchAvailable(host: host_mod.Host) bool {
    const table = host.sdk(.workbench_v2) catch return false;
    return table.open_search != null;
}

pub fn reveal(host: host_mod.Host, value: []const u8) host_mod.Error!void {
    if (!action_sdk.validateDrop(&.{abi.view(value)})) return error.Argument;
    const table = try host.sdk(.workbench_v1);
    const invoke = table.reveal_path orelse return error.Unavailable;
    try host_mod.mapStatus(invoke(table.context, abi.view(value), @intCast(raw.PULSE_NAVIGATE_REVEAL_ITEM)));
}

pub fn search(host: host_mod.Host, value: []const u8) host_mod.Error!void {
    if (value.len == 0 or value.len > 256 or !std.unicode.utf8ValidateSlice(value)) return error.Argument;
    for (value) |ch| {
        if (ch < 32 or ch == 127) return error.Argument;
    }
    const table = try host.sdk(.workbench_v2);
    const invoke = table.open_search orelse return error.Unavailable;
    try host_mod.mapStatus(invoke(table.context, abi.view(value)));
}

test "selection and tray summaries reject malformed borrowed snapshots" {
    var selection: SelectionSummary = .{};
    var item = std.mem.zeroes(raw.PulseContextSelectionEntry);
    item.size = @sizeOf(raw.PulseContextSelectionEntry);
    var snapshot = std.mem.zeroes(raw.PulseContextSelectionSnapshot);
    snapshot.size = @sizeOf(raw.PulseContextSelectionSnapshot);
    snapshot.entries = &item;
    snapshot.entry_count = 1;
    snapshot.selection_revision = 0x0000000200000003;
    SelectionSummary.capture(&selection, &snapshot);
    try std.testing.expectEqual(@as([3]u32, .{ 1, 3, 2 }), selection.values.?);
    item.size = 0;
    SelectionSummary.capture(&selection, &snapshot);
    try std.testing.expect(selection.values == null);
    snapshot.entry_count = 257;
    SelectionSummary.capture(&selection, &snapshot);
    try std.testing.expect(selection.values == null);
    snapshot.entry_count = 1;
    snapshot.entries = null;
    SelectionSummary.capture(&selection, &snapshot);
    try std.testing.expect(selection.values == null);

    var tray: TraySummary = .{ .revision = 0 };
    var tray_snapshot = std.mem.zeroes(raw.PulseTraySnapshot);
    tray_snapshot.size = @sizeOf(raw.PulseTraySnapshot);
    tray_snapshot.total_bytes = 0x0000000500000007;
    TraySummary.capture(&tray, &tray_snapshot);
    try std.testing.expectEqual(@as([3]u32, .{ 0, 7, 5 }), tray.values.?);
    tray_snapshot.revision = 1;
    TraySummary.capture(&tray, &tray_snapshot);
    try std.testing.expect(tray.values == null);
    tray_snapshot.revision = 0;
    tray_snapshot.entry_count = 1;
    TraySummary.capture(&tray, &tray_snapshot);
    try std.testing.expect(tray.values == null);
    TraySummary.capture(&tray, null);
    try std.testing.expect(tray.values == null);
}

test "borrowed context path is copied, loading and multiple selection rejected" {
    var path: Path = .{};
    var directory = std.mem.zeroes(raw.PulseContextSnapshot);
    directory.size = @sizeOf(raw.PulseContextSnapshot);
    var source = [_]u8{ 'C', ':', '\\', 'a' };
    directory.directory = abi.view(&source);
    Path.directory(&path, &directory);
    source[3] = 'z';
    try std.testing.expectEqualStrings("C:\\a", path.value());
    directory.loading = 1;
    Path.directory(&path, &directory);
    try std.testing.expectEqual(@as(usize, 0), path.len);
    var selection = std.mem.zeroes(raw.PulseContextSelectionSnapshot);
    selection.size = @sizeOf(raw.PulseContextSelectionSnapshot);
    selection.entry_count = 2;
    Path.selection(&path, &selection);
    try std.testing.expectEqual(@as(usize, 0), path.len);
}
