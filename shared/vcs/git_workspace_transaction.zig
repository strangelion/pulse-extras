//! Reviewed local Git branch, stash, and opt-in single-file discard transactions.
//!
//! Safety boundaries:
//! - Explicit one-shot `Plan` with live filesystem & HEAD/index revalidation.
//! - Runs only an approved local Git binary under isolated environment
//!   (`GIT_CONFIG_NOSYSTEM=1`, empty `GIT_CONFIG_GLOBAL`, `GIT_TERMINAL_PROMPT=0`,
//!   `GIT_NO_LAZY_FETCH=1`, `core.hooksPath=<scratch>/disabled-hooks`,
//!   `commit.gpgsign=false`).
//! - Never uses `git branch -D` (force delete), `git reset --hard`, or `git clean`.
//! - Refuses detached HEAD, conflicted index entries, dirty tracked worktree on
//!   branch switch / stash apply / stash pop, deleting the current or unmerged
//!   branch, stashing a clean worktree, and discarding untracked files.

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
pub const Author = commit_tx.Author;
pub const Cancellation = commit_tx.Cancellation;

pub const max_branch_bytes: usize = 128;
pub const max_stash_message_bytes: usize = 256;
pub const max_target_bytes: usize = 512;
pub const max_stash_entries: usize = 32;
const max_index_bytes: u32 = 8 * 1024 * 1024;

pub const Action = enum {
    branch_create,
    branch_switch,
    branch_delete_safe,
    stash_save,
    stash_apply,
    stash_pop,
    discard_file,

    pub fn isDestructive(self: Action) bool {
        return self == .discard_file;
    }
};

fn checkCancelled(cancel: ?Cancellation) !void {
    if (cancel) |value| {
        if (value.check(value.context) != 0) return error.Cancelled;
    }
}

/// Strict local Git branch name validator (no leading `-`/`.`/`/`, no `..`/`//`/`@{`,
/// no `.lock` suffix, no spaces or shell/rev-parse metacharacters).
pub fn validBranchName(name: []const u8) bool {
    if (name.len == 0 or name.len > max_branch_bytes) return false;
    if (name[0] == '-' or name[0] == '.' or name[0] == '/') return false;
    if (name[name.len - 1] == '/' or name[name.len - 1] == '.') return false;
    if (std.mem.eql(u8, name, "HEAD") or std.mem.eql(u8, name, "@")) return false;
    if (std.mem.endsWith(u8, name, ".lock")) return false;
    if (std.mem.indexOf(u8, name, "..") != null or std.mem.indexOf(u8, name, "//") != null or std.mem.indexOf(u8, name, "@{") != null or std.mem.indexOf(u8, name, "/.") != null or std.mem.indexOf(u8, name, ".lock/") != null) return false;
    for (name) |b| {
        if (b <= 0x20 or b >= 0x7f) return false;
        switch (b) {
            '~', '^', ':', '?', '*', '[', '\\', '"', '\'', '`' => return false,
            else => {},
        }
    }
    return true;
}

/// Strict stash reference validator: `stash@{0}` through `stash@{99}`.
pub fn validStashRef(ref: []const u8) bool {
    if (!std.mem.startsWith(u8, ref, "stash@{") or ref.len < 9 or ref[ref.len - 1] != '}') return false;
    const digits = ref["stash@{".len .. ref.len - 1];
    if (digits.len == 0 or digits.len > 2) return false;
    if (digits.len == 2 and digits[0] == '0') return false;
    for (digits) |d| {
        if (!std.ascii.isDigit(d)) return false;
    }
    return true;
}

/// Optional single-line UTF-8 stash message (0..256 bytes, no control chars/quotes/backslash).
pub fn validStashMessage(msg: []const u8) bool {
    if (msg.len > max_stash_message_bytes or !std.unicode.utf8ValidateSlice(msg)) return false;
    for (msg) |b| {
        if (b < 0x20 or b == 0x7f or b == '"' or b == '\\') return false;
    }
    return true;
}

pub const Target = struct {
    bytes: [max_target_bytes]u8 = undefined,
    len: u16 = 0,

    pub fn init(action: Action, raw: []const u8) !Target {
        const trimmed = std.mem.trim(u8, raw, " \t\r\n");
        var normalized: [max_target_bytes]u8 = undefined;
        if (trimmed.len > max_target_bytes) return error.InvalidWorkspaceTarget;
        @memcpy(normalized[0..trimmed.len], trimmed);
        const value = normalized[0..trimmed.len];
        switch (action) {
            .branch_create, .branch_switch, .branch_delete_safe => {
                if (!validBranchName(value)) return error.InvalidBranchName;
            },
            .stash_save => {
                if (!validStashMessage(value)) return error.InvalidStashMessage;
            },
            .stash_apply, .stash_pop => {
                if (!validStashRef(value)) return error.InvalidStashRef;
            },
            .discard_file => {
                for (value) |*b| {
                    if (b.* == '\\') b.* = '/';
                }
                if (!contract.safeRelativePath(value)) return error.InvalidGitPath;
            },
        }
        var out: Target = .{ .len = @intCast(value.len) };
        @memcpy(out.bytes[0..value.len], value);
        return out;
    }

    pub fn slice(self: *const Target) []const u8 {
        return self.bytes[0..self.len];
    }

    pub fn eql(self: *const Target, other: *const Target) bool {
        return std.mem.eql(u8, self.slice(), other.slice());
    }
};

pub const StashEntry = struct {
    ref: [16]u8 = undefined,
    ref_len: u8 = 0,
    subject: [160]u8 = undefined,
    subject_len: u8 = 0,

    pub fn refSlice(self: *const StashEntry) []const u8 {
        return self.ref[0..self.ref_len];
    }

    pub fn subjectSlice(self: *const StashEntry) []const u8 {
        return self.subject[0..self.subject_len];
    }
};

pub const StashList = struct {
    entries: [max_stash_entries]StashEntry = undefined,
    count: usize = 0,

    pub fn parse(output: []const u8) StashList {
        var list: StashList = .{};
        var rest = output;
        while (rest.len != 0 and list.count < max_stash_entries) {
            const ref_end = std.mem.indexOfScalar(u8, rest, 0) orelse break;
            const ref = std.mem.trim(u8, rest[0..ref_end], "\r\n ");
            rest = rest[ref_end + 1 ..];
            const subj_end = std.mem.indexOfScalar(u8, rest, 0) orelse rest.len;
            const subj = std.mem.trim(u8, rest[0..subj_end], "\r\n ");
            rest = if (subj_end < rest.len) rest[subj_end + 1 ..] else "";
            if (!validStashRef(ref)) continue;
            var entry: StashEntry = .{};
            entry.ref_len = @intCast(@min(ref.len, entry.ref.len));
            @memcpy(entry.ref[0..entry.ref_len], ref[0..entry.ref_len]);
            entry.subject_len = @intCast(@min(subj.len, entry.subject.len));
            @memcpy(entry.subject[0..entry.subject_len], subj[0..entry.subject_len]);
            list.entries[list.count] = entry;
            list.count += 1;
        }
        return list;
    }
};

pub const Plan = struct {
    scope: Scope,
    evidence: Evidence,

    pub const Scope = struct {
        root: identity.Path,
        tool: identity.Path,
        action: Action,
        target: Target,
        generation: u64,

        pub fn eql(self: *const Scope, other: *const Scope) bool {
            return self.generation == other.generation and self.action == other.action and
                self.root.eql(other.root.slice()) and self.tool.eql(other.tool.slice()) and
                self.target.eql(&other.target);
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
        author: ?Author,
        discard_file: ?FileStamp,
    };

    pub fn consume(slot: *?Plan, scope: *const Scope) !Plan {
        const plan = slot.* orelse return error.WorkspaceReviewMissing;
        slot.* = null;
        if (!plan.scope.eql(scope)) return error.WorkspaceReviewChanged;
        return plan;
    }

    pub fn revalidate(self: *const Plan, current: *const Evidence) !void {
        if (!std.meta.eql(self.evidence, current.*)) return error.WorkspaceReviewChanged;
    }
};

fn runGit(runner: *process.Runner, executable: []const u8, repository: []const u8, scratch: []const u8, environment: *const std.process.Environ.Map, args: []const []const u8, stdout_limit: usize) !process.Outcome {
    const prefix = [_][]const u8{ executable, "-C", repository, "--literal-pathspecs", "-c", "core.fsmonitor=false", "-c", "core.splitIndex=false" };
    var argv: [32][]const u8 = undefined;
    if (prefix.len + args.len > argv.len) return error.InvalidRequest;
    @memcpy(argv[0..prefix.len], &prefix);
    @memcpy(argv[prefix.len..][0..args.len], args);
    return runner.run(.{
        .argv = argv[0 .. prefix.len + args.len],
        .cwd = scratch,
        .environ_map = environment,
        .timeout_ns = 30 * std.time.ns_per_s,
        .stdout_limit = stdout_limit,
        .stderr_limit = 16 * 1024,
    });
}

fn checkNoConflictsAndTracked(ls_files_z: []const u8, tracked_target: ?[]const u8) !bool {
    var found = false;
    var rest = ls_files_z;
    while (rest.len != 0) {
        const end = std.mem.indexOfScalar(u8, rest, 0) orelse return error.TruncatedGitIndex;
        const row = rest[0..end];
        const tab = std.mem.indexOfScalar(u8, row, '\t') orelse return error.InvalidGitIndex;
        if (tab != 49 or row[6] != ' ' or row[47] != ' ' or tab + 1 == row.len) return error.InvalidGitIndex;
        if (row[48] != '0') return error.ConflictedGitIndex;
        if (tracked_target) |target| {
            if (std.mem.eql(u8, row[tab + 1 ..], target)) found = true;
        }
        rest = rest[end + 1 ..];
    }
    return found;
}

/// Bounded read-only stash list query under an approved isolated runner.
pub noinline fn listStashes(runner: *process.Runner, executable: []const u8, repository: []const u8, scratch: []const u8, environment: *const std.process.Environ.Map) !StashList {
    if (runner.policy != .approved_local or !runner.git_isolation or runner.git_index_isolation) return error.UnsupportedGitProfile;
    var out = try runGit(runner, executable, repository, scratch, environment, &.{ "stash", "list", "--format=%gd%x00%gs%x00", "-n", "32" }, 64 * 1024);
    defer out.deinit();
    if (!out.succeeded()) return error.GitWorkspaceQueryFailed;
    return StashList.parse(out.stdout);
}

fn trackedDirty(runner: *process.Runner, executable: []const u8, repository: []const u8, scratch: []const u8, environment: *const std.process.Environ.Map) !bool {
    var status = try runGit(runner, executable, repository, scratch, environment, &.{ "status", "--porcelain=v1", "-z", "--untracked-files=no" }, 64 * 1024);
    defer status.deinit();
    if (!status.succeeded()) return error.GitWorkspaceQueryFailed;
    return status.stdout.len != 0;
}

fn branchExists(runner: *process.Runner, executable: []const u8, repository: []const u8, scratch: []const u8, environment: *const std.process.Environ.Map, branch_name: []const u8) !bool {
    var ref_buf: [max_branch_bytes + 16]u8 = undefined;
    const ref_name = try std.fmt.bufPrint(&ref_buf, "refs/heads/{s}", .{branch_name});
    var out = try runGit(runner, executable, repository, scratch, environment, &.{ "show-ref", "--verify", "--quiet", ref_name }, 1024);
    defer out.deinit();
    if (out.status != .exited) return error.GitWorkspaceQueryFailed;
    return out.exit_code == 0;
}

/// Cross-platform isolated Git branch / stash / opt-in tracked discard execution.
pub noinline fn executeWorkspaceAction(
    runner: *process.Runner,
    executable: []const u8,
    repository: []const u8,
    scratch_path: []const u8,
    environment: *const std.process.Environ.Map,
    action: Action,
    target: *const Target,
    expected_head: Object,
    expected_branch_ref: *const RefPath,
    author: ?Author,
) !void {
    if (runner.policy != .approved_local or !runner.git_isolation or runner.git_index_isolation) return error.UnsupportedGitProfile;
    if (comptime builtin.os.tag == .windows) {
        if (runner.tree_policy != .windows_job) return error.UnsupportedGitProfile;
    }
    _ = try review.parseObject(&expected_head);
    _ = try Target.init(action, target.slice());

    // 1. Verify symbolic HEAD and OID match reviewed snapshot (refuses detached HEAD).
    {
        var sym = try runGit(runner, executable, repository, scratch_path, environment, &.{ "symbolic-ref", "-q", "HEAD" }, 512);
        defer sym.deinit();
        if (!sym.succeeded()) return error.DetachedHead;
        if (!std.mem.eql(u8, std.mem.trimEnd(u8, sym.stdout, "\r\n"), expected_branch_ref.slice())) return error.WorkspaceReviewChanged;
    }
    {
        var rev = try runGit(runner, executable, repository, scratch_path, environment, &.{ "rev-parse", "--verify", "HEAD^{commit}" }, 256);
        defer rev.deinit();
        if (!rev.succeeded()) return error.GitWorkspaceQueryFailed;
        const oid = try review.parseObject(std.mem.trimEnd(u8, rev.stdout, "\r\n"));
        if (!std.mem.eql(u8, &oid, &expected_head)) return error.WorkspaceReviewChanged;
    }

    // 2. Always refuse conflicted index; for discard_file also require file is tracked in index.
    {
        var idx = try runGit(runner, executable, repository, scratch_path, environment, &.{ "ls-files", "--stage", "-z" }, 4 * 1024 * 1024);
        defer idx.deinit();
        if (!idx.succeeded()) return error.GitWorkspaceQueryFailed;
        const tracked = try checkNoConflictsAndTracked(idx.stdout, if (action == .discard_file) target.slice() else null);
        if (action == .discard_file and !tracked) return error.UntrackedDiscardUnsupported;
    }

    var hooks_buf: [4096]u8 = undefined;
    const hooks_arg = try std.fmt.bufPrint(&hooks_buf, "core.hooksPath={s}" ++ std.fs.path.sep_str ++ "disabled-hooks", .{scratch_path});

    switch (action) {
        .branch_create => {
            const name = target.slice();
            if (try branchExists(runner, executable, repository, scratch_path, environment, name)) return error.BranchAlreadyExists;
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{ "-c", hooks_arg, "checkout", "-b", name }, 16 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitWorkspaceCommandFailed;
            // Verify HEAD now points to the newly created branch.
            var sym = try runGit(runner, executable, repository, scratch_path, environment, &.{ "symbolic-ref", "-q", "HEAD" }, 512);
            defer sym.deinit();
            var expected_new_buf: [max_branch_bytes + 16]u8 = undefined;
            const expected_new = try std.fmt.bufPrint(&expected_new_buf, "refs/heads/{s}", .{name});
            if (!sym.succeeded() or !std.mem.eql(u8, std.mem.trimEnd(u8, sym.stdout, "\r\n"), expected_new)) return error.GitWorkspaceVerificationFailed;
        },
        .branch_switch => {
            const name = target.slice();
            if (!try branchExists(runner, executable, repository, scratch_path, environment, name)) return error.BranchNotFound;
            if (try trackedDirty(runner, executable, repository, scratch_path, environment)) return error.DirtyWorkingTree;
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{ "-c", hooks_arg, "checkout", name }, 16 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitWorkspaceCommandFailed;
            var sym = try runGit(runner, executable, repository, scratch_path, environment, &.{ "symbolic-ref", "-q", "HEAD" }, 512);
            defer sym.deinit();
            var expected_new_buf: [max_branch_bytes + 16]u8 = undefined;
            const expected_new = try std.fmt.bufPrint(&expected_new_buf, "refs/heads/{s}", .{name});
            if (!sym.succeeded() or !std.mem.eql(u8, std.mem.trimEnd(u8, sym.stdout, "\r\n"), expected_new)) return error.GitWorkspaceVerificationFailed;
        },
        .branch_delete_safe => {
            const name = target.slice();
            if (std.mem.eql(u8, name, expected_branch_ref.branchName())) return error.CannotDeleteCurrentBranch;
            if (!try branchExists(runner, executable, repository, scratch_path, environment, name)) return error.BranchNotFound;
            // Strictly safe delete `-d` (refuses unmerged branches; NEVER `-D`).
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{ "-c", hooks_arg, "branch", "-d", "--", name }, 16 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitWorkspaceCommandFailed;
            if (try branchExists(runner, executable, repository, scratch_path, environment, name)) return error.GitWorkspaceVerificationFailed;
        },
        .stash_save => {
            if (!try trackedDirty(runner, executable, repository, scratch_path, environment)) return error.NothingToStash;
            const auth = author orelse return error.MissingGitAuthor;
            _ = try Author.init(auth.name.slice(), auth.email.slice());
            var name_buf: [commit_tx.max_author_bytes + 16]u8 = undefined;
            const name_arg = try std.fmt.bufPrint(&name_buf, "user.name={s}", .{auth.name.slice()});
            var email_buf: [commit_tx.max_author_bytes + 16]u8 = undefined;
            const email_arg = try std.fmt.bufPrint(&email_buf, "user.email={s}", .{auth.email.slice()});
            const msg = if (target.len > 0) target.slice() else "Pulse reviewed stash";
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{
                "-c",    hooks_arg, "-c", "commit.gpgsign=false", "-c", name_arg, "-c", email_arg,
                "stash", "push",    "-m", msg,
            }, 16 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitWorkspaceCommandFailed;
        },
        .stash_apply, .stash_pop => {
            if (try trackedDirty(runner, executable, repository, scratch_path, environment)) return error.DirtyWorkingTree;
            const sub: []const u8 = if (action == .stash_apply) "apply" else "pop";
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{ "-c", hooks_arg, "stash", sub, "--", target.slice() }, 16 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitWorkspaceCommandFailed;
        },
        .discard_file => {
            var out = try runGit(runner, executable, repository, scratch_path, environment, &.{ "-c", hooks_arg, "restore", "--worktree", "--", target.slice() }, 16 * 1024);
            defer out.deinit();
            if (!out.succeeded()) return error.GitWorkspaceCommandFailed;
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
    if (!std.mem.eql(u8, &file.contents, &digest)) return error.WorkspaceReviewChanged;
    return .{ .text = text, .file = file };
}

fn observeOptionalFile(path: []const u8, limit: u32) !?FileStamp {
    windows.requireAbsent(path) catch return stamp(try windows.observeFileContents(path, limit));
    return null;
}

/// Capture Windows branch / stash / opt-in discard review without running Git.
pub noinline fn observePlan(io: std.Io, scope: *const Plan.Scope) !Plan {
    if (comptime builtin.os.tag != .windows) return error.UnsupportedGitProfile;
    const root = scope.root.slice();
    const tool = scope.tool.slice();
    if (!approval.strictPath(root) or !approval.strictPath(tool) or !std.ascii.eqlIgnoreCase(std.fs.path.basename(tool), "git.exe")) return error.InvalidGitPath;
    _ = try Target.init(scope.action, scope.target.slice());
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
    const author: ?Author = if (scope.action == .stash_save) try commit_tx.extractLocalAuthor(config.text) else commit_tx.extractLocalAuthor(config.text) catch null;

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

    var discard_stamp: ?FileStamp = null;
    if (scope.action == .discard_file) {
        const rel = scope.target.slice();
        for (rel, 0..) |byte, idx| {
            if (byte != '/') continue;
            const parent = try joined(root, rel[0..idx]);
            _ = try windows.observeIdentity(parent.slice(), true);
            for ([_][]const u8{ ".git", ".jj", ".svn", ".hg", ".gitattributes" }) |leaf| {
                const path = try joined(parent.slice(), leaf);
                try windows.requireAbsent(path.slice());
            }
        }
        const target_path = try joined(root, rel);
        discard_stamp = try observeOptionalFile(target_path.slice(), 16 * 1024 * 1024);
    }

    const executable_identity = fileIdentity(try windows.observeSessionToolIdentity(tool));
    const executable = try std.Io.Dir.openFileAbsolute(io, tool, .{ .follow_symlinks = false });
    defer executable.close(io);
    const tool_digest = try trust.digestFile(io, executable);
    if (!std.mem.eql(u8, &executable_identity, &fileIdentity(try windows.observeSessionToolIdentity(tool)))) return error.WorkspaceReviewChanged;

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
            .discard_file = discard_stamp,
        },
    };
}

const WorkspaceBuffers = struct {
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
        const name: [46]u8 = ("pulse-work-op-" ++ std.fmt.bytesToHex(nonce, .lower)).*;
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
        if (failed) return error.WorkspaceCleanupFailed;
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
        return if (result) |_| error.WorkspaceAppliedCleanupFailed else |_| error.WorkspaceCleanupFailed;
    };
    try result;
}

noinline fn runPlanInScratch(allocator: std.mem.Allocator, io: std.Io, plan: *const Plan, scratch: *const Scratch, cancel: ?Cancellation) !void {
    try scratch.dir.writeFile(io, .{ .sub_path = process.git_global_config_name, .data = "", .flags = .{ .exclusive = true } });
    const cwd = scratch.path.slice();
    const bufs = try allocator.create(WorkspaceBuffers);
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
    try executeWorkspaceAction(
        &runner,
        plan.scope.tool.slice(),
        plan.scope.root.slice(),
        cwd,
        &env,
        plan.scope.action,
        &plan.scope.target,
        plan.evidence.head,
        &plan.evidence.branch_ref,
        plan.evidence.author,
    );
    try runner.checkDrained();
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

test "branch, stash, and discard target validators reject malformed or unsafe inputs" {
    try std.testing.expect(validBranchName("feature/sourcegit-lite"));
    try std.testing.expect(!validBranchName("-flag"));
    try std.testing.expect(!validBranchName("a..b"));
    try std.testing.expect(!validBranchName("bad.lock"));
    try std.testing.expect(!validBranchName("HEAD"));
    try std.testing.expect(!validBranchName("a b"));

    try std.testing.expect(validStashRef("stash@{0}"));
    try std.testing.expect(validStashRef("stash@{12}"));
    try std.testing.expect(!validStashRef("stash@{01}"));
    try std.testing.expect(!validStashRef("stash@{100}"));
    try std.testing.expect(!validStashRef("HEAD@{0}"));

    const parsed = StashList.parse("stash@{0}\x00On main: work in progress\x00stash@{1}\x00On main: second\x00");
    try std.testing.expectEqual(@as(usize, 2), parsed.count);
    try std.testing.expectEqualStrings("stash@{0}", parsed.entries[0].refSlice());
    try std.testing.expectEqualStrings("On main: work in progress", parsed.entries[0].subjectSlice());
    try std.testing.expectEqualStrings("stash@{1}", parsed.entries[1].refSlice());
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
        std.debug.print("Git workspace fixture command {s}: {s}\n", .{ args[0], result.stderr });
        return error.UnexpectedFixtureResult;
    }
    return result.stdout;
}

test "real Git branch create/switch/safe-delete, stash save/list/apply/pop, and opt-in file discard enforce all guards" {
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
    try repository.dir.writeFile(io, .{ .sub_path = "app.txt", .data = "v0\n" });
    allocator.free(try fixtureGit(&env, base, &.{ "add", "--", "app.txt" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "base" }, true));
    try repository.dir.writeFile(io, .{ .sub_path = ".git/hooks/post-checkout", .data = "#!/bin/sh\nexit 1\n" });

    const head_raw = try fixtureGit(&env, base, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(head_raw);
    const head = try review.parseObject(std.mem.trimEnd(u8, head_raw, "\r\n"));
    const main_ref = try RefPath.init("refs/heads/main");
    const feat_ref = try RefPath.init("refs/heads/feature/ui");
    const author = try Author.init("Pulse Author", "author@example.invalid");

    // 1. Branch create & switch
    const feat_target = try Target.init(.branch_create, "feature/ui");
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_create, &feat_target, head, &main_ref, author);

    // Refuse deleting current branch
    const del_cur = try Target.init(.branch_delete_safe, "feature/ui");
    try std.testing.expectError(error.CannotDeleteCurrentBranch, executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_delete_safe, &del_cur, head, &feat_ref, author));

    // Dirty worktree refuses branch switch
    try repository.dir.writeFile(io, .{ .sub_path = "app.txt", .data = "dirty\n" });
    const main_target = try Target.init(.branch_switch, "main");
    try std.testing.expectError(error.DirtyWorkingTree, executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_switch, &main_target, head, &feat_ref, author));

    // 2. Stash save -> list -> switch to main -> safe delete merged feature/ui
    const stash_msg = try Target.init(.stash_save, "save dirty edit");
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .stash_save, &stash_msg, head, &feat_ref, author);
    try std.testing.expectError(error.NothingToStash, executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .stash_save, &stash_msg, head, &feat_ref, author));

    const stashes = try listStashes(&runner, executable.slice(), base, scratch_path, &env);
    try std.testing.expectEqual(@as(usize, 1), stashes.count);
    try std.testing.expectEqualStrings("stash@{0}", stashes.entries[0].refSlice());

    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_switch, &main_target, head, &feat_ref, author);
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_delete_safe, &del_cur, head, &main_ref, author);

    // Safe delete refuses unmerged branch
    const unmerged_branch = try Target.init(.branch_create, "unmerged-topic");
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_create, &unmerged_branch, head, &main_ref, author);
    const topic_ref = try RefPath.init("refs/heads/unmerged-topic");
    try repository.dir.writeFile(io, .{ .sub_path = "topic.txt", .data = "only on topic\n" });
    allocator.free(try fixtureGit(&env, base, &.{ "add", "--", "topic.txt" }, true));
    allocator.free(try fixtureGit(&env, base, &.{ "-c", "user.name=Pulse Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "topic" }, true));
    const topic_head_raw = try fixtureGit(&env, base, &.{ "rev-parse", "HEAD" }, true);
    defer allocator.free(topic_head_raw);
    const topic_head = try review.parseObject(std.mem.trimEnd(u8, topic_head_raw, "\r\n"));
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_switch, &main_target, topic_head, &topic_ref, author);
    const del_topic = try Target.init(.branch_delete_safe, "unmerged-topic");
    try std.testing.expectError(error.GitWorkspaceCommandFailed, executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .branch_delete_safe, &del_topic, head, &main_ref, author));

    // 3. Stash apply (keeps stash), then opt-in discard tracked file, then stash pop (drops stash)
    const stash0 = try Target.init(.stash_apply, "stash@{0}");
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .stash_apply, &stash0, head, &main_ref, author);
    var file_buf: [64]u8 = undefined;
    try std.testing.expectEqualStrings("dirty\n", try repository.dir.readFile(io, "app.txt", &file_buf));
    try std.testing.expectEqual(@as(usize, 1), (try listStashes(&runner, executable.slice(), base, scratch_path, &env)).count);

    // Refuse discarding an untracked file
    try repository.dir.writeFile(io, .{ .sub_path = "untracked.txt", .data = "keep me\n" });
    const bad_discard = try Target.init(.discard_file, "untracked.txt");
    try std.testing.expectError(error.UntrackedDiscardUnsupported, executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .discard_file, &bad_discard, head, &main_ref, author));

    // Opt-in tracked discard restores app.txt to v0\n
    const good_discard = try Target.init(.discard_file, "app.txt");
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .discard_file, &good_discard, head, &main_ref, author);
    try std.testing.expectEqualStrings("v0\n", try repository.dir.readFile(io, "app.txt", &file_buf));

    // Stash pop restores dirty\n and removes stash@{0}
    const pop0 = try Target.init(.stash_pop, "stash@{0}");
    try executeWorkspaceAction(&runner, executable.slice(), base, scratch_path, &env, .stash_pop, &pop0, head, &main_ref, author);
    try std.testing.expectEqualStrings("dirty\n", try repository.dir.readFile(io, "app.txt", &file_buf));
    try std.testing.expectEqual(@as(usize, 0), (try listStashes(&runner, executable.slice(), base, scratch_path, &env)).count);

    try runner.checkDrained();
}
