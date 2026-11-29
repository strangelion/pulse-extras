//! Owned bounded Smart Shelf tray view, selection tickets, and own-task activity.
//!
//! Borrowed `pulse.tray` snapshot data expires at callback return. `TrayView`
//! copies bounded entries and strings into caller-owned heap storage and tracks
//! overflow explicitly so callers never silently operate on a partial subset.
//! Lexical path classification is NOT filesystem trust or authorization.
const std = @import("std");
const abi = @import("pulse_abi");
const raw = @import("pulse_raw");
const tray_mod = @import("pulse_tray");
const path_syntax = @import("path_syntax");

pub const max_items: usize = 256;
pub const max_string_bytes: usize = 512 * 1024;
pub const max_selected_ids: usize = max_items;
pub const max_failure_bytes: usize = 160;
pub const progress_interval_ms: u64 = 100; // <= 10 Hz visual updates

pub const ItemFlag = struct {
    pub const folder: u32 = @intCast(raw.PULSE_TRAY_ITEM_FOLDER);
    pub const move_intent: u32 = @intCast(raw.PULSE_TRAY_ITEM_MOVE_INTENT);
    pub const missing: u32 = @intCast(raw.PULSE_TRAY_ITEM_MISSING);
    pub const in_flight: u32 = @intCast(raw.PULSE_TRAY_ITEM_IN_FLIGHT);
};

pub const Item = struct {
    item_id: u64 = 0,
    batch_id: u64 = 0,
    size_bytes: u64 = 0,
    flags: u32 = 0,
    path_offset: u32 = 0,
    path_len: u32 = 0,
    name_offset: u32 = 0,
    name_len: u32 = 0,
    path_kind: path_syntax.Kind = .empty,

    pub fn isFolder(self: Item) bool {
        return (self.flags & ItemFlag.folder) != 0;
    }

    pub fn isActionable(self: Item) bool {
        return (self.flags & (ItemFlag.missing | ItemFlag.in_flight)) == 0;
    }
};

pub const OverflowReason = enum {
    none,
    item_cap,
    string_cap,
};

/// Owned immutable snapshot of the host StagingTray.
/// Allocate on heap or pass by pointer; never copy by value onto an owner stack.
pub const TrayView = struct {
    allocator: std.mem.Allocator,
    host_epoch: u64 = 0,
    revision: u64 = 0,
    total_bytes: u64 = 0,
    host_entry_count: u32 = 0,
    usable_entry_count: u32 = 0,
    skipped_non_actionable: u32 = 0,
    overflow: OverflowReason = .none,
    items: []Item = &.{},
    strings: []u8 = &.{},

    pub fn initEmpty(allocator: std.mem.Allocator, host_epoch: u64) TrayView {
        return .{ .allocator = allocator, .host_epoch = host_epoch };
    }

    pub fn deinit(self: *TrayView) void {
        if (self.items.len != 0) self.allocator.free(self.items);
        if (self.strings.len != 0) self.allocator.free(self.strings);
        self.* = .{ .allocator = self.allocator };
    }

    pub fn pathOf(self: *const TrayView, item: Item) []const u8 {
        return self.strings[item.path_offset .. item.path_offset + item.path_len];
    }

    pub fn nameOf(self: *const TrayView, item: Item) []const u8 {
        return self.strings[item.name_offset .. item.name_offset + item.name_len];
    }

    pub fn findById(self: *const TrayView, item_id: u64) ?*const Item {
        if (item_id == 0) return null;
        for (self.items) |*item| {
            if (item.item_id == item_id) return item;
        }
        return null;
    }

    pub fn isOverflowed(self: *const TrayView) bool {
        return self.overflow != .none;
    }

    /// Copy a borrowed PulseTraySnapshot synchronously during callback execution.
    /// Non-actionable (MISSING / IN_FLIGHT) items are excluded from `items` and
    /// counted explicitly. Oversized snapshots set `overflow` instead of
    /// silently pretending the stored subset is the whole tray.
    pub fn fromRaw(
        allocator: std.mem.Allocator,
        host_epoch: u64,
        snapshot_ptr: [*c]const raw.PulseTraySnapshot,
    ) (error{ InvalidSnapshot, OutOfMemory })!TrayView {
        const raw_entries = try tray_mod.entries(snapshot_ptr);
        const snap = snapshot_ptr.*;

        var usable_total: u32 = 0;
        var skipped: u32 = 0;
        var kept_items: usize = 0;
        var kept_strings: usize = 0;
        var overflow: OverflowReason = .none;
        // The SDK bounds raw entries at 4096. Track identity for all usable
        // rows, including rows beyond the retained snapshot capacity.
        var seen = std.AutoHashMap(u64, void).init(allocator);
        defer seen.deinit();

        for (raw_entries) |*entry| {
            const path = (try tray_mod.usablePath(entry)) orelse {
                skipped += 1;
                continue;
            };
            if (entry.item_id == 0) return error.InvalidSnapshot;
            const identity = try seen.getOrPut(entry.item_id);
            if (identity.found_existing) return error.InvalidSnapshot;
            const raw_name = abi.slice(entry.name) orelse fallbackName(path);
            if (!validText(path) or !validText(raw_name)) return error.InvalidSnapshot;
            usable_total += 1;
            if (overflow != .none) continue;
            if (kept_items >= max_items) {
                overflow = .item_cap;
                continue;
            }
            const add_bytes = std.math.add(usize, path.len, raw_name.len) catch {
                overflow = .string_cap;
                continue;
            };
            const next_strings = std.math.add(usize, kept_strings, add_bytes) catch {
                overflow = .string_cap;
                continue;
            };
            if (next_strings > max_string_bytes) {
                overflow = .string_cap;
                continue;
            }
            kept_items += 1;
            kept_strings = next_strings;
        }

        const items: []Item = if (kept_items == 0) &.{} else try allocator.alloc(Item, kept_items);
        errdefer if (items.len != 0) allocator.free(items);
        const strings: []u8 = if (kept_strings == 0) &.{} else try allocator.alloc(u8, kept_strings);
        errdefer if (strings.len != 0) allocator.free(strings);

        var idx: usize = 0;
        var str_pos: usize = 0;
        for (raw_entries) |*entry| {
            if (idx >= kept_items) break;
            const path = (try tray_mod.usablePath(entry)) orelse continue;
            const name = abi.slice(entry.name) orelse fallbackName(path);
            const path_off: u32 = @intCast(str_pos);
            @memcpy(strings[str_pos..][0..path.len], path);
            str_pos += path.len;
            const name_off: u32 = @intCast(str_pos);
            @memcpy(strings[str_pos..][0..name.len], name);
            str_pos += name.len;
            items[idx] = .{
                .item_id = entry.item_id,
                .batch_id = entry.batch_id,
                .size_bytes = entry.size_bytes,
                .flags = entry.flags,
                .path_offset = path_off,
                .path_len = @intCast(path.len),
                .name_offset = name_off,
                .name_len = @intCast(name.len),
                .path_kind = path_syntax.classify(path),
            };
            idx += 1;
        }

        return .{
            .allocator = allocator,
            .host_epoch = host_epoch,
            .revision = snap.revision,
            .total_bytes = snap.total_bytes,
            .host_entry_count = snap.entry_count,
            .usable_entry_count = usable_total,
            .skipped_non_actionable = skipped,
            .overflow = overflow,
            .items = items,
            .strings = strings,
        };
    }
};

fn validText(value: []const u8) bool {
    if (!std.unicode.utf8ValidateSlice(value)) return false;
    for (value) |ch| {
        if (ch < 32 or ch == 127) return false;
    }
    return true;
}

fn fallbackName(path: []const u8) []const u8 {
    var end = path.len;
    while (end > 0 and (path[end - 1] == '\\' or path[end - 1] == '/')) : (end -= 1) {}
    if (end == 0) return path;
    var start = end;
    while (start > 0 and path[start - 1] != '\\' and path[start - 1] != '/') : (start -= 1) {}
    return path[start..end];
}

pub const SelectionScope = enum {
    empty,
    explicit_items,
    whole_tray,
};

pub const SelectionSummary = struct {
    scope: SelectionScope = .empty,
    count: usize = 0,
    files: usize = 0,
    folders: usize = 0,
    overflowed: bool = false,
};

pub const ValidationError = error{
    StaleEpoch,
    StaleRevision,
    StaleSurface,
    OverflowSelection,
    EmptySelection,
    MissingOrInFlightItem,
};

/// Latched selection identity bound to exact owner epoch, surface generation,
/// and tray revision. Contains no raw host pointers.
pub const SelectionTicket = struct {
    owner_epoch: u64 = 0,
    surface_generation: u64 = 0,
    snapshot_revision: u64 = 0,
    scope: SelectionScope = .empty,
    ids: [max_selected_ids]u64 = @splat(0),
    count: usize = 0,

    pub fn selectedIds(self: *const SelectionTicket) []const u64 {
        return self.ids[0..self.count];
    }

    pub fn latchExplicit(
        owner_epoch: u64,
        surface_generation: u64,
        view: *const TrayView,
        requested_ids: []const u64,
    ) ValidationError!SelectionTicket {
        if (requested_ids.len == 0) return error.EmptySelection;
        if (requested_ids.len > max_selected_ids) return error.OverflowSelection;
        var ticket: SelectionTicket = .{
            .owner_epoch = owner_epoch,
            .surface_generation = surface_generation,
            .snapshot_revision = view.revision,
            .scope = .explicit_items,
        };
        for (requested_ids) |id| {
            const item = view.findById(id) orelse return error.MissingOrInFlightItem;
            if (!item.isActionable()) return error.MissingOrInFlightItem;
            // Deduplicate explicit IDs deterministically while preserving order.
            var seen = false;
            for (ticket.ids[0..ticket.count]) |existing| {
                if (existing == id) {
                    seen = true;
                    break;
                }
            }
            if (!seen) {
                ticket.ids[ticket.count] = id;
                ticket.count += 1;
            }
        }
        return ticket;
    }

    pub fn latchWholeTray(
        owner_epoch: u64,
        surface_generation: u64,
        view: *const TrayView,
    ) ValidationError!SelectionTicket {
        if (view.isOverflowed()) return error.OverflowSelection;
        if (view.items.len == 0) return error.EmptySelection;
        var ticket: SelectionTicket = .{
            .owner_epoch = owner_epoch,
            .surface_generation = surface_generation,
            .snapshot_revision = view.revision,
            .scope = .whole_tray,
        };
        for (view.items) |item| {
            if (!item.isActionable()) continue;
            ticket.ids[ticket.count] = item.item_id;
            ticket.count += 1;
        }
        if (ticket.count == 0) return error.EmptySelection;
        return ticket;
    }

    /// Revalidate before committing an action. Any epoch, revision, overflow,
    /// or item disappearance cancels instead of operating on a stale item.
    pub fn revalidate(self: *const SelectionTicket, current_epoch: u64, view: *const TrayView) ValidationError!SelectionSummary {
        if (self.owner_epoch != current_epoch or view.host_epoch != current_epoch) return error.StaleEpoch;
        if (self.snapshot_revision != view.revision) return error.StaleRevision;
        if (self.scope == .empty or self.count == 0) return error.EmptySelection;
        if (self.scope == .whole_tray and view.isOverflowed()) return error.OverflowSelection;
        var files: usize = 0;
        var folders: usize = 0;
        for (self.selectedIds()) |id| {
            const item = view.findById(id) orelse return error.MissingOrInFlightItem;
            if (!item.isActionable()) return error.MissingOrInFlightItem;
            if (item.isFolder()) folders += 1 else files += 1;
        }
        return .{
            .scope = self.scope,
            .count = self.count,
            .files = files,
            .folders = folders,
            .overflowed = view.isOverflowed(),
        };
    }

    pub fn revalidateForSurface(self: *const SelectionTicket, current_epoch: u64, current_surface: u64, view: *const TrayView) ValidationError!SelectionSummary {
        if (self.surface_generation != current_surface) return error.StaleSurface;
        return self.revalidate(current_epoch, view);
    }

    pub fn summarize(self: *const SelectionTicket, view: *const TrayView) SelectionSummary {
        if (self.scope == .empty or self.count == 0) {
            return .{ .scope = .empty, .overflowed = view.isOverflowed() };
        }
        var files: usize = 0;
        var folders: usize = 0;
        var live: usize = 0;
        for (self.selectedIds()) |id| {
            const item = view.findById(id) orelse continue;
            if (!item.isActionable()) continue;
            live += 1;
            if (item.isFolder()) folders += 1 else files += 1;
        }
        return .{
            .scope = self.scope,
            .count = live,
            .files = files,
            .folders = folders,
            .overflowed = view.isOverflowed(),
        };
    }
};

pub const ActivityPhase = enum {
    idle,
    accepted,
    running,
    cancelling,
    completed,
    partial,
    uncertain,
    failed,
    cancelled,

    pub fn isActive(self: ActivityPhase) bool {
        return self == .accepted or self == .running or self == .cancelling;
    }

    pub fn isTerminal(self: ActivityPhase) bool {
        return switch (self) {
            .completed, .partial, .uncertain, .failed, .cancelled => true,
            else => false,
        };
    }
};

/// Own-provider task activity. Never assumes cross-plugin task enumeration.
pub const Activity = struct {
    task_id: u64 = 0,
    generation: u64 = 0,
    phase: ActivityPhase = .idle,
    verified_bytes: u64 = 0,
    total_bytes: ?u64 = null,
    cancellable: bool = false,
    published: bool = true,
    failure_buf: [max_failure_bytes]u8 = @splat(0),
    failure_len: usize = 0,
    last_visual_publish_ms: u64 = 0,

    pub fn failureMessage(self: *const Activity) []const u8 {
        return self.failure_buf[0..self.failure_len];
    }

    pub fn setFailure(self: *Activity, redacted: []const u8) void {
        const len = @min(redacted.len, self.failure_buf.len);
        @memcpy(self.failure_buf[0..len], redacted[0..len]);
        self.failure_len = len;
    }

    /// Progress visuals coalesce to <=10 Hz, while terminal/error states
    /// publish immediately.
    pub fn shouldPublishVisual(self: *const Activity, now_ms: u64) bool {
        if (self.phase.isTerminal() or !self.published) return true;
        if (now_ms < self.last_visual_publish_ms) return true;
        return (now_ms - self.last_visual_publish_ms) >= progress_interval_ms;
    }
};

test "TrayView copies borrowed entries, skips missing/in-flight, and rejects malformed snapshots" {
    var path_a = "C:\\work\\alpha.txt".*;
    var name_a = "alpha.txt".*;
    const items = [_]raw.PulseTrayEntry{
        .{ .item_id = 11, .batch_id = 1, .size_bytes = 42, .flags = 0, .path = abi.view(&path_a), .name = abi.view(&name_a) },
        .{ .item_id = 12, .batch_id = 1, .size_bytes = 0, .flags = ItemFlag.missing, .path = abi.view("C:\\work\\gone.txt"), .name = abi.view("gone.txt") },
        .{ .item_id = 13, .batch_id = 1, .size_bytes = 0, .flags = ItemFlag.in_flight, .path = abi.view("C:\\work\\copying.txt"), .name = abi.view("copying.txt") },
        .{ .item_id = 14, .batch_id = 2, .size_bytes = 0, .flags = ItemFlag.folder, .path = abi.view("\\\\?\\C:\\work\\dir"), .name = abi.view("dir") },
    };
    const snap: raw.PulseTraySnapshot = .{
        .size = @sizeOf(raw.PulseTraySnapshot),
        .entry_count = items.len,
        .revision = 9,
        .total_bytes = 42,
        .entries = &items,
    };
    var view = try TrayView.fromRaw(std.testing.allocator, 3, &snap);
    defer view.deinit();

    // Mutate original borrowed buffers to verify TrayView owns independent copies.
    path_a[0] = 'Z';
    name_a[0] = 'z';

    try std.testing.expectEqual(@as(u64, 3), view.host_epoch);
    try std.testing.expectEqual(@as(u64, 9), view.revision);
    try std.testing.expectEqual(@as(u32, 2), view.usable_entry_count);
    try std.testing.expectEqual(@as(u32, 2), view.skipped_non_actionable);
    try std.testing.expectEqual(@as(usize, 2), view.items.len);
    try std.testing.expectEqualStrings("C:\\work\\alpha.txt", view.pathOf(view.items[0]));
    try std.testing.expectEqualStrings("alpha.txt", view.nameOf(view.items[0]));
    try std.testing.expectEqual(path_syntax.Kind.windows_drive, view.items[0].path_kind);
    try std.testing.expect(view.items[1].isFolder());
    try std.testing.expectEqual(path_syntax.Kind.windows_extended_drive, view.items[1].path_kind);

    // Zero item_id is rejected as malformed.
    const bad = [_]raw.PulseTrayEntry{.{ .item_id = 0, .path = abi.view("C:\\a") }};
    const bad_snap: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 1, .entries = &bad };
    try std.testing.expectError(error.InvalidSnapshot, TrayView.fromRaw(std.testing.allocator, 1, &bad_snap));
}

test "TrayView marks item-cap overflow explicitly and SelectionTicket blocks whole-tray overflow" {
    const raw_entries = try std.testing.allocator.alloc(raw.PulseTrayEntry, max_items + 2);
    defer std.testing.allocator.free(raw_entries);
    for (raw_entries, 0..) |*entry, i| {
        entry.* = .{
            .item_id = i + 1,
            .batch_id = 1,
            .path = abi.view("C:\\work\\f.txt"),
            .name = abi.view("f.txt"),
        };
    }
    const snap: raw.PulseTraySnapshot = .{
        .size = @sizeOf(raw.PulseTraySnapshot),
        .entry_count = @intCast(raw_entries.len),
        .revision = 5,
        .entries = raw_entries.ptr,
    };
    var view = try TrayView.fromRaw(std.testing.allocator, 1, &snap);
    defer view.deinit();

    try std.testing.expectEqual(OverflowReason.item_cap, view.overflow);
    try std.testing.expectEqual(@as(usize, max_items), view.items.len);
    try std.testing.expectEqual(@as(u32, max_items + 2), view.usable_entry_count);
    // Whole-tray selection is refused when overflowed; explicit selection of kept IDs still works.
    try std.testing.expectError(error.OverflowSelection, SelectionTicket.latchWholeTray(1, 1, &view));
    const explicit = try SelectionTicket.latchExplicit(1, 1, &view, &.{ 1, 2, 1 });
    try std.testing.expectEqual(@as(usize, 2), explicit.count);
    const summary = try explicit.revalidate(1, &view);
    try std.testing.expectEqual(@as(usize, 2), summary.files);
    try std.testing.expect(summary.overflowed);
}

test "SelectionTicket rejects stale revision, stale epoch, and vanished item" {
    const items = [_]raw.PulseTrayEntry{
        .{ .item_id = 21, .path = abi.view("C:\\a.txt"), .name = abi.view("a.txt") },
        .{ .item_id = 22, .flags = ItemFlag.folder, .path = abi.view("C:\\dir"), .name = abi.view("dir") },
    };
    const snap1: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 2, .revision = 10, .entries = &items };
    var v1 = try TrayView.fromRaw(std.testing.allocator, 2, &snap1);
    defer v1.deinit();

    const ticket = try SelectionTicket.latchWholeTray(2, 7, &v1);
    const ok_summary = try ticket.revalidate(2, &v1);
    try std.testing.expectEqual(@as(usize, 1), ok_summary.files);
    try std.testing.expectEqual(@as(usize, 1), ok_summary.folders);
    try std.testing.expectError(error.StaleEpoch, ticket.revalidate(3, &v1));
    try std.testing.expectError(error.StaleSurface, ticket.revalidateForSurface(2, 8, &v1));

    const snap2: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 1, .revision = 11, .entries = &items };
    var v2 = try TrayView.fromRaw(std.testing.allocator, 2, &snap2);
    defer v2.deinit();
    try std.testing.expectError(error.StaleRevision, ticket.revalidate(2, &v2));

    // Same revision but vanished item ID still fails revalidation.
    const snap3: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 1, .revision = 10, .entries = &items };
    var v3 = try TrayView.fromRaw(std.testing.allocator, 2, &snap3);
    defer v3.deinit();
    try std.testing.expectError(error.MissingOrInFlightItem, ticket.revalidate(2, &v3));
}

test "TrayView rejects duplicate actionable identities" {
    const rows = [_]raw.PulseTrayEntry{
        .{ .item_id = 42, .path = abi.view("C:\\first.txt"), .name = abi.view("first.txt") },
        .{ .item_id = 42, .path = abi.view("C:\\second.txt"), .name = abi.view("second.txt") },
    };
    const snap: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = rows.len, .revision = 1, .entries = &rows };
    try std.testing.expectError(error.InvalidSnapshot, TrayView.fromRaw(std.testing.allocator, 1, &snap));
}
