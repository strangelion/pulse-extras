//! Optional Pulse v1.0.62 file-manager integrations for the VCS panel:
//! - `pulse.statusbar` v1: compact branch/change chip + click to open/focus panel.
//! - `pulse.fileevents` v1: coalesced refresh trigger when Pulse modifies files
//!   inside the currently active trusted repository root.
//! - `pulse.columns` v1: display-only status column + icon badge backed solely by
//!   the active trusted Binding's read-only snapshot cache.
//!
//! Security & threading invariants:
//! - Strictly read-only: never executes VCS binaries inside column/badge queries
//!   or on untrusted/metadata-only preview repositories.
//! - `PulseColumnQueryFn` runs on a host worker thread: resolves up to 64 items
//!   under a short mutex lock, unlocks before invoking host `set_text`/`set_badge`,
//!   and checks `batch.is_cancelled` before and during traversal.
//! - `close()` unregisters columns/badges before clearing or allowing destruction
//!   so any running host worker query finishes before memory is freed.
const std = @import("std");
const builtin = @import("builtin");
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");
const diag = @import("pulse_diagnostics");
const identity = @import("vcs_identity");
const contract = @import("vcs_provider");
const vcs_panel = @import("vcs_panel");
const host_query = @import("vcs_host_query");

comptime {
    if (builtin.cpu.arch == .x86_64) {
        std.debug.assert(@sizeOf(raw.PulseStatusBarV1) == 48);
        std.debug.assert(@sizeOf(raw.PulseFileEventsV1) == 32);
        std.debug.assert(@sizeOf(raw.PulseColumnsV1) == 56);
        std.debug.assert(@sizeOf(raw.PulseStatusItemDesc) == 88);
        std.debug.assert(@sizeOf(raw.PulseFileEventItem) == 40);
        std.debug.assert(@sizeOf(raw.PulseFileEvent) == 32);
        std.debug.assert(@sizeOf(raw.PulseColumnItem) == 40);
        std.debug.assert(@sizeOf(raw.PulseColumnValue) == 24);
        std.debug.assert(@sizeOf(raw.PulseBadgeValue) == 24);
        std.debug.assert(@sizeOf(raw.PulseColumnBatch) == 48);
        std.debug.assert(@sizeOf(raw.PulseColumnDesc) == 80);
        std.debug.assert(@sizeOf(raw.PulseBadgeDesc) == 72);
    }
}

pub const status_item_id = "vcs.status";
pub const column_id = "vcs.file-status";
pub const badge_id = "vcs.file-badge";

const max_batch = 64;

pub const SnapshotState = struct {
    trusted_ready: bool = false,
    preview_only: bool = false,
    language: vcs_panel.Language = .en,
    kind: ?identity.Kind = null,
    root: identity.Path = .{},
    reference: contract.Text = .{},
    changes: contract.Changes = .{},
    counts: contract.CountAvailability = .{},
    files: contract.FileList = .{},
};

const LookupMatch = struct {
    kind: contract.FileList.Kind,
    xy: [2]u8 = .{ 0, 0 },
    is_dir: bool = false,
};

const Cache = struct {
    trusted_ready: bool = false,
    language: vcs_panel.Language = .en,
    kind: ?identity.Kind = null,
    root: identity.Path = .{},
    files: contract.FileList = .{},
    digest: u64 = 0,
};

pub const Integrations = struct {
    user: *anyopaque,
    on_status_click: *const fn (*anyopaque) void,
    on_file_event: *const fn (*anyopaque) void,

    statusbar: ?raw.PulseStatusBarV1 = null,
    status_handle: raw.PulseStatusItemHandle = 0,
    status_visible: bool = false,

    fileevents: ?raw.PulseFileEventsV1 = null,
    fileevents_sub: raw.PulseFileEventSubscription = 0,

    columns: ?raw.PulseColumnsV1 = null,
    column_handle: raw.PulseColumnHandle = 0,
    badge_handle: raw.PulseColumnHandle = 0,

    mutex: std.atomic.Mutex = .unlocked,
    cache: Cache = .{},
    active: bool = false,

    const initial: Integrations = .{
        .user = undefined,
        .on_status_click = undefined,
        .on_file_event = undefined,
    };

    fn lockCache(self: *Integrations) void {
        while (!self.mutex.tryLock()) std.atomic.spinLoopHint();
    }

    pub fn initInPlace(
        self: *Integrations,
        user: *anyopaque,
        on_status_click: *const fn (*anyopaque) void,
        on_file_event: *const fn (*anyopaque) void,
    ) void {
        @memcpy(std.mem.asBytes(self), std.mem.asBytes(&initial));
        self.user = user;
        self.on_status_click = on_status_click;
        self.on_file_event = on_file_event;
    }

    pub fn open(self: *Integrations, host: host_mod.Host, language: vcs_panel.Language) void {
        if (self.active) return;
        self.active = true;
        {
            self.lockCache();
            defer self.mutex.unlock();
            self.cache.language = language;
            self.cache.trusted_ready = false;
            self.cache.root = .{};
            self.cache.files = .{};
            self.cache.digest = 0;
        }
        self.openStatusBar(host, language);
        self.openFileEvents(host);
        self.openColumns(host, language);
    }

    fn openStatusBar(self: *Integrations, host: host_mod.Host, language: vcs_panel.Language) void {
        const table = (host.queryOptional(
            raw.PulseStatusBarV1,
            raw.PULSE_STATUSBAR_INTERFACE_NAME,
            raw.PULSE_STATUSBAR_VERSION_1,
        ) catch null) orelse return;
        if (table.add_item == null or table.update_item == null or table.remove_item == null) return;
        var desc = std.mem.zeroes(raw.PulseStatusItemDesc);
        desc.size = @sizeOf(raw.PulseStatusItemDesc);
        desc.tone = raw.PULSE_STATUS_TONE_MUTED;
        desc.id = abi.view(status_item_id);
        desc.text = abi.view("VCS");
        desc.icon = abi.view("#18");
        desc.tooltip = abi.view(if (language == .zh) "Pulse VCS（点击打开或刷新面板）" else "Pulse VCS (click to open or refresh panel)");
        desc.on_click = &onStatusClick;
        desc.user = self;
        var handle: raw.PulseStatusItemHandle = 0;
        if (table.add_item.?(table.context, &desc, &handle) != abi.ok or handle == 0) {
            diag.event("vcs-statusbar-add-failed");
            return;
        }
        self.statusbar = table;
        self.status_handle = handle;
        self.status_visible = true;
        if (table.set_visible) |set_vis| {
            _ = set_vis(table.context, handle, 0);
            self.status_visible = false;
        }
    }

    fn openFileEvents(self: *Integrations, host: host_mod.Host) void {
        const table = (host.queryOptional(
            raw.PulseFileEventsV1,
            raw.PULSE_FILEEVENTS_INTERFACE_NAME,
            raw.PULSE_FILEEVENTS_VERSION_1,
        ) catch null) orelse return;
        if (table.subscribe == null or table.unsubscribe == null) return;
        var sub: raw.PulseFileEventSubscription = 0;
        if (table.subscribe.?(table.context, raw.PULSE_FILE_EVENT_ALL_KINDS, &onFileEvent, self, &sub) != abi.ok or sub == 0) {
            diag.event("vcs-fileevents-subscribe-failed");
            return;
        }
        self.fileevents = table;
        self.fileevents_sub = sub;
    }

    fn openColumns(self: *Integrations, host: host_mod.Host, language: vcs_panel.Language) void {
        const table = (host.queryOptional(
            raw.PulseColumnsV1,
            raw.PULSE_COLUMNS_INTERFACE_NAME,
            raw.PULSE_COLUMNS_VERSION_1,
        ) catch null) orelse return;
        if (table.register_column == null or table.register_badge == null or table.invalidate == null or table.unregister == null) return;
        self.columns = table;

        var col = std.mem.zeroes(raw.PulseColumnDesc);
        col.size = @sizeOf(raw.PulseColumnDesc);
        col.applies_to = raw.PULSE_COLUMN_APPLIES_ALL;
        col.id = abi.view(column_id);
        col.title = abi.view(if (language == .zh) "VCS 状态" else "VCS Status");
        col.width_dip = 112;
        col.@"align" = raw.PULSE_COLUMN_ALIGN_START;
        col.query = &queryColumn;
        col.user = self;
        var col_handle: raw.PulseColumnHandle = 0;
        if (table.register_column.?(table.context, &col, &col_handle) == abi.ok and col_handle != 0) {
            self.column_handle = col_handle;
        } else {
            diag.event("vcs-column-register-failed");
        }

        var badge = std.mem.zeroes(raw.PulseBadgeDesc);
        badge.size = @sizeOf(raw.PulseBadgeDesc);
        badge.applies_to = raw.PULSE_COLUMN_APPLIES_ALL;
        badge.id = abi.view(badge_id);
        badge.title = abi.view(if (language == .zh) "VCS 标记" else "VCS Badge");
        badge.query = &queryBadge;
        badge.user = self;
        var badge_handle: raw.PulseColumnHandle = 0;
        if (table.register_badge.?(table.context, &badge, &badge_handle) == abi.ok and badge_handle != 0) {
            self.badge_handle = badge_handle;
        } else {
            diag.event("vcs-badge-register-failed");
        }
    }

    pub noinline fn syncFromBinding(self: *Integrations, binding: *const host_query.Binding) void {
        if (!self.active) return;
        const view = &binding.controller.current;
        const trusted_ready = binding.accepting and !binding.metadata_only and !binding.approval_locked and
            view.phase == .ready and !view.stale and view.workspace != null and view.snapshot != null;
        const preview_only = binding.accepting and binding.metadata_only and view.workspace != null;
        self.updateStatusBarFromBinding(binding, trusted_ready, preview_only);
        self.updateColumnCacheFromBinding(binding, trusted_ready);
    }

    noinline fn updateColumnCacheFromBinding(self: *Integrations, binding: *const host_query.Binding, trusted_ready: bool) void {
        const view = &binding.controller.current;
        var changed = false;
        var language_changed = false;
        {
            self.lockCache();
            defer self.mutex.unlock();
            language_changed = self.cache.language != binding.language;
            self.cache.language = binding.language;
            if (trusted_ready) {
                const ws = &view.workspace.?;
                const snap = &view.snapshot.?;
                const next_digest = computeFilesDigest(ws.kind, ws.root.slice(), &snap.files);
                if (!self.cache.trusted_ready or self.cache.digest != next_digest or language_changed) {
                    self.cache.trusted_ready = true;
                    self.cache.kind = ws.kind;
                    self.cache.root = ws.root;
                    self.cache.files = snap.files;
                    self.cache.digest = next_digest;
                    changed = true;
                }
            } else if (self.cache.trusted_ready) {
                self.cache.trusted_ready = false;
                self.cache.kind = null;
                self.cache.root = .{};
                self.cache.files = .{};
                self.cache.digest = 0;
                changed = true;
            }
        }
        if (self.columns) |table| {
            if (language_changed) {
                if (table.set_title) |set_title| {
                    if (self.column_handle != 0) {
                        _ = set_title(table.context, self.column_handle, abi.view(if (binding.language == .zh) "VCS 状态" else "VCS Status"));
                    }
                    if (self.badge_handle != 0) {
                        _ = set_title(table.context, self.badge_handle, abi.view(if (binding.language == .zh) "VCS 标记" else "VCS Badge"));
                    }
                }
            }
            if (changed) {
                if (table.invalidate) |inv| {
                    if (self.column_handle != 0) _ = inv(table.context, self.column_handle, abi.view(""));
                    if (self.badge_handle != 0) _ = inv(table.context, self.badge_handle, abi.view(""));
                }
            }
        }
    }

    noinline fn updateStatusBarFromBinding(self: *Integrations, binding: *const host_query.Binding, trusted_ready: bool, preview_only: bool) void {
        const table = self.statusbar orelse return;
        if (self.status_handle == 0) return;
        const view = &binding.controller.current;
        var text_buf: [64]u8 = undefined;
        var tip_buf: [256]u8 = undefined;

        var tone: u32 = raw.PULSE_STATUS_TONE_MUTED;
        var visible = false;
        var text: []const u8 = "VCS";
        var tooltip: []const u8 = if (binding.language == .zh) "Pulse VCS（点击打开面板）" else "Pulse VCS (click to open panel)";

        if (trusted_ready) {
            const ws = &view.workspace.?;
            const snap = &view.snapshot.?;
            visible = true;
            const formatted = formatStatusChip(&text_buf, &tip_buf, binding.language, ws.kind, ws.root.slice(), snap.reference.slice(), snap.changes, snap.counts, false);
            text = formatted.text;
            tooltip = formatted.tooltip;
            tone = formatted.tone;
        } else if (preview_only) {
            const ws = &view.workspace.?;
            visible = true;
            const ref = if (view.snapshot) |*snap| snap.reference.slice() else "";
            const formatted = formatStatusChip(&text_buf, &tip_buf, binding.language, ws.kind, ws.root.slice(), ref, .{}, .{}, true);
            text = formatted.text;
            tooltip = formatted.tooltip;
            tone = formatted.tone;
        }

        if (!visible) {
            if (self.status_visible) {
                if (table.set_visible) |set_vis| {
                    _ = set_vis(table.context, self.status_handle, 0);
                    self.status_visible = false;
                }
            }
            return;
        }

        var desc = std.mem.zeroes(raw.PulseStatusItemDesc);
        desc.size = @sizeOf(raw.PulseStatusItemDesc);
        desc.tone = tone;
        desc.id = abi.view(status_item_id);
        desc.text = abi.view(text);
        desc.icon = abi.view("#18");
        desc.tooltip = abi.view(tooltip);
        desc.on_click = &onStatusClick;
        desc.user = self;
        _ = table.update_item.?(table.context, self.status_handle, &desc);
        if (!self.status_visible) {
            if (table.set_visible) |set_vis| {
                _ = set_vis(table.context, self.status_handle, 1);
                self.status_visible = true;
            }
        }
    }

    pub fn close(self: *Integrations) host_mod.Error!void {
        self.active = false;
        var failure: ?host_mod.Error = null;

        // Unregister columns & badges FIRST so any running host worker query
        // returns before cache/instance teardown proceeds.
        if (self.columns) |table| {
            if (self.column_handle != 0) {
                const status = table.unregister.?(table.context, self.column_handle);
                host_mod.mapStatus(status) catch |err| if (err != error.State) {
                    failure = err;
                };
                if (failure == null) self.column_handle = 0;
            }
            if (self.badge_handle != 0) {
                const status = table.unregister.?(table.context, self.badge_handle);
                host_mod.mapStatus(status) catch |err| if (err != error.State) {
                    if (failure == null) failure = err;
                };
                if (failure == null) self.badge_handle = 0;
            }
            if (self.column_handle == 0 and self.badge_handle == 0) self.columns = null;
        }

        if (self.fileevents) |table| {
            if (self.fileevents_sub != 0) {
                const status = table.unsubscribe.?(table.context, self.fileevents_sub);
                host_mod.mapStatus(status) catch |err| if (err != error.State) {
                    if (failure == null) failure = err;
                };
                if (failure == null) self.fileevents_sub = 0;
            }
            if (self.fileevents_sub == 0) self.fileevents = null;
        }

        if (self.statusbar) |table| {
            if (self.status_handle != 0) {
                const status = table.remove_item.?(table.context, self.status_handle);
                host_mod.mapStatus(status) catch |err| if (err != error.State) {
                    if (failure == null) failure = err;
                };
                if (failure == null) {
                    self.status_handle = 0;
                    self.status_visible = false;
                }
            }
            if (self.status_handle == 0) self.statusbar = null;
        }

        {
            self.lockCache();
            defer self.mutex.unlock();
            self.cache.trusted_ready = false;
            self.cache.kind = null;
            self.cache.root = .{};
            self.cache.files = .{};
            self.cache.digest = 0;
        }

        if (failure) |err| return err;
    }

    pub fn retireAtHostDestroy(self: *Integrations) void {
        self.active = false;
        self.columns = null;
        self.column_handle = 0;
        self.badge_handle = 0;
        self.fileevents = null;
        self.fileevents_sub = 0;
        self.statusbar = null;
        self.status_handle = 0;
        self.status_visible = false;
        self.lockCache();
        defer self.mutex.unlock();
        self.cache.trusted_ready = false;
        self.cache.kind = null;
        self.cache.root = .{};
        self.cache.files = .{};
        self.cache.digest = 0;
    }

    fn onStatusClick(user: ?*anyopaque, handle: raw.PulseStatusItemHandle) callconv(.c) void {
        const self: *Integrations = @ptrCast(@alignCast(user orelse return));
        if (!self.active or handle == 0 or handle != self.status_handle) return;
        self.on_status_click(self.user);
    }

    fn onFileEvent(user: ?*anyopaque, event_ptr: ?*const raw.PulseFileEvent) callconv(.c) void {
        const self: *Integrations = @ptrCast(@alignCast(user orelse return));
        if (!self.active) return;
        const event = event_ptr orelse return;
        if (event.size < @sizeOf(raw.PulseFileEvent) or event.item_count == 0 or event.items == null) return;

        var root_copy: identity.Path = .{};
        var active_trusted = false;
        {
            self.lockCache();
            defer self.mutex.unlock();
            active_trusted = self.cache.trusted_ready and self.cache.root.len != 0;
            if (active_trusted) root_copy = self.cache.root;
        }
        if (!active_trusted) return;

        const root = root_copy.slice();
        const count = @min(event.item_count, 1024);
        var relevant = false;
        for (event.items[0..count]) |*item| {
            if (item.size < @sizeOf(raw.PulseFileEventItem)) continue;
            if (abi.slice(item.source)) |src| {
                if (pathWithinRoot(src, root)) {
                    relevant = true;
                    break;
                }
            }
            if (abi.slice(item.destination)) |dst| {
                if (pathWithinRoot(dst, root)) {
                    relevant = true;
                    break;
                }
            }
        }
        if (relevant) self.on_file_event(self.user);
    }

    noinline fn resolveBatch(
        self: *Integrations,
        batch: *const raw.PulseColumnBatch,
        out: *[max_batch]?LookupMatch,
        out_lang: *vcs_panel.Language,
    ) usize {
        const count: usize = @min(batch.count, max_batch);
        if (count == 0 or batch.items == null) return 0;
        if (batch.is_cancelled) |is_cancelled| {
            if (is_cancelled(batch.context) != 0) return 0;
        }

        self.lockCache();
        defer self.mutex.unlock();
        out_lang.* = self.cache.language;
        if (!self.cache.trusted_ready or !self.cache.files.available or self.cache.files.count == 0 or self.cache.root.len == 0) {
            return 0;
        }
        const root = self.cache.root.slice();
        var rel_buf: [identity.max_path_bytes]u8 = undefined;
        var matched: usize = 0;
        for (0..count) |i| {
            out[i] = null;
            if (batch.is_cancelled) |is_cancelled| {
                if (is_cancelled(batch.context) != 0) return 0;
            }
            const item = &batch.items[i];
            if (item.size < @sizeOf(raw.PulseColumnItem)) continue;
            const path = abi.slice(item.path) orelse continue;
            const rel = relativePath(path, root, &rel_buf) orelse continue;
            if (rel.len == 0) continue;
            const is_dir = (item.flags & raw.PULSE_COLUMN_ITEM_DIRECTORY) != 0;
            out[i] = lookupFileStatus(&self.cache.files, rel, is_dir);
            if (out[i] != null) matched += 1;
        }
        return matched;
    }

    fn queryColumn(user: ?*anyopaque, batch_ptr: ?*const raw.PulseColumnBatch) callconv(.c) abi.Status {
        const self: *Integrations = @ptrCast(@alignCast(user orelse return abi.error_argument));
        const batch = batch_ptr orelse return abi.error_argument;
        if (batch.size < @sizeOf(raw.PulseColumnBatch) or batch.set_text == null) return abi.error_argument;

        var matches: [max_batch]?LookupMatch = @splat(null);
        var lang: vcs_panel.Language = .en;
        if (self.resolveBatch(batch, &matches, &lang) == 0) return abi.ok;

        const count: usize = @min(batch.count, max_batch);
        for (0..count) |i| {
            if (batch.is_cancelled) |is_cancelled| {
                if (is_cancelled(batch.context) != 0) return abi.ok;
            }
            const match = matches[i] orelse continue;
            const cell = columnCellFor(match, lang);
            var value = std.mem.zeroes(raw.PulseColumnValue);
            value.size = @sizeOf(raw.PulseColumnValue);
            value.tone = cell.tone;
            value.text = abi.view(cell.text);
            _ = batch.set_text.?(batch.context, @intCast(i), &value);
        }
        return abi.ok;
    }

    fn queryBadge(user: ?*anyopaque, batch_ptr: ?*const raw.PulseColumnBatch) callconv(.c) abi.Status {
        const self: *Integrations = @ptrCast(@alignCast(user orelse return abi.error_argument));
        const batch = batch_ptr orelse return abi.error_argument;
        if (batch.size < @sizeOf(raw.PulseColumnBatch) or batch.set_badge == null) return abi.error_argument;

        var matches: [max_batch]?LookupMatch = @splat(null);
        var lang: vcs_panel.Language = .en;
        if (self.resolveBatch(batch, &matches, &lang) == 0) return abi.ok;

        const count: usize = @min(batch.count, max_batch);
        for (0..count) |i| {
            if (batch.is_cancelled) |is_cancelled| {
                if (is_cancelled(batch.context) != 0) return abi.ok;
            }
            const match = matches[i] orelse continue;
            const badge = badgeFor(match) orelse continue;
            var value = std.mem.zeroes(raw.PulseBadgeValue);
            value.size = @sizeOf(raw.PulseBadgeValue);
            value.tone = badge.tone;
            value.icon = abi.view(badge.icon);
            _ = batch.set_badge.?(batch.context, @intCast(i), &value);
        }
        return abi.ok;
    }
};

const FormattedChip = struct {
    text: []const u8,
    tooltip: []const u8,
    tone: u32,
};

fn sanitizeNoControl(bytes: []u8) []const u8 {
    for (bytes) |*b| {
        if (b.* < 0x20 or b.* == 0x7f) b.* = ' ';
    }
    return bytes;
}

pub fn formatStatusChip(
    text_buf: *[64]u8,
    tip_buf: *[256]u8,
    lang: vcs_panel.Language,
    kind: identity.Kind,
    root: []const u8,
    reference: []const u8,
    changes: contract.Changes,
    counts: contract.CountAvailability,
    preview_only: bool,
) FormattedChip {
    const provider = kind.displayName();
    var ref_trim = reference;
    if (ref_trim.len > 22) ref_trim = ref_trim[0..22];

    if (preview_only) {
        const text = if (ref_trim.len != 0)
            std.fmt.bufPrint(text_buf, "{s} {s} ({s})", .{
                provider,
                ref_trim,
                if (lang == .zh) "预览" else "preview",
            }) catch provider
        else
            std.fmt.bufPrint(text_buf, "{s} ({s})", .{
                provider,
                if (lang == .zh) "预览" else "preview",
            }) catch provider;
        const tip = std.fmt.bufPrint(tip_buf, "{s}: {s} ({s})", .{
            provider,
            if (root.len > 140) root[root.len - 140 ..] else root,
            if (lang == .zh) "仅元数据预览，未授予执行信任" else "metadata preview only; no execution trust",
        }) catch provider;
        return .{
            .text = sanitizeNoControl(text_buf[0..text.len]),
            .tooltip = sanitizeNoControl(tip_buf[0..tip.len]),
            .tone = raw.PULSE_STATUS_TONE_MUTED,
        };
    }

    const dirty = changes.modified + changes.staged + changes.untracked + changes.conflicted;
    const tone: u32 = if (changes.conflicted != 0)
        raw.PULSE_STATUS_TONE_DANGER
    else if (dirty != 0)
        raw.PULSE_STATUS_TONE_WARNING
    else if (counts.modified == .ready or counts.staged == .ready)
        raw.PULSE_STATUS_TONE_SUCCESS
    else
        raw.PULSE_STATUS_TONE_ACCENT;

    const text = blk: {
        if (changes.conflicted != 0) {
            break :blk std.fmt.bufPrint(text_buf, "{s} {s} !{d}", .{
                provider,
                if (ref_trim.len != 0) ref_trim else "-",
                changes.conflicted,
            }) catch provider;
        }
        if (dirty != 0) {
            break :blk std.fmt.bufPrint(text_buf, "{s} {s} +{d}", .{
                provider,
                if (ref_trim.len != 0) ref_trim else "-",
                dirty,
            }) catch provider;
        }
        break :blk std.fmt.bufPrint(text_buf, "{s} {s}", .{
            provider,
            if (ref_trim.len != 0) ref_trim else if (lang == .zh) "已就绪" else "ready",
        }) catch provider;
    };

    const tip = std.fmt.bufPrint(tip_buf, "{s} {s} | M:{d} S:{d} U:{d} C:{d} | {s}", .{
        provider,
        if (ref_trim.len != 0) ref_trim else "-",
        changes.modified,
        changes.staged,
        changes.untracked,
        changes.conflicted,
        if (root.len > 140) root[root.len - 140 ..] else root,
    }) catch provider;

    return .{
        .text = sanitizeNoControl(text_buf[0..text.len]),
        .tooltip = sanitizeNoControl(tip_buf[0..tip.len]),
        .tone = tone,
    };
}

fn computeFilesDigest(kind: identity.Kind, root: []const u8, files: *const contract.FileList) u64 {
    var hasher = std.hash.Wyhash.init(0x5643535f434f4c53);
    hasher.update(&[_]u8{@backingInt(kind)});
    hasher.update(root);
    hasher.update(&[_]u8{ @intFromBool(files.available), files.count });
    for (files.rows[0..files.count]) |row| {
        hasher.update(&[_]u8{ @backingInt(row.kind), row.xy[0], row.xy[1], @intFromBool(row.tree_conflict) });
        hasher.update(files.slice(row.path));
    }
    return hasher.final();
}

fn isSep(ch: u8) bool {
    return ch == '/' or ch == '\\';
}

fn charEqual(a: u8, b: u8) bool {
    if (isSep(a) and isSep(b)) return true;
    if (builtin.os.tag == .windows) return std.ascii.toLower(a) == std.ascii.toLower(b);
    return a == b;
}

pub fn pathWithinRoot(path: []const u8, root: []const u8) bool {
    var clean_root = root;
    while (clean_root.len > 1 and isSep(clean_root[clean_root.len - 1])) {
        if (clean_root.len == 3 and clean_root[1] == ':') break;
        clean_root = clean_root[0 .. clean_root.len - 1];
    }
    if (clean_root.len == 0 or path.len < clean_root.len) return false;
    for (clean_root, 0..) |ch, i| {
        if (!charEqual(path[i], ch)) return false;
    }
    if (path.len == clean_root.len) return true;
    if (isSep(clean_root[clean_root.len - 1])) return true;
    return isSep(path[clean_root.len]);
}

pub fn relativePath(path: []const u8, root: []const u8, out: []u8) ?[]const u8 {
    if (!pathWithinRoot(path, root)) return null;
    var clean_root = root;
    while (clean_root.len > 1 and isSep(clean_root[clean_root.len - 1])) {
        if (clean_root.len == 3 and clean_root[1] == ':') break;
        clean_root = clean_root[0 .. clean_root.len - 1];
    }
    var rest = path[clean_root.len..];
    while (rest.len != 0 and isSep(rest[0])) rest = rest[1..];
    while (rest.len != 0 and isSep(rest[rest.len - 1])) rest = rest[0 .. rest.len - 1];
    if (rest.len > out.len) return null;
    for (rest, 0..) |ch, i| {
        out[i] = if (ch == '\\') '/' else ch;
    }
    return out[0..rest.len];
}

fn relEqual(a: []const u8, b: []const u8) bool {
    var a_clean = a;
    var b_clean = b;
    while (a_clean.len != 0 and isSep(a_clean[a_clean.len - 1])) a_clean = a_clean[0 .. a_clean.len - 1];
    while (b_clean.len != 0 and isSep(b_clean[b_clean.len - 1])) b_clean = b_clean[0 .. b_clean.len - 1];
    if (a_clean.len != b_clean.len) return false;
    for (a_clean, b_clean) |x, y| {
        if (!charEqual(x, y)) return false;
    }
    return true;
}

fn relStartsWithDir(entry_path: []const u8, dir_rel: []const u8) bool {
    if (entry_path.len <= dir_rel.len) return false;
    for (dir_rel, 0..) |ch, i| {
        if (!charEqual(entry_path[i], ch)) return false;
    }
    return isSep(entry_path[dir_rel.len]);
}

fn kindPriority(kind: contract.FileList.Kind) u8 {
    return switch (kind) {
        .conflict, .obstructed => 6,
        .deleted, .missing => 5,
        .modified, .property, .replaced => 4,
        .added, .renamed, .copied => 3,
        .untracked => 2,
        .incomplete, .external, .unknown => 1,
        .ignored => 0,
    };
}

fn lookupFileStatus(files: *const contract.FileList, rel: []const u8, is_dir: bool) ?LookupMatch {
    var best: ?LookupMatch = null;
    for (files.rows[0..files.count]) |row| {
        const entry = files.slice(row.path);
        if (relEqual(entry, rel)) {
            return .{ .kind = if (row.tree_conflict) .conflict else row.kind, .xy = row.xy, .is_dir = is_dir };
        }
        if (is_dir and relStartsWithDir(entry, rel)) {
            const effective_kind: contract.FileList.Kind = if (row.tree_conflict) .conflict else row.kind;
            if (best == null or kindPriority(effective_kind) > kindPriority(best.?.kind)) {
                best = .{ .kind = effective_kind, .xy = .{ 0, 0 }, .is_dir = true };
            }
        }
    }
    return best;
}

const CellSpec = struct {
    text: []const u8,
    tone: u32,
};

fn columnCellFor(match: LookupMatch, lang: vcs_panel.Language) CellSpec {
    if (match.is_dir) {
        return switch (match.kind) {
            .conflict, .obstructed => .{ .text = if (lang == .zh) "含冲突" else "Contains conflict", .tone = raw.PULSE_COLUMN_TONE_DANGER },
            .untracked => .{ .text = if (lang == .zh) "含未跟踪" else "Has untracked", .tone = raw.PULSE_COLUMN_TONE_ACCENT },
            .ignored => .{ .text = if (lang == .zh) "已忽略" else "Ignored", .tone = raw.PULSE_COLUMN_TONE_MUTED },
            else => .{ .text = if (lang == .zh) "含变更" else "Contains changes", .tone = raw.PULSE_COLUMN_TONE_WARNING },
        };
    }
    if (match.xy[0] != 0 and match.xy[0] != ' ' and match.xy[0] != '?' and match.xy[0] != '!' and
        match.xy[1] != 0 and match.xy[1] != ' ' and match.kind == .modified)
    {
        return .{ .text = if (lang == .zh) "已暂存+修改" else "Staged + Modified", .tone = raw.PULSE_COLUMN_TONE_WARNING };
    }
    return switch (match.kind) {
        .conflict, .obstructed => .{ .text = if (lang == .zh) "冲突" else "Conflict", .tone = raw.PULSE_COLUMN_TONE_DANGER },
        .modified, .property, .replaced => .{ .text = if (lang == .zh) "已修改" else "Modified", .tone = raw.PULSE_COLUMN_TONE_WARNING },
        .added => .{ .text = if (lang == .zh) "新增" else "Added", .tone = raw.PULSE_COLUMN_TONE_SUCCESS },
        .renamed => .{ .text = if (lang == .zh) "重命名" else "Renamed", .tone = raw.PULSE_COLUMN_TONE_SUCCESS },
        .copied => .{ .text = if (lang == .zh) "已复制" else "Copied", .tone = raw.PULSE_COLUMN_TONE_SUCCESS },
        .deleted, .missing => .{ .text = if (lang == .zh) "已删除" else "Deleted", .tone = raw.PULSE_COLUMN_TONE_DANGER },
        .untracked => .{ .text = if (lang == .zh) "未跟踪" else "Untracked", .tone = raw.PULSE_COLUMN_TONE_ACCENT },
        .ignored => .{ .text = if (lang == .zh) "已忽略" else "Ignored", .tone = raw.PULSE_COLUMN_TONE_MUTED },
        .incomplete, .external, .unknown => .{ .text = if (lang == .zh) "已变更" else "Changed", .tone = raw.PULSE_COLUMN_TONE_DEFAULT },
    };
}

const BadgeSpec = struct {
    icon: []const u8,
    tone: u32,
};

fn badgeFor(match: LookupMatch) ?BadgeSpec {
    return switch (match.kind) {
        .conflict, .obstructed => .{ .icon = "#53", .tone = raw.PULSE_COLUMN_TONE_DANGER },
        .modified, .property, .replaced => .{ .icon = "#23", .tone = raw.PULSE_COLUMN_TONE_WARNING },
        .added, .renamed, .copied => .{ .icon = "#16", .tone = raw.PULSE_COLUMN_TONE_SUCCESS },
        .deleted, .missing => .{ .icon = "#32", .tone = raw.PULSE_COLUMN_TONE_DANGER },
        .untracked => .{ .icon = "#31", .tone = raw.PULSE_COLUMN_TONE_ACCENT },
        .ignored => null,
        .incomplete, .external, .unknown => .{ .icon = "#52", .tone = raw.PULSE_COLUMN_TONE_DEFAULT },
    };
}

test "pathWithinRoot and relativePath enforce strict directory boundaries" {
    var buf: [256]u8 = undefined;
    try std.testing.expect(pathWithinRoot("/work/repo", "/work/repo"));
    try std.testing.expect(pathWithinRoot("/work/repo/src/main.zig", "/work/repo"));
    try std.testing.expect(pathWithinRoot("/work/repo/src/main.zig", "/work/repo/"));
    try std.testing.expect(!pathWithinRoot("/work/repo2/src/main.zig", "/work/repo"));
    try std.testing.expectEqualStrings("src/main.zig", relativePath("/work/repo/src/main.zig", "/work/repo/", &buf).?);
    try std.testing.expect(relativePath("/work/repo2/src/main.zig", "/work/repo", &buf) == null);
}

test "formatStatusChip enforces bounds and tone selection" {
    var text_buf: [64]u8 = undefined;
    var tip_buf: [256]u8 = undefined;

    const clean = formatStatusChip(&text_buf, &tip_buf, .en, .git, "/work/repo", "main", .{}, .{ .modified = .ready }, false);
    try std.testing.expectEqual(@as(u32, raw.PULSE_STATUS_TONE_SUCCESS), clean.tone);
    try std.testing.expectEqualStrings("Git main", clean.text);

    const conflict = formatStatusChip(&text_buf, &tip_buf, .zh, .jj, "/work/repo", "main\x07", .{ .conflicted = 2, .modified = 1 }, .{ .modified = .ready }, false);
    try std.testing.expectEqual(@as(u32, raw.PULSE_STATUS_TONE_DANGER), conflict.tone);
    try std.testing.expect(std.mem.indexOfScalar(u8, conflict.text, 0x07) == null);

    const preview = formatStatusChip(&text_buf, &tip_buf, .zh, .svn, "/work/repo", "trunk", .{}, .{}, true);
    try std.testing.expectEqual(@as(u32, raw.PULSE_STATUS_TONE_MUTED), preview.tone);
    try std.testing.expect(std.mem.indexOf(u8, preview.text, "预览") != null);
}

test "v1.0.62 statusbar, fileevents, and columns integrate cleanly and degrade on older hosts" {
    const MockHost = struct {
        available: bool = true,
        status_added: usize = 0,
        status_updated: usize = 0,
        status_removed: usize = 0,
        status_visible_val: u32 = 1,
        status_click_cb: raw.PulseStatusItemClickFn = null,
        status_click_user: ?*anyopaque = null,

        fe_subscribed: usize = 0,
        fe_unsubscribed: usize = 0,
        fe_cb: raw.PulseFileEventFn = null,
        fe_user: ?*anyopaque = null,

        col_registered: usize = 0,
        badge_registered: usize = 0,
        col_invalidated: usize = 0,
        col_unregistered: usize = 0,
        col_query: raw.PulseColumnQueryFn = null,
        col_user: ?*anyopaque = null,
        badge_query: raw.PulseColumnQueryFn = null,
        badge_user: ?*anyopaque = null,

        clicks_seen: usize = 0,
        events_seen: usize = 0,

        fn onClick(user: *anyopaque) void {
            const self: *@This() = @ptrCast(@alignCast(user));
            self.clicks_seen += 1;
        }
        fn onEvent(user: *anyopaque) void {
            const self: *@This() = @ptrCast(@alignCast(user));
            self.events_seen += 1;
        }

        fn addItem(ctx: ?*anyopaque, desc: ?*const raw.PulseStatusItemDesc, out: ?*raw.PulseStatusItemHandle) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (desc == null or out == null) return abi.error_argument;
            self.status_added += 1;
            self.status_click_cb = desc.?.on_click;
            self.status_click_user = desc.?.user;
            out.?.* = 11;
            return abi.ok;
        }
        fn updateItem(ctx: ?*anyopaque, handle: raw.PulseStatusItemHandle, desc: ?*const raw.PulseStatusItemDesc) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (handle != 11 or desc == null) return abi.error_argument;
            self.status_updated += 1;
            return abi.ok;
        }
        fn setVisible(ctx: ?*anyopaque, handle: raw.PulseStatusItemHandle, visible: u32) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (handle != 11) return abi.error_argument;
            self.status_visible_val = visible;
            return abi.ok;
        }
        fn removeItem(ctx: ?*anyopaque, handle: raw.PulseStatusItemHandle) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (handle != 11) return abi.error_argument;
            self.status_removed += 1;
            return abi.ok;
        }

        fn subscribeFe(ctx: ?*anyopaque, kinds: u32, cb: raw.PulseFileEventFn, user: ?*anyopaque, out: ?*raw.PulseFileEventSubscription) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (kinds != raw.PULSE_FILE_EVENT_ALL_KINDS or cb == null or out == null) return abi.error_argument;
            self.fe_subscribed += 1;
            self.fe_cb = cb;
            self.fe_user = user;
            out.?.* = 22;
            return abi.ok;
        }
        fn unsubscribeFe(ctx: ?*anyopaque, sub: raw.PulseFileEventSubscription) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (sub != 22) return abi.error_argument;
            self.fe_unsubscribed += 1;
            return abi.ok;
        }

        fn registerCol(ctx: ?*anyopaque, desc: ?*const raw.PulseColumnDesc, out: ?*raw.PulseColumnHandle) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (desc == null or out == null) return abi.error_argument;
            self.col_registered += 1;
            self.col_query = desc.?.query;
            self.col_user = desc.?.user;
            out.?.* = 33;
            return abi.ok;
        }
        fn registerBadge(ctx: ?*anyopaque, desc: ?*const raw.PulseBadgeDesc, out: ?*raw.PulseColumnHandle) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (desc == null or out == null) return abi.error_argument;
            self.badge_registered += 1;
            self.badge_query = desc.?.query;
            self.badge_user = desc.?.user;
            out.?.* = 34;
            return abi.ok;
        }
        fn invalidateCol(ctx: ?*anyopaque, handle: raw.PulseColumnHandle, path: abi.StringView) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            _ = path;
            if (handle != 33 and handle != 34) return abi.error_argument;
            self.col_invalidated += 1;
            return abi.ok;
        }
        fn unregisterCol(ctx: ?*anyopaque, handle: raw.PulseColumnHandle) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (handle != 33 and handle != 34) return abi.error_argument;
            self.col_unregistered += 1;
            return abi.ok;
        }

        fn queryInterface(ctx: ?*anyopaque, name: abi.StringView, version: u32, out: ?*anyopaque, size: u32) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            if (!self.available or version != 1 or out == null) return abi.error_unavailable;
            const n = abi.slice(name) orelse return abi.error_argument;
            if (std.mem.eql(u8, n, raw.PULSE_STATUSBAR_INTERFACE_NAME)) {
                if (size < @sizeOf(raw.PulseStatusBarV1)) return abi.error_abi;
                const dst: *raw.PulseStatusBarV1 = @ptrCast(@alignCast(out.?));
                dst.* = .{
                    .size = @sizeOf(raw.PulseStatusBarV1),
                    .version = 1,
                    .context = self,
                    .add_item = &addItem,
                    .update_item = &updateItem,
                    .set_visible = &setVisible,
                    .remove_item = &removeItem,
                };
                return abi.ok;
            }
            if (std.mem.eql(u8, n, raw.PULSE_FILEEVENTS_INTERFACE_NAME)) {
                if (size < @sizeOf(raw.PulseFileEventsV1)) return abi.error_abi;
                const dst: *raw.PulseFileEventsV1 = @ptrCast(@alignCast(out.?));
                dst.* = .{
                    .size = @sizeOf(raw.PulseFileEventsV1),
                    .version = 1,
                    .context = self,
                    .subscribe = &subscribeFe,
                    .unsubscribe = &unsubscribeFe,
                };
                return abi.ok;
            }
            if (std.mem.eql(u8, n, raw.PULSE_COLUMNS_INTERFACE_NAME)) {
                if (size < @sizeOf(raw.PulseColumnsV1)) return abi.error_abi;
                const dst: *raw.PulseColumnsV1 = @ptrCast(@alignCast(out.?));
                dst.* = .{
                    .size = @sizeOf(raw.PulseColumnsV1),
                    .version = 1,
                    .context = self,
                    .register_column = &registerCol,
                    .register_badge = &registerBadge,
                    .invalidate = &invalidateCol,
                    .unregister = &unregisterCol,
                };
                return abi.ok;
            }
            return abi.error_unavailable;
        }
    };

    const BatchSink = struct {
        cancelled: bool = false,
        texts: [4]?[]const u8 = @splat(null),
        badges: [4]?[]const u8 = @splat(null),

        fn isCancelled(ctx: ?*anyopaque) callconv(.c) u32 {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            return @intFromBool(self.cancelled);
        }
        fn setText(ctx: ?*anyopaque, index: u32, value: ?*const raw.PulseColumnValue) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            self.texts[index] = abi.slice(value.?.text);
            return abi.ok;
        }
        fn setBadge(ctx: ?*anyopaque, index: u32, value: ?*const raw.PulseBadgeValue) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(ctx.?));
            self.badges[index] = abi.slice(value.?.icon);
            return abi.ok;
        }
    };

    // 1. Old V1 host without optional v1.0.62 interfaces degrades silently.
    var old_mock: MockHost = .{ .available = false };
    const old_raw_host: abi.HostV1 = .{ .size = @sizeOf(abi.HostV1), .version = abi.abi_version, .context = &old_mock, .query_interface = &MockHost.queryInterface };
    const old_host = try host_mod.Host.init(&old_raw_host);
    const old_int = try std.testing.allocator.create(Integrations);
    defer std.testing.allocator.destroy(old_int);
    old_int.initInPlace(&old_mock, &MockHost.onClick, &MockHost.onEvent);
    old_int.open(old_host, .en);
    try std.testing.expect(old_int.statusbar == null and old_int.fileevents == null and old_int.columns == null);
    try old_int.close();

    // 2. Full v1.0.62 host exercises statusbar, fileevents, and columns/badges.
    var mock: MockHost = .{};
    const raw_host: abi.HostV1 = .{ .size = @sizeOf(abi.HostV1), .version = abi.abi_version, .context = &mock, .query_interface = &MockHost.queryInterface };
    const host = try host_mod.Host.init(&raw_host);
    const integ = try std.testing.allocator.create(Integrations);
    defer std.testing.allocator.destroy(integ);
    integ.initInPlace(&mock, &MockHost.onClick, &MockHost.onEvent);
    integ.open(host, .en);
    try std.testing.expectEqual(@as(usize, 1), mock.status_added);
    try std.testing.expectEqual(@as(usize, 1), mock.fe_subscribed);
    try std.testing.expectEqual(@as(usize, 1), mock.col_registered);
    try std.testing.expectEqual(@as(usize, 1), mock.badge_registered);

    // Populate trusted cache directly and test column + badge + file events.
    {
        integ.lockCache();
        defer integ.mutex.unlock();
        integ.cache.trusted_ready = true;
        integ.cache.kind = .git;
        integ.cache.root = try identity.Path.init("/work/repo");
        integ.cache.files = .{ .available = true };
        integ.cache.files.add("src/main.zig", "", .{ .path = .{}, .kind = .modified, .xy = .{ 'M', 'M' } });
        integ.cache.files.add("src/conflict.zig", "", .{ .path = .{}, .kind = .conflict });
        integ.cache.files.add("new.txt", "", .{ .path = .{}, .kind = .untracked });
    }

    const items = [_]raw.PulseColumnItem{
        .{ .size = @sizeOf(raw.PulseColumnItem), .flags = 0, .path = abi.view("/work/repo/src/main.zig"), .size_bytes = 10, .modified_unix_ms = 1 },
        .{ .size = @sizeOf(raw.PulseColumnItem), .flags = raw.PULSE_COLUMN_ITEM_DIRECTORY, .path = abi.view("/work/repo/src"), .size_bytes = 0, .modified_unix_ms = 1 },
        .{ .size = @sizeOf(raw.PulseColumnItem), .flags = 0, .path = abi.view("/work/repo/clean.zig"), .size_bytes = 5, .modified_unix_ms = 1 },
        .{ .size = @sizeOf(raw.PulseColumnItem), .flags = 0, .path = abi.view("/work/repo/new.txt"), .size_bytes = 5, .modified_unix_ms = 1 },
    };
    var sink: BatchSink = .{};
    const batch: raw.PulseColumnBatch = .{
        .size = @sizeOf(raw.PulseColumnBatch),
        .count = items.len,
        .items = &items,
        .context = &sink,
        .is_cancelled = &BatchSink.isCancelled,
        .set_text = &BatchSink.setText,
        .set_badge = &BatchSink.setBadge,
    };
    try std.testing.expectEqual(abi.ok, mock.col_query.?(mock.col_user, &batch));
    try std.testing.expectEqual(abi.ok, mock.badge_query.?(mock.badge_user, &batch));
    try std.testing.expectEqualStrings("Staged + Modified", sink.texts[0].?);
    try std.testing.expectEqualStrings("Contains conflict", sink.texts[1].?);
    try std.testing.expect(sink.texts[2] == null);
    try std.testing.expectEqualStrings("Untracked", sink.texts[3].?);
    try std.testing.expectEqualStrings("#23", sink.badges[0].?);
    try std.testing.expectEqualStrings("#53", sink.badges[1].?);
    try std.testing.expect(sink.badges[2] == null);
    try std.testing.expectEqualStrings("#31", sink.badges[3].?);

    // Cancelled batch produces no writes.
    var cancelled_sink: BatchSink = .{ .cancelled = true };
    var cancelled_batch = batch;
    cancelled_batch.context = &cancelled_sink;
    try std.testing.expectEqual(abi.ok, mock.col_query.?(mock.col_user, &cancelled_batch));
    try std.testing.expect(cancelled_sink.texts[0] == null);

    // Status bar click triggers callback.
    mock.status_click_cb.?(mock.status_click_user, 11);
    try std.testing.expectEqual(@as(usize, 1), mock.clicks_seen);

    // File events filter strictly by trusted workspace root.
    const outside_item = raw.PulseFileEventItem{ .size = @sizeOf(raw.PulseFileEventItem), .reserved = 0, .source = abi.view("/work/repo2/a.txt"), .destination = abi.view("") };
    const outside_ev = raw.PulseFileEvent{ .size = @sizeOf(raw.PulseFileEvent), .kind = raw.PULSE_FILE_EVENT_DELETE, .sequence = 1, .items = &outside_item, .item_count = 1, .total_count = 1 };
    mock.fe_cb.?(mock.fe_user, &outside_ev);
    try std.testing.expectEqual(@as(usize, 0), mock.events_seen);

    const inside_item = raw.PulseFileEventItem{ .size = @sizeOf(raw.PulseFileEventItem), .reserved = 0, .source = abi.view("/work/repo/src/main.zig"), .destination = abi.view("") };
    const inside_ev = raw.PulseFileEvent{ .size = @sizeOf(raw.PulseFileEvent), .kind = raw.PULSE_FILE_EVENT_RENAME, .sequence = 2, .items = &inside_item, .item_count = 1, .total_count = 1 };
    mock.fe_cb.?(mock.fe_user, &inside_ev);
    try std.testing.expectEqual(@as(usize, 1), mock.events_seen);

    // Clean teardown unregisters everything.
    try integ.close();
    try std.testing.expectEqual(@as(usize, 2), mock.col_unregistered);
    try std.testing.expectEqual(@as(usize, 1), mock.fe_unsubscribed);
    try std.testing.expectEqual(@as(usize, 1), mock.status_removed);
}
