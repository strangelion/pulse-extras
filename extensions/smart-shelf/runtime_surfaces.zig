//! Native command/panel broker. All entry points are owner-thread only.
//! Worker handles are never native IDs. Retirement precedes native removal.
const std = @import("std");
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");
const commands = @import("pulse_commands");
const ui = @import("pulse_ui_model");
const plan = @import("runtime_plan.zig");
const rpc = @import("runtime_rpc.zig");
const data_provider = @import("runtime_provider.zig");
const worker_providers = @import("runtime_worker_providers.zig");
const Digest = [32]u8;
const layout_model = @import("runtime_layout.zig");
const Kind = enum { command, panel, settings, status, provider, preview, column, badge, vfs };
fn capability(kind: Kind) u32 {
    return switch (kind) {
        .command => plan.commands_register,
        .panel => plan.ui_panel,
        .settings => plan.ui_settings,
        .status => plan.ui_statusbar,
        .provider => plan.ui_data,
        .preview => plan.preview_register,
        .column => plan.columns_register,
        .badge => plan.badges_register,
        .vfs => plan.vfs_mount,
    };
}
fn quota(kind: Kind) usize {
    return switch (kind) {
        .command => 24,
        .panel => 8,
        .settings => 6,
        .status => 2,
        .provider => 4,
        .preview => 1,
        .column, .badge, .vfs => 4,
    };
}
fn workerKind(kind: Kind) ?worker_providers.Kind {
    return switch (kind) {
        .preview => .preview,
        .column => .column,
        .badge => .badge,
        .vfs => .vfs,
        else => null,
    };
}
fn registration(kind: Kind) bool {
    return switch (kind) {
        .command, .status, .preview, .column, .badge => true,
        else => false,
    };
}
const State = enum { free, creating, creating_retired, live, closing, retired };
const Entry = struct {
    state: State = .free,
    kind: Kind = .command,
    digest: Digest = @splat(0),
    handle: u32 = 0,
    native_command: u64 = 0,
    command_table: ?commands.Table = null,
    native_panel: ?ui.Panel = null,
    settings_table: ?raw.PulseSettingsPagesV2 = null,
    settings_page: u64 = 0,
    settings_model: ?ui.TableV1 = null,
    visible: bool = true,
    layout: layout_model.Layout = .{},
    scalar: ?u32 = null,
    status_table: ?raw.PulseStatusBarV1 = null,
    status_item: u64 = 0,
    unresolved: bool = false,
    provider: data_provider.Provider = .{},
    worker: worker_providers.Native = .{},
};
const Handles = struct {
    command: u32 = 0,
    panel: u32 = 0,
    settings: u32 = 0,
    status: u32 = 0,
    provider: u32 = 0,
    preview: u32 = 0,
    column: u32 = 0,
    badge: u32 = 0,
    vfs: u32 = 0,

    fn slot(self: *Handles, kind: Kind) *u32 {
        return switch (kind) {
            .command => &self.command,
            .panel => &self.panel,
            .settings => &self.settings,
            .status => &self.status,
            .provider => &self.provider,
            .preview => &self.preview,
            .column => &self.column,
            .badge => &self.badge,
            .vfs => &self.vfs,
        };
    }
    fn get(self: Handles, kind: Kind) u32 {
        return switch (kind) {
            .command => self.command,
            .panel => self.panel,
            .settings => self.settings,
            .status => self.status,
            .provider => self.provider,
            .preview => self.preview,
            .column => self.column,
            .badge => self.badge,
            .vfs => self.vfs,
        };
    }
};
pub const Draft = struct {
    digest: Digest,
    epoch: u64,
    generation: u64,
    mask: u32,
    original: Handles,
    desired: Handles,
    values: data_provider.Values = .{},
    column_limit: u32 = worker_providers.default_limit,
    badge_limit: u32 = worker_providers.default_limit,
    vfs_value: u32 = 0,
    vfs_writable: bool = false,
    refresh_column: bool = false,
    refresh_badge: bool = false,
    refresh_vfs: bool = false,
    navigate_vfs: bool = false,
    command_visible: ?bool = null,
    panel_value: ?u32 = null,
    settings_value: ?u32 = null,
    settings_status: ?u32 = null,
    status_value: ?u32 = null,
    status_visible: ?bool = null,
    panel_layout: layout_model.Layout = .{},
    settings_layout: layout_model.Layout = .{},
    panel_layout_dirty: bool = false,
    settings_layout_dirty: bool = false,

    fn value(self: *const Draft, kind: Kind) u32 {
        return switch (kind) {
            .column => self.column_limit,
            .badge => self.badge_limit,
            .vfs => self.vfs_value,
            else => 0,
        };
    }
    fn refresh(self: *const Draft, kind: Kind) bool {
        return switch (kind) {
            .column => self.refresh_column,
            .badge => self.refresh_badge,
            .vfs => self.refresh_vfs,
            else => false,
        };
    }
    fn extra(self: *const Draft, kind: Kind) bool {
        return self.refresh(kind) or switch (kind) {
            .vfs => self.navigate_vfs,
            .command => self.command_visible != null,
            .panel => self.panel_value != null or self.panel_layout_dirty,
            .settings => self.settings_value != null or self.settings_status != null or self.settings_layout_dirty,
            .status => self.status_value != null or self.status_visible != null,
            else => false,
        };
    }
};
pub const Outcome = enum { unchanged, committed, partial, failed };
pub const run_command = "shelf.lua.run";
const panel_commands = [_]abi.StringView{abi.view(run_command)};

pub const Bank = struct {
    // All native resource families share a hard total of 44 slots, in
    // addition to their individual SDK quotas. Failed retirement occupies one.
    entries: [44]Entry = @splat(.{}),
    generation: u64 = 0,
    next_handle: u32 = 0,

    fn same(a: Digest, b: Digest) bool {
        return std.mem.eql(u8, &a, &b);
    }

    fn current(self: *const Bank, digest: Digest, kind: Kind) u32 {
        for (&self.entries) |*e| {
            if (e.state == .live and e.kind == kind and same(e.digest, digest)) return e.handle;
        }
        return 0;
    }

    fn valid(self: *const Bank, draft: *const Draft, epoch: u64) bool {
        return self.generation != std.math.maxInt(u64) and draft.generation == self.generation and draft.epoch == epoch;
    }

    pub fn begin(self: *const Bank, digest: Digest, epoch: u64, mask: u32) ?Draft {
        if (self.generation == std.math.maxInt(u64) or mask & plan.surface_caps == 0) return null;
        var pair: Handles = .{};
        for (std.enums.values(Kind)) |kind| pair.slot(kind).* = self.current(digest, kind);
        var values: data_provider.Values = .{};
        var panel_layout: layout_model.Layout = .{};
        var settings_layout: layout_model.Layout = .{};
        for (&self.entries) |*e| {
            if (e.state != .live or !same(e.digest, digest)) continue;
            if (e.kind == .provider) values = e.provider.values;
            if (e.kind == .panel) panel_layout = e.layout;
            if (e.kind == .settings) settings_layout = e.layout;
        }
        return .{ .digest = digest, .epoch = epoch, .generation = self.generation, .mask = mask, .original = pair, .desired = pair, .values = values, .panel_layout = panel_layout, .settings_layout = settings_layout };
    }

    pub fn call(self: *Bank, draft: *Draft, epoch: u64, request: rpc.Request) ?[3]u32 {
        if (!self.valid(draft, epoch)) return null;
        const dot = std.mem.indexOfScalar(u8, request.method, '.') orelse return null;
        const prefix = request.method[0..dot];
        const kind: Kind = if (std.mem.eql(u8, prefix, "commands")) .command else if (std.mem.eql(u8, prefix, "panel")) .panel else if (std.mem.eql(u8, prefix, "settings")) .settings else if (std.mem.eql(u8, prefix, "statusbar")) .status else if (std.mem.eql(u8, prefix, "provider")) .provider else if (std.mem.eql(u8, prefix, "preview")) .preview else if (std.mem.eql(u8, prefix, "column")) .column else if (std.mem.eql(u8, prefix, "badge")) .badge else if (std.mem.eql(u8, prefix, "vfs")) .vfs else return null;
        if (draft.mask & capability(kind) == 0) return null;
        const method = request.method[dot + 1 ..];
        const desired = draft.desired.slot(kind);
        const original = draft.original.get(kind);
        if ((kind == .panel or kind == .settings) and (std.mem.eql(u8, method, "layout") or std.mem.startsWith(u8, method, "cell."))) {
            if (desired.* == 0) return null;
            const layout = if (kind == .panel) &draft.panel_layout else &draft.settings_layout;
            if (!layout.call(method, request.arg orelse return null)) return null;
            if (kind == .panel) draft.panel_layout_dirty = true else draft.settings_layout_dirty = true;
            return .{ 1, 0, 0 };
        }
        // Every update targets this digest's own desired resource, never a
        // native ID or arbitrary handle supplied by the worker.
        if ((kind == .command or kind == .status) and std.mem.eql(u8, method, "visible")) {
            if (desired.* == 0) return null;
            const visible = request.arg orelse return null;
            if (visible > 1) return null;
            if (kind == .command) draft.command_visible = visible == 1 else draft.status_visible = visible == 1;
            return .{ 1, 0, 0 };
        }
        if ((kind == .panel or kind == .settings or kind == .status) and std.mem.eql(u8, method, "value")) {
            if (desired.* == 0) return null;
            const scalar = request.arg orelse return null;
            switch (kind) {
                .panel => draft.panel_value = scalar,
                .settings => draft.settings_value = scalar,
                .status => draft.status_value = scalar,
                else => unreachable,
            }
            return .{ 1, 0, 0 };
        }
        if (kind == .settings and std.mem.eql(u8, method, "status")) {
            if (desired.* == 0) return null;
            const status = request.arg orelse return null;
            if (status > 4) return null;
            draft.settings_status = status;
            return .{ 1, 0, 0 };
        }
        // Worker snapshots are immutable for each registration. Configure
        // only a new resource; an existing handle cannot be repurposed.
        if ((kind == .column or kind == .badge) and std.mem.eql(u8, method, "limit")) {
            if (original != 0 or desired.* != 0) return null;
            const limit = request.arg orelse return null;
            if (kind == .column) draft.column_limit = limit else draft.badge_limit = limit;
            return .{ 1, 0, 0 };
        }
        if (kind == .vfs and std.mem.eql(u8, method, "writable")) {
            if (draft.mask & plan.vfs_write == 0 or original != 0 or desired.* != 0) return null;
            const value = request.arg orelse return null;
            if (value > 1) return null;
            draft.vfs_writable = value == 1;
            return .{ 1, 0, 0 };
        }
        if (kind == .vfs and std.mem.eql(u8, method, "value")) {
            if (original != 0 or desired.* != 0) return null;
            draft.vfs_value = request.arg orelse return null;
            return .{ 1, 0, 0 };
        }
        if ((kind == .column or kind == .badge or kind == .vfs) and std.mem.eql(u8, method, "refresh")) {
            if (desired.* == 0 or request.arg != desired.*) return null;
            switch (kind) {
                .column => draft.refresh_column = true,
                .badge => draft.refresh_badge = true,
                .vfs => draft.refresh_vfs = true,
                else => unreachable,
            }
            return .{ 1, 0, 0 };
        }
        if (kind == .vfs and std.mem.eql(u8, method, "navigate")) {
            if (desired.* == 0 or request.arg != desired.*) return null;
            draft.navigate_vfs = true;
            return .{ 1, 0, 0 };
        }
        if (kind == .provider and (std.mem.startsWith(u8, method, "set.") or std.mem.eql(u8, method, "get") or std.mem.eql(u8, method, "clear"))) {
            if (desired.* == 0) return null;
            return draft.values.call(request);
        }
        if (std.mem.eql(u8, method, "handle")) {
            if (request.arg != null) return null;
            return .{ desired.*, 0, 0 };
        }
        if (std.mem.eql(u8, method, if (registration(kind)) "register" else "open")) {
            if (request.arg != null) return null;
            if (desired.* == 0) {
                // One transition per resource per invocation. Don't replace a
                // retired handle in the same draft or wrap handle IDs.
                if (original != 0 or self.next_handle == std.math.maxInt(u32)) return null;
                self.next_handle += 1;
                desired.* = self.next_handle;
            }
            return .{ desired.*, 0, 0 };
        }
        if (std.mem.eql(u8, method, if (registration(kind)) "unregister" else "close")) {
            if (desired.* == 0 or request.arg != desired.*) return null;
            desired.* = 0;
            switch (kind) {
                .command => draft.command_visible = null,
                .panel => {
                    draft.panel_value = null;
                    draft.panel_layout_dirty = false;
                },
                .settings => {
                    draft.settings_value = null;
                    draft.settings_status = null;
                    draft.settings_layout_dirty = false;
                },
                .status => {
                    draft.status_value = null;
                    draft.status_visible = null;
                },
                .column => draft.refresh_column = false,
                .badge => draft.refresh_badge = false,
                .vfs => {
                    draft.refresh_vfs = false;
                    draft.navigate_vfs = false;
                },
                else => {},
            }
            return .{ 1, 0, 0 };
        }
        return null;
    }

    pub fn canCommit(self: *const Bank, draft: *const Draft, epoch: u64) bool {
        if (!self.valid(draft, epoch)) return false;
        for (std.enums.values(Kind)) |kind| {
            if (self.current(draft.digest, kind) != draft.original.get(kind)) return false;
        }
        return true;
    }

    fn closeEntry(e: *Entry) bool {
        if (e.state == .free) return true;
        if (e.state == .creating or e.state == .creating_retired) {
            // The creator will retire the returned resource, even if close
            // or unload reenters the native registration call.
            e.state = .creating_retired;
            return false;
        }
        if (e.state == .closing or e.unresolved) return false;
        e.state = .closing;
        if (!e.worker.retire()) {
            e.state = .retired;
            return false;
        }
        if (!e.provider.retire()) {
            e.state = .retired;
            return false;
        }
        if (e.native_command != 0) {
            const table = e.command_table orelse {
                e.state = .retired;
                return false;
            };
            table.unregister(e.native_command) catch |err| switch (err) {
                error.State => {},
                else => {
                    e.state = .retired;
                    return false;
                },
            };
            e.native_command = 0;
        }
        if (e.native_panel) |*panel| {
            panel.close() catch {
                e.state = .retired;
                return false;
            };
            e.native_panel = null;
        }
        if (e.settings_page != 0) {
            const t = e.settings_table orelse {
                e.state = .retired;
                return false;
            };
            const remove = t.remove orelse {
                e.state = .retired;
                return false;
            };
            host_mod.mapStatus(remove(t.context, e.settings_page)) catch |err| switch (err) {
                error.State => {},
                else => {
                    e.state = .retired;
                    return false;
                },
            };
            e.settings_page = 0;
        }
        if (e.status_item != 0) {
            const t = e.status_table orelse {
                e.state = .retired;
                return false;
            };
            const remove = t.remove_item orelse {
                e.state = .retired;
                return false;
            };
            host_mod.mapStatus(remove(t.context, e.status_item)) catch |err| switch (err) {
                error.State => {},
                else => {
                    e.state = .retired;
                    return false;
                },
            };
            e.status_item = 0;
        }
        e.* = .{};
        return true;
    }

    pub fn retire(self: *Bank, digest: ?Digest) bool {
        self.generation +|= 1;
        var ok = true;
        // First retire ALL matching live callbacks before invoking any host
        // removal. A host callback can reenter during unregister/close.
        for (&self.entries) |*e| {
            if (digest != null and !same(e.digest, digest.?)) continue;
            if (e.state == .live) e.state = .retired;
            e.provider.active = false;
            e.worker.pause();
            if (e.state == .creating) e.state = .creating_retired;
        }
        for (&self.entries) |*e| {
            if (e.state != .free and (digest == null or same(e.digest, digest.?))) {
                if (!closeEntry(e)) ok = false;
            }
        }
        return ok;
    }

    // Retry detached resources on existing owner ticks/reactivation. Never
    // reuse a slot whose native retirement is not confirmed.
    pub fn retryRetiredWorkers(self: *Bank) void {
        for (&self.entries) |*e| {
            if (e.state == .retired and !e.unresolved and !e.worker.unresolved and !e.provider.unresolved) _ = closeEntry(e);
        }
    }

    pub fn retained(self: *const Bank) bool {
        for (&self.entries) |*e| {
            if (e.state != .free) return true;
        }
        return false;
    }

    pub fn commandDigest(self: *const Bank, id: u64) ?Digest {
        if (id == 0) return null;
        for (&self.entries) |*e| {
            if (e.state == .live and e.visible and e.native_command == id) return e.digest;
        }
        return null;
    }

    pub fn panelDigest(self: *const Bank, id: u64) ?Digest {
        if (id == 0) return null;
        for (&self.entries) |*e| {
            if (e.state == .live) {
                if (e.settings_page == id) return e.digest;
                if (e.native_panel) |panel| {
                    if (panel.id == id) return e.digest;
                }
            }
        }
        return null;
    }

    pub fn statusDigest(self: *const Bank, id: u64) ?Digest {
        if (id == 0) return null;
        for (&self.entries) |*e| {
            if (e.state == .live and e.visible and e.status_item == id) return e.digest;
        }
        return null;
    }

    fn allocate(self: *Bank, kind: Kind, digest: Digest, handle: u32) ?*Entry {
        var count: usize = 0;
        var free: ?*Entry = null;
        for (&self.entries) |*e| {
            if (e.state == .free) {
                if (free == null) free = e;
            } else if (e.kind == kind) {
                count += 1;
                if (same(e.digest, digest)) return null; // even failed retirement
            }
        }
        if (count >= quota(kind)) return null;
        const e = free orelse return null;
        e.* = .{ .state = .creating, .kind = kind, .digest = digest, .handle = handle };
        return e;
    }

    fn workerExtra(self: *Bank, e: *Entry, draft: *const Draft, kind: Kind) bool {
        if (e.state != .live or self.generation != draft.generation) return false;
        if (draft.refresh(kind) and !e.worker.refresh()) return false;
        if (e.state != .live or self.generation != draft.generation) return false;
        if (kind == .vfs and draft.navigate_vfs and !e.worker.navigate()) return false;
        return e.state == .live and self.generation == draft.generation;
    }

    // Fixed, reviewed UI tree. Only the scalar changes; no script-provided
    // control IDs, callbacks, links, markup, paths or arbitrary layout.
    fn updateScalarPanel(panel: *ui.Panel, title: []const u8, value: ?u32, layout: layout_model.Layout) bool {
        var frame: layout_model.Frame = undefined;
        frame.build(title, run_command, value, layout);
        panel.update(&frame.tree) catch return false;
        return true;
    }

    fn surfaceExtra(self: *Bank, e: *Entry, draft: *const Draft, kind: Kind, host: host_mod.Host, title: []const u8, user: *anyopaque, status_cb: raw.PulseStatusItemClickFn) bool {
        if (e.state != .live or self.generation != draft.generation) return false;
        if (workerKind(kind) != null) return self.workerExtra(e, draft, kind);
        switch (kind) {
            .command => if (draft.command_visible) |visible| {
                const t = host.sdk(.commands_v2) catch return false;
                if (e.state != .live or self.generation != draft.generation) return false;
                const set = t.set_command_flags orelse return false;
                if (set(t.context, e.native_command, if (visible) 0 else @intCast(raw.PULSE_COMMAND_HIDDEN)) != abi.ok) return false;
                if (e.state != .live or self.generation != draft.generation) return false;
                e.visible = visible;
            },
            .panel => if (draft.panel_value != null or draft.panel_layout_dirty) {
                var panel = e.native_panel orelse return false;
                const scalar = if (draft.panel_value != null) draft.panel_value else e.scalar;
                if (!updateScalarPanel(&panel, title, scalar, draft.panel_layout)) return false;
                if (e.state != .live or self.generation != draft.generation) return false;
                e.layout = draft.panel_layout;
                e.scalar = scalar;
            },
            .settings => {
                if (draft.settings_value != null or draft.settings_layout_dirty) {
                    var panel: ui.Panel = .{ .table = e.settings_model orelse return false, .id = e.settings_page };
                    const scalar = if (draft.settings_value != null) draft.settings_value else e.scalar;
                    if (!updateScalarPanel(&panel, title, scalar, draft.settings_layout)) return false;
                    if (e.state != .live or self.generation != draft.generation) return false;
                    e.layout = draft.settings_layout;
                    e.scalar = scalar;
                }
                if (e.state != .live or self.generation != draft.generation) return false;
                if (draft.settings_status) |status| {
                    const t = e.settings_table orelse return false;
                    const set = t.set_status orelse return false;
                    const label = switch (status) {
                        0 => "",
                        1 => "Working",
                        2 => "Saved",
                        3 => "Warning",
                        4 => "Error",
                        else => return false,
                    };
                    if (set(t.context, e.settings_page, status, abi.view(label)) != abi.ok) return false;
                }
            },
            .status => {
                const t = e.status_table orelse return false;
                if (draft.status_value) |value| {
                    const update = t.update_item orelse return false;
                    var id_buf: [64]u8 = undefined;
                    const id = std.fmt.bufPrint(&id_buf, "strangelion.smart-shelf.lua.{d}", .{e.handle}) catch return false;
                    var text_buf: [32]u8 = undefined;
                    const label = std.fmt.bufPrint(&text_buf, "Shelf: {d}", .{value}) catch return false;
                    var desc = std.mem.zeroes(raw.PulseStatusItemDesc);
                    desc.size = @sizeOf(raw.PulseStatusItemDesc);
                    desc.id = abi.view(id);
                    desc.text = abi.view(label);
                    desc.tooltip = abi.view(title);
                    desc.on_click = status_cb;
                    desc.user = user;
                    if (update(t.context, e.status_item, &desc) != abi.ok) return false;
                }
                if (e.state != .live or self.generation != draft.generation) return false;
                if (draft.status_visible) |visible| {
                    const set = t.set_visible orelse return false;
                    if (set(t.context, e.status_item, @intFromBool(visible)) != abi.ok) return false;
                    if (e.state != .live or self.generation != draft.generation) return false;
                    e.visible = visible;
                }
            },
            else => {},
        }
        return e.state == .live and self.generation == draft.generation;
    }

    fn applyOne(self: *Bank, draft: *const Draft, kind: Kind, before: u32, after: u32, host: host_mod.Host, table: ?commands.Table, title: []const u8, user: *anyopaque, command_cb: commands.InvokeFn, panel_cb: ui.ClickFn, status_cb: raw.PulseStatusItemClickFn, provider_gate: data_provider.Gate) bool {
        if (before == after) {
            if (before == 0 or (kind != .provider and !draft.extra(kind))) return true;
            for (&self.entries) |*e| {
                if (e.state != .live or e.kind != kind or !same(e.digest, draft.digest) or e.handle != before) continue;
                if (kind == .provider) return e.provider.update(draft.values);
                return self.surfaceExtra(e, draft, kind, host, title, user, status_cb);
            }
            return false;
        }
        if (before != 0) {
            for (&self.entries) |*e| {
                if (e.state == .live and e.kind == kind and same(e.digest, draft.digest) and e.handle == before) return closeEntry(e);
            }
            return false;
        }
        const e = self.allocate(kind, draft.digest, after) orelse return false;
        if (workerKind(kind)) |native_kind| {
            if (!e.worker.register(host, native_kind, after, title, draft.value(kind), kind == .vfs and draft.vfs_writable)) {
                e.state = .retired;
                _ = closeEntry(e);
                return false;
            }
        } else if (kind == .command) {
            const t = table orelse {
                e.* = .{};
                return false;
            };
            if (t.raw.unregister_command == null) {
                e.* = .{};
                return false;
            }
            var id_buffer: [64]u8 = undefined;
            const id = std.fmt.bufPrint(&id_buffer, "strangelion.smart-shelf.lua.{d}", .{after}) catch unreachable;
            var desc = commands.descriptor(id, title, command_cb);
            desc.kinds = commands.Kind.files | commands.Kind.directories | commands.Kind.background;
            desc.user = user;
            e.command_table = t;
            const native_id = t.register(&desc) catch {
                e.* = .{};
                return false;
            };
            if (native_id == 0) {
                // A broken host may have retained the callback despite the
                // invalid ID. Keep the owner alive rather than guess cleanup.
                e.unresolved = true;
                e.state = .retired;
                return false;
            }
            e.native_command = native_id;
        } else if (kind == .status) {
            const t = host.sdk(.statusbar_v1) catch {
                e.* = .{};
                return false;
            };
            const add = t.add_item orelse {
                e.* = .{};
                return false;
            };
            if (t.remove_item == null) {
                e.* = .{};
                return false;
            }
            var id_buf: [64]u8 = undefined;
            const id = std.fmt.bufPrint(&id_buf, "strangelion.smart-shelf.lua.{d}", .{after}) catch unreachable;
            var desc = std.mem.zeroes(raw.PulseStatusItemDesc);
            desc.size = @sizeOf(raw.PulseStatusItemDesc);
            desc.id = abi.view(id);
            desc.text = abi.view(title);
            desc.tooltip = abi.view("Run reviewed Smart Shelf action");
            desc.on_click = status_cb;
            desc.user = user;
            e.status_table = t;
            var native_id: u64 = 0;
            host_mod.mapStatus(add(t.context, &desc, &native_id)) catch {
                e.* = .{};
                return false;
            };
            if (native_id == 0) {
                e.unresolved = true;
                e.state = .retired;
                return false;
            }
            e.status_item = native_id;
        } else {
            // The host copies this bounded tree synchronously; no raw script
            // pointer, arbitrary UI tree or user callback crosses the ABI.
            var children = [_]ui.Node{ ui.text(title), ui.button("Run action / 运行此动作", run_command), ui.node(ui.NodeKind.virtual_list) };
            children[0].id = abi.view("shelf.lua.title");
            children[1].id = abi.view("shelf.lua.button");
            var root = ui.node(ui.NodeKind.stack);
            root.id = abi.view("shelf.lua.root");
            children[2].id = abi.view(data_provider.node_id);
            children[2].state = .{ .present = 1, .value = abi.view(data_provider.selection_key) };
            children[2].min_height = .{ .present = 1, .value = 120 };
            ui.withChildren(&root, children[0..if (kind == .provider) @as(usize, 3) else 2]);
            var tree = std.mem.zeroes(ui.Tree);
            tree.size = @sizeOf(ui.Tree);
            tree.root = &root;
            tree.commands = &panel_commands;
            tree.command_count = panel_commands.len;
            const selection = [_]ui.State{.{ .key = abi.view(data_provider.selection_key), .value = abi.view("") }};
            if (kind == .provider) {
                tree.states = &selection;
                tree.state_count = selection.len;
            }
            if (kind == .settings) {
                const t = host.sdk(.settings_pages_v2) catch {
                    e.* = .{};
                    return false;
                };
                const create = t.create_tab orelse {
                    e.* = .{};
                    return false;
                };
                const query = t.query orelse {
                    e.* = .{};
                    return false;
                };
                if (t.remove == null) {
                    e.* = .{};
                    return false;
                }
                var id_buf: [64]u8 = undefined;
                const id = std.fmt.bufPrint(&id_buf, "shelf.lua.{d}", .{after}) catch unreachable;
                var desc = std.mem.zeroes(raw.PulseSettingsTabDesc);
                desc.size = @sizeOf(raw.PulseSettingsTabDesc);
                desc.id = abi.view(id);
                desc.title = abi.view(title);
                e.settings_table = t;
                var page: u64 = 0;
                host_mod.mapStatus(create(t.context, &desc, &tree, &page)) catch {
                    e.* = .{};
                    return false;
                };
                if (page == 0) {
                    e.unresolved = true;
                    e.state = .retired;
                    return false;
                }
                e.settings_page = page;
                if (e.state == .creating and self.generation == draft.generation) {
                    var model = std.mem.zeroes(ui.TableV1);
                    host_mod.mapStatus(query(t.context, page, abi.view(ui.interface_name), ui.version_1, @ptrCast(&model), @sizeOf(ui.TableV1))) catch {
                        e.state = .retired;
                        _ = closeEntry(e);
                        return false;
                    };
                    if (model.size < @sizeOf(ui.TableV1) or model.version != ui.version_1 or e.state != .creating or self.generation != draft.generation) {
                        e.state = .retired;
                        _ = closeEntry(e);
                        return false;
                    }
                    var panel: ui.Panel = .{ .table = model, .id = page };
                    _ = panel.subscribeCommand(run_command, panel_cb, user) catch {
                        e.state = .retired;
                        _ = closeEntry(e);
                        return false;
                    };
                    e.settings_model = model;
                    // Settings IDs are retired by settings.remove, not ui.close.
                }
            } else {
                var panel = ui.Panel.open(host, title, &tree) catch {
                    e.* = .{};
                    return false;
                };
                e.native_panel = panel;
                if (e.state == .creating and self.generation == draft.generation) {
                    _ = panel.subscribeCommand(run_command, panel_cb, user) catch {
                        e.state = .retired;
                        _ = closeEntry(e);
                        return false;
                    };
                    e.native_panel = panel;
                }
                if (kind == .provider and e.state == .creating and self.generation == draft.generation) {
                    if (!e.provider.register(host, panel.id, draft.digest, user, provider_gate, draft.values) or e.state != .creating or self.generation != draft.generation or !e.provider.bind()) {
                        e.state = .retired;
                        _ = closeEntry(e);
                        return false;
                    }
                }
            }
        }
        if (e.state != .creating or self.generation != draft.generation) {
            e.state = .retired;
            _ = closeEntry(e);
            return false;
        }
        e.state = .live;
        if (workerKind(kind) != null) {
            if (!e.worker.activate()) {
                _ = closeEntry(e);
                return false;
            }
        }
        if (kind == .provider) {
            e.provider.active = true;
            if (!e.provider.refresh()) {
                if (e.state != .free) _ = closeEntry(e);
                return false;
            }
        }
        if (draft.extra(kind)) return self.surfaceExtra(e, draft, kind, host, title, user, status_cb);
        return true;
    }

    pub fn commit(self: *Bank, draft: *const Draft, epoch: u64, host: host_mod.Host, table: ?commands.Table, title: []const u8, user: *anyopaque, command_cb: commands.InvokeFn, panel_cb: ui.ClickFn, status_cb: raw.PulseStatusItemClickFn, gate: *const fn (*anyopaque) bool, provider_gate: data_provider.Gate) Outcome {
        if (!self.canCommit(draft, epoch)) return .failed;
        var changed = false;
        for (std.enums.values(Kind)) |kind| {
            const before = draft.original.get(kind);
            const after = draft.desired.get(kind);
            if (before == after and (before == 0 or (kind != .provider and !draft.extra(kind)))) continue;
            if (!gate(user) or !self.valid(draft, epoch) or !self.applyOne(draft, kind, before, after, host, table, title, user, command_cb, panel_cb, status_cb, provider_gate)) {
                // Native registration/navigation can have succeeded before
                // an invalidation or reentrancy check fails. Never claim a
                // clean rollback for a visible resource or submitted effect.
                return if (changed or self.current(draft.digest, kind) != before or draft.extra(kind)) .partial else .failed;
            }
            changed = true;
            if (!gate(user)) {
                _ = self.retire(draft.digest);
                return .partial;
            }
        }
        return if (changed) .committed else .unchanged;
    }
};

test "surface handles are capability-scoped, monotonic and never publish before native commit" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 5, plan.commands_register).?;
    const h = bank.call(&a, 5, .{ .seq = 1, .method = "commands.register" }).?[0];
    try std.testing.expect(h != 0);
    try std.testing.expect(bank.call(&a, 5, .{ .seq = 2, .method = "panel.open" }) == null);
    try std.testing.expect(bank.commandDigest(h) == null);
    var b = bank.begin(@splat(2), 5, plan.commands_register).?;
    try std.testing.expect(bank.call(&b, 5, .{ .seq = 1, .method = "commands.unregister", .arg = h }) == null);
    const h2 = bank.call(&b, 5, .{ .seq = 2, .method = "commands.register" }).?[0];
    try std.testing.expect(h2 > h);
    try std.testing.expect(bank.retire(null));
    try std.testing.expect(!bank.canCommit(&a, 5));
    try std.testing.expect(bank.call(&b, 5, .{ .seq = 3, .method = "commands.handle" }) == null);
}

test "settings and status handles are independently authorized and retired" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 1, plan.ui_settings).?;
    const h = bank.call(&a, 1, .{ .seq = 1, .method = "settings.open" }).?[0];
    try std.testing.expect(bank.call(&a, 1, .{ .seq = 2, .method = "statusbar.register" }) == null);
    try std.testing.expect(bank.panelDigest(h) == null);
    var b = bank.begin(@splat(2), 1, plan.ui_statusbar).?;
    const h2 = bank.call(&b, 1, .{ .seq = 1, .method = "statusbar.register" }).?[0];
    try std.testing.expect(h2 > h);
    try std.testing.expect(bank.statusDigest(h2) == null);
    try std.testing.expect(bank.call(&b, 1, .{ .seq = 2, .method = "statusbar.unregister", .arg = h }) == null);
    try std.testing.expectEqual(@as(u32, 1), bank.call(&b, 1, .{ .seq = 3, .method = "statusbar.unregister", .arg = h2 }).?[0]);
    try std.testing.expect(bank.retire(null));
    try std.testing.expect(!bank.canCommit(&a, 1));
}

test "provider handle and values are staged under their own grant" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 1, plan.ui_data).?;
    try std.testing.expect(bank.call(&a, 1, .{ .seq = 1, .method = "provider.set.0", .arg = 7 }) == null);
    const h = bank.call(&a, 1, .{ .seq = 2, .method = "provider.open" }).?[0];
    try std.testing.expectEqual(@as(u32, 1), bank.call(&a, 1, .{ .seq = 3, .method = "provider.set.0", .arg = 7 }).?[0]);
    var b = bank.begin(@splat(2), 1, plan.ui_data).?;
    try std.testing.expect(bank.call(&b, 1, .{ .seq = 1, .method = "provider.close", .arg = h }) == null);
    try std.testing.expectEqual(@as(u32, 0), bank.call(&b, 1, .{ .seq = 2, .method = "provider.handle" }).?[0]);
    try std.testing.expect(bank.retire(null));
    try std.testing.expect(!bank.canCommit(&a, 1));
}

test "worker provider configuration, handles and staged refresh are digest scoped" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 1, plan.columns_register | plan.vfs_mount).?;
    try std.testing.expectEqual(@as(u32, 1), bank.call(&a, 1, .{ .seq = 1, .method = "column.limit", .arg = 42 }).?[0]);
    const h = bank.call(&a, 1, .{ .seq = 2, .method = "column.register" }).?[0];
    try std.testing.expect(bank.call(&a, 1, .{ .seq = 3, .method = "column.limit", .arg = 2 }) == null);
    try std.testing.expect(bank.call(&a, 1, .{ .seq = 4, .method = "badge.register" }) == null);
    try std.testing.expectEqual(@as(u32, 1), bank.call(&a, 1, .{ .seq = 5, .method = "column.refresh", .arg = h }).?[0]);
    try std.testing.expectEqual(@as(u32, 42), a.column_limit);
    try std.testing.expect(a.refresh_column);
    var b = bank.begin(@splat(2), 1, plan.columns_register | plan.vfs_mount).?;
    try std.testing.expect(bank.call(&b, 1, .{ .seq = 1, .method = "column.refresh", .arg = h }) == null);
    const v = bank.call(&b, 1, .{ .seq = 2, .method = "vfs.open" }).?[0];
    try std.testing.expect(bank.call(&b, 1, .{ .seq = 3, .method = "vfs.navigate", .arg = h }) == null);
    try std.testing.expectEqual(@as(u32, 1), bank.call(&b, 1, .{ .seq = 4, .method = "vfs.navigate", .arg = v }).?[0]);
    try std.testing.expect(b.navigate_vfs);
    try std.testing.expectEqual(@as(u32, 1), bank.call(&b, 1, .{ .seq = 5, .method = "vfs.close", .arg = v }).?[0]);
    try std.testing.expect(!b.navigate_vfs);
    try std.testing.expect(bank.retire(null));
    try std.testing.expect(!bank.canCommit(&a, 1));
}

test "native UI updates are staged, digest scoped and discarded on close" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 7, plan.ui_panel | plan.ui_settings | plan.commands_register | plan.ui_statusbar).?;
    try std.testing.expect(bank.call(&a, 7, .{ .seq = 1, .method = "panel.value", .arg = 0 }) == null);
    const h = bank.call(&a, 7, .{ .seq = 2, .method = "panel.open" }).?[0];
    try std.testing.expectEqual(@as(u32, 1), bank.call(&a, 7, .{ .seq = 3, .method = "panel.value", .arg = 4294967295 }).?[0]);
    try std.testing.expect(a.extra(.panel));
    _ = bank.call(&a, 7, .{ .seq = 4, .method = "settings.open" }).?;
    try std.testing.expect(bank.call(&a, 7, .{ .seq = 5, .method = "settings.status", .arg = 5 }) == null);
    _ = bank.call(&a, 7, .{ .seq = 6, .method = "settings.status", .arg = 3 }).?;
    _ = bank.call(&a, 7, .{ .seq = 7, .method = "commands.register" }).?;
    try std.testing.expect(bank.call(&a, 7, .{ .seq = 8, .method = "commands.visible", .arg = 2 }) == null);
    _ = bank.call(&a, 7, .{ .seq = 9, .method = "commands.visible", .arg = 0 }).?;
    _ = bank.call(&a, 7, .{ .seq = 10, .method = "statusbar.register" }).?;
    _ = bank.call(&a, 7, .{ .seq = 11, .method = "statusbar.value", .arg = 0 }).?;
    var b = bank.begin(@splat(2), 7, plan.ui_panel).?;
    try std.testing.expect(bank.call(&b, 7, .{ .seq = 1, .method = "panel.value", .arg = 42 }) == null);
    _ = bank.call(&a, 7, .{ .seq = 12, .method = "panel.close", .arg = h }).?;
    try std.testing.expect(!a.extra(.panel));
    try std.testing.expect(bank.retire(null));
    try std.testing.expect(!bank.canCommit(&a, 7));
}

test "writable VFS must be separately granted and configured before registration" {
    var bank: Bank = .{};
    var a = bank.begin(@splat(1), 7, plan.vfs_mount).?;
    try std.testing.expect(bank.call(&a, 7, .{ .seq = 1, .method = "vfs.writable", .arg = 1 }) == null);
    var b = bank.begin(@splat(2), 7, plan.vfs_mount | plan.vfs_write).?;
    try std.testing.expect(bank.call(&b, 7, .{ .seq = 1, .method = "vfs.writable", .arg = 2 }) == null);
    _ = bank.call(&b, 7, .{ .seq = 2, .method = "vfs.writable", .arg = 1 }).?;
    _ = bank.call(&b, 7, .{ .seq = 3, .method = "vfs.open" }).?;
    try std.testing.expect(b.vfs_writable);
    try std.testing.expect(bank.call(&b, 7, .{ .seq = 4, .method = "vfs.writable", .arg = 0 }) == null);
}
