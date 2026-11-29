//! Typed Smart Shelf action descriptors, capability evaluator, and static registry.
//!
//! Action IDs are stable namespaced identifiers (never menu indices).
//! Duplicate IDs or conflicting wheel slots are rejected at registration time.
//! Capability evaluation is a pure UI/admission decision, NOT authorization;
//! providers still perform authoritative validation and approval checks.
const std = @import("std");
const model = @import("shelf_model");

pub const max_actions: usize = 32;
pub const max_wheel_slots: usize = 8;
pub const max_levels: u8 = 2;

pub const RiskClass = enum {
    read_only,
    clipboard,
    handoff,
    sensitive,
};

pub const SelectionMask = struct {
    allow_empty: bool = false,
    allow_single_file: bool = true,
    allow_single_folder: bool = true,
    allow_multiple: bool = true,
    require_whole_tray_confirmed: bool = false,
};

pub const DisabledReason = enum {
    none,
    no_selection,
    overflow_selection,
    unsupported_item_kind,
    provider_unavailable,
    busy,
    stale_context,
    policy_denied,
    missing_or_in_flight,
};

pub const Capability = struct {
    enabled: bool = false,
    reason: DisabledReason = .none,

    pub fn allow() Capability {
        return .{ .enabled = true, .reason = .none };
    }

    pub fn deny(reason: DisabledReason) Capability {
        return .{ .enabled = false, .reason = reason };
    }
};

pub const EvalContext = struct {
    view: *const model.TrayView,
    ticket: *const model.SelectionTicket,
    summary: model.SelectionSummary,
    busy: bool = false,
    provider_ready: bool = true,
    user: ?*anyopaque = null,
};

pub const CapabilityFn = *const fn (ctx: *const EvalContext) Capability;

pub const ActionDescriptor = struct {
    id: []const u8,
    label: []const u8,
    icon_key: []const u8 = "",
    /// Fixed wheel slot (0..7) or null for list-only actions.
    slot: ?u8 = null,
    /// Wheel nesting level (0 = primary, 1 = submenu; <=1).
    level: u8 = 0,
    selection: SelectionMask = .{},
    risk: RiskClass = .read_only,
    evaluate: ?CapabilityFn = null,
    user: ?*anyopaque = null,
};

pub const RegistrationError = error{
    InvalidId,
    InvalidLabel,
    InvalidSlot,
    InvalidLevel,
    DuplicateId,
    DuplicateSlot,
    CapacityExceeded,
};

pub const WheelSlot = struct {
    occupied: bool = false,
    action_index: usize = 0,
    action_id: []const u8 = "",
    label: []const u8 = "",
    capability: Capability = Capability.deny(.provider_unavailable),
};

pub const WheelLevelView = struct {
    slots: [max_wheel_slots]WheelSlot = @splat(.{}),
    slot_count: usize = 0,

    pub fn enabledMask(self: *const WheelLevelView) [max_wheel_slots]bool {
        var mask: [max_wheel_slots]bool = @splat(false);
        for (self.slots, 0..) |slot, i| {
            mask[i] = slot.occupied and slot.capability.enabled;
        }
        return mask;
    }
};

pub const ActionRequest = struct {
    invocation_id: u64 = 0,
    commit_generation: u64 = 0,
    action_id: []const u8 = "",
    ticket: model.SelectionTicket = .{},
};

pub const ResultOutcome = enum {
    completed,
    partial,
    uncertain,
    failed,
    cancelled,
};

pub const ActionResult = struct {
    invocation_id: u64 = 0,
    commit_generation: u64 = 0,
    outcome: ResultOutcome = .failed,
    verified_paths_count: u32 = 0,
    redacted_reason_buf: [model.max_failure_bytes]u8 = @splat(0),
    redacted_reason_len: usize = 0,

    pub fn reason(self: *const ActionResult) []const u8 {
        return self.redacted_reason_buf[0..self.redacted_reason_len];
    }

    pub fn withReason(
        invocation_id: u64,
        commit_generation: u64,
        outcome: ResultOutcome,
        verified_paths_count: u32,
        text: []const u8,
    ) ActionResult {
        var out: ActionResult = .{
            .invocation_id = invocation_id,
            .commit_generation = commit_generation,
            .outcome = outcome,
            .verified_paths_count = verified_paths_count,
        };
        const len = @min(text.len, out.redacted_reason_buf.len);
        @memcpy(out.redacted_reason_buf[0..len], text[0..len]);
        out.redacted_reason_len = len;
        return out;
    }
};

pub fn validActionId(id: []const u8) bool {
    if (id.len == 0 or id.len > 64) return false;
    var has_dot = false;
    for (id) |byte| {
        if (byte == '.') has_dot = true;
        const ok = (byte >= 'a' and byte <= 'z') or
            (byte >= '0' and byte <= '9') or
            byte == '.' or byte == '_' or byte == '-';
        if (!ok) return false;
    }
    return has_dot and id[0] != '.' and id[id.len - 1] != '.';
}

pub const Registry = struct {
    items: [max_actions]ActionDescriptor = undefined,
    count: usize = 0,

    pub fn register(self: *Registry, desc: ActionDescriptor) RegistrationError!void {
        if (!validActionId(desc.id)) return error.InvalidId;
        if (desc.label.len == 0 or desc.label.len > 64) return error.InvalidLabel;
        if (desc.level >= max_levels) return error.InvalidLevel;
        if (desc.slot) |slot| {
            if (slot >= max_wheel_slots) return error.InvalidSlot;
        }
        if (self.count >= max_actions) return error.CapacityExceeded;
        for (self.items[0..self.count]) |existing| {
            if (std.mem.eql(u8, existing.id, desc.id)) return error.DuplicateId;
            if (desc.slot != null and existing.slot != null and existing.level == desc.level and existing.slot.? == desc.slot.?) {
                return error.DuplicateSlot;
            }
        }
        self.items[self.count] = desc;
        self.count += 1;
    }

    pub fn find(self: *const Registry, id: []const u8) ?*const ActionDescriptor {
        for (self.items[0..self.count]) |*item| {
            if (std.mem.eql(u8, item.id, id)) return item;
        }
        return null;
    }

    pub fn evaluateAction(self: *const Registry, desc: *const ActionDescriptor, base: *const EvalContext) Capability {
        _ = self;
        if (!base.provider_ready) return Capability.deny(.provider_unavailable);
        if (base.busy) return Capability.deny(.busy);
        const s = base.summary;
        if (s.overflowed and s.scope == .whole_tray) return Capability.deny(.overflow_selection);
        if (s.count == 0) {
            if (!desc.selection.allow_empty) return Capability.deny(.no_selection);
        } else if (s.count == 1) {
            if (s.folders == 1 and !desc.selection.allow_single_folder) return Capability.deny(.unsupported_item_kind);
            if (s.files == 1 and !desc.selection.allow_single_file) return Capability.deny(.unsupported_item_kind);
        } else {
            if (!desc.selection.allow_multiple) return Capability.deny(.unsupported_item_kind);
            if (s.folders > 0 and !desc.selection.allow_single_folder) return Capability.deny(.unsupported_item_kind);
            if (s.files > 0 and !desc.selection.allow_single_file) return Capability.deny(.unsupported_item_kind);
        }
        if (desc.evaluate) |eval_fn| {
            var ctx = base.*;
            ctx.user = desc.user;
            return eval_fn(&ctx);
        }
        return Capability.allow();
    }

    /// Evaluate fixed wheel slots for the requested level. Disabled slots stay
    /// in place so muscle-memory geometry never slides around during a gesture.
    pub fn evaluateWheel(self: *const Registry, level: u8, base: *const EvalContext) WheelLevelView {
        var view: WheelLevelView = .{};
        if (level >= max_levels) return view;
        var highest_slot: usize = 0;
        var any = false;
        for (self.items[0..self.count], 0..) |*desc, idx| {
            if (desc.level != level) continue;
            const slot = desc.slot orelse continue;
            if (slot >= max_wheel_slots) continue;
            view.slots[slot] = .{
                .occupied = true,
                .action_index = idx,
                .action_id = desc.id,
                .label = desc.label,
                .capability = self.evaluateAction(desc, base),
            };
            if (slot > highest_slot) highest_slot = slot;
            any = true;
        }
        view.slot_count = if (any) highest_slot + 1 else 0;
        return view;
    }
};

test "Registry rejects duplicate IDs, conflicting slots, and invalid descriptors" {
    var reg: Registry = .{};
    try std.testing.expectError(error.InvalidId, reg.register(.{ .id = "no_namespace", .label = "Bad" }));
    try std.testing.expectError(error.InvalidLabel, reg.register(.{ .id = "shelf.copy", .label = "" }));
    try std.testing.expectError(error.InvalidSlot, reg.register(.{ .id = "shelf.copy", .label = "Copy", .slot = 8 }));
    try std.testing.expectError(error.InvalidLevel, reg.register(.{ .id = "shelf.copy", .label = "Copy", .level = 2 }));

    try reg.register(.{ .id = "shelf.copy_path", .label = "Copy path", .slot = 0, .level = 0, .risk = .clipboard });
    try std.testing.expectError(error.DuplicateId, reg.register(.{ .id = "shelf.copy_path", .label = "Dup", .slot = 1 }));
    try std.testing.expectError(error.DuplicateSlot, reg.register(.{ .id = "shelf.other", .label = "Clash", .slot = 0, .level = 0 }));
    // Same slot index on level 1 (submenu) is valid.
    try reg.register(.{ .id = "shelf.sub_item", .label = "Sub", .slot = 0, .level = 1 });
    try std.testing.expectEqual(@as(usize, 2), reg.count);
}

test "Registry keeps wheel slots stationary when capabilities disable an action" {
    const Policy = struct {
        fn allowOnlyFiles(ctx: *const EvalContext) Capability {
            return if (ctx.summary.folders == 0) Capability.allow() else Capability.deny(.policy_denied);
        }
    };
    var reg: Registry = .{};
    try reg.register(.{
        .id = "shelf.copy_path",
        .label = "Copy path",
        .slot = 0,
        .selection = .{ .allow_single_file = true, .allow_single_folder = true, .allow_multiple = false },
    });
    try reg.register(.{
        .id = "shelf.verify",
        .label = "Verify",
        .slot = 2,
        .evaluate = &Policy.allowOnlyFiles,
    });

    var view = model.TrayView.initEmpty(std.testing.allocator, 1);
    defer view.deinit();
    const ticket: model.SelectionTicket = .{};

    // Empty selection disables both slots without shifting slot 2 to slot 0.
    const empty_ctx: EvalContext = .{ .view = &view, .ticket = &ticket, .summary = .{ .scope = .empty, .count = 0 } };
    const wheel_empty = reg.evaluateWheel(0, &empty_ctx);
    try std.testing.expectEqual(@as(usize, 3), wheel_empty.slot_count);
    try std.testing.expect(wheel_empty.slots[0].occupied and !wheel_empty.slots[0].capability.enabled);
    try std.testing.expectEqual(DisabledReason.no_selection, wheel_empty.slots[0].capability.reason);
    try std.testing.expect(!wheel_empty.slots[1].occupied);
    try std.testing.expect(wheel_empty.slots[2].occupied and !wheel_empty.slots[2].capability.enabled);

    // Single folder enables copy_path (slot 0) while keeping verify (slot 2) disabled with policy_denied.
    const folder_ctx: EvalContext = .{
        .view = &view,
        .ticket = &ticket,
        .summary = .{ .scope = .explicit_items, .count = 1, .folders = 1 },
    };
    const wheel_folder = reg.evaluateWheel(0, &folder_ctx);
    try std.testing.expect(wheel_folder.slots[0].capability.enabled);
    try std.testing.expect(!wheel_folder.slots[2].capability.enabled);
    try std.testing.expectEqual(DisabledReason.policy_denied, wheel_folder.slots[2].capability.reason);
}
