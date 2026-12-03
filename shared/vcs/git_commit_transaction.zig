//! Reviewed local Git commit and amend transaction.
//!
//! Safety boundaries:
//! - Explicit one-shot `Plan` with live filesystem & HEAD/index revalidation.
//! - Runs only an approved local Git binary under isolated environment
//!   (`GIT_CONFIG_NOSYSTEM=1`, empty `GIT_CONFIG_GLOBAL`, `GIT_TERMINAL_PROMPT=0`,
//!   `GIT_NO_LAZY_FETCH=1`, `core.hooksPath=<scratch>/disabled-hooks`,
//!   `commit.gpgsign=false`, `--no-verify`).
//! - Refuses detached HEAD, conflicted index entries, empty commits on `.create`,
//!   amending merge commits, worktrees, submodules, and active merge/rebase states.
//! - Verifies the new HEAD commit OID, parent lineage, and symbolic branch ref
//!   after commit completion.

const std = @import("std");
const builtin = @import("builtin");
const process = @import("pulse_process");
const contract = @import("vcs_provider");
const approval = @import("vcs_approval");
const identity = @import("vcs_identity");
const windows = @import("vcs_windows_evidence");
const trust = @import("process_trust");
const review = @import("vcs_git_index_transaction").review;

const Sha256 = std.crypto.hash.sha2.Sha256;

pub const Object = review.Object;
pub const FileStamp = review.FileStamp;
pub const max_message_bytes: usize = 4096;
pub const max_author_bytes: usize = 128;
pub const max_ref_bytes: usize = 256;
const max_index_bytes: u32 = 8 * 1024 * 1024;
const commit_msg_name = "pulse-commit-msg.txt";

pub const Mode = enum {
    create,
    amend,
};

pub const Cancellation = struct {
    check: *const fn (?*anyopaque) callconv(.c) u32,
    context: ?*anyopaque,
};

fn checkCancelled(cancel: ?Cancellation) !void {
    if (cancel) |value| {
        if (value.check(value.context) != 0) return error.Cancelled;
    }
}

pub const Message = struct {
    bytes: [max_message_bytes]u8 = undefined,
    len: u16 = 0,

    pub fn init(raw: []const u8) !Message {
        if (raw.len == 0 or !std.unicode.utf8ValidateSlice(raw)) return error.InvalidCommitMessage;
        var out: Message = .{};
        var idx: usize = 0;
        var has_visible = false;
        var i: usize = 0;
        while (i < raw.len) : (i += 1) {
            const b = raw[i];
            if (b == '\r') {
                if (i + 1 >= raw.len or raw[i + 1] != '\n') return error.InvalidCommitMessage;
                continue;
            }
            if (b == 0 or b == 0x7f or (b < 0x20 and b != '\n' and b != '\t')) return error.InvalidCommitMessage;
            if (idx >= max_message_bytes) return error.InvalidCommitMessage;
            if (b != ' ' and b != '\t' and b != '\n') has_visible = true;
            out.bytes[idx] = b;
            idx += 1;
        }
        if (!has_visible or idx == 0) return error.InvalidCommitMessage;
        out.len = @intCast(idx);
        return out;
    }

    pub fn slice(self: *const Message) []const u8 {
        return self.bytes[0..self.len];
    }

    pub fn eql(self: *const Message, other: *const Message) bool {
        return std.mem.eql(u8, self.slice(), other.slice());
    }

    pub fn firstLine(self: *const Message) []const u8 {
        const text = self.slice();
        const trimmed = std.mem.trimStart(u8, text, " \t\n");
        const nl = std.mem.indexOfScalar(u8, trimmed, '\n') orelse trimmed.len;
        return std.mem.trimEnd(u8, trimmed[0..nl], " \t");
    }
};

pub const AuthorField = struct {
    bytes: [max_author_bytes]u8 = undefined,
    len: u8 = 0,

    pub fn init(raw: []const u8) !AuthorField {
        const trimmed = std.mem.trim(u8, raw, " \t");
        if (trimmed.len == 0 or trimmed.len > max_author_bytes or !std.unicode.utf8ValidateSlice(trimmed)) return error.InvalidGitAuthor;
        for (trimmed) |b| {
            if (b < 0x20 or b == 0x7f or b == '<' or b == '>' or b == '"' or b == '\\') return error.InvalidGitAuthor;
        }
        var out: AuthorField = .{ .len = @intCast(trimmed.len) };
        @memcpy(out.bytes[0..trimmed.len], trimmed);
        return out;
    }

    pub fn slice(self: *const AuthorField) []const u8 {
        return self.bytes[0..self.len];
    }

    pub fn eql(self: *const AuthorField, other: *const AuthorField) bool {
        return std.mem.eql(u8, self.slice(), other.slice());
    }
};

pub const Author = struct {
    name: AuthorField = .{},
    email: AuthorField = .{},

    pub fn init(name_raw: []const u8, email_raw: []const u8) !Author {
        const name = try AuthorField.init(name_raw);
        const email = try AuthorField.init(email_raw);
        const es = email.slice();
        const at = std.mem.indexOfScalar(u8, es, '@') orelse return error.InvalidGitAuthor;
        if (at == 0 or at + 1 >= es.len or std.mem.indexOfAny(u8, es, " \t") != null) return error.InvalidGitAuthor;
        return .{ .name = name, .email = email };
    }

    pub fn eql(self: *const Author, other: *const Author) bool {
        return self.name.eql(&other.name) and self.email.eql(&other.email);
    }
};

pub const RefPath = struct {
    bytes: [max_ref_bytes]u8 = undefined,
    len: u16 = 0,

    pub fn init(raw: []const u8) !RefPath {
        if (!std.mem.startsWith(u8, raw, "refs/heads/") or raw.len <= "refs/heads/".len or raw.len > max_ref_bytes) return error.UnsupportedGitProfile;
        if (!contract.safeRelativePath(raw)) return error.UnsupportedGitProfile;
        var out: RefPath = .{ .len = @intCast(raw.len) };
        @memcpy(out.bytes[0..raw.len], raw);
        return out;
    }

    pub fn slice(self: *const RefPath) []const u8 {
        return self.bytes[0..self.len];
    }

    pub fn branchName(self: *const RefPath) []const u8 {
        return self.slice()["refs/heads/".len..];
    }

    pub fn eql(self: *const RefPath, other: *const RefPath) bool {
        return std.mem.eql(u8, self.slice(), other.slice());
    }
};

/// Parse `[user]` name & email from a validated local `.git/config`.
pub fn extractLocalAuthor(config_bytes: []const u8) !Author {
    var in_user = false;
    var name: ?[]const u8 = null;
    var email: ?[]const u8 = null;
    var lines = std.mem.splitScalar(u8, config_bytes, '\n');
    while (lines.next()) |raw| {
        const line = std.mem.trim(u8, raw, " \t\r");
        if (line.len == 0 or line[0] == '#' or line[0] == ';') continue;
        if (line[0] == '[') {
            in_user = std.ascii.eqlIgnoreCase(line, "[user]");
            continue;
        }
        if (!in_user) continue;
        const eq = std.mem.indexOfScalar(u8, line, '=') orelse continue;
        const key = std.mem.trim(u8, line[0..eq], " \t");
        const val = std.mem.trim(u8, line[eq + 1 ..], " \t");
        if (std.ascii.eqlIgnoreCase(key, "name")) name = val else if (std.ascii.eqlIgnoreCase(key, "email")) email = val;
    }
    return Author.init(name orelse return error.MissingGitAuthor, email orelse return error.MissingGitAuthor);
}

pub const Plan = struct {
    scope: Scope,
    evidence: Evidence,

    pub const Scope = struct {
        root: identity.Path,
        tool: identity.Path,
        mode: Mode,
        message: Message,
        generation: u64,

        pub fn eql(self: *const Scope, other: *const Scope) bool {
            return self.generation == other.generation and self.mode == other.mode and
                self.root.eql(other.root.slice()) and self.tool.eql(other.tool.slice()) and
                self.message.eql(&other.message);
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
        author: Author,
    };

    /// One-shot consumption on every confirmation attempt.
    pub fn consume(slot: *?Plan, scope: *const Scope) !Plan {
        const plan = slot.* orelse return error.CommitReviewMissing;
        slot.* = null;
        if (!plan.scope.eql(scope)) return error.CommitReviewChanged;
        return plan;
    }

    pub fn revalidate(self: *const Plan, current: *const Evidence) !void {
        if (!std.meta.eql(self.evidence, current.*)) return error.CommitReviewChanged;
    }
};

pub const Receipt = struct {
    commit: Object,
    parent: ?Object,
    branch_ref: RefPath,
    mode: Mode,
};

fn runGitQuery(runner: *process.Runner, executable: []const u8, repository: []const u8, scratch: []const u8, environment: *const std.process.Environ.Map, args: []const []const u8, stdout_limit: usize) !process.Outcome {
    const prefix = [_][]const u8{ executable, "-C", repository, "--literal-pathspecs", "-c", "core.fsmonitor=false", "-c", "core.splitIndex=false" };
    var argv: [24][]const u8 = undefined;
    if (prefix.len + args.len > argv.len) return error.InvalidRequest;
    @memcpy(argv[0..prefix.len], &prefix);
    @memcpy(argv[prefix.len..][0..args.len], args);
    return runner.run(.{
        .argv = argv[0 .. prefix.len + args.len],
        .cwd = scratch,
        .environ_map = environment,
        .timeout_ns = 15 * std.time.ns_per_s,
        .stdout_limit = stdout_limit,
        .stderr_limit = 8192,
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

fn parseParentsLine(line: []const u8) !struct { head: Object, first_parent: ?Object, parent_count: usize } {
    const trimmed = std.mem.trim(u8, line, " \t\r\n");
    var it = std.mem.tokenizeScalar(u8, trimmed, ' ');
    const head = try review.parseObject(it.next() orelse return error.InvalidGitObject);
    var first_parent: ?Object = null;
    var count: usize = 0;
    while (it.next()) |tok| {
        const oid = try review.parseObject(tok);
        if (count == 0) first_parent = oid;
        count += 1;
    }
    return .{ .head = head, .first_parent = first_parent, .parent_count = count };
}

/// Cross-platform isolated Git commit / amend execution.
/// Caller must have configured `runner` with `approved_local` + `git_isolation`
/// (and `windows_job` on Windows) and created an empty global config inside `scratch_path`.
pub noinline fn executeCommit(
    runner: *process.Runner,
    io: std.Io,
    executable: []const u8,
    repository: []const u8,
    scratch_dir: std.Io.Dir,
    scratch_path: []const u8,
    environment: *const std.process.Environ.Map,
    mode: Mode,
    message: *const Message,
    author: *const Author,
    expected_head: Object,
    expected_branch_ref: *const RefPath,
) !Receipt {
    if (runner.policy != .approved_local or !runner.git_isolation or runner.git_index_isolation) return error.UnsupportedGitProfile;
    if (comptime builtin.os.tag == .windows) {
        if (runner.tree_policy != .windows_job) return error.UnsupportedGitProfile;
    }
    _ = try review.parseObject(&expected_head);
    _ = try Author.init(author.name.slice(), author.email.slice());

    // 1. Refuse detached HEAD and verify expected branch ref.
    {
        var sym = try runGitQuery(runner, executable, repository, scratch_path, environment, &.{ "symbolic-ref", "-q", "HEAD" }, 512);
        defer sym.deinit();
        if (!sym.succeeded()) return error.DetachedHead;
        const actual_ref = std.mem.trimEnd(u8, sym.stdout, "\r\n");
        if (!std.mem.eql(u8, actual_ref, expected_branch_ref.slice())) return error.CommitReviewChanged;
    }

    // 2. Verify HEAD OID & parent count (refuse amending merge commits).
    const before_lineage = blk: {
        var rev = try runGitQuery(runner, executable, repository, scratch_path, environment, &.{ "rev-list", "--parents", "-n", "1", "HEAD" }, 1024);
        defer rev.deinit();
        if (!rev.succeeded()) return error.GitCommitQueryFailed;
        const parsed = try parseParentsLine(rev.stdout);
        if (!std.mem.eql(u8, &parsed.head, &expected_head)) return error.CommitReviewChanged;
        if (mode == .amend and parsed.parent_count > 1) return error.MergeCommitAmendUnsupported;
        break :blk parsed;
    };

    // 3. Refuse any conflicted index entry.
    {
        var idx = try runGitQuery(runner, executable, repository, scratch_path, environment, &.{ "ls-files", "--stage", "-z" }, 4 * 1024 * 1024);
        defer idx.deinit();
        if (!idx.succeeded()) return error.GitCommitQueryFailed;
        try checkNoConflicts(idx.stdout);
    }

    // 4. For `.create`, require staged changes (refuse empty commit).
    if (mode == .create) {
        var diff = try runGitQuery(runner, executable, repository, scratch_path, environment, &.{ "diff", "--cached", "--quiet" }, 4096);
        defer diff.deinit();
        if (diff.status != .exited) return error.GitCommitQueryFailed;
        if (diff.exit_code == 0) return error.NothingStaged;
        if (diff.exit_code != 1) return error.GitCommitQueryFailed;
    }

    // 5. Write commit message file exclusively into scratch dir.
    try scratch_dir.writeFile(io, .{ .sub_path = commit_msg_name, .data = message.slice(), .flags = .{ .exclusive = true } });
    defer scratch_dir.deleteFile(io, commit_msg_name) catch {};

    var hooks_buf: [4096]u8 = undefined;
    const hooks_arg = try std.fmt.bufPrint(&hooks_buf, "core.hooksPath={s}" ++ std.fs.path.sep_str ++ "disabled-hooks", .{scratch_path});
    var msg_path_buf: [4096]u8 = undefined;
    const msg_file_arg = try std.fmt.bufPrint(&msg_path_buf, "--file={s}" ++ std.fs.path.sep_str ++ commit_msg_name, .{scratch_path});
    var name_buf: [max_author_bytes + 16]u8 = undefined;
    const name_arg = try std.fmt.bufPrint(&name_buf, "user.name={s}", .{author.name.slice()});
    var email_buf: [max_author_bytes + 16]u8 = undefined;
    const email_arg = try std.fmt.bufPrint(&email_buf, "user.email={s}", .{author.email.slice()});

    var argv_buf: [28][]const u8 = undefined;
    const base_args = [_][]const u8{
        executable,
        "-C",
        repository,
        "--literal-pathspecs",
        "-c",
        hooks_arg,
        "-c",
        "core.fsmonitor=false",
        "-c",
        "core.splitIndex=false",
        "-c",
        "commit.gpgsign=false",
        "-c",
        "tag.gpgsign=false",
        "-c",
        name_arg,
        "-c",
        email_arg,
        "commit",
        "--no-verify",
        msg_file_arg,
    };
    var argc: usize = base_args.len;
    @memcpy(argv_buf[0..argc], &base_args);
    if (mode == .amend) {
        argv_buf[argc] = "--amend";
        argc += 1;
    }

    {
        var commit_out = try runner.run(.{
            .argv = argv_buf[0..argc],
            .cwd = scratch_path,
            .environ_map = environment,
            .timeout_ns = 30 * std.time.ns_per_s,
            .stdout_limit = 16 * 1024,
            .stderr_limit = 16 * 1024,
        });
        defer commit_out.deinit();
        if (!commit_out.succeeded()) return error.GitCommitCommandFailed;
    }

    // 6. Post-commit verification: branch ref still matches & lineage is exact.
    {
        var sym = try runGitQuery(runner, executable, repository, scratch_path, environment, &.{ "symbolic-ref", "-q", "HEAD" }, 512);
        defer sym.deinit();
        if (!sym.succeeded()) return error.GitCommitVerificationFailed;
        const actual_ref = std.mem.trimEnd(u8, sym.stdout, "\r\n");
        if (!std.mem.eql(u8, actual_ref, expected_branch_ref.slice())) return error.GitCommitVerificationFailed;
    }
    const after_lineage = blk: {
        var rev = try runGitQuery(runner, executable, repository, scratch_path, environment, &.{ "rev-list", "--parents", "-n", "1", "HEAD" }, 1024);
        defer rev.deinit();
        if (!rev.succeeded()) return error.GitCommitVerificationFailed;
        break :blk try parseParentsLine(rev.stdout);
    };
    switch (mode) {
        .create => {
            if (std.mem.eql(u8, &after_lineage.head, &expected_head)) return error.GitCommitVerificationFailed;
            const parent = after_lineage.first_parent orelse return error.GitCommitVerificationFailed;
            if (!std.mem.eql(u8, &parent, &expected_head)) return error.GitCommitVerificationFailed;
        },
        .amend => {
            if (before_lineage.first_parent) |orig_parent| {
                const new_parent = after_lineage.first_parent orelse return error.GitCommitVerificationFailed;
                if (!std.mem.eql(u8, &new_parent, &orig_parent)) return error.GitCommitVerificationFailed;
            } else if (after_lineage.first_parent != null) {
                return error.GitCommitVerificationFailed;
            }
        },
    }

    return .{
        .commit = after_lineage.head,
        .parent = after_lineage.first_parent,
        .branch_ref = expected_branch_ref.*,
        .mode = mode,
    };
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
    if (!std.mem.eql(u8, &file.contents, &digest)) return error.CommitReviewChanged;
    return .{ .text = text, .file = file };
}

/// Capture Windows commit review without running Git. Requires a symbolic
/// branch HEAD (`ref: refs/heads/...`), clean local `.git/config` with `[user]`
/// name/email, and no active merge/rebase/worktree/submodule state.
pub noinline fn observePlan(io: std.Io, scope: *const Plan.Scope) !Plan {
    if (comptime builtin.os.tag != .windows) return error.UnsupportedGitProfile;
    const root = scope.root.slice();
    const tool = scope.tool.slice();
    if (!approval.strictPath(root) or !approval.strictPath(tool) or !std.ascii.eqlIgnoreCase(std.fs.path.basename(tool), "git.exe")) return error.InvalidGitPath;
    _ = try Message.init(scope.message.slice());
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
    const author = try extractLocalAuthor(config.text);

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
    if (!std.mem.eql(u8, &executable_identity, &fileIdentity(try windows.observeSessionToolIdentity(tool)))) return error.CommitReviewChanged;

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
            .author = author,
        },
    };
}

const CommitBuffers = struct {
    config: [trust.max_git_config_path_bytes]u8 = undefined,
    system: [identity.max_path_bytes]u8 = undefined,
};

const Scratch = struct {
    name: [48]u8,
    path: identity.Path,
    dir: std.Io.Dir,

    fn create(io: std.Io, metadata: std.Io.Dir, git: []const u8) !Scratch {
        var nonce: [16]u8 = undefined;
        try io.randomSecure(&nonce);
        const name: [48]u8 = ("pulse-commit-op-" ++ std.fmt.bytesToHex(nonce, .lower)).*;
        const path = try joined(git, &name);
        try metadata.createDir(io, &name, .default_dir);
        errdefer metadata.deleteDir(io, &name) catch {};
        _ = try windows.observeIdentity(path.slice(), true);
        const dir = try metadata.openDir(io, &name, .{ .follow_symlinks = false });
        return .{ .name = name, .path = path, .dir = dir };
    }

    fn cleanup(self: Scratch, io: std.Io, metadata: std.Io.Dir) !void {
        var failed = false;
        for ([_][]const u8{ commit_msg_name, process.git_global_config_name }) |name| {
            self.dir.deleteFile(io, name) catch |err| switch (err) {
                error.FileNotFound => {},
                else => failed = true,
            };
        }
        self.dir.close(io);
        metadata.deleteDir(io, &self.name) catch {
            failed = true;
        };
        if (failed) return error.CommitCleanupFailed;
    }
};

/// Revalidate evidence and execute the confirmed local Git commit / amend on Windows.
pub noinline fn applyPlan(allocator: std.mem.Allocator, io: std.Io, plan: *const Plan, cancel: ?Cancellation) !Receipt {
    try checkCancelled(cancel);
    const current = try observePlan(io, &plan.scope);
    try plan.revalidate(&current.evidence);
    const git_path = try joined(plan.scope.root.slice(), ".git");
    const metadata = try std.Io.Dir.openDirAbsolute(io, git_path.slice(), .{ .follow_symlinks = false });
    defer metadata.close(io);
    const scratch = try Scratch.create(io, metadata, git_path.slice());
    const result = runPlanInScratch(allocator, io, plan, &scratch, cancel);
    scratch.cleanup(io, metadata) catch {
        return if (result) |_| error.CommitAppliedCleanupFailed else |_| error.CommitCleanupFailed;
    };
    return result;
}

noinline fn runPlanInScratch(allocator: std.mem.Allocator, io: std.Io, plan: *const Plan, scratch: *const Scratch, cancel: ?Cancellation) !Receipt {
    try scratch.dir.writeFile(io, .{ .sub_path = process.git_global_config_name, .data = "", .flags = .{ .exclusive = true } });
    const cwd = scratch.path.slice();
    const bufs = try allocator.create(CommitBuffers);
    defer allocator.destroy(bufs);
    const config = try process.gitGlobalConfigPath(cwd, &bufs.config);
    const system = try windows.systemDirectory(&bufs.system);
    var env = std.process.Environ.Map.init(allocator);
    defer env.deinit();
    const names = [_][]const u8{ "SystemRoot", "WINDIR", "HOME", "XDG_CONFIG_HOME", "TEMP", "TMP", "GIT_CONFIG_NOSYSTEM", "GIT_TERMINAL_PROMPT", "GIT_OPTIONAL_LOCKS", "GIT_CONFIG_GLOBAL", "GIT_ATTR_NOSYSTEM", "GIT_NO_LAZY_FETCH" };
    const values = [_][]const u8{ system, system, cwd, cwd, cwd, cwd, "1", "0", "0", config, "1", "1" };
    for (names, values) |key, value| try env.put(key, value);

    var runner = process.Runner.init(allocator, io);
    try runner.configureApproved(.{ .path = plan.scope.tool.slice(), .digest = plan.evidence.tool.contents }, 30 * std.time.ns_per_s);
    try runner.configureTree(.windows_job);
    try runner.configureGitIsolation();

    try checkCancelled(cancel);
    const receipt = try executeCommit(
        &runner,
        io,
        plan.scope.tool.slice(),
        plan.scope.root.slice(),
        scratch.dir,
        cwd,
        &env,
        plan.scope.mode,
        &plan.scope.message,
        &plan.evidence.author,
        plan.evidence.head,
        &plan.evidence.branch_ref,
    );
    try runner.checkDrained();
    return receipt;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

test "commit message and author validation enforce strict UTF-8 and reject unsafe control characters" {
    const msg = try Message.init("feat(vcs): add local commit\r\n\r\nbody line\n");
    try std.testing.expectEqualStrings("feat(vcs): add local commit\n\nbody line\n", msg.slice());
    try std.testing.expectEqualStrings("feat(vcs): add local commit", msg.firstLine());
    try std.testing.expectError(error.InvalidCommitMessage, Message.init(""));
    try std.testing.expectError(error.InvalidCommitMessage, Message.init("   \n\t  "));
    try std.testing.expectError(error.InvalidCommitMessage, Message.init("bad\x00nul"));
    try std.testing.expectError(error.InvalidCommitMessage, Message.init("bare\rcr"));

    const auth = try extractLocalAuthor("[core]\n\trepositoryformatversion = 0\n\tbare = false\n[user]\n\tname = Pulse Dev\n\temail = dev@example.invalid\n");
    try std.testing.expectEqualStrings("Pulse Dev", auth.name.slice());
    try std.testing.expectEqualStrings("dev@example.invalid", auth.email.slice());
    try std.testing.expectError(error.MissingGitAuthor, extractLocalAuthor("[core]\n\tbare = false\n"));
    try std.testing.expectError(error.InvalidGitAuthor, Author.init("Bad<Name>", "dev@example.invalid"));
    try std.testing.expectError(error.InvalidGitAuthor, Author.init("Good Name", "not-an-email"));
}

test "commit plan is one-shot and rejects message or evidence drift" {
    const scope: Plan.Scope = .{
        .root = try identity.Path.init("/fixture"),
        .tool = try identity.Path.init("/tools/git"),
        .mode = .create,
        .message = try Message.init("initial message"),
        .generation = 7,
    };
    const plan: Plan = .{
        .scope = scope,
        .evidence = .{
            .tool = .{ .identity = @splat(1), .contents = @splat(2) },
            .repository = @splat(3),
            .metadata = @splat(4),
            .config = .{ .identity = @splat(5), .contents = @splat(6) },
            .branch_ref = try RefPath.init("refs/heads/main"),
            .head = @splat('a'),
            .head_file = .{ .identity = @splat(7), .contents = @splat(8) },
            .reference = .{ .identity = @splat(9), .contents = @splat(10) },
            .index = .{ .identity = @splat(11), .contents = @splat(12) },
            .author = try Author.init("Pulse Dev", "dev@example.invalid"),
        },
    };
    var slot: ?Plan = plan;
    var drifted = scope;
    drifted.message = try Message.init("different message");
    try std.testing.expectError(error.CommitReviewChanged, Plan.consume(&slot, &drifted));
    try std.testing.expectError(error.CommitReviewMissing, Plan.consume(&slot, &scope));

    slot = plan;
    const approved = try Plan.consume(&slot, &scope);
    try approved.revalidate(&plan.evidence);
    try std.testing.expectError(error.CommitReviewMissing, Plan.consume(&slot, &scope));

    var changed_evidence = plan.evidence;
    changed_evidence.index.contents[0] ^= 0xff;
    try std.testing.expectError(error.CommitReviewChanged, approved.revalidate(&changed_evidence));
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
        std.debug.print("Git commit fixture command {s}: {s}\n", .{ args[0], result.stderr });
        return error.UnexpectedFixtureResult;
    }
    return result.stdout;
}

test "real Git commit and amend enforce safety guards, disable hooks, and verify lineage" {
    const cli = @import("vcs_cli");
    const allocator = std.testing.allocator;
    const io = std.testing.io;
    var repository = std.testing.tmpDir(.{});
    defer repository.cleanup();
    var scratch = std.testing.tmpDir(.{});
    defer scratch.cleanup();
    const base = try repository.dir.realPathFileAlloc(io, ".", allocator);
    defer allocator.free(base);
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
    try runner.configureApproved(.{ .path = executable.slice(), .digest = digest }, 30 * std.time.ns_per_s);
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

    allocator.free(try fixtureGit(&env, base, &.{ "init", "-q", "-b", "main" }, true));
    try repository.dir.writeFile(io, .{ .sub_path = "file.txt", .data = "v0\n" });
    allocator.free(try fixtureGit(&env, base, &.{ "add", "--", "file.txt" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "base commit" }, true));

    // Plant a hostile pre-commit hook inside .git/hooks that would fail if executed.
    try repository.dir.writeFile(io, .{ .sub_path = ".git/hooks/pre-commit", .data = "#!/bin/sh\nexit 1\n" });

    const base_head_raw = try fixtureGit(&env, base, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(base_head_raw);
    const base_head = try review.parseObject(std.mem.trimEnd(u8, base_head_raw, "\r\n"));
    const main_ref = try RefPath.init("refs/heads/main");
    const author = try Author.init("Pulse Author", "author@example.invalid");

    // 1. Refuse `.create` when nothing is staged.
    const empty_msg = try Message.init("should fail");
    try std.testing.expectError(
        error.NothingStaged,
        executeCommit(&runner, io, executable.slice(), base, scratch.dir, scratch_path, &env, .create, &empty_msg, &author, base_head, &main_ref),
    );

    // 2. Stage file.txt and leave unstaged.txt untracked; execute `.create`.
    try repository.dir.writeFile(io, .{ .sub_path = "file.txt", .data = "v1\n" });
    try repository.dir.writeFile(io, .{ .sub_path = "unstaged.txt", .data = "stay untracked\n" });
    allocator.free(try fixtureGit(&env, base, &.{ "add", "--", "file.txt" }, true));
    const create_msg = try Message.init("feat: stage v1\n\nDetailed commit body.");
    const receipt1 = try executeCommit(&runner, io, executable.slice(), base, scratch.dir, scratch_path, &env, .create, &create_msg, &author, base_head, &main_ref);
    try std.testing.expect(!std.mem.eql(u8, &receipt1.commit, &base_head));
    try std.testing.expectEqualSlices(u8, &base_head, &receipt1.parent.?);
    try std.testing.expectEqualStrings("main", receipt1.branch_ref.branchName());

    const subject1 = try fixtureGit(&env, base, &.{ "log", "-1", "--format=%s|%an|%ae" }, true);
    defer allocator.free(subject1);
    try std.testing.expectEqualStrings("feat: stage v1|Pulse Author|author@example.invalid\n", subject1);

    // 3. Execute `.amend` updating message (and verify parent stays base_head).
    const amend_msg = try Message.init("feat: stage v1 (amended)");
    const receipt2 = try executeCommit(&runner, io, executable.slice(), base, scratch.dir, scratch_path, &env, .amend, &amend_msg, &author, receipt1.commit, &main_ref);
    try std.testing.expect(!std.mem.eql(u8, &receipt2.commit, &receipt1.commit));
    try std.testing.expectEqualSlices(u8, &base_head, &receipt2.parent.?);
    const subject2 = try fixtureGit(&env, base, &.{ "log", "-1", "--format=%s" }, true);
    defer allocator.free(subject2);
    try std.testing.expectEqualStrings("feat: stage v1 (amended)\n", subject2);

    // The hostile hook has served its purpose: the reviewed create and amend
    // both succeeded without running it. Remove it before ordinary fixture
    // commits; Git for Windows treats this script as executable even when
    // the POSIX executable bit is absent.
    try repository.dir.deleteFile(io, ".git/hooks/pre-commit");

    // 4. Refuse detached HEAD.
    allocator.free(try fixtureGit(&env, base, &.{ "checkout", "-q", "--detach", "HEAD" }, true));
    try std.testing.expectError(
        error.DetachedHead,
        executeCommit(&runner, io, executable.slice(), base, scratch.dir, scratch_path, &env, .amend, &amend_msg, &author, receipt2.commit, &main_ref),
    );
    allocator.free(try fixtureGit(&env, base, &.{ "checkout", "-q", "main" }, true));

    // 5. Refuse amending a merge commit.
    allocator.free(try fixtureGit(&env, base, &.{ "checkout", "-q", "-b", "side", &base_head }, true));
    try repository.dir.writeFile(io, .{ .sub_path = "side.txt", .data = "side\n" });
    allocator.free(try fixtureGit(&env, base, &.{ "add", "--", "side.txt" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "side commit" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "checkout", "-q", "main" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "merge", "-q", "--no-ff", "-m", "merge side", "side" }, true));
    const merge_head_raw = try fixtureGit(&env, base, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(merge_head_raw);
    const merge_head = try review.parseObject(std.mem.trimEnd(u8, merge_head_raw, "\r\n"));
    try std.testing.expectError(
        error.MergeCommitAmendUnsupported,
        executeCommit(&runner, io, executable.slice(), base, scratch.dir, scratch_path, &env, .amend, &amend_msg, &author, merge_head, &main_ref),
    );

    // 6. Refuse commit on conflicted index.
    allocator.free(try fixtureGit(&env, base, &.{ "checkout", "-q", "side" }, true));
    try repository.dir.writeFile(io, .{ .sub_path = "file.txt", .data = "side-conflict\n" });
    allocator.free(try fixtureGit(&env, base, &.{ "add", "--", "file.txt" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "side conflict" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "checkout", "-q", "main" }, true));
    try repository.dir.writeFile(io, .{ .sub_path = "file.txt", .data = "main-conflict\n" });
    allocator.free(try fixtureGit(&env, base, &.{ "add", "--", "file.txt" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "main conflict" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "merge", "-q", "--no-edit", "side" }, false));
    const unmerged = try fixtureGit(&env, base, &.{ "ls-files", "-u" }, true);
    defer allocator.free(unmerged);
    try std.testing.expect(unmerged.len > 0);
    const conflict_head_raw = try fixtureGit(&env, base, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(conflict_head_raw);
    const conflict_head = try review.parseObject(std.mem.trimEnd(u8, conflict_head_raw, "\r\n"));
    try std.testing.expectError(
        error.ConflictedGitIndex,
        executeCommit(&runner, io, executable.slice(), base, scratch.dir, scratch_path, &env, .create, &create_msg, &author, conflict_head, &main_ref),
    );

    try runner.checkDrained();
}
