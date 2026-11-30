//! Native VCS candidate. The default source loads one explicitly reviewed
//! Windows user grant; absent grant permits only non-executing metadata preview.
//! Real-host acceptance and production auditor certification are release gates.

const std = @import("std");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");
const async_host = @import("pulse_async_host");
const host_query = @import("vcs_host_query");
const host_integrations = @import("vcs_host_integrations");
const diag = @import("pulse_diagnostics");
const approval = @import("vcs_approval");
const source = @import("vcs_native_source");
const commands = @import("pulse_commands");
const context = @import("pulse_context");
const mount = @import("pulse_ui_mount");
const owner_timer = @import("pulse_owner_timer");
const peer_endpoint = @import("sdk_peer_endpoint");
const project_route = @import("project_route.zig");
const settings_mod = @import("settings.zig");
const vcs_panel = @import("vcs_panel");
const identity = @import("vcs_identity");
const contract = @import("vcs_provider");

const allocator = std.heap.page_allocator;

const Instance = struct {
    host: host_mod.Host,
    settings: ?*settings_mod.Settings = null,
    binding: ?*host_query.Binding = null,
    integrations: ?*host_integrations.Integrations = null,
    session: ?approval.NativeSession = null,
    session_revoked: bool = false,
    active: bool = false,
    menu_table: ?commands.Table = null,
    menu_id: commands.CommandId = 0,
    menu_accepting: bool = false,
    menu_invoking: bool = false,
    peer: peer_endpoint.Endpoint = .{},
    peer_accepting: bool = false,
    peer_toggle_id: commands.CommandId = 0,
    peer_review_id: commands.CommandId = 0,
    poll_enabled: bool = true,
    timer: owner_timer.Timer,
    auto_root: ?identity.Path = null,
    panel_automatic: bool = false,
    mounting_panel: bool = false,

    fn syncTaskTimer(user: *anyopaque) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        const settings_pending = if (self.settings) |settings| settings.hasPendingTask() else false;
        const panel_pending = if (self.binding) |binding| binding.hasPendingTask() else false;
        self.timer.set(self.poll_enabled and (settings_pending or panel_pending or self.peer.enabled())) catch |err| {
            diag.event(@errorName(err));
        };
    }

    fn pollTasks(user: *anyopaque) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        if (!self.poll_enabled) return;
        if (self.peer.enabled()) {
            if (!self.peer_accepting) {
                self.peer.close();
            } else {
                const opened = if (self.binding) |binding| binding.model != null else false;
                if (!self.peer.tick(.{ .mask = 15, .values = .{ 1, @intFromBool(opened), @intFromBool(self.active), @intFromBool(self.peer.pending_open), 0, 0, 0, 0 } })) diag.event("vcs-peer-closed");
            }
        }
        if (self.settings) |settings| settings.checkPendingTasks();
        if (self.binding) |binding| binding.checkPendingTask() catch |err| {
            if (binding.last_error == null or binding.last_error.? != err) diag.status("vcs-panel-task-poll", statusOf(err));
            binding.last_error = err;
        };
        syncTaskTimer(self);
    }

    // Entry-time registration is required by commands.h: discovering a menu
    // must not open the panel or acquire the protected Git grant.
    fn registerMenu(self: *Instance) void {
        const table = commands.Table.init(self.host) catch |err| {
            diag.status("vcs-menu-unavailable", @intFromError(err));
            return;
        };
        if (table.raw.unregister_command == null) return;
        var item = commands.descriptor("vcs.open-current", "VCS: Current or selected item / 当前或选中项目", &invokeMenu);
        item.kinds = commands.Kind.files | commands.Kind.directories;
        item.min_selection = 0;
        item.max_selection = 4096;
        item.user = self;
        self.menu_table = table;
        self.menu_id = table.register(&item) catch |err| {
            diag.status("vcs-menu-register-failed", @intFromError(err));
            return;
        };
        // A successful zero ID is unusable; never admit its callbacks.
        self.menu_accepting = self.menu_id != 0;
        diag.status("vcs-menu-registered", @intFromBool(self.menu_accepting));
        var toggle = commands.descriptor("vcs.peer-toggle", "VCS: Toggle Smart Shelf link / 切换灵动架连接", &onPeerCommand);
        toggle.kinds = commands.Kind.files | commands.Kind.directories | commands.Kind.background;
        toggle.max_selection = 4096;
        toggle.user = self;
        self.peer_toggle_id = table.register(&toggle) catch 0;
        var review = commands.descriptor("vcs.peer-review", "VCS: Open requested panel / 确认灵动架请求", &onPeerCommand);
        review.kinds = toggle.kinds;
        review.max_selection = 4096;
        review.user = self;
        self.peer_review_id = table.register(&review) catch 0;
    }

    fn openFromMenu(self: *Instance) host_mod.Error!void {
        if (self.active) {
            if (self.binding) |binding| {
                if (binding.accepting) {
                    // Refresh the owner context synchronously, without using
                    // selected filenames as an authorization or tool argument.
                    try binding.navigation.refreshCurrent();
                    binding.pump() catch |err| {
                        if (err != error.State) return err;
                        if (binding.accepting and binding.model != null) {
                            try binding.detachPanel();
                        } else if (!binding.accepting) {
                            // A failed detach still owns its bindings.
                            try self.stop();
                        } else return err;
                    };
                } else try self.stop();
            } else return error.State;
        } else if (self.binding != null or self.session != null) {
            try self.stop();
        }
        try self.start();
        const binding = self.binding orelse return error.State;
        if (binding.model == null) {
            binding.open(self.host) catch |err| {
                diag.status("vcs-panel-open", statusOf(err));
                if (self.settings) |settings| settings.setMainPanelFailed(true);
                return err;
            };
            diag.event("vcs-panel-created-and-subscribed");
            try binding.render();
        }
        if (self.settings) |settings| settings.setMainPanelFailed(false);
        self.panel_automatic = false;
        const model = binding.model orelse return error.State;
        // Best effort only: the host can refuse an occupied sidebar. The
        // existing panel remains the fallback and retains its ownership.
        if (mount.Mount.init(self.host)) |placement| {
            placement.request(model.id, .sidebar) catch |err| diag.status("vcs-menu-mount-refused", @intFromError(err));
        } else |err| diag.status("vcs-menu-mount-unavailable", @intFromError(err));
    }

    fn openSettings(self: *Instance) void {
        if (self.settings == null) {
            const settings = allocator.create(settings_mod.Settings) catch {
                diag.event("vcs-settings-allocation-failed");
                return;
            };
            settings.initInPlace(self.host, self, &currentProject, &settingsUpdated);
            settings.folder_opened = &selectedFolderOpened;
            settings.task_activity = &syncTaskTimer;
            settings.sidebar_status_changed = &sidebarStatusChanged;
            if (comptime @hasDecl(source, "inspectProjectGrant") and @hasDecl(source, "forgetProjectGrant")) {
                settings.grant_access = .{ .inspect = &inspectProjectGrant, .forget = &forgetProjectGrant, .invalidate = &invalidateProjectGrant };
            }
            self.settings = settings;
        }
        if (self.settings) |settings| settings.open() catch |err| diag.status("vcs-settings-open", statusOf(err));
    }

    fn inspectProjectGrant(_: *anyopaque, root: *const identity.Path, kind: identity.Kind) contract.SavedHint {
        if (comptime @hasDecl(source, "inspectProjectGrant")) return source.inspectProjectGrant(root, kind);
        return .{ .state = .unavailable };
    }

    fn forgetProjectGrant(_: *anyopaque, root: *const identity.Path, kind: identity.Kind) host_mod.Error!void {
        if (comptime @hasDecl(source, "forgetProjectGrant")) return source.forgetProjectGrant(root, kind);
        return error.Unavailable;
    }

    fn invalidateProjectGrant(user: *anyopaque, root: *const identity.Path, kind: identity.Kind) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        if (self.binding) |binding| {
            binding.invalidateSavedScope(root, kind) catch |err| diag.status("vcs-grant-invalidate", @intFromError(err));
        }
    }

    fn selectedFolderOpened(user: *anyopaque) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        self.openFromMenu() catch |err| diag.status("vcs-selected-folder-panel", @intFromError(err));
    }

    fn onStatusBarClick(user: *anyopaque) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        self.openFromMenu() catch |err| diag.status("vcs-statusbar-open", @intFromError(err));
    }

    fn onWorkspaceFileEvent(user: *anyopaque) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        if (!self.active) return;
        if (self.binding) |binding| binding.requestFileEventRefresh();
    }

    fn sidebarStatusChanged(user: *anyopaque) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        if (self.binding) |binding| {
            if (binding.model != null)
                binding.render() catch |err| diag.status("vcs-sidebar-website-render", statusOf(err));
        }
    }

    fn describeForge(user: ?*anyopaque, root: *const identity.Path) ?vcs_panel.ForgeView {
        const self: *Instance = @ptrCast(@alignCast(user orelse return null));
        const settings = self.settings orelse return null;
        return settings.forgeView(root);
    }

    fn openForge(user: ?*anyopaque, index: usize) void {
        const self: *Instance = @ptrCast(@alignCast(user orelse return));
        const settings = self.settings orelse return;
        const current = currentProject(self) orelse return;
        settings.openWorkspaceWebsite(&current.root, index);
    }

    fn syncAutomaticPanel(self: *Instance, binding: *host_query.Binding) void {
        if (!self.active or self.mounting_panel or !binding.accepting) return;
        const settings = self.settings orelse return;
        const view = &binding.controller.current;
        const root = if (view.phase == .ready and !view.stale and view.workspace != null)
            &view.workspace.?.root
        else
            null;
        const configured = if (root) |path| settings.projectForWorkspace(path) != null else false;
        const same_root = if (self.auto_root) |*last|
            if (root) |path| last.eql(path.slice()) else false
        else
            false;
        // While a refresh for the same directory is pending, leave its
        // existing sidebar in place until the new workspace is published.
        if (root == null and (view.phase == .queued or view.phase == .refreshing)) {
            if (self.auto_root) |*last| {
                if (binding.navigation.latest) |*latest| {
                    if (latest.directory()) |directory| {
                        if (host_query.Binding.pathWithinRoot(directory, last.slice())) return;
                    }
                }
            }
        }
        if ((!same_root or !configured) and self.panel_automatic) {
            binding.detachPanel() catch |err| {
                diag.status("vcs-sidebar-detach", statusOf(err));
                return;
            };
            self.panel_automatic = false;
        }
        if (!configured) {
            self.auto_root = null;
            return;
        }
        if (binding.model != null or same_root) return;
        // One attempt per workspace. An occupied sidebar, a narrow host, or
        // closing the panel leaves the status-bar and context-menu launchers.
        self.auto_root = root.?.*;
        const placement = mount.Mount.init(self.host) catch return;
        self.mounting_panel = true;
        defer self.mounting_panel = false;
        binding.open(self.host) catch |err| {
            diag.status("vcs-sidebar-create", statusOf(err));
            return;
        };
        const model = binding.model orelse return;
        const mounted = blk: {
            placement.request(model.id, .sidebar) catch |err| {
                diag.status("vcs-sidebar-mount-set", statusOf(err));
                break :blk false;
            };
            const info = placement.get(model.id) catch |err| {
                diag.status("vcs-sidebar-mount-get", statusOf(err));
                break :blk false;
            };
            diag.status("vcs-sidebar-placement", info.placement);
            break :blk info.placement == @backingInt(mount.Placement.sidebar);
        };
        if (!mounted) {
            binding.detachPanel() catch |err| diag.status("vcs-sidebar-detach", statusOf(err));
            diag.event("vcs-sidebar-slot-unavailable");
            return;
        }
        self.panel_automatic = true;
        diag.event("vcs-sidebar-auto-mounted");
        binding.render() catch |err| diag.status("vcs-sidebar-render", statusOf(err));
    }

    fn onBindingRendered(user: ?*anyopaque) void {
        const self: *Instance = @ptrCast(@alignCast(user orelse return));
        const binding = self.binding orelse return;
        if (self.integrations) |integ| integ.syncFromBinding(binding);
        if (self.settings) |settings| {
            if (binding.metadata_only and binding.controller.current.phase == .ready and !binding.controller.current.stale) {
                if (binding.controller.current.snapshot) |*snapshot| settings.offerDetectedTools(&snapshot.preview_tools);
            }
        }
        syncTaskTimer(self);
        self.syncAutomaticPanel(binding);
    }

    fn sameTools(a: settings_mod.Tools, b: settings_mod.Tools) bool {
        for (a, b) |lhs, rhs| {
            if (lhs == null and rhs == null) continue;
            if (lhs == null or rhs == null) return false;
            if (!lhs.?.eql(rhs.?.slice())) return false;
        }
        return true;
    }

    fn settingsUpdated(user: *anyopaque, tools: settings_mod.Tools, language: vcs_panel.Language) void {
        const self: *Instance = @ptrCast(@alignCast(user));
        if (self.binding) |binding| {
            const tools_changed = !sameTools(binding.configured_tools, tools);
            binding.configured_tools = tools;
            binding.language = language;
            if (tools_changed) binding.local_review = null;
            if (binding.accepting) binding.render() catch |err| diag.status("vcs-settings-view", @intFromError(err));
        }
    }

    fn currentProject(user: *anyopaque) ?settings_mod.Current {
        const self: *Instance = @ptrCast(@alignCast(user));
        const binding = self.binding orelse return null;
        if (!binding.accepting) return null;
        binding.navigation.refreshCurrent() catch return null;
        if (binding.navigation.pending or binding.controller.current.phase != .ready or binding.controller.current.stale) return null;
        const workspace = binding.controller.current.workspace orelse return null;
        const snapshot = binding.controller.current.snapshot orelse return null;
        return .{
            .root = workspace.root,
            .remote = snapshot.remote_web,
            .kind = workspace.kind,
            .availability = snapshot.availability,
            .reference = snapshot.reference,
            .revision = snapshot.revision,
            .changes = snapshot.changes,
            .counts = snapshot.counts,
        };
    }

    fn start(self: *Instance) host_mod.Error!void {
        self.poll_enabled = true;
        self.openSettings();
        if (self.active) {
            if (self.binding) |binding| {
                if (binding.accepting) return;
            }
            return error.State;
        }
        if (self.binding != null or self.session != null) return error.State;
        const table = try async_host.taskTable(self.host);
        const binding = allocator.create(host_query.Binding) catch return error.Initialization;
        binding.initInPlace(table, settings_mod.Locale.auto.language()) catch |err| {
            allocator.destroy(binding);
            return err;
        };
        self.binding = binding;
        errdefer self.stop() catch |err| diag.status("vcs-rollback-failed", @intFromError(err));
        if (self.settings) |settings| {
            if (settings.loaded) {
                binding.configured_tools = settings.stored.tools;
                binding.language = settings.stored.locale.language();
            }
        }
        if (self.integrations == null) {
            if (allocator.create(host_integrations.Integrations)) |integ| {
                integ.initInPlace(self, &onStatusBarClick, &onWorkspaceFileEvent);
                self.integrations = integ;
            } else |_| {
                diag.event("vcs-integrations-allocation-failed");
            }
        }
        if (self.integrations) |integ| {
            integ.open(self.host, binding.language);
        }
        binding.on_rendered = &onBindingRendered;
        binding.on_rendered_user = self;
        if (!self.session_revoked) {
            const input_value = source.acquire(allocator) catch |err| blk: {
                if (comptime @hasDecl(source, "configurePreview")) {
                    diag.status("vcs-approval-unavailable", @intFromError(err));
                    break :blk null;
                } else return err;
            };
            if (input_value) |input| {
                self.session = approval.NativeSession.init(input, allocator);
                try self.session.?.configure(binding);
                // Supported wake hints only; no polling loop. An unavailable
                // dispatcher is a visible activation failure, not fallback.
                try binding.configureDispatch(try async_host.Dispatch.init(self.host));
            }
        }
        if (self.session == null) {
            if (comptime @hasDecl(source, "configurePreview")) {
                // The actual host has dispatch; an older/mock host without
                // it keeps the existing locked, non-executing model.
                if (async_host.Dispatch.init(self.host)) |dispatch| {
                    try source.configurePreview(binding);
                    try binding.configureDispatch(dispatch);
                } else |_| try binding.lockExecution();
            } else try binding.lockExecution();
        }
        if (binding.resolver != null) {
            binding.forge_view = &describeForge;
            binding.forge_click = &openForge;
        }
        try binding.beginHeadless();
        binding.openNavigation(self.host) catch |err| {
            diag.status("vcs-panel-navigation", statusOf(err));
            return err;
        };
        diag.event("vcs-background-navigation-ready");
        // Start only from the owner after the borrowed initial context call
        // returned. Later navigation uses bounded dispatch/manual Check.
        if (self.session != null or binding.metadata_only) try binding.pump();
        if (self.integrations) |integ| integ.syncFromBinding(binding);
        self.active = true;
        self.syncAutomaticPanel(binding);
        if (self.settings) |settings| settings.setMainPanelFailed(false);
    }

    fn stop(self: *Instance) host_mod.Error!void {
        self.active = false;
        self.panel_automatic = false;
        self.auto_root = null;
        if (self.binding) |binding| {
            binding.on_rendered = null;
            binding.on_rendered_user = null;
        }
        if (self.integrations) |integ| {
            try integ.close();
            self.integrations = null;
            allocator.destroy(integ);
        }
        if (self.session) |*session| session.stopAdmission();
        if (self.binding) |binding| {
            try binding.requestStop();
            binding.checkDrained() catch return error.State;
            try binding.finishLocalAccess();
            if (binding.approval_locked and self.session != null) self.session_revoked = true;
            self.binding = null;
            allocator.destroy(binding);
        }
        try self.finishSession();
    }

    fn finishSession(self: *Instance) host_mod.Error!void {
        if (self.session) |*session| {
            session.finish() catch return error.State;
            self.session = null;
        }
    }
};

// Copy only an exact direct child from the borrowed selection. Neither the
// menu snapshot nor the fresh read can authorize an executable.
const FolderSelection = struct {
    revision: u64,
    parent: identity.Path,
    path: identity.Path,
    confirmed: bool = false,
    directory: bool = true,

    fn read(snapshot: *const commands.SelectionSnapshot) ?FolderSelection {
        return readKind(snapshot, true);
    }

    fn readKind(snapshot: *const commands.SelectionSnapshot, directory: bool) ?FolderSelection {
        if (!context.validSelection(snapshot) or snapshot.entry_count != 1 or snapshot.entries == null) return null;
        const row = &snapshot.entries[0];
        if (row.size < @sizeOf(context.SelectionEntry) or (row.flags & context.EntryFlag.directory != 0) != directory) return null;
        const parent = project_route.ordinaryHostPath(abi.slice(snapshot.directory) orelse return null) orelse return null;
        const path = project_route.ordinaryHostPath(abi.slice(row.path) orelse return null) orelse return null;
        const name = abi.slice(row.name) orelse return null;
        if (!std.mem.eql(u8, std.fs.path.dirname(path) orelse return null, parent) or !std.mem.eql(u8, std.fs.path.basename(path), name)) return null;
        return .{ .revision = snapshot.selection_revision, .parent = identity.Path.init(parent) catch return null, .path = identity.Path.init(path) catch return null, .directory = directory };
    }

    fn fresh(user: ?*anyopaque, snapshot: [*c]const commands.SelectionSnapshot) callconv(.c) void {
        const self: *FolderSelection = @ptrCast(@alignCast(user orelse return));
        self.confirmed = false;
        if (snapshot == null) return;
        const other = readKind(&snapshot.*, self.directory) orelse return;
        self.confirmed = self.revision == other.revision and self.parent.eql(other.parent.slice()) and self.path.eql(other.path.slice());
    }
};

fn onPeerCommand(user: ?*anyopaque, id: commands.CommandId, _: [*c]const commands.SelectionSnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.peer_accepting or !self.poll_enabled or id == 0) return;
    if (id == self.peer_toggle_id) {
        if (self.peer.enabled()) {
            self.peer.close();
            diag.event("vcs-peer-disabled");
        } else if (self.peer.open("vcs")) {
            self.timer.set(true) catch {
                self.peer.close();
                diag.event("vcs-peer-timer-failed");
                return;
            };
            diag.event("vcs-peer-enabled");
        } else diag.event("vcs-peer-unavailable");
        Instance.syncTaskTimer(self);
    } else if (id == self.peer_review_id and self.peer.takeOpen()) {
        self.openFromMenu() catch |err| diag.status("vcs-peer-open", statusOf(err));
    }
}

fn invokeMenu(user: ?*anyopaque, id: commands.CommandId, snapshot: [*c]const commands.SelectionSnapshot) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(user orelse return));
    if (!self.menu_accepting or self.menu_invoking or id == 0 or id != self.menu_id) return;
    if (snapshot == null or !context.validSelection(&snapshot.*)) return;
    if (snapshot.*.entry_count > 4096 or (snapshot.*.entry_count != 0 and snapshot.*.entries == null)) return;
    const directory = abi.slice(snapshot.*.directory) orelse return;
    if (directory.len == 0 or directory.len > 32768 or !std.unicode.utf8ValidateSlice(directory) or std.mem.indexOfScalar(u8, directory, 0) != null) return;
    self.menu_invoking = true;
    defer self.menu_invoking = false;
    diag.status("vcs-menu-selection-count", snapshot.*.entry_count);
    if (snapshot.*.entry_count == 1) {
        const row = &snapshot.*.entries[0];
        if (row.size < @sizeOf(context.SelectionEntry)) return;
        const folder = row.flags & context.EntryFlag.directory != 0;
        var selected = FolderSelection.readKind(&snapshot.*, folder) orelse {
            diag.event("vcs-menu-selection-path-rejected");
            if (@import("builtin").os.tag == .windows) {
                const path = abi.slice(row.path) orelse "";
                const prefix = "\\\\?\\";
                const extended = std.mem.startsWith(u8, directory, prefix) or std.mem.startsWith(u8, path, prefix);
                diag.status("vcs-menu-selection-extended-drive-syntax", @intFromBool(extended));
            }
            return;
        };
        const table = context.Table.init(self.host.raw()) catch |err| {
            diag.status("vcs-menu-context", statusOf(err));
            return;
        };
        table.getSelection(&FolderSelection.fresh, &selected) catch |err| {
            diag.status("vcs-menu-selection-reread", statusOf(err));
            return;
        };
        if (!selected.confirmed) {
            diag.event("vcs-menu-selection-changed");
            return;
        }
        if (folder) {
            self.openSettings();
            if (self.settings) |settings| {
                settings.openFolder(selected.path.slice()) catch |err| {
                    diag.event(@errorName(err));
                    return;
                };
                diag.event("vcs-menu-folder-dispatched");
            }
            return;
        }
        self.openFromMenu() catch |err| {
            diag.status("vcs-menu-open-failed", statusOf(err));
            return;
        };
        if (self.binding) |binding| binding.prepareSelectedFile(&selected.path) catch |err| diag.status("vcs-selected-file-prefill", statusOf(err));
        return;
    }
    // Empty or multi-selection retains the current-directory action.
    self.openFromMenu() catch |err| {
        diag.status("vcs-menu-open-failed", statusOf(err));
        return;
    };
    diag.event("vcs-menu-open");
}

test "selected folder requires exact direct child and unchanged fresh selection" {
    const parent = if (@import("builtin").os.tag == .windows) "C:\\work" else "/work";
    const child = if (@import("builtin").os.tag == .windows) "C:\\work\\repo" else "/work/repo";
    var row: context.SelectionEntry = .{ .size = @sizeOf(context.SelectionEntry), .flags = context.EntryFlag.directory, .path = abi.view(child), .name = abi.view("repo") };
    var snapshot: commands.SelectionSnapshot = .{ .size = @sizeOf(commands.SelectionSnapshot), .selection_revision = 9, .directory = abi.view(parent), .entries = &row, .entry_count = 1 };
    var selected = FolderSelection.read(&snapshot).?;
    FolderSelection.fresh(&selected, &snapshot);
    try std.testing.expect(selected.confirmed);
    snapshot.selection_revision += 1;
    FolderSelection.fresh(&selected, &snapshot);
    try std.testing.expect(!selected.confirmed);
    row.name = abi.view("other");
    try std.testing.expect(FolderSelection.read(&snapshot) == null);
    row.name = abi.view("repo");
    row.flags = 0;
    try std.testing.expect(FolderSelection.read(&snapshot) == null);
    var selected_file = FolderSelection.readKind(&snapshot, false).?;
    FolderSelection.fresh(&selected_file, &snapshot);
    try std.testing.expect(selected_file.confirmed);
    row.flags = context.EntryFlag.directory;
    FolderSelection.fresh(&selected_file, &snapshot);
    try std.testing.expect(!selected_file.confirmed);
    snapshot.entry_count = 2;
    try std.testing.expect(FolderSelection.read(&snapshot) == null);
}

test "selected folder normalizes the host's extended drive spelling and rejects unsafe aliases" {
    if (@import("builtin").os.tag != .windows) return error.SkipZigTest;
    var row: context.SelectionEntry = .{
        .size = @sizeOf(context.SelectionEntry),
        .flags = context.EntryFlag.directory,
        .path = abi.view("\\\\?\\C:\\work\\repo"),
        .name = abi.view("repo"),
    };
    var snapshot: commands.SelectionSnapshot = .{
        .size = @sizeOf(commands.SelectionSnapshot),
        .selection_revision = 17,
        .directory = abi.view("\\\\?\\C:\\work"),
        .entries = &row,
        .entry_count = 1,
    };
    var selected = FolderSelection.read(&snapshot).?;
    try std.testing.expect(selected.path.eql("C:\\work\\repo"));
    snapshot.directory = abi.view("C:\\work");
    row.path = abi.view("C:\\work\\repo");
    FolderSelection.fresh(&selected, &snapshot);
    try std.testing.expect(selected.confirmed);
    snapshot.selection_revision += 1;
    FolderSelection.fresh(&selected, &snapshot);
    try std.testing.expect(!selected.confirmed);
    for ([_][]const u8{
        "\\\\?\\UNC\\server\\work\\repo",
        "\\\\.\\C:\\work\\repo",
        "\\\\?\\C:\\work\\repo:alternate",
        "\\\\?\\C:\\work\\..\\repo",
        "\\\\?\\C:\\work\\COM¹.txt",
        "\\\\?\\C:\\work\\\\repo",
        "\\\\?\\C:\\work\\repo.",
    }) |bad| try std.testing.expect(project_route.ordinaryHostPath(bad) == null);
}

fn statusOf(err: host_mod.Error) abi.Status {
    return switch (err) {
        error.Argument => abi.error_argument,
        error.Abi => abi.error_abi,
        error.Unavailable => abi.error_unavailable,
        error.Initialization => abi.error_initialization,
        error.State => abi.error_state,
        error.Load => abi.error_load,
        error.Entry => abi.error_entry,
        error.Permission => abi.error_permission,
        error.SdkPreview => abi.error_sdk_preview,
        error.Unknown => abi.error_state,
    };
}

fn activate(raw: ?*anyopaque) callconv(.c) abi.Status {
    const self: *Instance = @ptrCast(@alignCast(raw orelse return abi.error_argument));
    self.start() catch |err| {
        diag.status("vcs-activate-failed", @intFromError(err));
        // Keep a valid independent settings page only after the main-panel
        // rollback has completely drained. Never mask retained ownership.
        if (!self.active and self.binding == null and self.integrations == null and self.session == null) {
            if (self.settings) |settings| {
                if (settings.active and settings.page != 0 and settings.panel != null and !settings.poisoned) {
                    settings.setMainPanelFailed(true);
                    self.peer_accepting = true;
                    diag.event("vcs-activated-settings-only");
                    return abi.ok;
                }
            }
        }
        return statusOf(err);
    };
    self.peer_accepting = true;
    diag.event(if (self.session != null) "vcs-activated-reviewed" else if (self.binding != null and self.binding.?.metadata_only) "vcs-activated-preview" else "vcs-activated-locked");
    return abi.ok;
}

fn deactivate(raw: ?*anyopaque) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(raw orelse return));
    self.peer_accepting = false;
    self.peer.close();
    self.poll_enabled = false;
    self.timer.close() catch |err| diag.status("vcs-owner-timer-close-failed", @intFromError(err));
    if (self.settings) |settings| settings.close() catch |err| diag.status("vcs-settings-deactivate", @intFromError(err));
    self.stop() catch |err| {
        diag.status("vcs-deactivate-failed", @intFromError(err));
        return;
    };
    diag.event("vcs-deactivated");
}

fn destroy(raw: ?*anyopaque) callconv(.c) void {
    const self: *Instance = @ptrCast(@alignCast(raw orelse return));
    self.menu_accepting = false;
    self.peer_accepting = false;
    self.peer.close();
    self.poll_enabled = false;
    const timer_outcome = self.timer.retireAtHostDestroy();
    switch (timer_outcome) {
        .clean => {},
        .detached_window_leaked => diag.event("vcs-owner-timer-window-leaked"),
        .callback_retained => {
            diag.event("vcs-owner-timer-callback-retained");
            if (self.timer.module_handle == 0) diag.event("vcs-owner-timer-module-pin-failed");
        },
    }
    if (self.settings) |settings| settings.retireAtHostDestroy();
    if (self.menu_id != 0) {
        if (self.menu_table) |table| {
            table.unregister(self.menu_id) catch |err| {
                // Final destroy only: commands.h guarantees host stop
                // invalidates menu callbacks. STATE is expected host-first.
                if (err != error.State) diag.status("vcs-menu-unregister-failed", @intFromError(err));
            };
        }
        self.menu_id = 0;
    }
    if (self.menu_table) |table| {
        for ([_]commands.CommandId{ self.peer_toggle_id, self.peer_review_id }) |id| {
            if (id != 0) table.unregister(id) catch |err| {
                if (err != error.State) diag.status("vcs-peer-command-unregister", @intFromError(err));
            };
        }
    }
    self.peer_toggle_id = 0;
    self.peer_review_id = 0;
    self.menu_table = null;
    self.stop() catch |err| {
        diag.status("vcs-destroy-stop-failed", @intFromError(err));
        // At final destroy the SDK stop boundary suppresses callbacks and
        // joins host-owned task work. The source must own no live producers.
        // Never use this retirement path for ordinary deactivate.
        if (self.integrations) |integ| {
            integ.retireAtHostDestroy();
            self.integrations = null;
            allocator.destroy(integ);
        }
        if (self.binding) |binding| {
            binding.retireAtHostDestroy() catch |retire_err| {
                diag.status("vcs-destroy-drain-failed", @intFromError(retire_err));
                return;
            };
            binding.checkDrained() catch return;
            binding.finishLocalAccess() catch |finish_err| {
                diag.status("vcs-local-session-finish-failed", @intFromError(finish_err));
                return;
            };
            self.binding = null;
            allocator.destroy(binding);
        }
        self.finishSession() catch |finish_err| {
            diag.status("vcs-destroy-runner-failed", @intFromError(finish_err));
            return;
        };
    };
    if (self.settings) |settings| {
        self.settings = null;
        allocator.destroy(settings);
    }
    // Only retain self if Win32 still holds a live subclass callback to &self.timer.
    if (timer_outcome != .callback_retained) allocator.destroy(self);
}

export fn PulsePluginSdkPreview() callconv(.c) u32 {
    return abi.sdk_preview;
}

export fn PulsePluginEntryV1(host_ptr: ?*const abi.HostV1, out_ptr: ?*abi.PluginV1) callconv(.c) abi.Status {
    const host = host_ptr orelse return abi.error_abi;
    const out = out_ptr orelse return abi.error_abi;
    if (host.size < @sizeOf(abi.HostV1) or out.size < @sizeOf(abi.PluginV1)) return abi.error_abi;
    if (host.version != abi.abi_version or out.version != abi.abi_version) return abi.error_abi;
    const validated = host_mod.Host.init(host) catch |err| return statusOf(err);
    const self = allocator.create(Instance) catch return abi.error_initialization;
    self.* = .{ .host = validated, .timer = .{ .callback = &Instance.pollTasks, .user = self } };
    self.registerMenu();
    self.openSettings();
    out.* = .{
        .size = @sizeOf(abi.PluginV1),
        .version = abi.abi_version,
        .instance = self,
        .activate = activate,
        .deactivate = deactivate,
        .destroy = destroy,
    };
    return abi.ok;
}

fn unavailable(_: ?*anyopaque, _: abi.StringView, _: u32, _: ?*anyopaque, _: u32) callconv(.c) abi.Status {
    return abi.error_unavailable;
}

test "native entry refuses incompatible host and missing task interface without retaining state" {
    var host: abi.HostV1 = .{ .size = @sizeOf(abi.HostV1), .version = abi.abi_version, .context = null, .query_interface = null };
    var out = std.mem.zeroes(abi.PluginV1);
    out.size = @sizeOf(abi.PluginV1);
    out.version = abi.abi_version;
    try std.testing.expectEqual(abi.error_unavailable, PulsePluginEntryV1(&host, &out));
    try std.testing.expect(out.instance == null);
    host.query_interface = &unavailable;
    try std.testing.expectEqual(abi.ok, PulsePluginEntryV1(&host, &out));
    defer out.destroy.?(out.instance);
    try std.testing.expectEqual(abi.error_unavailable, out.activate.?(out.instance));
    const self: *Instance = @ptrCast(@alignCast(out.instance.?));
    try std.testing.expect(self.binding == null and !self.active);
    out.deactivate.?(out.instance);
    try std.testing.expectEqual(abi.error_unavailable, out.activate.?(out.instance));
    try std.testing.expect(self.binding == null and !self.active);
}

/// Standalone approval-tool ABI. These calls are not host callbacks. The
/// caller loads this exact reviewed DLL and invokes them explicitly.
export fn PulseVcsInspectV1(input: ?[*]const u8, length: u32, output: ?[*]u8, capacity: u32, written: ?*u32) callconv(.c) abi.Status {
    const count = written orelse return abi.error_argument;
    count.* = 0;
    if (length == 0 or length > 128 * 1024 or capacity > approval.Review.record_max_bytes) return abi.error_argument;
    const bytes = input orelse return abi.error_argument;
    const result = output orelse return abi.error_argument;
    if (comptime @hasDecl(source, "inspect")) {
        const size = source.inspect(bytes[0..length], result[0..capacity]) catch |err| return statusOf(err);
        count.* = @intCast(size);
        return abi.ok;
    } else return abi.error_unavailable;
}

export fn PulseVcsConfirmV1(input: ?[*]const u8, length: u32, review: ?[*]const u8, review_length: u32) callconv(.c) abi.Status {
    if (length == 0 or length > 128 * 1024 or review_length == 0 or review_length > approval.Review.record_max_bytes) return abi.error_argument;
    const bytes = input orelse return abi.error_argument;
    const record = review orelse return abi.error_argument;
    if (comptime @hasDecl(source, "confirm")) {
        source.confirm(bytes[0..length], record[0..review_length]) catch |err| return statusOf(err);
        return abi.ok;
    } else return abi.error_unavailable;
}

export fn PulseVcsRevokeV1() callconv(.c) abi.Status {
    if (comptime @hasDecl(source, "revokeSaved")) {
        source.revokeSaved() catch |err| return statusOf(err);
        return abi.ok;
    } else return abi.error_unavailable;
}
