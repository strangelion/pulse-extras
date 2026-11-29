//! Deterministic orthogonal Smart Shelf interaction state machine.
//!
//! Orthogonal state dimensions:
//! - `Lifecycle`: inactive -> active -> stopping -> drained
//! - `Gesture`:   idle -> armed -> wheel_open -> highlighted -> committing / cancelled -> idle
//! - `Surface`:   hidden -> compact -> expanded (plus temporary drag_target mode)
//! - `Task`:      own-provider activity (admitted -> running -> cancelling -> terminal -> published)
//!
//! Pure Zig with no OS or Win32 calls. Uses fake monotonic timestamps in tests
//! and enforces paired down/up input ownership, bounded 32-event control queue
//! with latest-only pointer/progress coalescing, and out-of-band cancel/terminal
//! retention so control overflow never drops cancellation or completion.
const std = @import("std");
const model = @import("shelf_model");
const action = @import("shelf_action");
const geometry = @import("shelf_geometry");

pub const max_control_events: usize = 32;
pub const max_pages: u8 = action.max_levels;

pub const Lifecycle = enum {
    inactive,
    active,
    stopping,
    drained,
};

pub const Gesture = enum {
    idle,
    armed,
    wheel_open,
    highlighted,
    committing,
    cancelled,
};

pub const Surface = enum {
    hidden,
    compact,
    expanded,
    drag_target,
};

pub const InputButton = enum(u8) {
    primary = 0,
    secondary = 1,
    middle = 2,
    shortcut = 3,
};

pub const InputDisposition = enum {
    pass_through,
    swallowed,
};

/// Paired down/up suppression ledger.
/// A swallowed down requires its matching up to be swallowed by the same owner
/// (even if the wheel closed mid-gesture); unmatched releases are never swallowed.
pub const InputLedger = struct {
    swallowed_down: [4]bool = @splat(false),

    pub fn recordSwallowedDown(self: *InputLedger, button: InputButton) void {
        self.swallowed_down[@backingInt(button)] = true;
    }

    pub fn consumeUp(self: *InputLedger, button: InputButton) InputDisposition {
        const idx = @backingInt(button);
        if (self.swallowed_down[idx]) {
            self.swallowed_down[idx] = false;
            return .swallowed;
        }
        return .pass_through;
    }

    pub fn hasPendingRelease(self: *const InputLedger) bool {
        for (self.swallowed_down) |down| if (down) return true;
        return false;
    }
};

pub const ProgressUpdate = struct {
    invocation_id: u64 = 0,
    generation: u64 = 0,
    verified_bytes: u64 = 0,
    total_bytes: ?u64 = null,
    cancellable: bool = false,
    now_ms: u64 = 0,
};

pub const ControlEvent = union(enum) {
    activate: u64, // owner_epoch
    begin_stop,
    toggle_compact,
    toggle_expanded,
    hide_surface,
    drag_enter: u64, // drop_generation
    drag_leave: u64, // drop_generation
    trigger_down: struct {
        button: InputButton,
        point_dip: geometry.Point,
        display: geometry.DisplayMetrics,
        now_ms: u64,
        fullscreen_blocked: bool = false,
    },
    trigger_up: struct {
        button: InputButton,
        point_dip: geometry.Point,
        now_ms: u64,
    },
    scroll: i32,
    keyboard_focus_slot: u8,
    keyboard_confirm: u64, // now_ms
    explicit_action: struct {
        action_id: []const u8,
        now_ms: u64,
    },
    cancel_gesture: CancelReason,
    tray_revision_changed: u64,
    dpi_or_display_changed,
    mark_terminal_published,
};

pub const CancelReason = enum {
    escape,
    cancel_mode,
    capture_loss,
    window_deactivated,
    dead_zone_release,
    gap_or_outside_release,
    disabled_slot_release,
    stale_context,
    dpi_change,
    fullscreen_blocked,
    shutdown,
    overflow,
};

pub const EffectKind = enum {
    none,
    dispatch_action,
    request_task_cancel,
    refused_intent,
};

pub const Effect = struct {
    kind: EffectKind = .none,
    disposition: InputDisposition = .pass_through,
    layout_changed: bool = false,
    visual_dirty: bool = false,
    wheel_opened: bool = false,
    wheel_closed: bool = false,
    highlighted_changed: bool = false,
    confirmed: bool = false,
    cancel_reason: ?CancelReason = null,
    refusal_reason: action.DisabledReason = .none,
    dispatch_invocation_id: u64 = 0,
    dispatch_action_id: []const u8 = "",
    cancel_invocation_id: u64 = 0,
};

/// Bounded 32-event control ring + latest-only coalesced pointer/progress slots
/// + out-of-band cancel and terminal slots (never dropped on queue overflow).
pub const EventQueue = struct {
    ring: [max_control_events]ControlEvent = undefined,
    head: usize = 0,
    len: usize = 0,
    overflow_count: u32 = 0,

    latest_pointer: ?struct {
        point_dip: geometry.Point,
        now_ms: u64,
    } = null,
    latest_progress: ?ProgressUpdate = null,

    // Out-of-band priority slots: never dropped even when `ring` is full.
    pending_cancel: ?CancelReason = null,
    pending_task_cancel: bool = false,
    pending_terminal: ?action.ActionResult = null,

    pub fn pushControl(self: *EventQueue, event: ControlEvent) error{QueueFull}!void {
        if (self.len >= max_control_events) {
            self.overflow_count +|= 1;
            return error.QueueFull;
        }
        const tail = (self.head + self.len) % max_control_events;
        self.ring[tail] = event;
        self.len += 1;
    }

    pub fn popControl(self: *EventQueue) ?ControlEvent {
        if (self.len == 0) return null;
        const ev = self.ring[self.head];
        self.head = (self.head + 1) % max_control_events;
        self.len -= 1;
        return ev;
    }

    pub fn setPointer(self: *EventQueue, point_dip: geometry.Point, now_ms: u64) void {
        self.latest_pointer = .{ .point_dip = point_dip, .now_ms = now_ms };
    }

    pub fn setProgress(self: *EventQueue, update: ProgressUpdate) void {
        self.latest_progress = update;
    }

    pub fn setCancel(self: *EventQueue, reason: CancelReason, cancel_task: bool) void {
        self.pending_cancel = reason;
        if (cancel_task) self.pending_task_cancel = true;
    }

    pub fn setTerminal(self: *EventQueue, result: action.ActionResult) void {
        self.pending_terminal = result;
    }

    pub fn hasPending(self: *const EventQueue) bool {
        return self.pending_cancel != null or self.pending_task_cancel or self.pending_terminal != null or
            self.len > 0 or self.latest_pointer != null or self.latest_progress != null;
    }
};

/// Owner-thread Smart Shelf interaction controller state.
/// Allocate inside heap-owned `Instance`; never return by value on owner stack.
pub const Reducer = struct {
    lifecycle: Lifecycle = .inactive,
    gesture: Gesture = .idle,
    surface: Surface = .hidden,
    pre_drag_surface: Surface = .hidden,

    owner_epoch: u64 = 0,
    surface_generation: u64 = 0,
    gesture_generation: u64 = 0,
    drop_generation: u64 = 0,
    next_invocation_id: u64 = 1,

    wheel_config: geometry.WheelConfig = .{ .sector_count = 6 },
    wheel_level: u8 = 0,
    wheel_layout: ?geometry.WheelLayout = null,
    list_fallback_rect: ?geometry.Rect = null,
    wheel_view: action.WheelLevelView = .{},
    highlighted_slot: ?u8 = null,
    fresh_move_satisfied: bool = true,
    committed_in_gesture: bool = false,
    trigger_button: ?InputButton = null,

    latched_ticket: model.SelectionTicket = .{},
    activity: model.Activity = .{},
    active_request_action_id: []const u8 = "",
    active_request_invocation_id: u64 = 0,

    ledger: InputLedger = .{},
    queue: EventQueue = .{},

    pub fn init(self: *Reducer, config: geometry.WheelConfig) void {
        self.* = .{ .wheel_config = config };
    }

    pub fn isDrained(self: *const Reducer) bool {
        return self.lifecycle == .drained;
    }

    pub fn hasActiveTask(self: *const Reducer) bool {
        return self.activity.phase.isActive();
    }

    pub fn needsTaskDrain(self: *const Reducer) bool {
        return self.activity.phase.isActive() or (self.activity.phase.isTerminal() and !self.activity.published);
    }

    fn checkDrainTransition(self: *Reducer) void {
        if (self.lifecycle == .stopping and !self.needsTaskDrain()) {
            self.lifecycle = .drained;
        }
    }

    fn retireGesture(self: *Reducer, reason: CancelReason, effect: *Effect) void {
        const was_open = self.gesture == .wheel_open or self.gesture == .highlighted or self.gesture == .armed or self.gesture == .committing;
        self.gesture = .cancelled;
        self.gesture_generation += 1;
        self.wheel_layout = null;
        self.list_fallback_rect = null;
        self.highlighted_slot = null;
        self.trigger_button = null;
        self.fresh_move_satisfied = true;
        self.committed_in_gesture = false;
        self.gesture = .idle;
        if (was_open) {
            effect.wheel_closed = true;
            effect.visual_dirty = true;
            effect.cancel_reason = reason;
        }
    }

    fn refreshWheelCapabilities(
        self: *Reducer,
        view: *const model.TrayView,
        registry: *const action.Registry,
        provider_ready: bool,
    ) void {
        const summary = self.latched_ticket.summarize(view);
        const eval_ctx: action.EvalContext = .{
            .view = view,
            .ticket = &self.latched_ticket,
            .summary = summary,
            .busy = self.activity.phase.isActive(),
            .provider_ready = provider_ready,
        };
        self.wheel_view = registry.evaluateWheel(self.wheel_level, &eval_ctx);
    }

    fn commitActionId(
        self: *Reducer,
        action_id: []const u8,
        view: *const model.TrayView,
        registry: *const action.Registry,
        provider_ready: bool,
        now_ms: u64,
        effect: *Effect,
    ) void {
        if (self.lifecycle != .active) {
            effect.kind = .refused_intent;
            effect.refusal_reason = .stale_context;
            return;
        }
        if (self.activity.phase.isActive()) {
            effect.kind = .refused_intent;
            effect.refusal_reason = .busy;
            return;
        }
        const desc = registry.find(action_id) orelse {
            effect.kind = .refused_intent;
            effect.refusal_reason = .provider_unavailable;
            return;
        };

        // Revalidate selection unless the action explicitly allows an empty selection.
        var summary: model.SelectionSummary = .{ .scope = .empty, .overflowed = view.isOverflowed() };
        if (self.latched_ticket.count == 0 or self.latched_ticket.scope == .empty) {
            if (!desc.selection.allow_empty) {
                effect.kind = .refused_intent;
                effect.refusal_reason = if (view.isOverflowed()) .overflow_selection else .no_selection;
                return;
            }
        } else {
            summary = self.latched_ticket.revalidateForSurface(self.owner_epoch, self.surface_generation, view) catch |err| {
                effect.kind = .refused_intent;
                effect.refusal_reason = switch (err) {
                    error.StaleEpoch, error.StaleRevision, error.StaleSurface => .stale_context,
                    error.OverflowSelection => .overflow_selection,
                    error.EmptySelection => .no_selection,
                    error.MissingOrInFlightItem => .missing_or_in_flight,
                };
                return;
            };
        }

        const eval_ctx: action.EvalContext = .{
            .view = view,
            .ticket = &self.latched_ticket,
            .summary = summary,
            .busy = false,
            .provider_ready = provider_ready,
        };
        const cap = registry.evaluateAction(desc, &eval_ctx);
        if (!cap.enabled) {
            effect.kind = .refused_intent;
            effect.refusal_reason = cap.reason;
            return;
        }

        const inv_id = self.next_invocation_id;
        self.next_invocation_id += 1;
        self.active_request_invocation_id = inv_id;
        self.active_request_action_id = desc.id;
        self.activity = .{
            .task_id = inv_id,
            .generation = self.gesture_generation,
            .phase = .accepted,
            .verified_bytes = 0,
            .total_bytes = null,
            .cancellable = true,
            .published = false,
            .last_visual_publish_ms = now_ms,
        };
        effect.kind = .dispatch_action;
        effect.dispatch_invocation_id = inv_id;
        effect.dispatch_action_id = desc.id;
        effect.confirmed = true;
        effect.visual_dirty = true;
    }

    /// Process a single control event synchronously.
    pub fn applyControl(
        self: *Reducer,
        event: ControlEvent,
        view: *const model.TrayView,
        selection: *const model.SelectionTicket,
        registry: *const action.Registry,
        provider_ready: bool,
    ) Effect {
        var effect: Effect = .{};
        switch (event) {
            .activate => |epoch| {
                self.owner_epoch = epoch;
                self.surface_generation += 1;
                self.gesture_generation += 1;
                self.lifecycle = .active;
                self.gesture = .idle;
                // Default-off: activation never auto-opens an overlay surface.
                self.surface = .hidden;
                effect.visual_dirty = true;
            },
            .begin_stop => {
                self.lifecycle = .stopping;
                self.surface = .hidden;
                self.surface_generation += 1;
                self.retireGesture(.shutdown, &effect);
                if (self.activity.phase.isActive() and self.activity.phase != .cancelling) {
                    self.activity.phase = .cancelling;
                    effect.kind = .request_task_cancel;
                    effect.cancel_invocation_id = self.activity.task_id;
                }
                self.checkDrainTransition();
                effect.visual_dirty = true;
            },
            .toggle_compact => {
                if (self.lifecycle != .active) {
                    effect.kind = .refused_intent;
                    effect.refusal_reason = .stale_context;
                    return effect;
                }
                self.surface = if (self.surface == .hidden) .compact else .hidden;
                self.surface_generation += 1;
                effect.layout_changed = true;
                effect.visual_dirty = true;
            },
            .toggle_expanded => {
                if (self.lifecycle != .active) {
                    effect.kind = .refused_intent;
                    effect.refusal_reason = .stale_context;
                    return effect;
                }
                self.surface = if (self.surface == .expanded) .compact else .expanded;
                self.surface_generation += 1;
                effect.layout_changed = true;
                effect.visual_dirty = true;
            },
            .hide_surface => {
                self.surface = .hidden;
                self.surface_generation += 1;
                self.retireGesture(.cancel_mode, &effect);
                effect.visual_dirty = true;
            },
            .drag_enter => |gen| {
                if (self.lifecycle != .active) return effect;
                self.drop_generation = gen;
                if (self.surface != .drag_target) self.pre_drag_surface = self.surface;
                self.surface = .drag_target;
                effect.visual_dirty = true;
            },
            .drag_leave => |gen| {
                // Only matching generation clears drag_target (prevents stale DragLeave race).
                if (self.surface == .drag_target and gen == self.drop_generation) {
                    self.surface = self.pre_drag_surface;
                    effect.visual_dirty = true;
                }
            },
            .trigger_down => |ev| {
                if (self.lifecycle != .active or ev.fullscreen_blocked) {
                    effect.disposition = .pass_through;
                    if (ev.fullscreen_blocked) effect.cancel_reason = .fullscreen_blocked;
                    return effect;
                }
                if (self.gesture != .idle) {
                    // Reject reentrant trigger while a gesture is already active.
                    effect.disposition = .pass_through;
                    return effect;
                }
                const presentation = geometry.WheelLayout.compute(ev.point_dip, ev.display, self.wheel_config) catch {
                    effect.disposition = .pass_through;
                    return effect;
                };
                self.gesture_generation += 1;
                self.wheel_level = 0;
                self.highlighted_slot = null;
                self.committed_in_gesture = false;
                self.trigger_button = ev.button;
                self.latched_ticket = selection.*;
                self.refreshWheelCapabilities(view, registry, provider_ready);

                switch (presentation) {
                    .wheel => |layout| {
                        self.wheel_layout = layout;
                        self.list_fallback_rect = null;
                        self.fresh_move_satisfied = !layout.requires_fresh_move;
                    },
                    .list_fallback => |rect| {
                        self.wheel_layout = null;
                        self.list_fallback_rect = rect;
                        self.fresh_move_satisfied = false;
                    },
                }
                self.gesture = .wheel_open;
                self.ledger.recordSwallowedDown(ev.button);
                effect.disposition = .swallowed;
                effect.wheel_opened = true;
                effect.layout_changed = true;
                effect.visual_dirty = true;
            },
            .trigger_up => |ev| {
                // Always pair a previously swallowed down with its up, even if closed!
                effect.disposition = self.ledger.consumeUp(ev.button);
                if (self.gesture != .wheel_open and self.gesture != .highlighted) return effect;
                if (self.trigger_button != ev.button) return effect;
                if (self.committed_in_gesture) {
                    self.retireGesture(.cancel_mode, &effect);
                    return effect;
                }
                const layout = self.wheel_layout orelse {
                    self.retireGesture(.cancel_mode, &effect);
                    return effect;
                };
                if (!self.fresh_move_satisfied) {
                    self.retireGesture(.dead_zone_release, &effect);
                    return effect;
                }
                // Re-evaluate capabilities at commit time against current view.
                self.refreshWheelCapabilities(view, registry, provider_ready);
                const enabled = self.wheel_view.enabledMask();
                const hit = layout.exactHit(ev.point_dip);
                switch (hit) {
                    .dead_zone => self.retireGesture(.dead_zone_release, &effect),
                    .gap, .outside => self.retireGesture(.gap_or_outside_release, &effect),
                    .sector => |slot| {
                        if (slot >= geometry.max_sectors or !enabled[slot]) {
                            self.retireGesture(.disabled_slot_release, &effect);
                            return effect;
                        }
                        const action_id = self.wheel_view.slots[slot].action_id;
                        self.gesture = .committing;
                        self.committed_in_gesture = true;
                        self.commitActionId(action_id, view, registry, provider_ready, ev.now_ms, &effect);
                        // Retire gesture immediately after at-most-once commit attempt.
                        self.wheel_layout = null;
                        self.highlighted_slot = null;
                        self.trigger_button = null;
                        self.gesture = .idle;
                        self.gesture_generation += 1;
                        effect.wheel_closed = true;
                    },
                }
            },
            .scroll => |delta| {
                // Ordinary scroll passes through untouched whenever wheel is closed.
                if (self.gesture != .wheel_open and self.gesture != .highlighted) {
                    effect.disposition = .pass_through;
                    return effect;
                }
                // Wheel open: scroll navigates levels only, NEVER executes an action.
                effect.disposition = .swallowed;
                if (delta != 0 and max_pages > 1) {
                    self.wheel_level = if (self.wheel_level == 0) 1 else 0;
                    self.highlighted_slot = null;
                    self.fresh_move_satisfied = false;
                    self.refreshWheelCapabilities(view, registry, provider_ready);
                    effect.visual_dirty = true;
                }
            },
            .keyboard_focus_slot => |slot| {
                if (self.lifecycle != .active) return effect;
                if (self.gesture != .wheel_open and self.gesture != .highlighted) return effect;
                self.refreshWheelCapabilities(view, registry, provider_ready);
                if (slot < geometry.max_sectors and self.wheel_view.slots[slot].occupied and self.wheel_view.slots[slot].capability.enabled) {
                    self.highlighted_slot = slot;
                    self.fresh_move_satisfied = true;
                    self.gesture = .highlighted;
                    effect.highlighted_changed = true;
                    effect.visual_dirty = true;
                }
            },
            .keyboard_confirm => |now_ms| {
                if (self.lifecycle != .active) return effect;
                if (self.gesture != .highlighted or self.committed_in_gesture) return effect;
                const slot = self.highlighted_slot orelse return effect;
                self.refreshWheelCapabilities(view, registry, provider_ready);
                if (slot >= geometry.max_sectors or !self.wheel_view.slots[slot].capability.enabled) {
                    self.retireGesture(.disabled_slot_release, &effect);
                    return effect;
                }
                self.gesture = .committing;
                self.committed_in_gesture = true;
                self.commitActionId(self.wheel_view.slots[slot].action_id, view, registry, provider_ready, now_ms, &effect);
                self.wheel_layout = null;
                self.highlighted_slot = null;
                self.trigger_button = null;
                self.gesture = .idle;
                self.gesture_generation += 1;
                effect.wheel_closed = true;
            },
            .explicit_action => |ev| {
                self.latched_ticket = selection.*;
                self.commitActionId(ev.action_id, view, registry, provider_ready, ev.now_ms, &effect);
            },
            .cancel_gesture => |reason| {
                self.retireGesture(reason, &effect);
            },
            .tray_revision_changed => |new_rev| {
                // Stale selection during open wheel invalidates gesture safely.
                if ((self.gesture == .wheel_open or self.gesture == .highlighted) and
                    self.latched_ticket.count > 0 and self.latched_ticket.snapshot_revision != new_rev)
                {
                    self.retireGesture(.stale_context, &effect);
                }
                effect.visual_dirty = true;
            },
            .dpi_or_display_changed => {
                self.surface_generation += 1;
                self.retireGesture(.dpi_change, &effect);
                effect.layout_changed = true;
                effect.visual_dirty = true;
            },
            .mark_terminal_published => {
                if (self.activity.phase.isTerminal()) {
                    self.activity.published = true;
                    self.checkDrainTransition();
                    effect.visual_dirty = true;
                }
            },
        }
        return effect;
    }

    /// Apply a coalesced pointer move (hover highlight ONLY — never commits!).
    pub fn applyPointerMove(
        self: *Reducer,
        point_dip: geometry.Point,
        view: *const model.TrayView,
        registry: *const action.Registry,
        provider_ready: bool,
    ) Effect {
        var effect: Effect = .{};
        if (self.lifecycle != .active) return effect;
        if (self.gesture != .wheel_open and self.gesture != .highlighted) return effect;
        const layout = self.wheel_layout orelse return effect;

        // Require actual intentional movement away from clamped invocation point.
        if (!self.fresh_move_satisfied) {
            const dx = point_dip.x - layout.invocation.x;
            const dy = point_dip.y - layout.invocation.y;
            if (dx * dx + dy * dy < 16.0) return effect; // >= 4 DIP intentional move
            self.fresh_move_satisfied = true;
        }

        self.refreshWheelCapabilities(view, registry, provider_ready);
        const enabled = self.wheel_view.enabledMask();
        const hit = layout.hoverHit(point_dip, self.highlighted_slot, enabled);
        const next_slot: ?u8 = switch (hit) {
            .sector => |slot| if (slot < geometry.max_sectors and enabled[slot]) slot else null,
            else => null,
        };
        if (next_slot != self.highlighted_slot) {
            self.highlighted_slot = next_slot;
            self.gesture = if (next_slot != null) .highlighted else .wheel_open;
            effect.highlighted_changed = true;
            effect.visual_dirty = true;
        }
        return effect;
    }

    /// Apply coalesced own-task progress (ignores stale task IDs).
    pub fn applyProgress(self: *Reducer, update: ProgressUpdate) Effect {
        var effect: Effect = .{};
        if (!self.activity.phase.isActive() or update.invocation_id != self.activity.task_id) return effect;
        if (self.activity.phase == .accepted) self.activity.phase = .running;
        self.activity.verified_bytes = update.verified_bytes;
        self.activity.total_bytes = update.total_bytes;
        self.activity.cancellable = update.cancellable;
        if (self.activity.shouldPublishVisual(update.now_ms)) {
            self.activity.last_visual_publish_ms = update.now_ms;
            effect.visual_dirty = true;
        }
        return effect;
    }

    /// Apply terminal result from own provider. Retained unpublished until UI acknowledges.
    pub fn applyTerminal(self: *Reducer, result: action.ActionResult) Effect {
        var effect: Effect = .{};
        if (result.invocation_id == 0 or result.invocation_id != self.activity.task_id) return effect;
        if (self.activity.phase.isTerminal()) return effect; // ignore duplicate terminal
        self.activity.phase = switch (result.outcome) {
            .completed => .completed,
            .partial => .partial,
            .uncertain => .uncertain,
            .failed => .failed,
            .cancelled => .cancelled,
        };
        self.activity.cancellable = false;
        self.activity.published = false;
        self.activity.setFailure(result.reason());
        effect.visual_dirty = true;
        return effect;
    }

    /// Drain out-of-band priority slots first (cancel, terminal), then queued
    /// control events, then coalesced pointer/progress.
    pub fn drainQueue(
        self: *Reducer,
        view: *const model.TrayView,
        selection: *const model.SelectionTicket,
        registry: *const action.Registry,
        provider_ready: bool,
    ) Effect {
        var combined: Effect = .{};

        if (self.queue.pending_cancel) |reason| {
            self.queue.pending_cancel = null;
            const e = self.applyControl(.{ .cancel_gesture = reason }, view, selection, registry, provider_ready);
            mergeEffect(&combined, e);
        }
        if (self.queue.pending_task_cancel) {
            self.queue.pending_task_cancel = false;
            if (self.activity.phase.isActive() and self.activity.phase != .cancelling) {
                self.activity.phase = .cancelling;
                combined.kind = .request_task_cancel;
                combined.cancel_invocation_id = self.activity.task_id;
                combined.visual_dirty = true;
            }
        }
        if (self.queue.pending_terminal) |res| {
            self.queue.pending_terminal = null;
            const e = self.applyTerminal(res);
            mergeEffect(&combined, e);
        }
        while (self.queue.popControl()) |ev| {
            const e = self.applyControl(ev, view, selection, registry, provider_ready);
            mergeEffect(&combined, e);
        }
        if (self.queue.latest_pointer) |ptr| {
            self.queue.latest_pointer = null;
            const e = self.applyPointerMove(ptr.point_dip, view, registry, provider_ready);
            mergeEffect(&combined, e);
        }
        if (self.queue.latest_progress) |prog| {
            self.queue.latest_progress = null;
            const e = self.applyProgress(prog);
            mergeEffect(&combined, e);
        }
        return combined;
    }
};

fn mergeEffect(dst: *Effect, src: Effect) void {
    if (src.kind != .none) {
        dst.kind = src.kind;
        dst.refusal_reason = src.refusal_reason;
        if (src.dispatch_invocation_id != 0) {
            dst.dispatch_invocation_id = src.dispatch_invocation_id;
            dst.dispatch_action_id = src.dispatch_action_id;
        }
        if (src.cancel_invocation_id != 0) {
            dst.cancel_invocation_id = src.cancel_invocation_id;
        }
    }
    if (src.disposition == .swallowed) dst.disposition = .swallowed;
    dst.layout_changed = dst.layout_changed or src.layout_changed;
    dst.visual_dirty = dst.visual_dirty or src.visual_dirty;
    dst.wheel_opened = dst.wheel_opened or src.wheel_opened;
    dst.wheel_closed = dst.wheel_closed or src.wheel_closed;
    dst.highlighted_changed = dst.highlighted_changed or src.highlighted_changed;
    dst.confirmed = dst.confirmed or src.confirmed;
    if (src.cancel_reason != null) dst.cancel_reason = src.cancel_reason;
}

const TestFixture = struct {
    view: model.TrayView,
    ticket: model.SelectionTicket,
    registry: action.Registry = .{},
    reducer: Reducer = .{},
    display: geometry.DisplayMetrics = .{
        .work_area = .{ .left = 0, .top = 0, .right = 1920, .bottom = 1080 },
        .dpi = 96.0,
    },

    fn init(allocator: std.mem.Allocator) !TestFixture {
        const abi = @import("pulse_abi");
        const raw = @import("pulse_raw");
        const items = [_]raw.PulseTrayEntry{
            .{ .item_id = 101, .batch_id = 1, .size_bytes = 128, .path = abi.view("C:\\work\\doc.txt"), .name = abi.view("doc.txt") },
        };
        const snap: raw.PulseTraySnapshot = .{
            .size = @sizeOf(raw.PulseTraySnapshot),
            .entry_count = 1,
            .revision = 4,
            .total_bytes = 128,
            .entries = &items,
        };
        var view = try model.TrayView.fromRaw(allocator, 1, &snap);
        errdefer view.deinit();
        const ticket = try model.SelectionTicket.latchWholeTray(1, 1, &view);

        var reg: action.Registry = .{};
        try reg.register(.{
            .id = "shelf.copy_path",
            .label = "Copy path",
            .slot = 0,
            .level = 0,
            .risk = .clipboard,
        });
        try reg.register(.{
            .id = "shelf.folder_only",
            .label = "Folder only",
            .slot = 1,
            .level = 0,
            .selection = .{ .allow_single_file = false, .allow_single_folder = true, .allow_multiple = false },
        });
        try reg.register(.{
            .id = "shelf.refresh",
            .label = "Refresh",
            .slot = 0,
            .level = 1,
            .selection = .{ .allow_empty = true },
        });

        var r: Reducer = .{};
        r.init(.{ .sector_count = 6 });
        _ = r.applyControl(.{ .activate = 1 }, &view, &ticket, &reg, true);
        return .{ .view = view, .ticket = ticket, .registry = reg, .reducer = r };
    }

    fn deinit(self: *TestFixture) void {
        self.view.deinit();
    }
};

test "paired down/up ledger swallows matching up after Esc and never swallows unmatched up" {
    var f = try TestFixture.init(std.testing.allocator);
    defer f.deinit();

    // Unmatched release is passed through.
    const unmatched = f.reducer.applyControl(.{ .trigger_up = .{ .button = .middle, .point_dip = .{ .x = 500, .y = 500 }, .now_ms = 10 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(InputDisposition.pass_through, unmatched.disposition);

    // Open wheel via middle button.
    const down = f.reducer.applyControl(.{ .trigger_down = .{ .button = .middle, .point_dip = .{ .x = 500, .y = 500 }, .display = f.display, .now_ms = 20 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(InputDisposition.swallowed, down.disposition);
    try std.testing.expect(down.wheel_opened);
    try std.testing.expectEqual(Gesture.wheel_open, f.reducer.gesture);

    // Escape closes wheel immediately without committing.
    const esc = f.reducer.applyControl(.{ .cancel_gesture = .escape }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expect(esc.wheel_closed);
    try std.testing.expectEqual(Gesture.idle, f.reducer.gesture);

    // Matching middle-up is STILL swallowed by the same input owner, with no commit.
    const up = f.reducer.applyControl(.{ .trigger_up = .{ .button = .middle, .point_dip = .{ .x = 500, .y = 420 }, .now_ms = 30 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(InputDisposition.swallowed, up.disposition);
    try std.testing.expectEqual(EffectKind.none, up.kind);

    // Duplicate second release is unmatched and passed through.
    const dup = f.reducer.applyControl(.{ .trigger_up = .{ .button = .middle, .point_dip = .{ .x = 500, .y = 420 }, .now_ms = 40 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(InputDisposition.pass_through, dup.disposition);
}

test "hover never commits, valid release commits at most once, dead zone/disabled/scroll behave strictly" {
    var f = try TestFixture.init(std.testing.allocator);
    defer f.deinit();

    // Closed wheel: scroll passes through untouched.
    const closed_scroll = f.reducer.applyControl(.{ .scroll = 1 }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(InputDisposition.pass_through, closed_scroll.disposition);

    // Open wheel at (500, 500).
    _ = f.reducer.applyControl(.{ .trigger_down = .{ .button = .secondary, .point_dip = .{ .x = 500, .y = 500 }, .display = f.display, .now_ms = 100 } }, &f.view, &f.ticket, &f.registry, true);

    // Hovering sector 0 (North: 500, 420) highlights ONLY and never dispatches.
    const hover = f.reducer.applyPointerMove(.{ .x = 500, .y = 420 }, &f.view, &f.registry, true);
    try std.testing.expectEqual(EffectKind.none, hover.kind);
    try std.testing.expectEqual(@as(?u8, 0), f.reducer.highlighted_slot);
    try std.testing.expectEqual(Gesture.highlighted, f.reducer.gesture);

    // Release on sector 0 commits exactly once.
    const commit = f.reducer.applyControl(.{ .trigger_up = .{ .button = .secondary, .point_dip = .{ .x = 500, .y = 420 }, .now_ms = 120 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.dispatch_action, commit.kind);
    try std.testing.expectEqualStrings("shelf.copy_path", commit.dispatch_action_id);
    try std.testing.expect(commit.wheel_closed);
    try std.testing.expectEqual(Gesture.idle, f.reducer.gesture);

    // Complete and publish the task before testing another gesture.
    _ = f.reducer.applyTerminal(action.ActionResult.withReason(commit.dispatch_invocation_id, f.reducer.activity.generation, .completed, 1, ""));
    _ = f.reducer.applyControl(.mark_terminal_published, &f.view, &f.ticket, &f.registry, true);

    // Reopen and release in dead zone -> cancels with no dispatch.
    _ = f.reducer.applyControl(.{ .trigger_down = .{ .button = .secondary, .point_dip = .{ .x = 500, .y = 500 }, .display = f.display, .now_ms = 200 } }, &f.view, &f.ticket, &f.registry, true);
    const dead = f.reducer.applyControl(.{ .trigger_up = .{ .button = .secondary, .point_dip = .{ .x = 500, .y = 500 }, .now_ms = 210 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.none, dead.kind);
    try std.testing.expectEqual(CancelReason.dead_zone_release, dead.cancel_reason.?);

    // Reopen, scroll switches page without executing, release on disabled slot 1 cancels.
    _ = f.reducer.applyControl(.{ .trigger_down = .{ .button = .secondary, .point_dip = .{ .x = 500, .y = 500 }, .display = f.display, .now_ms = 300 } }, &f.view, &f.ticket, &f.registry, true);
    const open_scroll = f.reducer.applyControl(.{ .scroll = 1 }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(InputDisposition.swallowed, open_scroll.disposition);
    try std.testing.expectEqual(EffectKind.none, open_scroll.kind);
    try std.testing.expectEqual(@as(u8, 1), f.reducer.wheel_level);
    // Scroll back to level 0, move to satisfy fresh_move, release on disabled slot 1 (330 deg).
    _ = f.reducer.applyControl(.{ .scroll = -1 }, &f.view, &f.ticket, &f.registry, true);
    const rad330 = 330.0 * (std.math.pi / 180.0);
    const s1_pt: geometry.Point = .{ .x = 500 + 80 * @cos(rad330), .y = 500 + 80 * @sin(rad330) };
    _ = f.reducer.applyPointerMove(s1_pt, &f.view, &f.registry, true);
    const dis = f.reducer.applyControl(.{ .trigger_up = .{ .button = .secondary, .point_dip = s1_pt, .now_ms = 320 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.none, dis.kind);
    try std.testing.expectEqual(CancelReason.disabled_slot_release, dis.cancel_reason.?);
}

test "clamped edge open requires fresh move before commit, and stale tray revision cancels gesture" {
    var f = try TestFixture.init(std.testing.allocator);
    defer f.deinit();

    // Open right at top-left edge (5, 5): layout clamps center to (128, 128), requires_fresh_move = true.
    _ = f.reducer.applyControl(.{ .trigger_down = .{ .button = .secondary, .point_dip = .{ .x = 5, .y = 5 }, .display = f.display, .now_ms = 10 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expect(!f.reducer.fresh_move_satisfied);
    // Immediate release without moving cancels instead of misfiring a sector.
    const immediate = f.reducer.applyControl(.{ .trigger_up = .{ .button = .secondary, .point_dip = .{ .x = 128, .y = 48 }, .now_ms = 15 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.none, immediate.kind);

    // Open normally, then tray revision changes -> gesture is retired cleanly.
    _ = f.reducer.applyControl(.{ .trigger_down = .{ .button = .secondary, .point_dip = .{ .x = 500, .y = 500 }, .display = f.display, .now_ms = 50 } }, &f.view, &f.ticket, &f.registry, true);
    const stale = f.reducer.applyControl(.{ .tray_revision_changed = 999 }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expect(stale.wheel_closed);
    try std.testing.expectEqual(CancelReason.stale_context, stale.cancel_reason.?);
}

test "bounded control queue overflow refuses new intents without dropping out-of-band cancel or terminal" {
    var f = try TestFixture.init(std.testing.allocator);
    defer f.deinit();

    // Dispatch an active task via explicit action.
    const started = f.reducer.applyControl(.{ .explicit_action = .{ .action_id = "shelf.copy_path", .now_ms = 10 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.dispatch_action, started.kind);

    // Saturate the 32-slot control queue.
    for (0..max_control_events) |_| {
        try f.reducer.queue.pushControl(.toggle_compact);
    }
    try std.testing.expectError(error.QueueFull, f.reducer.queue.pushControl(.toggle_expanded));
    try std.testing.expectEqual(@as(u32, 1), f.reducer.queue.overflow_count);

    // Out-of-band cancel + terminal MUST still be accepted even while ring is full.
    f.reducer.queue.setCancel(.escape, true);
    f.reducer.queue.setTerminal(action.ActionResult.withReason(started.dispatch_invocation_id, f.reducer.activity.generation, .cancelled, 0, "user cancelled"));

    const drained = f.reducer.drainQueue(&f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(model.ActivityPhase.cancelled, f.reducer.activity.phase);
    try std.testing.expect(!f.reducer.activity.published);
    try std.testing.expect(drained.visual_dirty);
}

test "shutdown stops admission and only transitions to drained after terminal publication" {
    var f = try TestFixture.init(std.testing.allocator);
    defer f.deinit();

    const started = f.reducer.applyControl(.{ .explicit_action = .{ .action_id = "shelf.copy_path", .now_ms = 10 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.dispatch_action, started.kind);

    // Begin stop while task is active -> stopping (NOT drained yet) + request cancel.
    const stop = f.reducer.applyControl(.begin_stop, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(Lifecycle.stopping, f.reducer.lifecycle);
    try std.testing.expectEqual(EffectKind.request_task_cancel, stop.kind);
    try std.testing.expect(!f.reducer.isDrained());

    // New intent during stopping is refused.
    const refused = f.reducer.applyControl(.{ .explicit_action = .{ .action_id = "shelf.refresh", .now_ms = 20 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.refused_intent, refused.kind);

    // Task completes -> still waiting for terminal publication before drained.
    _ = f.reducer.applyTerminal(action.ActionResult.withReason(started.dispatch_invocation_id, f.reducer.activity.generation, .cancelled, 0, "cancelled on stop"));
    try std.testing.expect(!f.reducer.isDrained());

    // Mark terminal published -> lifecycle transitions cleanly to drained.
    _ = f.reducer.applyControl(.mark_terminal_published, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expect(f.reducer.isDrained());
}

test "explicit action cannot restamp a stale surface selection" {
    var f = try TestFixture.init(std.testing.allocator);
    defer f.deinit();
    _ = f.reducer.applyControl(.toggle_compact, &f.view, &f.ticket, &f.registry, true);
    const refused = f.reducer.applyControl(.{ .explicit_action = .{ .action_id = "shelf.copy_path", .now_ms = 10 } }, &f.view, &f.ticket, &f.registry, true);
    try std.testing.expectEqual(EffectKind.refused_intent, refused.kind);
    try std.testing.expectEqual(action.DisabledReason.stale_context, refused.refusal_reason);
}
