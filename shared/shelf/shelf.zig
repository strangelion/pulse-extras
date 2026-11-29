//! Smart Shelf shared pure-Zig interaction core.
//!
//! Aggregates the renderer-independent model, action registry, logical-DIP
//! geometry, bounded monotonic motion scheduler, and deterministic orthogonal
//! interaction reducer. No Win32, COM, shell, or cross-plugin ABI assumptions.
pub const model = @import("shelf_model");
pub const action = @import("shelf_action");
pub const geometry = @import("shelf_geometry");
pub const motion = @import("shelf_motion");
pub const reducer = @import("shelf_reducer");

const std = @import("std");
const abi = @import("pulse_abi");
const raw = @import("pulse_raw");

test "end-to-end headless shelf flow: tray snapshot -> wheel -> motion -> keyboard/pointer commit -> terminal drain" {
    const items = [_]raw.PulseTrayEntry{
        .{ .item_id = 1, .batch_id = 7, .size_bytes = 256, .path = abi.view("C:\\work\\report.pdf"), .name = abi.view("report.pdf") },
        .{ .item_id = 2, .batch_id = 7, .size_bytes = 0, .flags = model.ItemFlag.missing, .path = abi.view("C:\\work\\gone.pdf"), .name = abi.view("gone.pdf") },
    };
    const snap: raw.PulseTraySnapshot = .{
        .size = @sizeOf(raw.PulseTraySnapshot),
        .entry_count = items.len,
        .revision = 12,
        .total_bytes = 256,
        .entries = &items,
    };

    var view = try model.TrayView.fromRaw(std.testing.allocator, 1, &snap);
    defer view.deinit();
    const ticket = try model.SelectionTicket.latchWholeTray(1, 1, &view);

    var reg: action.Registry = .{};
    try reg.register(.{ .id = "shelf.copy_path", .label = "Copy path", .slot = 0, .level = 0, .risk = .clipboard });
    try reg.register(.{ .id = "shelf.refresh", .label = "Refresh", .slot = 1, .level = 0, .selection = .{ .allow_empty = true } });

    const r = try std.testing.allocator.create(reducer.Reducer);
    defer std.testing.allocator.destroy(r);
    r.init(.{ .sector_count = 6 });

    var sched: motion.Scheduler = .{};
    const display: geometry.DisplayMetrics = .{
        .work_area = .{ .left = 0, .top = 0, .right = 1920, .bottom = 1080 },
        .dpi = 144.0,
    };

    _ = r.applyControl(.{ .activate = 1 }, &view, &ticket, &reg, true);
    try std.testing.expectEqual(reducer.Surface.hidden, r.surface);
    try std.testing.expect(!sched.needsTimer());

    // Open wheel via shortcut and confirm via keyboard (same action IDs as mouse).
    const opened = r.applyControl(.{ .trigger_down = .{
        .button = .shortcut,
        .point_dip = .{ .x = 600, .y = 400 },
        .display = display,
        .now_ms = 1000,
    } }, &view, &ticket, &reg, true);
    try std.testing.expect(opened.wheel_opened);
    sched.openWheel(1000, r.owner_epoch, r.gesture_generation);
    try std.testing.expect(sched.needsTimer());

    // Keyboard select slot 0 and confirm even BEFORE open animation finishes (logical state is authoritative).
    const focus = r.applyControl(.{ .keyboard_focus_slot = 0 }, &view, &ticket, &reg, true);
    try std.testing.expect(focus.highlighted_changed);
    sched.setHighlight(true, 1016, r.owner_epoch, r.gesture_generation);

    const confirm = r.applyControl(.{ .keyboard_confirm = 1032 }, &view, &ticket, &reg, true);
    try std.testing.expectEqual(reducer.EffectKind.dispatch_action, confirm.kind);
    try std.testing.expectEqualStrings("shelf.copy_path", confirm.dispatch_action_id);
    sched.pulseConfirm(1032, r.owner_epoch, r.gesture_generation);
    sched.closeWheel(1032, r.owner_epoch, r.gesture_generation);

    // Advance past close fade: timer stops completely (zero idle animation frames).
    const final_frame = sched.advance(1300);
    try std.testing.expect(final_frame.close_completed);
    try std.testing.expect(!sched.needsTimer());

    // Progress coalescing (10 Hz) + immediate terminal publication + clean shutdown drain.
    const p1 = r.applyProgress(.{ .invocation_id = confirm.dispatch_invocation_id, .verified_bytes = 128, .total_bytes = 256, .now_ms = 1050 });
    try std.testing.expect(p1.visual_dirty); // unpublished accepted -> running publishes
    const p2 = r.applyProgress(.{ .invocation_id = confirm.dispatch_invocation_id, .verified_bytes = 256, .total_bytes = 256, .now_ms = 1080 });
    try std.testing.expect(p2.visual_dirty);

    const term = r.applyTerminal(action.ActionResult.withReason(confirm.dispatch_invocation_id, r.activity.generation, .completed, 1, ""));
    try std.testing.expect(term.visual_dirty);
    _ = r.applyControl(.mark_terminal_published, &view, &ticket, &reg, true);
    _ = r.applyControl(.begin_stop, &view, &ticket, &reg, true);
    try std.testing.expect(r.isDrained());
}

test "drag_target generation guard and DPI change invalidation" {
    const abi_view = abi.view("C:\\work\\a.txt");
    const items = [_]raw.PulseTrayEntry{.{ .item_id = 1, .path = abi_view, .name = abi.view("a.txt") }};
    const snap: raw.PulseTraySnapshot = .{ .size = @sizeOf(raw.PulseTraySnapshot), .entry_count = 1, .revision = 1, .entries = &items };
    var view = try model.TrayView.fromRaw(std.testing.allocator, 1, &snap);
    defer view.deinit();
    const ticket = try model.SelectionTicket.latchWholeTray(1, 1, &view);

    var reg: action.Registry = .{};
    try reg.register(.{ .id = "shelf.copy_path", .label = "Copy path", .slot = 0 });

    const r = try std.testing.allocator.create(reducer.Reducer);
    defer std.testing.allocator.destroy(r);
    r.init(.{ .sector_count = 6 });
    _ = r.applyControl(.{ .activate = 1 }, &view, &ticket, &reg, true);

    // Drag enter gen 1 -> drag enter gen 2 -> stale drag leave gen 1 must NOT exit drag_target.
    _ = r.applyControl(.{ .drag_enter = 1 }, &view, &ticket, &reg, true);
    try std.testing.expectEqual(reducer.Surface.drag_target, r.surface);
    _ = r.applyControl(.{ .drag_enter = 2 }, &view, &ticket, &reg, true);
    _ = r.applyControl(.{ .drag_leave = 1 }, &view, &ticket, &reg, true);
    try std.testing.expectEqual(reducer.Surface.drag_target, r.surface);
    _ = r.applyControl(.{ .drag_leave = 2 }, &view, &ticket, &reg, true);
    try std.testing.expectEqual(reducer.Surface.hidden, r.surface);

    // DPI change retires an open wheel cleanly.
    const disp: geometry.DisplayMetrics = .{ .work_area = .{ .left = 0, .top = 0, .right = 1920, .bottom = 1080 }, .dpi = 96.0 };
    _ = r.applyControl(.{ .trigger_down = .{ .button = .secondary, .point_dip = .{ .x = 500, .y = 500 }, .display = disp, .now_ms = 10 } }, &view, &ticket, &reg, true);
    try std.testing.expectEqual(reducer.Gesture.wheel_open, r.gesture);
    const dpi_ev = r.applyControl(.dpi_or_display_changed, &view, &ticket, &reg, true);
    try std.testing.expect(dpi_ev.wheel_closed);
    try std.testing.expectEqual(reducer.CancelReason.dpi_change, dpi_ev.cancel_reason.?);
    try std.testing.expectEqual(reducer.Gesture.idle, r.gesture);
}
