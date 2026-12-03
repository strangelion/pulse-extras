//! Host-independent VCS panel controller and native SDK model builder.
//! A single serialized coordinator owns Controller, Session, providers and
//! Runner. Blocking joins are coordinator operations, never UI callbacks.
//! UI delivery must copy View by value and use the official host dispatch;
//! do not share this mutable controller with a UI thread. No SDK calls here.
//! The caller supplies a resolved, authorized workspace and approved tool.
//! This module does not authorize execution or start filesystem discovery.

const std = @import("std");
const identity = @import("vcs_identity");
const contract = @import("vcs_provider");
const Session = @import("vcs_session").Session;
const abi = @import("pulse_abi");
const ui = @import("pulse_ui_model");
const capabilities = @import("vcs_capabilities");
const detect = @import("vcs_detect");

pub const Phase = enum { empty, queued, refreshing, ready, failed, cancelled, stopped };
pub const Language = enum { en, zh };
pub const WorkbenchTab = enum { changes, history, refs };
pub const command_refresh = "vcs.refresh";
pub const command_cancel = "vcs.cancel";
pub const command_check = "vcs.check";
pub const command_revoke = "vcs.revoke";
pub const command_trust_git = "vcs.trust.git";
pub const command_trust_jj = "vcs.trust.jj";
pub const command_trust_svn = "vcs.trust.svn";
pub const command_trust_hg = "vcs.trust.hg";
pub const command_trust_confirm = "vcs.trust.confirm";
pub const command_trust_cancel = "vcs.trust.cancel";
pub const command_trust_reset = "vcs.trust.reset";
pub const command_trust_remember = "vcs.trust.remember";
pub const command_trust_reuse = "vcs.trust.reuse";
pub const command_trust_forget = "vcs.trust.forget";
pub const command_trust_forget_all = "vcs.trust.forget-all";
pub const state_executable = "vcs.executable";
pub const state_file_filter = "vcs.files.filter";
pub const command_file_filter = "vcs.files.search";
pub const command_file_clear = "vcs.files.clear";
pub const command_file_prev = "vcs.files.prev";
pub const command_file_next = "vcs.files.next";
pub const command_scope_all = "vcs.files.scope-all";
pub const command_scope_staged = "vcs.files.scope-staged";
pub const command_scope_unstaged = "vcs.files.scope-unstaged";
pub const command_tab_changes = "vcs.tab.changes";
pub const command_tab_history = "vcs.tab.history";
pub const command_tab_refs = "vcs.tab.refs";

pub const state_detail_path = "vcs.detail.path";
pub const state_detail_revision = "vcs.detail.revision";
pub const state_history_offset = "vcs.detail.offset";
pub const detail_kinds = [_]contract.DetailKind{ .history, .file_history, .revision_info, .working_diff, .staged_diff, .revision_diff, .content, .refs, .workspaces, .operations, .local_info, .properties };
pub const detail_actions = [_][]const u8{ "vcs.detail.history", "vcs.detail.file-history", "vcs.detail.revision-info", "vcs.detail.working-diff", "vcs.detail.staged-diff", "vcs.detail.revision-diff", "vcs.detail.content", "vcs.detail.refs", "vcs.detail.workspaces", "vcs.detail.operations", "vcs.detail.local-info", "vcs.detail.properties" };
pub const pick_actions = [_][]const u8{ "vcs.pick.0", "vcs.pick.1", "vcs.pick.2", "vcs.pick.3", "vcs.pick.4", "vcs.pick.5", "vcs.pick.6", "vcs.pick.7", "vcs.pick.8", "vcs.pick.9", "vcs.pick.10", "vcs.pick.11" };
pub const revision_pick_actions = [_][]const u8{ "vcs.rev.0", "vcs.rev.1", "vcs.rev.2", "vcs.rev.3", "vcs.rev.4", "vcs.rev.5", "vcs.rev.6", "vcs.rev.7", "vcs.rev.8", "vcs.rev.9", "vcs.rev.10", "vcs.rev.11", "vcs.rev.12", "vcs.rev.13", "vcs.rev.14", "vcs.rev.15" };
pub const workbench_commands = [_][]const u8{ command_tab_changes, command_tab_history, command_tab_refs };
pub const scope_commands = [_][]const u8{ command_scope_all, command_scope_staged, command_scope_unstaged };
pub const command_detail_prev = "vcs.detail.prev";
pub const command_detail_next = "vcs.detail.next";
pub const command_history_prev = "vcs.detail.history-prev";
pub const command_history_next = "vcs.detail.history-next";
pub const advanced_commands = detail_actions ++ pick_actions ++ revision_pick_actions ++ workbench_commands ++ scope_commands ++ [_][]const u8{ command_detail_prev, command_detail_next, command_file_clear, command_history_prev, command_history_next };
pub const full_command_count = 18 + advanced_commands.len;
pub const forge_actions = [_][]const u8{
    "vcs.sidebar.repository", "vcs.sidebar.issues", "vcs.sidebar.reviews", "vcs.sidebar.ci", "vcs.sidebar.releases",
};
pub const state_forge_status = "vcs.sidebar.status";

pub const ForgeView = struct {
    remote: contract.Text = .{},
    enabled: [forge_actions.len]bool = @splat(false),
    status: contract.Text = .{},
};

pub fn isWorkbenchCommand(name: []const u8) bool {
    for (workbench_commands) |command| {
        if (std.mem.eql(u8, command, name)) return true;
    }
    return false;
}

pub fn isScopeCommand(name: []const u8) bool {
    for (scope_commands) |command| {
        if (std.mem.eql(u8, command, name)) return true;
    }
    return false;
}

pub fn isDetailCommand(name: []const u8) bool {
    if (std.mem.eql(u8, name, command_file_clear) or isWorkbenchCommand(name) or isScopeCommand(name)) return false;
    for (advanced_commands) |command| {
        if (std.mem.eql(u8, command, name)) return true;
    }
    return false;
}

pub fn isFileCommand(name: []const u8) bool {
    return std.mem.eql(u8, name, command_file_filter) or std.mem.eql(u8, name, command_file_clear) or std.mem.eql(u8, name, command_file_prev) or std.mem.eql(u8, name, command_file_next) or isScopeCommand(name);
}

pub const TrustMode = enum { session, remember, reuse };

pub const LocalReview = struct {
    root: identity.Path,
    executable: identity.Path,
    kind: identity.Kind,
    generation: u64,
    mode: TrustMode = .session,
};

pub const SetupIssue = enum { invalid, busy, changed, denied, forgotten, all_forgotten };

pub fn trustKind(name: []const u8) ?identity.Kind {
    if (std.mem.eql(u8, name, command_trust_git)) return .git;
    if (std.mem.eql(u8, name, command_trust_jj)) return .jj;
    if (std.mem.eql(u8, name, command_trust_svn)) return .svn;
    if (std.mem.eql(u8, name, command_trust_hg)) return .hg;
    return null;
}
pub const Command = enum { refresh, cancel, check };

pub fn parseCommand(name: []const u8) ?Command {
    if (std.mem.eql(u8, name, command_refresh)) return .refresh;
    if (std.mem.eql(u8, name, command_cancel)) return .cancel;
    if (std.mem.eql(u8, name, command_check)) return .check;
    return null;
}

pub const View = struct {
    phase: Phase,
    workbench_tab: WorkbenchTab = .changes,
    file_scope: contract.FileList.Scope = .all,
    file_page: usize = 0,
    file_filter: contract.Text = .{},
    file_controls: bool = false,
    detail_supported: bool = false,
    forge_commands: bool = false,
    forge: ?ForgeView = null,
    detail_pending: bool = false,
    detail_scope: ?*const contract.DetailRequest = null,
    detail_data: ?*const contract.DetailText = null,
    detail_error: ?contract.Error = null,
    detail_page: usize = 0,
    detail_path: identity.Path = .{},
    detail_revision: contract.Text = .{},
    history_offset: contract.Text = .{},
    workspace: ?identity.Workspace = null,
    snapshot: ?contract.Snapshot = null,
    stale: bool = false,
    failure: ?contract.Error = null,
    discovery_available: bool = false,
    approval_required: bool = false,
    metadata_only: bool = false,
    local_setup: bool = false,
    reset_configured: bool = false,
    saved_trust_configured: bool = false,
    saved_trust_selected: bool = false,
    local_review: ?LocalReview = null,
    setup_issue: ?SetupIssue = null,
    tool_version: contract.Text = .{},
    revocation_configured: bool = false,
    approved_root: ?identity.Path = null,
    persistent_revocation: bool = false,
    revocation_failed: bool = false,
};

const Selection = struct {
    provider: contract.Provider,
    workspace: identity.Workspace,
};

pub const Controller = struct {
    session: Session,
    selection: ?Selection = null,
    phase: Phase = .empty,
    failure: ?contract.Error = null,

    pub fn init(io: std.Io, ttl_ms: i64, now: *const fn () i64) Controller {
        return .{ .session = Session.init(io, ttl_ms, now) };
    }

    /// Successful admission commits the selection; a failed admission clears
    /// the previous selection and invalidates its pending publication.
    pub fn select(self: *Controller, provider: contract.Provider, workspace: *const identity.Workspace) error{ Stopped, Unsupported, ResourceBusy }!void {
        if (self.phase == .stopped) return error.Stopped;
        _ = self.session.request(provider, workspace) catch |err| {
            self.clear();
            self.selection = .{ .provider = provider, .workspace = workspace.* };
            self.phase = .failed;
            self.failure = if (err == error.Unsupported) error.Unsupported else error.ResourceLimit;
            return err;
        };
        self.selection = .{ .provider = provider, .workspace = workspace.* };
        self.phase = .queued;
        self.failure = null;
    }

    pub fn refresh(self: *Controller) error{ Stopped, Unsupported, ResourceBusy, NoSelection }!void {
        if (self.phase == .stopped) return error.Stopped;
        const selected = self.selection orelse return error.NoSelection;
        try self.select(selected.provider, &selected.workspace);
    }

    /// Clear selection immediately; an outstanding obsolete job still needs
    /// joining. Keep the owner alive until shutdown returns.
    pub fn clear(self: *Controller) void {
        if (self.phase == .stopped) return;
        self.session.invalidate();
        self.selection = null;
        self.failure = null;
        self.phase = .empty;
    }

    /// Failed admission leaves work queued for an explicit retry.
    pub fn startNext(self: *Controller) error{ Stopped, Busy, ResourceBusy, ConcurrencyUnavailable }!bool {
        const started = try self.session.startNext();
        if (started) self.phase = .refreshing;
        return started;
    }

    pub fn join(self: *Controller) error{NoActiveTask}!void {
        const result = try self.session.awaitActive();
        switch (result) {
            .published => self.phase = .ready,
            .failed => |err| {
                self.phase = .failed;
                self.failure = err;
            },
            .discarded => {
                // A newer queued selection or clear already owns the phase.
            },
        }
    }

    /// Cancel the current selection, including any waiting query. Invalidate
    /// before the join so a raced completion can never publish. May block.
    pub fn cancel(self: *Controller) void {
        if (self.phase == .stopped or self.selection == null) return;
        self.session.invalidate();
        if (self.session.hasActive()) self.session.cancelActive() catch unreachable;
        self.failure = null;
        self.phase = .cancelled;
    }

    pub fn shutdown(self: *Controller) void {
        self.session.shutdown();
        self.selection = null;
        self.failure = null;
        self.phase = .stopped;
    }

    /// Copy by value; cache never exports mutable or borrowed storage.
    /// A stale snapshot remains stale even when its previous phase was ready.
    pub fn view(self: *Controller) View {
        var result: View = .{ .phase = self.phase, .failure = self.failure };
        const selected = self.selection orelse return result;
        result.workspace = selected.workspace;
        switch (self.session.lookup(&selected.workspace)) {
            .missing => {},
            .fresh => |value| result.snapshot = value,
            .stale => |value| {
                result.snapshot = value;
                result.stale = true;
            },
        }
        return result;
    }
};

fn loc(lang: Language, en: []const u8, zh: []const u8) []const u8 {
    return if (lang == .zh) zh else en;
}

fn phaseLabel(lang: Language, phase: Phase) []const u8 {
    return switch (phase) {
        .empty => loc(lang, "No repository selected", "未选择仓库"),
        .queued => loc(lang, "Waiting to refresh", "等待刷新"),
        .refreshing => loc(lang, "Refreshing", "正在刷新"),
        .ready => loc(lang, "Query complete", "查询完成"),
        .failed => loc(lang, "Query failed", "查询失败"),
        .cancelled => loc(lang, "Cancelled", "已取消"),
        .stopped => loc(lang, "Stopped", "已停止"),
    };
}

fn availabilityLabel(lang: Language, state: contract.Availability) []const u8 {
    return switch (state) {
        .ready => loc(lang, "Available", "可用"),
        .empty => loc(lang, "Empty", "空"),
        .unknown => loc(lang, "Unknown", "未知"),
        .unsupported => loc(lang, "Unsupported", "不支持"),
        .not_queried => loc(lang, "Not queried", "未查询"),
        .not_connected => loc(lang, "Not connected", "未连接"),
        .stale => loc(lang, "Stale", "过期"),
    };
}

fn fileKindLabel(lang: Language, kind: contract.FileList.Kind) []const u8 {
    if (lang != .zh) return kind.label();
    return switch (kind) {
        .modified => "修改",
        .added => "新增",
        .deleted => "删除",
        .renamed => "重命名",
        .copied => "复制",
        .replaced => "替换",
        .untracked => "未跟踪",
        .ignored => "忽略",
        .missing => "缺失",
        .conflict => "冲突",
        .external => "外部",
        .obstructed => "受阻",
        .incomplete => "不完整",
        .property => "属性",
        .unknown => "未知",
    };
}

fn detailKindLabel(lang: Language, kind: contract.DetailKind) []const u8 {
    return switch (kind) {
        .history => loc(lang, "History", "提交历史"),
        .file_history => loc(lang, "File history", "文件历史"),
        .revision_info => loc(lang, "Revision details", "版本详情"),
        .working_diff => loc(lang, "Working file diff", "工作区差异"),
        .staged_diff => loc(lang, "Staged file diff", "暂存差异"),
        .revision_diff => loc(lang, "Revision file diff", "版本差异"),
        .content => loc(lang, "File content / BASE", "文件内容 / BASE"),
        .refs => loc(lang, "References / bookmarks", "引用 / 书签"),
        .workspaces => loc(lang, "Workspaces", "工作区"),
        .operations => loc(lang, "Operation log", "操作日志"),
        .local_info => loc(lang, "Local revision metadata", "本地版本元数据"),
        .properties => loc(lang, "Local property names", "本地属性名"),
        else => @tagName(kind),
    };
}

fn failureLabel(lang: Language, err: contract.Error) []const u8 {
    return switch (err) {
        error.CliMissing => loc(lang, "CLI unavailable", "工具不可用"),
        error.CliTooOld => loc(lang, "CLI version too old", "工具版本过低"),
        error.NotConnected => loc(lang, "Repository unavailable", "仓库不可用"),
        error.Unsupported => loc(lang, "Unsupported operation", "不支持的操作"),
        error.Stale => loc(lang, "Repository changed", "仓库已变化"),
        error.Parse => loc(lang, "Invalid path or tool output", "路径无效或工具输出异常"),
        error.Timeout => loc(lang, "Timed out", "执行超时"),
        error.Cancelled => loc(lang, "Cancelled", "已取消"),
        error.Permission => loc(lang, "Permission or approval required", "需要权限或审批"),
        error.Io => loc(lang, "I/O failure", "输入输出失败"),
        error.OutOfMemory => loc(lang, "Memory allocation failed", "内存分配失败"),
        error.ResourceLimit => loc(lang, "Resource limit reached", "达到资源限制"),
    };
}

/// Caller-owned buffers and nodes; do not move the Content after build until
/// the synchronous UI model create/update call has copied its contents.
/// All visible data is copied; no references into the View or cache remain.
/// build is read-only; buildInteractive declares the fixed owner commands.
pub const Content = struct {
    pub const capacity = 320;
    const text_capacity = 176;
    const line_bytes = identity.max_path_bytes + 64;
    lines: [text_capacity][line_bytes]u8 = undefined,
    text_len: usize = 0,
    nodes: [capacity]ui.Node = undefined,
    len: usize = 0,
    top_sections: [16]ui.Node = undefined,
    top_len: usize = 0,
    scratch_items: [44]ui.Node = undefined,
    scratch_btns: [detail_kinds.len]ui.Node = undefined,
    tab_labels: [3][48]u8 = undefined,
    scope_labels: [3][48]u8 = undefined,
    root: ui.Node = undefined,
    commands: [full_command_count + forge_actions.len]abi.StringView = undefined,
    states: [7]ui.State = undefined,

    fn allocNodes(self: *Content, slice: []const ui.Node) []const ui.Node {
        if (slice.len == 0 or self.len + slice.len > capacity) return &.{};
        const start = self.len;
        @memcpy(self.nodes[start .. start + slice.len], slice);
        self.len += slice.len;
        return self.nodes[start .. start + slice.len];
    }

    fn makeText(self: *Content, id: []const u8, label: []const u8, value: []const u8, role: ?[]const u8) ui.Node {
        if (self.text_len >= text_capacity) {
            var fallback = ui.text("");
            fallback.id = abi.view(id);
            return fallback;
        }
        const buffer = &self.lines[self.text_len];
        const line = std.fmt.bufPrint(buffer, "{s}{s}", .{ label, value }) catch buffer[0..0];
        // Prevent display controls from forging additional lines. Preserve
        // UTF-8, but replace ASCII control characters in display text only.
        for (buffer[0..line.len]) |*byte| {
            if (byte.* < 0x20 or byte.* == 0x7f) byte.* = ' ';
        }
        self.text_len += 1;
        var node = ui.text(buffer[0..line.len]);
        node.id = abi.view(id);
        if (role) |r| node.role = .{ .present = 1, .value = abi.view(r) };
        return node;
    }

    fn makeButton(id: []const u8, label: []const u8, command: []const u8, kind: ?[]const u8) ui.Node {
        var node = ui.button(label, command);
        node.id = abi.view(id);
        if (kind) |k| node.kind = .{ .present = 1, .value = abi.view(k) };
        return node;
    }

    fn makeInput(key: []const u8, label: []const u8, placeholder: ?[]const u8) ui.Node {
        var node = ui.node(ui.NodeKind.text_input);
        node.id = abi.view(key);
        node.state = .{ .present = 1, .value = abi.view(key) };
        node.text = .{ .present = 1, .value = abi.view(label) };
        if (placeholder) |p| node.placeholder = .{ .present = 1, .value = abi.view(p) };
        return node;
    }

    fn makeStack(self: *Content, id: []const u8, horizontal: bool, gap: i32, children: []const ui.Node) ui.Node {
        var node = ui.node(ui.NodeKind.stack);
        node.id = abi.view(id);
        if (horizontal) node.orientation = .{ .present = 1, .value = abi.view("horizontal") };
        node.gap = .{ .present = 1, .value = gap };
        ui.withChildren(&node, self.allocNodes(children));
        return node;
    }

    fn makeGrid(self: *Content, id: []const u8, cols: i32, gap: i32, children: []const ui.Node) ui.Node {
        var node = ui.node(ui.NodeKind.grid);
        node.id = abi.view(id);
        node.columns = .{ .present = 1, .value = cols };
        node.gap = .{ .present = 1, .value = gap };
        ui.withChildren(&node, self.allocNodes(children));
        return node;
    }

    fn makeGroup(self: *Content, id: []const u8, title: []const u8, children: []const ui.Node) ui.Node {
        var node = ui.node(ui.NodeKind.group);
        node.id = abi.view(id);
        node.text = .{ .present = 1, .value = abi.view(title) };
        node.bordered = .{ .present = 1, .value = 1 };
        node.gap = .{ .present = 1, .value = 6 };
        ui.withChildren(&node, self.allocNodes(children));
        return node;
    }

    fn pushSection(self: *Content, node: ui.Node) void {
        if (self.top_len < self.top_sections.len) {
            self.top_sections[self.top_len] = node;
            self.top_len += 1;
        }
    }

    fn makeCount(self: *Content, lang: Language, id: []const u8, label: []const u8, number: u32, availability: contract.Availability, snapshot_availability: contract.Availability) ui.Node {
        if (snapshot_availability != .ready) return self.makeText(id, label, availabilityLabel(lang, snapshot_availability), null);
        if (availability != .ready) return self.makeText(id, label, availabilityLabel(lang, availability), null);
        var buffer: [16]u8 = undefined;
        return self.makeText(id, label, std.fmt.bufPrint(&buffer, "{d}", .{number}) catch "", null);
    }

    pub noinline fn build(self: *Content, lang: Language, view: *const View, tree: *ui.Tree) void {
        self.len = 0;
        self.text_len = 0;
        self.top_len = 0;

        // Section 1: Status, Trust & Workspace summary card.
        const summary = &self.scratch_items;
        var s_len: usize = 0;
        const status = if (view.discovery_available and view.workspace == null) switch (view.phase) {
            .queued => loc(lang, "Waiting to discover repository", "等待识别仓库"),
            .refreshing => loc(lang, "Discovering repository", "正在识别仓库"),
            else => phaseLabel(lang, view.phase),
        } else phaseLabel(lang, view.phase);
        summary[s_len] = self.makeText("vcs.phase", "", status, null);
        summary[s_len].binding = .{ .present = 1, .value = abi.view("state.vcs.phase") };
        self.states[0] = .{ .key = abi.view("vcs.phase"), .value = abi.view(status) };
        s_len += 1;
        if (view.approval_required) {
            summary[s_len] = self.makeText("vcs.approval", "", if (view.revocation_configured)
                loc(lang, "Session approval revoked", "本次授权已撤销")
            else
                loc(lang, "Execution locked: production approval unavailable", "执行已锁定：尚未提供生产授权"), "caption");
            s_len += 1;
        }
        if (view.metadata_only) {
            summary[s_len] = self.makeText("vcs.preview", "", loc(lang, "Repository preview (no external commands)", "仓库预览（不执行外部命令）"), "caption");
            s_len += 1;
            summary[s_len] = self.makeText("vcs.preview-help", "", if (view.local_setup)
                loc(lang, "To query changes, select an installed tool and explicitly trust this repository.", "如需查询变更，请指定已安装的工具，并明确确认信任当前仓库。")
            else
                loc(lang, "External command access requires explicit approval.", "外部命令访问需要明确授权。"), "caption");
            s_len += 1;
        } else if (view.local_setup and !view.approval_required) {
            summary[s_len] = self.makeText("vcs.local-trust", "", if (view.reset_configured) loc(lang, "Trusted local session (not a sandbox). Switching repositories returns to preview.", "本次会话已信任（非沙箱）。切换其他仓库时将自动回到预览状态。") else loc(lang, "Trusted local session (not a sandbox). Close and reopen to change repository or provider.", "本次会话已信任（非沙箱）。更换仓库或类型需关闭后重新打开。"), "caption");
            s_len += 1;
        }
        if (view.saved_trust_selected and !view.approval_required) {
            summary[s_len] = self.makeText("vcs.saved-trust", "", loc(lang, "Saved local approval selected; identity and tool digest must match before use.", "已选择持久化本地授权；使用前必须匹配仓库身份与工具摘要。"), "caption");
            s_len += 1;
        }
        if (view.approved_root) |root| {
            summary[s_len] = self.makeText("vcs.approved-root", loc(lang, "Approved root: ", "授权根目录："), root.slice(), "caption");
            s_len += 1;
        }
        if (!view.metadata_only and !view.approval_required and view.tool_version.slice().len != 0) {
            summary[s_len] = self.makeText("vcs.tool-version", loc(lang, "Verified tool version: ", "已验证工具版本："), view.tool_version.slice(), "caption");
            s_len += 1;
        }
        if (view.revocation_failed) {
            summary[s_len] = self.makeText("vcs.revocation-error", "", loc(lang, "Session locked; permanent revocation failed. Use approval tool to revoke.", "会话已锁定；永久撤销失败，请使用授权工具撤销。"), null);
            s_len += 1;
        }
        if (view.failure) |err| {
            summary[s_len] = self.makeText("vcs.error", "", failureLabel(lang, err), null);
            s_len += 1;
        }
        if (view.workspace) |workspace| {
            summary[s_len] = self.makeText("vcs.provider", loc(lang, "Provider: ", "类型："), workspace.kind.displayName(), null);
            s_len += 1;
            summary[s_len] = self.makeText("vcs.root", loc(lang, "Workspace: ", "工作区："), workspace.root.slice(), "caption");
            s_len += 1;
        }
        if (view.snapshot) |*snapshot| {
            if (view.metadata_only) {
                if (snapshot.reference.slice().len != 0) {
                    summary[s_len] = self.makeText("vcs.reference", loc(lang, "HEAD branch: ", "HEAD 分支："), snapshot.reference.slice(), null);
                    s_len += 1;
                }
                if (snapshot.revision) |revision| {
                    summary[s_len] = self.makeText("vcs.revision", loc(lang, "Detached HEAD: ", "分离 HEAD："), revision.slice(), "caption");
                    s_len += 1;
                }
                summary[s_len] = self.makeText("vcs.detail", "", snapshot.detail.slice(), "caption");
                s_len += 1;
                summary[s_len] = self.makeText("vcs.status-unavailable", "", loc(lang, "Changes, staging and history: not queried", "变更、暂存及历史：未查询"), "caption");
                s_len += 1;
            } else {
                summary[s_len] = self.makeText("vcs.freshness", "", if (view.stale) loc(lang, "Previous data — stale", "历史数据（已过期）") else availabilityLabel(lang, snapshot.availability), "caption");
                s_len += 1;
                summary[s_len] = self.makeText("vcs.reference", loc(lang, "Reference: ", "引用："), if (snapshot.reference.slice().len == 0) loc(lang, "Not reported", "未报告") else snapshot.reference.slice(), null);
                s_len += 1;
                summary[s_len] = self.makeText("vcs.revision", loc(lang, "Revision: ", "版本："), if (snapshot.revision) |revision| revision.slice() else loc(lang, "Not reported", "未报告"), "caption");
                s_len += 1;
                if (snapshot.operation.len != 0) {
                    summary[s_len] = self.makeText("vcs.operation", loc(lang, "Recorded operation: ", "已记录操作："), snapshot.operation.slice(), "caption");
                    s_len += 1;
                }
                // Compact 2-column count grid instead of 6 tall vertical rows.
                const counts_grid = [_]ui.Node{
                    self.makeCount(lang, "vcs.staged", loc(lang, "Staged: ", "暂存："), snapshot.changes.staged, snapshot.counts.staged, snapshot.availability),
                    self.makeCount(lang, "vcs.modified", loc(lang, "Modified: ", "修改："), snapshot.changes.modified, snapshot.counts.modified, snapshot.availability),
                    self.makeCount(lang, "vcs.untracked", loc(lang, "Untracked: ", "未跟踪："), snapshot.changes.untracked, snapshot.counts.untracked, snapshot.availability),
                    self.makeCount(lang, "vcs.conflicted", loc(lang, "Conflict count: ", "冲突数量："), snapshot.changes.conflicted, snapshot.counts.conflicted, snapshot.availability),
                    self.makeCount(lang, "vcs.ahead", loc(lang, "Ahead: ", "领先："), snapshot.changes.ahead, snapshot.counts.ahead, snapshot.availability),
                    self.makeCount(lang, "vcs.behind", loc(lang, "Behind: ", "落后："), snapshot.changes.behind, snapshot.counts.behind, snapshot.availability),
                };
                summary[s_len] = self.makeGrid("vcs.counts.grid", 2, 4, &counts_grid);
                s_len += 1;
                if (snapshot.availability == .ready) {
                    if (snapshot.has_conflict) |conflict| {
                        summary[s_len] = self.makeText("vcs.conflict_presence", loc(lang, "Conflicts present: ", "存在冲突："), if (conflict) loc(lang, "Yes", "是") else loc(lang, "No", "否"), null);
                        s_len += 1;
                    }
                }
                if (snapshot.detail.slice().len != 0) {
                    summary[s_len] = self.makeText("vcs.detail", "", snapshot.detail.slice(), "caption");
                    s_len += 1;
                }
            }
        }
        self.pushSection(self.makeGroup("vcs.summary.card", loc(lang, "Workspace Status", "仓库状态"), summary[0..s_len]));

        if (view.snapshot) |*snapshot| {
            if (!view.metadata_only and !view.approval_required) {
                const show_tabs = view.file_controls and view.detail_supported and !view.stale and view.phase == .ready and snapshot.workspace != null;
                if (show_tabs) self.addWorkbenchTabs(lang, view, &snapshot.files);
                if (!show_tabs or view.workbench_tab == .changes) {
                    if (snapshot.files.available) self.addFilesSection(lang, view, &snapshot.files);
                }
                if (view.detail_supported and !view.stale and view.phase == .ready) {
                    if (snapshot.workspace) |workspace| self.addDetailsSection(lang, view, workspace.kind);
                }
            }
        }
        self.finalizeTree(tree);
    }

    noinline fn addWorkbenchTabs(self: *Content, lang: Language, view: *const View, files: *const contract.FileList) void {
        const changes_label = if (files.available)
            std.fmt.bufPrint(&self.tab_labels[0], "{s} ({d})", .{ loc(lang, "Changes", "变更"), files.count }) catch loc(lang, "Changes", "变更")
        else
            loc(lang, "Changes", "变更");
        const history_label = loc(lang, "History", "历史");
        const refs_label = loc(lang, "Refs & Info", "引用与信息");
        const tab_btns = [_]ui.Node{
            makeButton("vcs.tab.changes.btn", changes_label, command_tab_changes, if (view.workbench_tab == .changes) "primary" else "standard"),
            makeButton("vcs.tab.history.btn", history_label, command_tab_history, if (view.workbench_tab == .history) "primary" else "standard"),
            makeButton("vcs.tab.refs.btn", refs_label, command_tab_refs, if (view.workbench_tab == .refs) "primary" else "standard"),
        };
        self.pushSection(self.makeGrid("vcs.workbench.tabs", 3, 6, &tab_btns));
    }

    fn finalizeTree(self: *Content, tree: *ui.Tree) void {
        self.root = ui.node(ui.NodeKind.stack);
        self.root.id = abi.view("vcs.root.stack");
        self.root.gap = .{ .present = 1, .value = 8 };
        ui.withChildren(&self.root, self.allocNodes(self.top_sections[0..self.top_len]));
        tree.* = std.mem.zeroes(ui.Tree);
        tree.size = @sizeOf(ui.Tree);
        tree.root = &self.root;
        tree.states = &self.states;
        tree.state_count = 1;
    }

    noinline fn addFilesSection(self: *Content, lang: Language, view: *const View, files: *const contract.FileList) void {
        const items = &self.scratch_items;
        var count: usize = 0;
        const is_git = view.workspace != null and view.workspace.?.kind == .git;
        const active_scope: contract.FileList.Scope = if (is_git) view.file_scope else .all;
        const filter = view.file_filter.slice();
        const total = files.matchCountScope(active_scope, filter);
        const page_count = @max(1, (total + contract.FileList.page_size - 1) / contract.FileList.page_size);
        const page = @min(view.file_page, page_count - 1);
        var heading: [96]u8 = undefined;
        items[count] = self.makeText("vcs.files.heading", loc(lang, "File status: ", "文件状态："), std.fmt.bufPrint(&heading, "{d}/{d} · {d}/{d}", .{ page + 1, page_count, total, files.count }) catch "", "caption");
        count += 1;
        if (files.omitted != 0) {
            var count_text: [16]u8 = undefined;
            items[count] = self.makeText("vcs.files.omitted", loc(lang, "Not retained (limit/invalid path/unknown record): ", "未保留（上限、无效路径或未知记录）："), std.fmt.bufPrint(&count_text, "{d}", .{files.omitted}) catch "", "caption");
            count += 1;
        }
        if (is_git and view.file_controls and !view.stale and view.phase == .ready) {
            const all_lbl = std.fmt.bufPrint(&self.scope_labels[0], "{s} ({d})", .{ loc(lang, "All", "全部"), files.count }) catch loc(lang, "All", "全部");
            const staged_lbl = std.fmt.bufPrint(&self.scope_labels[1], "{s} ({d})", .{ loc(lang, "Staged", "已暂存"), files.stagedCount() }) catch loc(lang, "Staged", "已暂存");
            const unstaged_lbl = std.fmt.bufPrint(&self.scope_labels[2], "{s} ({d})", .{ loc(lang, "Unstaged", "未暂存"), files.unstagedCount() }) catch loc(lang, "Unstaged", "未暂存");
            const scope_bar = [_]ui.Node{
                makeButton("vcs.files.scope.all", all_lbl, command_scope_all, if (active_scope == .all) "primary" else "standard"),
                makeButton("vcs.files.scope.staged", staged_lbl, command_scope_staged, if (active_scope == .staged) "primary" else "standard"),
                makeButton("vcs.files.scope.unstaged", unstaged_lbl, command_scope_unstaged, if (active_scope == .unstaged) "primary" else "standard"),
            };
            items[count] = self.makeGrid("vcs.files.scope-bar", 3, 6, &scope_bar);
            count += 1;
        }
        if (view.file_controls and !view.stale and view.phase == .ready) {
            items[count] = makeInput(state_file_filter, loc(lang, "Search retained path/status (case-sensitive)", "搜索已保留路径或状态（区分大小写）"), null);
            count += 1;
            const search_bar = [_]ui.Node{
                makeButton("vcs.files.search.action", loc(lang, "Search", "搜索"), command_file_filter, "standard"),
                makeButton("vcs.files.clear.action", loc(lang, "Clear", "清除"), command_file_clear, "transparent"),
            };
            items[count] = self.makeStack("vcs.files.search-bar", true, 6, &search_bar);
            count += 1;
        }
        const ids = [_][]const u8{ "vcs.file.0", "vcs.file.1", "vcs.file.2", "vcs.file.3", "vcs.file.4", "vcs.file.5", "vcs.file.6", "vcs.file.7", "vcs.file.8", "vcs.file.9", "vcs.file.10", "vcs.file.11" };
        const sources = [_][]const u8{ "vcs.file.source.0", "vcs.file.source.1", "vcs.file.source.2", "vcs.file.source.3", "vcs.file.source.4", "vcs.file.source.5", "vcs.file.source.6", "vcs.file.source.7", "vcs.file.source.8", "vcs.file.source.9", "vcs.file.source.10", "vcs.file.source.11" };
        const disabled_ids = [_][]const u8{ "vcs.file.display-only.0", "vcs.file.display-only.1", "vcs.file.display-only.2", "vcs.file.display-only.3", "vcs.file.display-only.4", "vcs.file.display-only.5", "vcs.file.display-only.6", "vcs.file.display-only.7", "vcs.file.display-only.8", "vcs.file.display-only.9", "vcs.file.display-only.10", "vcs.file.display-only.11" };
        var normalized: [identity.max_path_bytes]u8 = undefined;
        var matched: usize = 0;
        var shown: usize = 0;
        for (files.rows[0..files.count]) |row| {
            if (!files.matchesScope(row, active_scope, filter)) continue;
            matched += 1;
            if (matched <= page * contract.FileList.page_size) continue;
            if (shown == ids.len) break;
            var label: [64]u8 = undefined;
            const kind_name = fileKindLabel(lang, row.kind);
            const prefix = if (row.xy[0] != 0)
                std.fmt.bufPrint(&label, "[{c}{c}] {s}: ", .{ row.xy[0], row.xy[1], kind_name }) catch ""
            else if (row.revision) |rev|
                std.fmt.bufPrint(&label, "{s} r{d}{s}{s}: ", .{ kind_name, rev, if (row.property_changed) " P" else "", if (row.tree_conflict) " T" else "" }) catch ""
            else
                std.fmt.bufPrint(&label, "{s}{s}{s}: ", .{ kind_name, if (row.property_changed) " P" else "", if (row.tree_conflict) " T" else "" }) catch "";
            var row_nodes: [3]ui.Node = undefined;
            var r_len: usize = 0;
            row_nodes[r_len] = self.makeText(ids[shown], prefix, files.slice(row.path), null);
            r_len += 1;
            if (row.original.len != 0) {
                row_nodes[r_len] = self.makeText(sources[shown], loc(lang, "From: ", "原路径："), files.slice(row.original), "caption");
                r_len += 1;
            }
            if (view.detail_supported and !view.detail_pending and !view.stale and view.phase == .ready) {
                if (view.workspace) |workspace| {
                    if (contract.selectableFilePath(workspace.kind, workspace.root.slice(), files.slice(row.path), row.kind, &normalized)) |rel| {
                        const selected = view.detail_path.len != 0 and view.detail_path.eql(rel);
                        row_nodes[r_len] = makeButton(pick_actions[shown], if (selected) loc(lang, "Selected", "已选") else loc(lang, "Diff", "查看差异"), pick_actions[shown], if (selected) "primary" else "standard");
                    } else {
                        row_nodes[r_len] = self.makeText(disabled_ids[shown], "", loc(lang, "Display only: not an admissible file path", "仅展示：不是可安全查询的文件路径"), "caption");
                    }
                    r_len += 1;
                }
            }
            items[count] = self.makeStack("vcs.file.row", r_len == 2, 6, row_nodes[0..r_len]);
            count += 1;
            shown += 1;
        }
        if (shown == 0) {
            const empty_msg = switch (active_scope) {
                .all => loc(lang, "No matching retained records", "没有匹配的已保留记录"),
                .staged => loc(lang, "No staged files in retained records", "当前无已暂存文件"),
                .unstaged => loc(lang, "No unstaged changes in retained records", "当前无未暂存变更"),
            };
            items[count] = self.makeText("vcs.files.empty", "", empty_msg, "caption");
            count += 1;
        }
        if (view.file_controls and !view.stale and view.phase == .ready and (page > 0 or page + 1 < page_count)) {
            var pager: [2]ui.Node = undefined;
            var p_len: usize = 0;
            if (page > 0) {
                pager[p_len] = makeButton("vcs.files.prev.action", loc(lang, "Previous files", "上一页文件"), command_file_prev, "standard");
                p_len += 1;
            }
            if (page + 1 < page_count) {
                pager[p_len] = makeButton("vcs.files.next.action", loc(lang, "Next files", "下一页文件"), command_file_next, "standard");
                p_len += 1;
            }
            items[count] = self.makeStack("vcs.files.pager", true, 6, pager[0..p_len]);
            count += 1;
        }
        self.pushSection(self.makeGroup("vcs.files.card", loc(lang, "Changed Files", "变更文件"), items[0..count]));
    }

    fn actionVisibleInTab(tab: WorkbenchTab, action: contract.DetailKind) bool {
        return switch (tab) {
            .changes => switch (action) {
                .working_diff, .staged_diff, .content, .file_history => true,
                else => false,
            },
            .history => switch (action) {
                .history, .file_history, .revision_info, .revision_diff => true,
                else => false,
            },
            .refs => switch (action) {
                .refs, .workspaces, .operations, .local_info, .properties => true,
                else => false,
            },
        };
    }

    fn isDiffScope(scope: ?*const contract.DetailRequest) bool {
        const s = scope orelse return false;
        return s.kind == .working_diff or s.kind == .staged_diff or s.kind == .revision_diff;
    }

    fn diffLineRole(line: []const u8) ?[]const u8 {
        if (std.mem.startsWith(u8, line, "@@") or
            std.mem.startsWith(u8, line, "diff --git ") or
            std.mem.startsWith(u8, line, "index ") or
            std.mem.startsWith(u8, line, "--- ") or
            std.mem.startsWith(u8, line, "+++ "))
        {
            return "caption";
        }
        return null;
    }

    noinline fn addDetailsSection(self: *Content, lang: Language, view: *const View, kind: identity.Kind) void {
        const items = &self.scratch_items;
        var count: usize = 0;
        const card_title = switch (view.workbench_tab) {
            .changes => loc(lang, "Diff & File Preview", "差异与文件预览"),
            .history => loc(lang, "Commit History", "提交历史"),
            .refs => loc(lang, "Refs, Workspaces & Metadata", "引用、工作区与元数据"),
        };
        items[count] = self.makeText("vcs.detail.heading", "", loc(lang, "Local read-only details", "本地只读详情"), "caption");
        count += 1;
        if (kind == .git and @import("builtin").os.tag == .windows) {
            items[count] = self.makeText("vcs.detail.write-limit", "", loc(lang, "Use the project library to review Git stage/unstage, commit/amend, branch, stash, discard, or optional HTTPS fetch/pull(--ff-only)/push (no --force).", "在项目库可审核 Git 暂存、提交/修订、分支、Stash、单文件丢弃，以及可选的非交互 HTTPS Fetch / Pull(--ff-only) / Push（无 --force）。"), "caption");
        } else {
            items[count] = self.makeText("vcs.detail.write-limit", "", loc(lang, "Use a reviewed external client for repository mutations.", "如需修改仓库，请使用已确认的外部客户端。"), "caption");
        }
        count += 1;
        if (kind == .git) {
            items[count] = self.makeText("vcs.detail.git-limit", "", loc(lang, "Working diff compares index to worktree; staged diff compares selected revision to index.", "工作区差异比较索引和工作树；暂存差异比较所选版本和索引。"), "caption");
            count += 1;
        } else if (kind == .hg) {
            items[count] = self.makeText("vcs.detail.hg-limit", "", loc(lang, "Local Mercurial only; history uses first parent as default anchor.", "仅本地 Mercurial；历史默认以第一父版本为锚点。"), "caption");
            count += 1;
        } else if (kind == .svn) {
            items[count] = self.makeText("vcs.detail.svn-limit", "", loc(lang, "Server history is not authorized; BASE/diff require a supported pristine-copy version.", "服务器历史未授权；本地 BASE 与差异需要支持完整 pristine 副本的版本。"), "caption");
            count += 1;
        } else if (kind == .jj) {
            items[count] = self.makeText("vcs.detail.jj-limit", "", loc(lang, "Recorded revisions only; unsnapshotted edits are not included.", "仅已记录版本，不包含尚未快照的编辑。"), "caption");
            count += 1;
        }
        if (view.detail_pending) {
            items[count] = self.makeText("vcs.detail.pending", "", loc(lang, "Query in progress; check or cancel", "正在查询；可检查结果或取消"), null);
            count += 1;
            self.pushSection(self.makeGroup("vcs.detail.card", card_title, items[0..count]));
            return;
        }
        const show_history_controls = (kind == .git or kind == .hg or kind == .jj) and (view.workbench_tab == .history or (view.detail_scope != null and (view.detail_scope.?.kind == .history or view.detail_scope.?.kind == .file_history)));
        if (view.workbench_tab != .refs or kind == .svn) {
            items[count] = makeInput(state_detail_path, loc(lang, "File (relative path; select above or enter)", "文件（相对仓库路径；可在上方选中或填写）"), null);
            count += 1;
        }
        if (kind != .svn and view.workbench_tab != .refs) {
            items[count] = makeInput(state_detail_revision, loc(lang, "Full commit ID (empty = current revision)", "完整提交 ID（留空使用当前版本）"), null);
            count += 1;
        }
        if (show_history_controls) {
            const offset_label = if (kind == .jj) loc(lang, "History offset (0–224, step 32)", "历史偏移（0–224，步长 32）") else loc(lang, "History offset (0–4096, step 32)", "历史偏移（0–4096，步长 32）");
            items[count] = makeInput(state_history_offset, offset_label, "0");
            count += 1;
            const hist_nav = [_]ui.Node{
                makeButton("vcs.detail.history-prev.action", loc(lang, "Newer 32 commits", "较新 32 条提交"), command_history_prev, "standard"),
                makeButton("vcs.detail.history-next.action", loc(lang, "Older 32 commits", "更早 32 条提交"), command_history_next, "standard"),
            };
            items[count] = self.makeStack("vcs.detail.history-nav", true, 6, &hist_nav);
            count += 1;
        }
        // Compact 2-column grid for tab-scoped detail actions.
        const en = [_][]const u8{ "History (32)", "File history", "Revision info", "Working diff", "Staged diff", "Revision diff", "File content / BASE", "Refs / bookmarks", "Workspaces", "Operation log", "Local metadata", "Property names" };
        const zh = [_][]const u8{ "提交历史（32 条）", "文件历史", "版本详情", "工作区差异", "暂存差异", "版本差异", "文件内容 / BASE", "引用 / 书签", "工作区", "操作日志", "本地版本元数据", "本地属性名" };
        const action_btns = &self.scratch_btns;
        var ab_len: usize = 0;
        for (detail_kinds, 0..) |action, i| {
            if (!contract.detailSupported(kind, action)) continue;
            // JJ maps working_diff and revision_diff to the same command; avoid duplicate button.
            if (kind == .jj and action == .revision_diff) continue;
            if (view.file_controls and !actionVisibleInTab(view.workbench_tab, action)) continue;
            const active = view.detail_scope != null and view.detail_scope.?.kind == action;
            action_btns[ab_len] = makeButton(detail_actions[i], loc(lang, en[i], zh[i]), detail_actions[i], if (active) "primary" else "standard");
            ab_len += 1;
        }
        if (ab_len != 0) {
            items[count] = self.makeGrid("vcs.detail.actions", 2, 6, action_btns[0..ab_len]);
            count += 1;
        }
        if (view.detail_error) |err| {
            items[count] = self.makeText("vcs.detail.error", "", failureLabel(lang, err), null);
            count += 1;
        }
        if (view.detail_scope) |scope| {
            items[count] = self.makeText("vcs.detail.kind", loc(lang, "Result: ", "结果："), detailKindLabel(lang, scope.kind), "caption");
            count += 1;
            if (scope.path.len != 0) {
                items[count] = self.makeText("vcs.detail.result-path", loc(lang, "File: ", "文件："), scope.path.slice(), "caption");
                count += 1;
            }
            if (scope.revision) |rev| {
                items[count] = self.makeText("vcs.detail.result-revision", loc(lang, "Revision: ", "版本："), rev.slice(), "caption");
                count += 1;
            }
        }
        if (view.detail_data) |data| {
            switch (data.state) {
                .binary => {
                    items[count] = self.makeText("vcs.detail.binary", "", loc(lang, "Binary content; not rendered as text", "二进制内容；不作为文本显示"), "caption");
                    count += 1;
                },
                .invalid_encoding => {
                    items[count] = self.makeText("vcs.detail.encoding", "", loc(lang, "Not valid UTF-8; text preview unavailable", "不是有效 UTF-8；无法显示文本"), "caption");
                    count += 1;
                },
                .text => {
                    const pages = data.pages();
                    const page = @min(view.detail_page, pages - 1);
                    var heading: [64]u8 = undefined;
                    items[count] = self.makeText("vcs.detail.page", loc(lang, "Output page: ", "输出页："), std.fmt.bufPrint(&heading, "{d}/{d}", .{ page + 1, pages }) catch "", "caption");
                    count += 1;
                    const ids = [_][]const u8{ "vcs.output.0", "vcs.output.1", "vcs.output.2", "vcs.output.3", "vcs.output.4", "vcs.output.5", "vcs.output.6", "vcs.output.7", "vcs.output.8", "vcs.output.9", "vcs.output.10", "vcs.output.11", "vcs.output.12", "vcs.output.13", "vcs.output.14", "vcs.output.15" };
                    const is_diff = isDiffScope(view.detail_scope);
                    var cursor: usize = 0;
                    var index: usize = 0;
                    while (data.nextChunk(&cursor)) |line| : (index += 1) {
                        if (index < page * contract.DetailText.page_size) continue;
                        const row = index - page * contract.DetailText.page_size;
                        if (row >= ids.len) break;
                        const role = if (is_diff) diffLineRole(line) else null;
                        const line_node = self.makeText(ids[row], "", if (line.len == 0) " " else line, role);
                        if (view.detail_scope) |scope| {
                            if ((scope.kind == .history or scope.kind == .file_history) and data.revisionAt(kind, index) != null) {
                                const pair = [_]ui.Node{ line_node, makeButton(revision_pick_actions[row], loc(lang, "Inspect", "查看"), revision_pick_actions[row], "standard") };
                                items[count] = self.makeStack("vcs.output.row", true, 6, &pair);
                                count += 1;
                                continue;
                            }
                        }
                        items[count] = line_node;
                        count += 1;
                    }
                    if (data.len == 0) {
                        items[count] = self.makeText("vcs.detail.empty", "", loc(lang, "No text returned", "没有返回文本"), "caption");
                        count += 1;
                    }
                    if (page > 0 or page + 1 < pages) {
                        var pager: [2]ui.Node = undefined;
                        var p_len: usize = 0;
                        if (page > 0) {
                            pager[p_len] = makeButton("vcs.detail.prev.action", loc(lang, "Previous page", "上一页输出"), command_detail_prev, "standard");
                            p_len += 1;
                        }
                        if (page + 1 < pages) {
                            pager[p_len] = makeButton("vcs.detail.next.action", loc(lang, "Next page", "下一页输出"), command_detail_next, "standard");
                            p_len += 1;
                        }
                        items[count] = self.makeStack("vcs.detail.pager", true, 6, pager[0..p_len]);
                        count += 1;
                    }
                },
            }
        }
        self.pushSection(self.makeGroup("vcs.detail.card", card_title, items[0..count]));
    }

    noinline fn addLocalSetupSection(self: *Content, lang: Language, view: *const View) void {
        const items = &self.scratch_items;
        var count: usize = 0;
        if (view.setup_issue) |issue| {
            items[count] = self.makeText("vcs.setup-error", "", switch (issue) {
                .invalid => loc(lang, "Enter the absolute path to the matching git.exe, jj.exe, svn.exe or hg.exe.", "请输入对应 git.exe、jj.exe、svn.exe 或 hg.exe 的绝对路径。"),
                .busy => loc(lang, "Wait for the current query to finish; Check result if needed.", "请等待当前查询结束，必要时点击检查结果。"),
                .changed => loc(lang, "Directory or selection changed. Review the current repository again.", "目录或选择已变化，请重新确认当前仓库。"),
                .denied => loc(lang, "Trust setup refused. Review the path and repository.", "授权设置被拒绝，请检查路径和仓库。"),
                .forgotten => loc(lang, "Saved approval for this root/provider revoked", "已撤销此目录及类型的持久授权"),
                .all_forgotten => loc(lang, "All saved local approvals revoked", "已撤销所有持久化本地授权"),
            }, null);
            count += 1;
        }
        if (view.saved_trust_configured and view.metadata_only and !view.approval_required) {
            items[count] = makeButton("vcs.action.trust-forget-all", loc(lang, "Revoke all saved local approvals", "撤销所有持久化本地授权"), command_trust_forget_all, "danger");
            count += 1;
        }
        if (view.metadata_only and !view.approval_required and view.phase == .ready and view.workspace != null and view.snapshot != null) {
            if (view.local_review) |review| {
                items[count] = self.makeText("vcs.review-kind", loc(lang, "Tool: ", "工具："), review.kind.displayName(), null);
                count += 1;
                items[count] = self.makeText("vcs.review-exe", loc(lang, "Executable: ", "程序："), review.executable.slice(), "caption");
                count += 1;
                items[count] = self.makeText("vcs.review-root", loc(lang, "Repository: ", "仓库："), review.root.slice(), "caption");
                count += 1;
                items[count] = self.makeText("vcs.review-warning", "", loc(lang, "Trust only known installations and repositories, including dependencies and configuration. Commands run as you; NOT a sandbox.", "仅信任已知的工具安装和仓库（含依赖及配置）。命令以当前用户身份运行，不是沙箱。"), "caption");
                count += 1;
                items[count] = self.makeText("vcs.review-scope", "", loc(lang, "Scope: local status, history, revision content, diff and references where supported.", "范围：支持的本地状态、历史、版本内容、差异和引用。"), "caption");
                count += 1;
                const btns = &self.scratch_btns;
                var b_len: usize = 0;
                btns[b_len] = makeButton("vcs.action.trust-confirm", loc(lang, "Trust for this session", "信任（仅本次会话）"), command_trust_confirm, "primary");
                b_len += 1;
                if (view.saved_trust_configured) {
                    btns[b_len] = makeButton("vcs.action.trust-remember", loc(lang, "Trust & remember", "信任并记住"), command_trust_remember, "primary");
                    b_len += 1;
                    btns[b_len] = makeButton("vcs.action.trust-reuse", loc(lang, "Reuse saved approval", "复用已有授权"), command_trust_reuse, "standard");
                    b_len += 1;
                    btns[b_len] = makeButton("vcs.action.trust-forget", loc(lang, "Revoke saved", "撤销持久授权"), command_trust_forget, "danger");
                    b_len += 1;
                }
                btns[b_len] = makeButton("vcs.action.trust-cancel", loc(lang, "Cancel review", "取消确认"), command_trust_cancel, "transparent");
                b_len += 1;
                items[count] = self.makeGrid("vcs.review.actions", 2, 6, btns[0..b_len]);
                count += 1;
            } else if (!view.stale) {
                const snapshot = if (view.snapshot) |*value| value else unreachable;
                items[count] = makeInput(state_executable, loc(lang, "Trusted executable (optional absolute path)", "受信任工具（可选绝对路径）"), "git.exe / jj.exe / svn.exe / hg.exe");
                count += 1;
                items[count] = self.makeText("vcs.setup-help", "", loc(lang, "Leave empty for configured, previously saved, or detected tool path, in that order.", "留空依次使用已配置、曾授权或检测到的工具路径。"), "caption");
                count += 1;
                const kinds = [_]identity.Kind{ .git, .jj, .svn, .hg };
                const ids = [_][]const u8{ "vcs.candidate.git", "vcs.candidate.jj", "vcs.candidate.svn", "vcs.candidate.hg" };
                const button_ids = [_][]const u8{ "vcs.action.trust-git", "vcs.action.trust-jj", "vcs.action.trust-svn", "vcs.action.trust-hg" };
                const labels = [_][]const u8{ "Git: ", "Jujutsu: ", "SVN: ", "Mercurial: " };
                const en = [_][]const u8{ "Review Git access", "Review Jujutsu access", "Review SVN access", "Review Mercurial access" };
                const zh = [_][]const u8{ "确认 Git 访问", "确认 Jujutsu 访问", "确认 SVN 访问", "确认 Mercurial 访问" };
                const actions = [_][]const u8{ command_trust_git, command_trust_jj, command_trust_svn, command_trust_hg };
                const saved_ids = [_][]const u8{ "vcs.saved.git", "vcs.saved.jj", "vcs.saved.svn", "vcs.saved.hg" };
                const saved_paths = [_][]const u8{ "vcs.saved-path.git", "vcs.saved-path.jj", "vcs.saved-path.svn", "vcs.saved-path.hg" };
                for (kinds, ids, button_ids, labels, en, zh, actions, saved_ids, saved_paths) |kind, id, button_id, label, english, chinese, action, saved_id, saved_path| {
                    if (!snapshot.previewHas(kind)) continue;
                    if (kind == .hg) {
                        items[count] = self.makeText("vcs.setup.hg-runtime", "", loc(lang, "Mercurial needs a self-contained installation that starts without inherited PATH or Python search paths.", "Mercurial 须使用无需继承 PATH 或 Python 搜索路径即可启动的独立安装。"), "caption");
                        count += 1;
                    }
                    items[count] = if (snapshot.previewTool(kind)) |path|
                        self.makeText(id, label, path.slice(), null)
                    else
                        self.makeText(id, label, loc(lang, "Not found; enter the installed path", "未找到，请填写已安装路径"), "caption");
                    count += 1;
                    if (view.saved_trust_configured) {
                        const hint = snapshot.savedHint(kind);
                        items[count] = self.makeText(saved_id, label, switch (hint.state) {
                            .not_checked => loc(lang, "Saved approval not checked", "尚未检查持久授权"),
                            .absent => loc(lang, "No saved approval observed", "未发现持久授权"),
                            .recorded => loc(lang, "Saved record observed; NOT revalidated", "发现持久授权记录，尚未重新验证"),
                            .unavailable => loc(lang, "Saved approval unavailable", "无法读取持久授权"),
                        }, "caption");
                        count += 1;
                        if (hint.executable) |path| {
                            items[count] = self.makeText(saved_path, loc(lang, "Saved tool: ", "记录中的工具："), path.slice(), "caption");
                            count += 1;
                        }
                    }
                    items[count] = makeButton(button_id, loc(lang, english, chinese), action, "primary");
                    count += 1;
                }
            }
        }
        if (count != 0) self.pushSection(self.makeGroup("vcs.setup.card", loc(lang, "Repository Trust", "仓库信任与授权"), items[0..count]));
    }

    /// Declare a stable vocabulary so subscriptions survive model updates.
    /// The owner still validates commands against current controller state.
    noinline fn addForgeSection(self: *Content, lang: Language, value: *const ForgeView) void {
        const items = &self.scratch_items;
        if (value.remote.len == 0) {
            items[0] = self.makeText("vcs.sidebar.remote", "", loc(lang, "Save a remote address in the Project Library to open repository pages.", "在项目库保存远程地址后，即可打开仓库相关页面。"), "caption");
            self.pushSection(self.makeGroup("vcs.sidebar.forge", loc(lang, "Remote repository", "远程仓库"), items[0..1]));
            return;
        }
        items[0] = self.makeText("vcs.sidebar.remote", "", value.remote.slice(), "caption");
        items[1] = self.makeText("vcs.sidebar.result", "", value.status.slice(), "caption");
        items[1].binding = .{ .present = 1, .value = abi.view("state." ++ state_forge_status) };
        const btns = &self.scratch_btns;
        const labels = [_][]const u8{ loc(lang, "Repository", "仓库主页"), "Issues", "PR / MR", "Actions / CI", "Releases" };
        for (forge_actions, labels, value.enabled, 0..) |action, label, enabled, index| {
            btns[index] = makeButton(action, label, action, "standard");
            btns[index].enabled = .{ .present = 1, .value = @intFromBool(enabled) };
        }
        items[2] = self.makeGrid("vcs.sidebar.links", 2, 6, btns[0..forge_actions.len]);
        self.pushSection(self.makeGroup("vcs.sidebar.forge", loc(lang, "Remote repository", "远程仓库"), items[0..3]));
    }

    pub noinline fn buildInteractive(self: *Content, lang: Language, view: *const View, tree: *ui.Tree) void {
        self.build(lang, view, tree);
        const base_commands = [_]abi.StringView{ abi.view(command_refresh), abi.view(command_cancel), abi.view(command_check), abi.view(command_revoke), abi.view(command_trust_git), abi.view(command_trust_jj), abi.view(command_trust_svn), abi.view(command_trust_hg), abi.view(command_trust_confirm), abi.view(command_trust_cancel), abi.view(command_trust_reset), abi.view(command_trust_remember), abi.view(command_trust_reuse), abi.view(command_trust_forget), abi.view(command_trust_forget_all), abi.view(command_file_filter), abi.view(command_file_prev), abi.view(command_file_next) };
        @memcpy(self.commands[0..base_commands.len], &base_commands);
        for (advanced_commands, base_commands.len..) |command, i| self.commands[i] = abi.view(command);
        if (view.forge) |*remote| self.addForgeSection(lang, remote);
        if (view.local_setup) self.addLocalSetupSection(lang, view);

        // Footer horizontal action bar.
        var footer: [4]ui.Node = undefined;
        var f_len: usize = 0;
        if (view.phase != .stopped) {
            if (!view.approval_required and (view.workspace != null or view.discovery_available)) {
                if (view.phase == .queued or view.phase == .refreshing or view.detail_pending) {
                    footer[f_len] = makeButton("vcs.action.cancel", loc(lang, "Cancel", "取消"), command_cancel, "danger");
                } else {
                    footer[f_len] = makeButton("vcs.action.refresh", loc(lang, "Refresh", "刷新"), command_refresh, "primary");
                }
                f_len += 1;
            }
            footer[f_len] = makeButton("vcs.action.check", loc(lang, "Check result", "检查结果"), command_check, "standard");
            f_len += 1;
            if (view.local_setup and view.reset_configured and (!view.metadata_only or view.approval_required)) {
                footer[f_len] = makeButton("vcs.action.trust-reset", loc(lang, "Switch repo / provider", "切换仓库 / 类型"), command_trust_reset, "standard");
                f_len += 1;
            }
            if (view.revocation_configured and !view.approval_required) {
                footer[f_len] = makeButton("vcs.action.revoke", if (view.persistent_revocation or view.saved_trust_selected) loc(lang, "Revoke saved", "永久撤销授权") else loc(lang, "Revoke session", "撤销本次授权"), command_revoke, "danger");
                f_len += 1;
            }
        }
        if (f_len != 0) self.pushSection(self.makeGrid("vcs.footer.actions", @intCast(@min(f_len, 2)), 6, footer[0..f_len]));

        self.finalizeTree(tree);
        tree.commands = &self.commands;
        tree.command_count = if (view.local_setup and view.saved_trust_configured) (if (view.file_controls) @as(u32, full_command_count) else 15) else if (view.local_setup) 11 else if (view.revocation_configured) 4 else 3;
        if (view.local_setup) {
            self.states[1] = .{ .key = abi.view(state_executable), .value = abi.view("") };
            self.states[2] = .{ .key = abi.view(state_file_filter), .value = abi.view(view.file_filter.slice()) };
            self.states[3] = .{ .key = abi.view(state_detail_path), .value = abi.view(view.detail_path.slice()) };
            self.states[4] = .{ .key = abi.view(state_detail_revision), .value = abi.view(view.detail_revision.slice()) };
            self.states[5] = .{ .key = abi.view(state_history_offset), .value = abi.view(view.history_offset.slice()) };
            tree.state_count = if (view.file_controls) 6 else 2;
        }
        if (view.forge_commands) {
            for (forge_actions, tree.command_count..) |action, index| self.commands[index] = abi.view(action);
            tree.command_count += forge_actions.len;
            self.states[tree.state_count] = .{
                .key = abi.view(state_forge_status),
                .value = abi.view(if (view.forge) |*remote| remote.status.slice() else ""),
            };
            tree.state_count += 1;
        }
    }

    fn findTextIn(node: *const ui.Node, id: []const u8) ?[]const u8 {
        if (abi.slice(node.id)) |node_id| {
            if (std.mem.eql(u8, node_id, id)) return abi.slice(node.text.value);
        }
        if (node.children.present != 0 and node.children.data != null) {
            for (node.children.data[0..node.children.count]) |*child| {
                if (findTextIn(child, id)) |found| return found;
            }
        }
        return null;
    }

    pub fn textFor(self: *const Content, id: []const u8) ?[]const u8 {
        return findTextIn(&self.root, id);
    }
};

fn clock() i64 {
    return 1000;
}

const Fake = struct {
    fail: bool = false,

    fn detectImpl(_: *anyopaque, _: []const u8, _: *detect.Result) void {}

    fn summarize(ctx: *anyopaque, workspace: *const identity.Workspace) contract.Error!contract.Snapshot {
        const self: *Fake = @ptrCast(@alignCast(ctx));
        if (self.fail) return error.Permission;
        return .{
            .availability = .ready,
            .workspace = workspace.*,
            .changes = .{ .modified = 3 },
            .counts = .{ .modified = .ready, .staged = .unsupported },
            .has_conflict = true,
        };
    }

    fn provider(self: *Fake, kind: identity.Kind) contract.Provider {
        var set: capabilities.Set = .empty;
        set.insert(.status);
        return .{
            .kind = kind,
            .display_name = "fixture",
            .capabilities = set,
            .ctx = self,
            .vtable = .{ .detect = detectImpl, .summarize = summarize },
        };
    }
};

test "controller renders only the latest selection and retains stale data on failure" {
    var fake: Fake = .{};
    var controller = Controller.init(std.testing.io, 1000, clock);
    defer controller.shutdown();
    const a = try identity.Workspace.init(.git, "a", "a");
    const b = try identity.Workspace.init(.jj, "b", "b");
    try controller.select(fake.provider(.git), &a);
    try std.testing.expectEqual(Phase.queued, controller.view().phase);
    try std.testing.expect(try controller.startNext());
    try controller.select(fake.provider(.jj), &b);
    try controller.join();
    try std.testing.expectEqual(Phase.queued, controller.view().phase);
    try std.testing.expect(controller.view().snapshot == null);
    try std.testing.expect(try controller.startNext());
    try controller.join();
    try std.testing.expectEqual(Phase.ready, controller.view().phase);
    try std.testing.expect(controller.view().workspace.?.root.eql("b"));

    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    const ready = controller.view();
    content.build(.zh, &ready, &tree);
    try std.testing.expectEqualStrings("暂存：不支持", content.textFor("vcs.staged").?);
    try std.testing.expectEqualStrings("修改：3", content.textFor("vcs.modified").?);
    try std.testing.expectEqualStrings("存在冲突：是", content.textFor("vcs.conflict_presence").?);

    fake.fail = true;
    try controller.refresh();
    try std.testing.expect(controller.view().stale);
    try std.testing.expect(try controller.startNext());
    try controller.join();
    const failed = controller.view();
    try std.testing.expectEqual(Phase.failed, failed.phase);
    try std.testing.expect(failed.stale);
    content.build(.en, &failed, &tree);
    try std.testing.expectEqualStrings("Previous data — stale", content.textFor("vcs.freshness").?);
    try std.testing.expectEqualStrings("Permission or approval required", content.textFor("vcs.error").?);
}

test "clearing and cancellation discard outstanding work and stop rejects new admission" {
    var fake: Fake = .{};
    var controller = Controller.init(std.testing.io, 1000, clock);
    defer controller.shutdown();
    const a = try identity.Workspace.init(.git, "a", "a");
    try controller.select(fake.provider(.git), &a);
    try std.testing.expect(try controller.startNext());
    controller.clear();
    try controller.join();
    try std.testing.expectEqual(Phase.empty, controller.view().phase);
    try std.testing.expect(controller.view().snapshot == null);
    try controller.select(fake.provider(.git), &a);
    try std.testing.expect(try controller.startNext());
    try controller.refresh();
    controller.cancel();
    try std.testing.expectEqual(Phase.cancelled, controller.view().phase);
    try std.testing.expect(!controller.session.hasActive());
    try std.testing.expect(!controller.session.hasQueued());
    controller.shutdown();
    try std.testing.expectError(error.Stopped, controller.select(fake.provider(.git), &a));
}

test "model owns its text and never renders unknown counts as numeric zero" {
    var view: View = .{
        .phase = .ready,
        .workspace = try identity.Workspace.init(.git, "repo", "repo"),
        .snapshot = .{ .availability = .ready, .counts = .{ .modified = .ready } },
    };
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    content.build(.en, &view, &tree);
    view = .{ .phase = .empty };
    try std.testing.expectEqualStrings("Modified: 0", content.textFor("vcs.modified").?);
    try std.testing.expectEqualStrings("Ahead: Not queried", content.textFor("vcs.ahead").?);
    try std.testing.expectEqualStrings("Workspace: repo", content.textFor("vcs.root").?);
    try std.testing.expectEqual(@as(u32, @intCast(content.top_len)), content.root.children.count);
    try std.testing.expect(content.len <= Content.capacity);
}

test "VCS panel buttons use the host kind field, never text role" {
    const button = Content.makeButton("button.test", "Check", command_check, "primary");
    try std.testing.expectEqual(@as(u32, 0), button.role.present);
    try std.testing.expectEqual(@as(u32, 1), button.kind.present);
    try std.testing.expectEqualStrings("primary", abi.slice(button.kind.value).?);
}

test "discovery phase offers cancel before a workspace and refresh after failure" {
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    var view: View = .{ .phase = .refreshing, .discovery_available = true };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expectEqualStrings("Discovering repository", content.textFor("vcs.phase").?);
    var found = false;
    for (content.nodes[0..content.len]) |node| {
        if (std.mem.eql(u8, abi.slice(node.id) orelse continue, "vcs.action.cancel")) found = true;
    }
    try std.testing.expect(found);
    view.phase = .failed;
    view.failure = error.Permission;
    content.buildInteractive(.en, &view, &tree);
    found = false;
    for (content.nodes[0..content.len]) |node| {
        if (std.mem.eql(u8, abi.slice(node.id) orelse continue, "vcs.action.refresh")) found = true;
    }
    try std.testing.expect(found);
}

test "metadata-only view never presents unqueried changes as status counts" {
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    const workspace = try identity.Workspace.init(.git, "repo", "repo");
    const view: View = .{ .phase = .ready, .workspace = workspace, .metadata_only = true, .snapshot = .{ .workspace = workspace, .availability = .not_queried, .reference = try contract.Text.init("main") } };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expectEqualStrings("HEAD branch: main", content.textFor("vcs.reference") orelse return error.TestUnexpectedResult);
    try std.testing.expect(content.textFor("vcs.preview") != null);
    try std.testing.expect(content.textFor("vcs.modified") == null);
    try std.testing.expect(content.textFor("vcs.staged") == null);
}

test "local trust setup shows explicit review and never claims status without consent" {
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    const workspace = try identity.Workspace.init(.git, "C:\\repo", "C:\\repo");
    var view: View = .{ .phase = .ready, .workspace = workspace, .metadata_only = true, .local_setup = true, .snapshot = .{ .workspace = workspace, .availability = .not_queried, .preview_kinds = 3, .preview_tools = .{ try identity.Path.init("C:\\tools\\git.exe"), null, null, null } } };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expectEqual(@as(u32, 11), tree.command_count);
    try std.testing.expectEqual(@as(u32, 2), tree.state_count);
    try std.testing.expect(content.textFor("vcs.status-unavailable") != null);
    try std.testing.expect(content.textFor("vcs.review-warning") == null);
    try std.testing.expectEqualStrings("Git: C:\\tools\\git.exe", content.textFor("vcs.candidate.git") orelse return error.TestUnexpectedResult);
    try std.testing.expect(content.textFor("vcs.action.trust-svn") == null);
    view.local_review = .{ .root = workspace.root, .kind = .jj, .executable = try identity.Path.init("C:\\tools\\jj.exe"), .generation = 1 };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expectEqualStrings("Executable: C:\\tools\\jj.exe", content.textFor("vcs.review-exe") orelse return error.TestUnexpectedResult);
    try std.testing.expect(content.textFor("vcs.review-warning") != null);
}

test "verified tool version is visible only in an approved view" {
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    var view: View = .{ .phase = .ready, .tool_version = try contract.Text.init("git version 2.56.1") };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expectEqualStrings("Verified tool version: git version 2.56.1", content.textFor("vcs.tool-version") orelse return error.TestUnexpectedResult);
    content.buildInteractive(.zh, &view, &tree);
    try std.testing.expectEqualStrings("已验证工具版本：git version 2.56.1", content.textFor("vcs.tool-version") orelse return error.TestUnexpectedResult);
    view.metadata_only = true;
    content.buildInteractive(.zh, &view, &tree);
    try std.testing.expect(content.textFor("vcs.tool-version") == null);
    view.metadata_only = false;
    view.approval_required = true;
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expect(content.textFor("vcs.tool-version") == null);
}

test "saved local approval commands require an explicit reviewed view" {
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    const workspace = try identity.Workspace.init(.git, "root", "root");
    var view: View = .{ .phase = .ready, .workspace = workspace, .snapshot = .{ .workspace = workspace }, .metadata_only = true, .local_setup = true, .saved_trust_configured = true };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expectEqual(@as(u32, 15), tree.command_count);
    try std.testing.expect(content.textFor("vcs.action.trust-remember") == null);
    try std.testing.expect(content.textFor("vcs.action.trust-forget-all") != null);
    view.snapshot.?.preview_kinds = 1;
    view.snapshot.?.preview_saved[0] = .{ .state = .recorded, .executable = try identity.Path.init("git.exe") };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expectEqualStrings("Git: Saved record observed; NOT revalidated", content.textFor("vcs.saved.git").?);
    try std.testing.expectEqualStrings("Saved tool: git.exe", content.textFor("vcs.saved-path.git").?);
    view.local_review = .{ .root = workspace.root, .executable = try identity.Path.init("git.exe"), .kind = .git, .generation = 1 };
    content.buildInteractive(.en, &view, &tree);
    try std.testing.expect(content.textFor("vcs.action.trust-remember") != null);
    try std.testing.expect(content.textFor("vcs.action.trust-reuse") != null);
    try std.testing.expect(content.textFor("vcs.action.trust-forget") != null);
}

test "native file list keeps unsafe rows visible but offers only admissible selection" {
    const workspace = try identity.Workspace.init(.git, "repo", "repo");
    var snapshot: contract.Snapshot = .{ .workspace = workspace, .availability = .ready };
    snapshot.files.available = true;
    snapshot.files.add("valid.txt", "", .{ .path = .{}, .kind = .modified });
    snapshot.files.add("folder/", "", .{ .path = .{}, .kind = .untracked });
    snapshot.files.add("AUX.txt", "", .{ .path = .{}, .kind = .modified });
    const view: View = .{ .phase = .ready, .workspace = workspace, .snapshot = snapshot, .detail_supported = true, .file_controls = true };
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    content.build(.en, &view, &tree);
    try std.testing.expect(content.textFor(pick_actions[0]) != null);
    try std.testing.expect(content.textFor(pick_actions[1]) == null);
    try std.testing.expect(content.textFor("vcs.file.display-only.1") != null);
    try std.testing.expect(content.textFor("vcs.file.display-only.2") != null);
    try std.testing.expect(content.textFor("vcs.detail.write-limit") != null);
}

test "chinese localization translates file and detail kinds and shows history paging" {
    const workspace = try identity.Workspace.init(.git, "repo", "repo");
    var snapshot: contract.Snapshot = .{ .workspace = workspace, .availability = .ready };
    snapshot.files.available = true;
    snapshot.files.add("src/main.zig", "", .{ .path = .{}, .kind = .modified });
    const scope: contract.DetailRequest = .{ .kind = .history, .offset = 32 };
    const detail_text = try contract.DetailText.init("commit 1");
    const view: View = .{
        .phase = .ready,
        .workspace = workspace,
        .snapshot = snapshot,
        .detail_supported = true,
        .file_controls = true,
        .detail_scope = &scope,
        .detail_data = &detail_text,
    };
    var content: Content = undefined;
    var tree: ui.Tree = undefined;
    content.build(.zh, &view, &tree);
    try std.testing.expectEqualStrings("修改: src/main.zig", content.textFor("vcs.file.0") orelse return error.TestUnexpectedResult);
    try std.testing.expectEqualStrings("结果：提交历史", content.textFor("vcs.detail.kind") orelse return error.TestUnexpectedResult);
    try std.testing.expect(content.textFor("vcs.detail.history-prev.action") != null);
    try std.testing.expect(content.textFor("vcs.detail.history-next.action") != null);
    try std.testing.expect(content.textFor("vcs.files.clear.action") != null);
}

test "workbench renders 3 tabs, Git staged/unstaged scope bar, 12 files, and 16-line unified diff" {
    const workspace = try identity.Workspace.init(.git, "repo", "repo");
    var snapshot: contract.Snapshot = .{ .workspace = workspace, .availability = .ready };
    snapshot.files.available = true;
    snapshot.files.add("staged.zig", "", .{ .path = .{}, .kind = .added, .xy = .{ 'A', '.' } });
    snapshot.files.add("unstaged.zig", "", .{ .path = .{}, .kind = .modified, .xy = .{ '.', 'M' } });
    const scope: contract.DetailRequest = .{ .kind = .working_diff, .path = try identity.Path.init("unstaged.zig") };
    const diff_text = try contract.DetailText.init("diff --git a/unstaged.zig b/unstaged.zig\n@@ -1,2 +1,2 @@\n-old\n+new");
    var view: View = .{
        .phase = .ready,
        .workbench_tab = .changes,
        .file_scope = .staged,
        .workspace = workspace,
        .snapshot = snapshot,
        .detail_supported = true,
        .file_controls = true,
        .detail_scope = &scope,
        .detail_data = &diff_text,
        .detail_path = try identity.Path.init("staged.zig"),
    };
    const content = try std.testing.allocator.create(Content);
    defer std.testing.allocator.destroy(content);
    var tree: ui.Tree = undefined;
    content.build(.zh, &view, &tree);

    try std.testing.expectEqualStrings("变更 (2)", content.textFor("vcs.tab.changes.btn").?);
    try std.testing.expectEqualStrings("历史", content.textFor("vcs.tab.history.btn").?);
    try std.testing.expectEqualStrings("引用与信息", content.textFor("vcs.tab.refs.btn").?);
    try std.testing.expectEqualStrings("全部 (2)", content.textFor("vcs.files.scope.all").?);
    try std.testing.expectEqualStrings("已暂存 (1)", content.textFor("vcs.files.scope.staged").?);
    try std.testing.expectEqualStrings("未暂存 (1)", content.textFor("vcs.files.scope.unstaged").?);
    // Scope=.staged shows only staged.zig and highlights its selected button.
    try std.testing.expectEqualStrings("[A.] 新增: staged.zig", content.textFor("vcs.file.0").?);
    try std.testing.expect(content.textFor("vcs.file.1") == null);
    try std.testing.expectEqualStrings("已选", content.textFor(pick_actions[0]).?);
    // Unified diff lines render cleanly.
    try std.testing.expectEqualStrings("@@ -1,2 +1,2 @@", content.textFor("vcs.output.1").?);

    // Switching to History tab hides Changed Files card and focuses on history actions.
    view.workbench_tab = .history;
    content.build(.en, &view, &tree);
    try std.testing.expect(content.textFor("vcs.file.0") == null);
    try std.testing.expect(content.textFor("vcs.detail.history") != null);
    try std.testing.expect(content.textFor("vcs.detail.working-diff") == null);

    // Switching to Refs tab shows refs/workspaces actions.
    view.workbench_tab = .refs;
    content.build(.en, &view, &tree);
    try std.testing.expect(content.textFor("vcs.detail.refs") != null);
    try std.testing.expect(content.textFor("vcs.detail.workspaces") != null);
    try std.testing.expect(content.textFor("vcs.detail.history") == null);
}
