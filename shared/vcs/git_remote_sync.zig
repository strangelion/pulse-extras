//! Optional reviewed Git remote sync: Fetch, Pull (--ff-only), and Push (no --force).
//!
//! Safety boundaries:
//! - Explicit opt-in per operation via one-shot `Plan` with live revalidation.
//! - Strictly non-interactive: `GIT_TERMINAL_PROMPT=0`, `credential.helper=`,
//!   `core.askPass=`, `core.hooksPath=<scratch>/disabled-hooks`, empty global config,
//!   and `GIT_CONFIG_NOSYSTEM=1`. Never prompts for or persists credentials.
//! - Production Windows path (`observePlan`/`applyPlan`) admits ONLY `https://`
//!   remote URLs without embedded credentials (`-c protocol.allow=never -c protocol.https.allow=always`).
//! - Never uses `--force`, `--force-with-lease`, `--delete`, `--tags`, `--all`,
//!   or automatic merge/rebase on pull.

const std = @import("std");
const builtin = @import("builtin");
const process = @import("pulse_process");
const contract = @import("vcs_provider");
const approval = @import("vcs_approval");
const identity = @import("vcs_identity");
const windows = @import("vcs_windows_evidence");
const trust = @import("process_trust");
const review = @import("vcs_git_index_transaction").review;
const commit_tx = @import("vcs_git_commit_transaction");

const Sha256 = std.crypto.hash.sha2.Sha256;

pub const Object = review.Object;
pub const FileStamp = review.FileStamp;
pub const RefPath = commit_tx.RefPath;
pub const Cancellation = commit_tx.Cancellation;

pub const max_remote_name_bytes: usize = 64;
pub const max_remote_url_bytes: usize = 512;
const max_index_bytes: u32 = 8 * 1024 * 1024;

pub const Action = enum {
    fetch,
    pull_ff_only,
    push,
};

pub const TransportPolicy = enum {
    /// Production policy: strictly `https://` without embedded user/password.
    https_only,
    /// Isolated fixture policy: strictly local bare-repository fixtures in tests.
    local_fixture_only,
};

fn checkCancelled(cancel: ?Cancellation) !void {
    if (cancel) |value| {
        if (value.check(value.context) != 0) return error.Cancelled;
    }
}

pub fn validRemoteName(name: []const u8) bool {
    if (name.len == 0 or name.len > max_remote_name_bytes) return false;
    if (name[0] == '-' or name[0] == '.') return false;
    if (std.mem.indexOf(u8, name, "..") != null) return false;
    for (name) |b| {
        const ok = std.ascii.isAlphanumeric(b) or b == '_' or b == '-' or b == '.';
        if (!ok) return false;
    }
    return true;
}

pub const RemoteName = struct {
    bytes: [max_remote_name_bytes]u8 = undefined,
    len: u8 = 0,

    pub fn init(raw: []const u8) !RemoteName {
        const trimmed = std.mem.trim(u8, raw, " \t\r\n");
        if (!validRemoteName(trimmed)) return error.InvalidRemoteName;
        var out: RemoteName = .{ .len = @intCast(trimmed.len) };
        @memcpy(out.bytes[0..trimmed.len], trimmed);
        return out;
    }

    pub fn slice(self: *const RemoteName) []const u8 {
        return self.bytes[0..self.len];
    }

    pub fn eql(self: *const RemoteName, other: *const RemoteName) bool {
        return std.mem.eql(u8, self.slice(), other.slice());
    }
};

pub const RemoteUrl = struct {
    bytes: [max_remote_url_bytes]u8 = undefined,
    len: u16 = 0,

    pub fn initHttps(raw: []const u8) !RemoteUrl {
        const trimmed = std.mem.trim(u8, raw, " \t\r\n");
        if (!std.mem.startsWith(u8, trimmed, "https://") or trimmed.len <= "https://".len or trimmed.len > max_remote_url_bytes) return error.UnsupportedRemoteProtocol;
        for (trimmed) |b| {
            if (b <= 0x20 or b >= 0x7f or b == '"' or b == '\\') return error.UnsupportedRemoteProtocol;
        }
        const after_scheme = trimmed["https://".len..];
        const slash = std.mem.indexOfScalar(u8, after_scheme, '/') orelse after_scheme.len;
        const authority = after_scheme[0..slash];
        // Reject embedded credentials (user:pass@host) and empty host.
        if (authority.len == 0 or std.mem.indexOfScalar(u8, authority, '@') != null) return error.UnsupportedRemoteProtocol;
        var out: RemoteUrl = .{ .len = @intCast(trimmed.len) };
        @memcpy(out.bytes[0..trimmed.len], trimmed);
        return out;
    }

    pub fn initLocalFixture(raw: []const u8) !RemoteUrl {
        const trimmed = std.mem.trim(u8, raw, " \t\r\n");
        if (trimmed.len == 0 or trimmed.len > max_remote_url_bytes) return error.UnsupportedRemoteProtocol;
        for (trimmed) |b| {
            if (b < 0x20 or b == 0x7f) return error.UnsupportedRemoteProtocol;
        }
        var out: RemoteUrl = .{ .len = @intCast(trimmed.len) };
        @memcpy(out.bytes[0..trimmed.len], trimmed);
        return out;
    }

    pub fn slice(self: *const RemoteUrl) []const u8 {
        return self.bytes[0..self.len];
    }

    pub fn eql(self: *const RemoteUrl, other: *const RemoteUrl) bool {
        return std.mem.eql(u8, self.slice(), other.slice());
    }
};

/// Extract `[remote "<name>"]` `url = ...` from a validated local `.git/config`.
/// Requires a strict `https://` URL with no embedded credentials.
pub fn extractHttpsRemoteUrl(config_bytes: []const u8, remote_name: []const u8) !RemoteUrl {
    if (!validRemoteName(remote_name)) return error.InvalidRemoteName;
    var header_buf: [max_remote_name_bytes + 16]u8 = undefined;
    const expected_header = try std.fmt.bufPrint(&header_buf, "[remote \"{s}\"]", .{remote_name});
    var in_remote = false;
    var url_found: ?[]const u8 = null;
    var lines = std.mem.splitScalar(u8, config_bytes, '\n');
    while (lines.next()) |raw| {
        const line = std.mem.trim(u8, raw, " \t\r");
        if (line.len == 0 or line[0] == '#' or line[0] == ';') continue;
        if (line[0] == '[') {
            in_remote = std.ascii.eqlIgnoreCase(line, expected_header);
            continue;
        }
        if (!in_remote) continue;
        const eq = std.mem.indexOfScalar(u8, line, '=') orelse continue;
        const key = std.mem.trim(u8, line[0..eq], " \t");
        const val = std.mem.trim(u8, line[eq + 1 ..], " \t");
        if (std.ascii.eqlIgnoreCase(key, "url")) {
            url_found = val;
        } else if (std.ascii.eqlIgnoreCase(key, "pushurl")) {
            // Reject diverging pushurl to keep reviewed remote target unambiguous.
            return error.UnsupportedRemoteProtocol;
        }
    }
    return RemoteUrl.initHttps(url_found orelse return error.RemoteNotFound);
}

pub const Plan = struct {
    scope: Scope,
    evidence: Evidence,

    pub const Scope = struct {
        root: identity.Path,
        tool: identity.Path,
        action: Action,
        remote: RemoteName,
        generation: u64,

        pub fn eql(self: *const Scope, other: *const Scope) bool {
            return self.generation == other.generation and self.action == other.action and
                self.root.eql(other.root.slice()) and self.tool.eql(other.tool.slice()) and
                self.remote.eql(&other.remote);
        }
    };

    pub const Evidence = struct {
        tool: FileStamp,
        repository: [12]u8,
        metadata: [12]u8,
        config: FileStamp,
        branch_ref: RefPath,
        head: Object,
        head_file: FileStamp,
        reference: FileStamp,
        index: FileStamp,
        remote_url: RemoteUrl,
    };

    pub fn consume(slot: *?Plan, scope: *const Scope) !Plan {
        const plan = slot.* orelse return error.RemoteReviewMissing;
        slot.* = null;
        if (!plan.scope.eql(scope)) return error.RemoteReviewChanged;
        return plan;
    }

    pub fn revalidate(self: *const Plan, current: *const Evidence) !void {
        if (!std.meta.eql(self.evidence, current.*)) return error.RemoteReviewChanged;
    }
};

fn runGit(runner: *process.Runner, executable: []const u8, repository: []const u8, scratch: []const u8, environment: *const std.process.Environ.Map, args: []const []const u8, timeout_ns: u64, stdout_limit: usize) !process.Outcome {
    const prefix = [_][]const u8{ executable, "-C", repository, "--literal-pathspecs", "-c", "core.fsmonitor=false", "-c", "core.splitIndex=false" };
    var argv: [36][]const u8 = undefined;
    if (prefix.len + args.len > argv.len) return error.InvalidRequest;
    @memcpy(argv[0..prefix.len], &prefix);
    @memcpy(argv[prefix.len..][0..args.len], args);
    return runner.run(.{
        .argv = argv[0 .. prefix.len + args.len],
        .cwd = scratch,
        .environ_map = environment,
        .timeout_ns = timeout_ns,
        .stdout_limit = stdout_limit,
        .stderr_limit = 32 * 1024,
    });
}

fn checkNoConflicts(ls_files_z: []const u8) !void {
    var rest = ls_files_z;
    while (rest.len != 0) {
        const end = std.mem.indexOfScalar(u8, rest, 0) orelse return error.TruncatedGitIndex;
        const row = rest[0..end];
        const tab = std.mem.indexOfScalar(u8, row, '\t') orelse return error.InvalidGitIndex;
        if (tab != 49 or row[6] != ' ' or row[47] != ' ' or tab + 1 == row.len) return error.InvalidGitIndex;
        if (row[48] != '0') return error.ConflictedGitIndex;
        rest = rest[end + 1 ..];
    }
}

/// Cross-platform isolated Git remote sync execution (`fetch`, `pull --ff-only`, `push`).
pub noinline fn executeSync(
    runner: *process.Runner,
    executable: []const u8,
    repository: []const u8,
    scratch_path: []const u8,
    environment: *const std.process.Environ.Map,
    action: Action,
    remote: *const RemoteName,
    expected_remote_url: *const RemoteUrl,
    expected_head: Object,
    expected_branch_ref: *const RefPath,
    policy: TransportPolicy,
) !void {
    if (runner.policy != .approved_local or !runner.git_isolation or runner.git_index_isolation) return error.UnsupportedGitProfile;
    if (comptime builtin.os.tag == .windows) {
        if (runner.tree_policy != .windows_job) return error.UnsupportedGitProfile;
    }
    _ = try review.parseObject(&expected_head);
    if (!validRemoteName(remote.slice())) return error.InvalidRemoteName;
    if (policy == .https_only) {
        _ = try RemoteUrl.initHttps(expected_remote_url.slice());
    }

    // 1. Verify symbolic HEAD and OID match reviewed snapshot (refuse detached HEAD).
    {
        var sym = try runGit(runner, executable, repository, scratch_path, environment, &.{ "symbolic-ref", "-q", "HEAD" }, 15 * std.time.ns_per_s, 512);
        defer sym.deinit();
        if (!sym.succeeded()) return error.DetachedHead;
        if (!std.mem.eql(u8, std.mem.trimEnd(u8, sym.stdout, "\r\n"), expected_branch_ref.slice())) return error.RemoteReviewChanged;
    }
    {
        var rev = try runGit(runner, executable, repository, scratch_path, environment, &.{ "rev-parse", "--verify", "HEAD^{commit}" }, 15 * std.time.ns_per_s, 256);
        defer rev.deinit();
        if (!rev.succeeded()) return error.GitRemoteQueryFailed;
        const oid = try review.parseObject(std.mem.trimEnd(u8, rev.stdout, "\r\n"));
        if (!std.mem.eql(u8, &oid, &expected_head)) return error.RemoteReviewChanged;
    }

    // 2. Verify configured remote URL matches the reviewed URL.
    {
        var url_out = try runGit(runner, executable, repository, scratch_path, environment, &.{ "remote", "get-url", "--", remote.slice() }, 15 * std.time.ns_per_s, 1024);
        defer url_out.deinit();
        if (!url_out.succeeded()) return error.RemoteNotFound;
        const actual_url = std.mem.trimEnd(u8, url_out.stdout, "\r\n");
        if (!std.mem.eql(u8, actual_url, expected_remote_url.slice())) return error.RemoteReviewChanged;
        if (policy == .https_only) {
            _ = try RemoteUrl.initHttps(actual_url);
        }
    }

    // 3. Always refuse conflicted index; for pull_ff_only also refuse dirty tracked worktree.
    {
        var idx = try runGit(runner, executable, repository, scratch_path, environment, &.{ "ls-files", "--stage", "-z" }, 15 * std.time.ns_per_s, 4 * 1024 * 1024);
        defer idx.deinit();
        if (!idx.succeeded()) return error.GitRemoteQueryFailed;
        try checkNoConflicts(idx.stdout);
    }
    if (action == .pull_ff_only) {
        var status = try runGit(runner, executable, repository, scratch_path, environment, &.{ "status", "--porcelain=v1", "-z", "--untracked-files=no" }, 15 * std.time.ns_per_s, 64 * 1024);
        defer status.deinit();
        if (!status.succeeded()) return error.GitRemoteQueryFailed;
        if (status.stdout.len != 0) return error.DirtyWorkingTree;
    }

    var hooks_buf: [4096]u8 = undefined;
    const hooks_arg = try std.fmt.bufPrint(&hooks_buf, "core.hooksPath={s}" ++ std.fs.path.sep_str ++ "disabled-hooks", .{scratch_path});
    const proto_allow: []const u8 = switch (policy) {
        .https_only => "protocol.https.allow=always",
        .local_fixture_only => "protocol.file.allow=always",
    };

    const sync_timeout = 60 * std.time.ns_per_s;
    switch (action) {
        .fetch => {
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{
                "-c",                      hooks_arg,              "-c",           "credential.helper=", "-c",    "core.askPass=",
                "-c",                      "protocol.allow=never", "-c",           proto_allow,          "fetch", "--no-tags",
                "--no-recurse-submodules", "--",                   remote.slice(),
            }, sync_timeout, 64 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitRemoteSyncFailed;
        },
        .pull_ff_only => {
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{
                "-c",          hooks_arg,              "-c", "credential.helper=", "-c",                             "core.askPass=",
                "-c",          "protocol.allow=never", "-c", proto_allow,          "pull",                           "--ff-only",
                "--no-rebase", "--no-tags",            "--", remote.slice(),       expected_branch_ref.branchName(),
            }, sync_timeout, 64 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitRemoteSyncFailed;
        },
        .push => {
            var refspec_buf: [commit_tx.max_ref_bytes * 2 + 2]u8 = undefined;
            const refspec = try std.fmt.bufPrint(&refspec_buf, "{s}:{s}", .{ expected_branch_ref.slice(), expected_branch_ref.slice() });
            // Strictly non-force single-branch push.
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{
                "-c", hooks_arg,              "-c",    "credential.helper=", "-c",   "core.askPass=",
                "-c", "protocol.allow=never", "-c",    proto_allow,          "push", "--no-verify",
                "--", remote.slice(),         refspec,
            }, sync_timeout, 64 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitRemoteSyncFailed;
        },
    }
}

fn fileIdentity(observed: windows.FileIdentity) [12]u8 {
    var bytes: [12]u8 = undefined;
    std.mem.writeInt(u32, bytes[0..4], observed.volume, .little);
    std.mem.writeInt(u64, bytes[4..12], observed.index, .little);
    return bytes;
}

fn stamp(observed: windows.ContentStamp) FileStamp {
    return .{ .identity = fileIdentity(observed.identity), .contents = observed.digest };
}

fn joined(base: []const u8, relative: []const u8) !identity.Path {
    var buffer: [identity.max_path_bytes]u8 = undefined;
    const path = try std.fmt.bufPrint(&buffer, "{s}\\{s}", .{ base, relative });
    for (buffer[base.len..path.len]) |*byte| {
        if (byte.* == '/') byte.* = '\\';
    }
    return identity.Path.init(path);
}

fn readStamped(path: []const u8, buffer: []u8) !struct { text: []const u8, file: FileStamp } {
    const file = stamp(try windows.observeFileContents(path, @intCast(buffer.len)));
    const text = try windows.readPreviewFile(path, buffer);
    var digest: [32]u8 = undefined;
    Sha256.hash(text, &digest, .{});
    if (!std.mem.eql(u8, &file.contents, &digest)) return error.RemoteReviewChanged;
    return .{ .text = text, .file = file };
}

/// Capture Windows remote sync review without running Git or contacting the network.
pub noinline fn observePlan(io: std.Io, scope: *const Plan.Scope) !Plan {
    if (comptime builtin.os.tag != .windows) return error.UnsupportedGitProfile;
    const root = scope.root.slice();
    const tool = scope.tool.slice();
    if (!approval.strictPath(root) or !approval.strictPath(tool) or !std.ascii.eqlIgnoreCase(std.fs.path.basename(tool), "git.exe")) return error.InvalidGitPath;
    if (!validRemoteName(scope.remote.slice())) return error.InvalidRemoteName;
    const git = try joined(root, ".git");
    const repository_identity = fileIdentity(try windows.observeIdentity(root, true));
    const git_identity = fileIdentity(try windows.observeIdentity(git.slice(), true));
    for ([_][]const u8{ ".jj", ".svn", ".hg", ".gitmodules", ".gitattributes" }) |leaf| {
        const path = try joined(root, leaf);
        try windows.requireAbsent(path.slice());
    }
    for ([_][]const u8{ "commondir", "config.worktree", "worktrees", "modules", "shallow", "MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "REBASE_HEAD", "rebase-merge", "rebase-apply", "info/attributes", "info/sparse-checkout", "objects/info/alternates", "objects/info/http-alternates", "refs/replace" }) |leaf| {
        const path = try joined(git.slice(), leaf);
        try windows.requireAbsent(path.slice());
    }
    const config_path = try joined(git.slice(), "config");
    var config_buffer: [4096]u8 = undefined;
    const config = try readStamped(config_path.slice(), &config_buffer);
    try windows.validateIndexConfig(config.text);
    const remote_url = try extractHttpsRemoteUrl(config.text, scope.remote.slice());

    const head_path = try joined(git.slice(), "HEAD");
    var head_buffer: [256]u8 = undefined;
    const stored = try readStamped(head_path.slice(), &head_buffer);
    const pointer = std.mem.trimEnd(u8, stored.text, "\r\n");
    if (!std.mem.startsWith(u8, pointer, "ref: ")) return error.DetachedHead;
    const branch_ref = try RefPath.init(pointer["ref: ".len..]);
    const branch_path = try joined(git.slice(), branch_ref.slice());
    var reference_buffer: [64]u8 = undefined;
    const ref_result = try readStamped(branch_path.slice(), &reference_buffer);
    const head_oid = try review.parseObject(std.mem.trimEnd(u8, ref_result.text, "\r\n"));

    const index_path = try joined(git.slice(), "index");
    const index = stamp(try windows.observeFileContents(index_path.slice(), max_index_bytes));

    const executable_identity = fileIdentity(try windows.observeSessionToolIdentity(tool));
    const executable = try std.Io.Dir.openFileAbsolute(io, tool, .{ .follow_symlinks = false });
    defer executable.close(io);
    const tool_digest = try trust.digestFile(io, executable);
    if (!std.mem.eql(u8, &executable_identity, &fileIdentity(try windows.observeSessionToolIdentity(tool)))) return error.RemoteReviewChanged;

    return .{
        .scope = scope.*,
        .evidence = .{
            .tool = .{ .identity = executable_identity, .contents = tool_digest },
            .repository = repository_identity,
            .metadata = git_identity,
            .config = config.file,
            .branch_ref = branch_ref,
            .head = head_oid,
            .head_file = stored.file,
            .reference = ref_result.file,
            .index = index,
            .remote_url = remote_url,
        },
    };
}

const SyncBuffers = struct {
    config: [trust.max_git_config_path_bytes]u8 = undefined,
    system: [identity.max_path_bytes]u8 = undefined,
};

const Scratch = struct {
    name: [46]u8,
    path: identity.Path,
    dir: std.Io.Dir,

    fn create(io: std.Io, metadata: std.Io.Dir, git: []const u8) !Scratch {
        var nonce: [16]u8 = undefined;
        try io.randomSecure(&nonce);
        const name: [46]u8 = ("pulse-sync-op-" ++ std.fmt.bytesToHex(nonce, .lower)).*;
        const path = try joined(git, &name);
        try metadata.createDir(io, &name, .default_dir);
        errdefer metadata.deleteDir(io, &name) catch {};
        _ = try windows.observeIdentity(path.slice(), true);
        const dir = try metadata.openDir(io, &name, .{ .follow_symlinks = false });
        return .{ .name = name, .path = path, .dir = dir };
    }

    fn cleanup(self: Scratch, io: std.Io, metadata: std.Io.Dir) !void {
        var failed = false;
        self.dir.deleteFile(io, process.git_global_config_name) catch |err| switch (err) {
            error.FileNotFound => {},
            else => failed = true,
        };
        self.dir.close(io);
        metadata.deleteDir(io, &self.name) catch {
            failed = true;
        };
        if (failed) return error.RemoteSyncCleanupFailed;
    }
};

pub noinline fn applyPlan(allocator: std.mem.Allocator, io: std.Io, plan: *const Plan, cancel: ?Cancellation) !void {
    try checkCancelled(cancel);
    const current = try observePlan(io, &plan.scope);
    try plan.revalidate(&current.evidence);
    const git_path = try joined(plan.scope.root.slice(), ".git");
    const metadata = try std.Io.Dir.openDirAbsolute(io, git_path.slice(), .{ .follow_symlinks = false });
    defer metadata.close(io);
    const scratch = try Scratch.create(io, metadata, git_path.slice());
    const result = runPlanInScratch(allocator, io, plan, &scratch, cancel);
    scratch.cleanup(io, metadata) catch {
        return if (result) |_| error.RemoteSyncAppliedCleanupFailed else |_| error.RemoteSyncCleanupFailed;
    };
    try result;
}

noinline fn runPlanInScratch(allocator: std.mem.Allocator, io: std.Io, plan: *const Plan, scratch: *const Scratch, cancel: ?Cancellation) !void {
    try scratch.dir.writeFile(io, .{ .sub_path = process.git_global_config_name, .data = "", .flags = .{ .exclusive = true } });
    const cwd = scratch.path.slice();
    const bufs = try allocator.create(SyncBuffers);
    defer allocator.destroy(bufs);
    const config = try process.gitGlobalConfigPath(cwd, &bufs.config);
    const system = try windows.systemDirectory(&bufs.system);
    var env = std.process.Environ.Map.init(allocator);
    defer env.deinit();
    const names = [_][]const u8{ "SystemRoot", "WINDIR", "HOME", "XDG_CONFIG_HOME", "TEMP", "TMP", "GIT_CONFIG_NOSYSTEM", "GIT_TERMINAL_PROMPT", "GIT_OPTIONAL_LOCKS", "GIT_CONFIG_GLOBAL", "GIT_ATTR_NOSYSTEM", "GIT_NO_LAZY_FETCH" };
    const values = [_][]const u8{ system, system, cwd, cwd, cwd, cwd, "1", "0", "0", config, "1", "1" };
    for (names, values) |key, value| try env.put(key, value);

    var runner = process.Runner.init(allocator, io);
    try runner.configureApproved(.{ .path = plan.scope.tool.slice(), .digest = plan.evidence.tool.contents }, 60 * std.time.ns_per_s);
    try runner.configureTree(.windows_job);
    try runner.configureGitIsolation();

    try checkCancelled(cancel);
    try executeSync(
        &runner,
        plan.scope.tool.slice(),
        plan.scope.root.slice(),
        cwd,
        &env,
        plan.scope.action,
        &plan.scope.remote,
        &plan.evidence.remote_url,
        plan.evidence.head,
        &plan.evidence.branch_ref,
        .https_only,
    );
    try runner.checkDrained();
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

test "remote name and HTTPS URL validation reject credentials, non-HTTPS protocols, and pushurl overrides" {
    _ = try RemoteName.init("origin");
    _ = try RemoteName.init("upstream-1.0");
    try std.testing.expectError(error.InvalidRemoteName, RemoteName.init("-bad"));
    try std.testing.expectError(error.InvalidRemoteName, RemoteName.init("a/b"));

    const ok_url = try RemoteUrl.initHttps("https://github.com/strangelion/pulse-extras.git");
    try std.testing.expectEqualStrings("https://github.com/strangelion/pulse-extras.git", ok_url.slice());
    try std.testing.expectError(error.UnsupportedRemoteProtocol, RemoteUrl.initHttps("http://github.com/a/b.git"));
    try std.testing.expectError(error.UnsupportedRemoteProtocol, RemoteUrl.initHttps("ssh://git@github.com/a/b.git"));
    try std.testing.expectError(error.UnsupportedRemoteProtocol, RemoteUrl.initHttps("file:///tmp/bare.git"));
    try std.testing.expectError(error.UnsupportedRemoteProtocol, RemoteUrl.initHttps("ext::sh -c bad"));
    try std.testing.expectError(error.UnsupportedRemoteProtocol, RemoteUrl.initHttps("https://user:secret@github.com/a/b.git"));

    const cfg_ok = "[core]\n\trepositoryformatversion = 0\n\tbare = false\n[remote \"origin\"]\n\turl = https://github.com/strangelion/pulse-extras.git\n";
    const parsed = try extractHttpsRemoteUrl(cfg_ok, "origin");
    try std.testing.expectEqualStrings("https://github.com/strangelion/pulse-extras.git", parsed.slice());

    const cfg_pushurl = "[remote \"origin\"]\n\turl = https://github.com/a/b.git\n\tpushurl = https://evil.example/b.git\n";
    try std.testing.expectError(error.UnsupportedRemoteProtocol, extractHttpsRemoteUrl(cfg_pushurl, "origin"));
}

fn fixtureGit(env: *const std.process.Environ.Map, cwd: []const u8, args: []const []const u8, expected: bool) ![]u8 {
    const allocator = std.testing.allocator;
    var argv: [16][]const u8 = undefined;
    argv[0..4].* = .{ "git", "-C", cwd, "--literal-pathspecs" };
    @memcpy(argv[4..][0..args.len], args);
    const result = std.process.run(allocator, std.testing.io, .{
        .argv = argv[0 .. 4 + args.len],
        .environ_map = env,
        .stdout_limit = .limited(16 * 1024),
        .stderr_limit = .limited(16 * 1024),
        .timeout = .{ .duration = .{ .raw = .fromSeconds(15), .clock = .awake } },
    }) catch |err| switch (err) {
        error.FileNotFound => return error.SkipZigTest,
        else => return err,
    };
    defer allocator.free(result.stderr);
    errdefer allocator.free(result.stdout);
    if ((result.term == .exited and result.term.exited == 0) != expected) {
        std.debug.print("Git remote fixture command {s}: {s}\n", .{ args[0], result.stderr });
        return error.UnexpectedFixtureResult;
    }
    return result.stdout;
}

test "real Git fetch, pull --ff-only, and non-force push against an isolated local bare remote" {
    const cli = @import("vcs_cli");
    const allocator = std.testing.allocator;
    const io = std.testing.io;
    var bare = std.testing.tmpDir(.{});
    defer bare.cleanup();
    var work1 = std.testing.tmpDir(.{});
    defer work1.cleanup();
    var work2 = std.testing.tmpDir(.{});
    defer work2.cleanup();
    var scratch = std.testing.tmpDir(.{});
    defer scratch.cleanup();

    const bare_path = try bare.dir.realPathFileAlloc(io, ".", allocator);
    defer allocator.free(bare_path);
    const work1_path = try work1.dir.realPathFileAlloc(io, ".", allocator);
    defer allocator.free(work1_path);
    const work2_path = try work2.dir.realPathFileAlloc(io, ".", allocator);
    defer allocator.free(work2_path);
    const scratch_path = try scratch.dir.realPathFileAlloc(io, ".", allocator);
    defer allocator.free(scratch_path);

    var config_buffer: [trust.max_git_config_path_bytes]u8 = undefined;
    const config_path = try process.gitGlobalConfigPath(scratch_path, &config_buffer);
    try scratch.dir.writeFile(io, .{ .sub_path = process.git_global_config_name, .data = "" });

    var inherited = try std.testing.environ.createMap(allocator);
    defer inherited.deinit();
    var tool_path: [4096]u8 = undefined;
    const search_path = inherited.get("PATH") orelse inherited.get("Path") orelse "";
    const executable = cli.locateCandidate(io, .git, search_path, &tool_path) orelse return cli.integrationUnavailable(.git);
    const binary = try std.Io.Dir.openFileAbsolute(io, executable.slice(), .{ .follow_symlinks = false });
    defer binary.close(io);
    const digest = try trust.digestFile(io, binary);

    var runner = process.Runner.init(allocator, io);
    try runner.configureApproved(.{ .path = executable.slice(), .digest = digest }, 60 * std.time.ns_per_s);
    try runner.configureGitIsolation();
    if (comptime builtin.os.tag == .windows) try runner.configureTree(.windows_job);

    var env = std.process.Environ.Map.init(allocator);
    defer env.deinit();
    if (comptime builtin.os.tag == .windows) {
        const system = inherited.get("SystemRoot") orelse return error.MissingSystemRoot;
        try env.put("SystemRoot", system);
    }
    try env.put("GIT_CONFIG_NOSYSTEM", "1");
    try env.put("GIT_CONFIG_GLOBAL", config_path);
    try env.put("GIT_ATTR_NOSYSTEM", "1");
    try env.put("GIT_TERMINAL_PROMPT", "0");
    try env.put("GIT_OPTIONAL_LOCKS", "0");
    try env.put("GIT_NO_LAZY_FETCH", "1");
    try env.put("HOME", scratch_path);
    try env.put("XDG_CONFIG_HOME", scratch_path);

    // Initialize bare remote + two checkouts sharing base commit c0.
    allocator.free(try fixtureGit(&env, bare_path, &.{ "init", "--bare", "-q", "-b", "main" }, true));
    allocator.free(try fixtureGit(&env, work1_path, &.{ "init", "-q", "-b", "main" }, true));
    try work1.dir.writeFile(io, .{ .sub_path = "readme.txt", .data = "v0\n" });
    allocator.free(try fixtureGit(&env, work1_path, &.{ "add", "--", "readme.txt" }, true));
    allocator.free(try fixtureGit(&env, work1_path, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "c0" }, true));
    allocator.free(try fixtureGit(&env, work1_path, &.{ "remote", "add", "origin", bare_path }, true));
    allocator.free(try fixtureGit(&env, work1_path, &.{ "push", "-q", "-u", "origin", "main" }, true));

    allocator.free(try fixtureGit(&env, work2_path, &.{ "clone", "-q", bare_path, "." }, true));
    const origin = try RemoteName.init("origin");
    const bare_url = try RemoteUrl.initLocalFixture(bare_path);
    const main_ref = try RefPath.init("refs/heads/main");

    // 1. work1 creates c1 and pushes via executeSync(.push).
    try work1.dir.writeFile(io, .{ .sub_path = "readme.txt", .data = "v1\n" });
    allocator.free(try fixtureGit(&env, work1_path, &.{ "add", "--", "readme.txt" }, true));
    allocator.free(try fixtureGit(&env, work1_path, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "c1" }, true));
    const c1_raw = try fixtureGit(&env, work1_path, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(c1_raw);
    const c1 = try review.parseObject(std.mem.trimEnd(u8, c1_raw, "\r\n"));

    // Production https_only policy refuses local bare path!
    try std.testing.expectError(
        error.UnsupportedRemoteProtocol,
        executeSync(&runner, executable.slice(), work1_path, scratch_path, &env, .push, &origin, &bare_url, c1, &main_ref, .https_only),
    );

    try executeSync(&runner, executable.slice(), work1_path, scratch_path, &env, .push, &origin, &bare_url, c1, &main_ref, .local_fixture_only);
    const bare_head = try fixtureGit(&env, bare_path, &.{ "rev-parse", "refs/heads/main" }, true);
    defer allocator.free(bare_head);
    try std.testing.expectEqualStrings(&c1, std.mem.trimEnd(u8, bare_head, "\r\n"));

    // 2. work2 fetches (remote tracking ref updates, HEAD stays c0).
    const c0_raw = try fixtureGit(&env, work2_path, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(c0_raw);
    const c0 = try review.parseObject(std.mem.trimEnd(u8, c0_raw, "\r\n"));
    try executeSync(&runner, executable.slice(), work2_path, scratch_path, &env, .fetch, &origin, &bare_url, c0, &main_ref, .local_fixture_only);
    const w2_remote = try fixtureGit(&env, work2_path, &.{ "rev-parse", "refs/remotes/origin/main" }, true);
    defer allocator.free(w2_remote);
    try std.testing.expectEqualStrings(&c1, std.mem.trimEnd(u8, w2_remote, "\r\n"));

    // 3. work2 dirty tracked worktree refuses pull --ff-only; clean worktree fast-forwards to c1.
    try work2.dir.writeFile(io, .{ .sub_path = "readme.txt", .data = "dirty\n" });
    try std.testing.expectError(
        error.DirtyWorkingTree,
        executeSync(&runner, executable.slice(), work2_path, scratch_path, &env, .pull_ff_only, &origin, &bare_url, c0, &main_ref, .local_fixture_only),
    );
    try work2.dir.writeFile(io, .{ .sub_path = "readme.txt", .data = "v0\n" });
    try executeSync(&runner, executable.slice(), work2_path, scratch_path, &env, .pull_ff_only, &origin, &bare_url, c0, &main_ref, .local_fixture_only);
    const w2_after_pull = try fixtureGit(&env, work2_path, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(w2_after_pull);
    try std.testing.expectEqualStrings(&c1, std.mem.trimEnd(u8, w2_after_pull, "\r\n"));

    // 4. Diverged branches: pull --ff-only refuses merge, push refuses non-fast-forward (no --force).
    try work1.dir.writeFile(io, .{ .sub_path = "a.txt", .data = "from work1\n" });
    allocator.free(try fixtureGit(&env, work1_path, &.{ "add", "--", "a.txt" }, true));
    allocator.free(try fixtureGit(&env, work1_path, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "c2" }, true));
    const c2_raw = try fixtureGit(&env, work1_path, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(c2_raw);
    const c2 = try review.parseObject(std.mem.trimEnd(u8, c2_raw, "\r\n"));
    try executeSync(&runner, executable.slice(), work1_path, scratch_path, &env, .push, &origin, &bare_url, c2, &main_ref, .local_fixture_only);

    try work2.dir.writeFile(io, .{ .sub_path = "b.txt", .data = "from work2\n" });
    allocator.free(try fixtureGit(&env, work2_path, &.{ "add", "--", "b.txt" }, true));
    allocator.free(try fixtureGit(&env, work2_path, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "c3" }, true));
    const c3_raw = try fixtureGit(&env, work2_path, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(c3_raw);
    const c3 = try review.parseObject(std.mem.trimEnd(u8, c3_raw, "\r\n"));

    try std.testing.expectError(
        error.GitRemoteSyncFailed,
        executeSync(&runner, executable.slice(), work2_path, scratch_path, &env, .pull_ff_only, &origin, &bare_url, c3, &main_ref, .local_fixture_only),
    );
    try std.testing.expectError(
        error.GitRemoteSyncFailed,
        executeSync(&runner, executable.slice(), work2_path, scratch_path, &env, .push, &origin, &bare_url, c3, &main_ref, .local_fixture_only),
    );

    try runner.checkDrained();
}
