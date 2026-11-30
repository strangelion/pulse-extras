//! The host owns the task and stable Job buffer until terminal release.
const std = @import("std");
const builtin = @import("builtin");
const raw = @import("pulse_raw");
const progress = @import("pulse_task_progress");
const plan = @import("runtime_plan.zig");
const rpc = @import("runtime_rpc.zig");
const runtime_file = @import("runtime_file.zig");
const runtime_net = @import("runtime_net.zig");
const runtime_peer = @import("runtime_peer.zig");

const RpcCallback = *const fn (?*anyopaque, [*]const u8, usize, *rpc.Reply) callconv(.c) c_int;
extern fn shelf_lua_run([*]const u8, [*]const u8, usize, [*]u8, usize, *usize, *const fn (?*anyopaque) callconv(.c) c_int, ?RpcCallback, ?*anyopaque) c_int;

pub const Job = struct {
    input: [plan.max_source + 128]u8 = undefined,
    input_len: usize = 0,
    worker_digest: [32]u8 = undefined,
    definition_digest: [32]u8 = undefined,
    mask: u32 = 0,
    output: [plan.max_output]u8 = undefined,
    output_len: usize = 0,
    code: c_int = 0,
    rpc_enabled: bool = false,
    file: runtime_file.Snapshot = .{},
    network: runtime_net.Snapshot = .{},
    peer_client: runtime_peer.Client = .{},
    external_attempted: bool = false,
    mailbox: rpc.Mailbox = .{},
    cancelled: std.atomic.Value(bool) = .init(false),

    pub fn prepare(self: *Job, script: []const u8, mask: u32, worker_digest: [32]u8, definition_digest: [32]u8, selected: usize, tray: usize) bool {
        if (script.len == 0 or script.len > plan.max_source or !plan.validMask(mask) or selected > tray or tray > 256) return false;
        const header = std.fmt.bufPrint(&self.input, "PULSE-SHELF-RUNTIME/1\n{d}\n{d}\n{d}\n", .{ mask, selected, tray }) catch return false;
        @memcpy(self.input[header.len .. header.len + script.len], script);
        self.input_len = header.len + script.len;
        self.worker_digest = worker_digest;
        self.definition_digest = definition_digest;
        self.mask = mask;
        self.output_len = 0;
        self.code = 0;
        self.rpc_enabled = false;
        self.file.clear();
        self.network.clear();
        self.peer_client = .{};
        self.external_attempted = false;
        self.mailbox.reset();
        self.cancelled.store(false, .release);
        return true;
    }

    const CancelContext = struct { job: *Job, task: [*c]const raw.PulseTaskContext };

    fn check(user: ?*anyopaque) callconv(.c) c_int {
        const c: *CancelContext = @ptrCast(@alignCast(user orelse return 1));
        return @intFromBool(c.job.cancelled.load(.acquire) or (if (c.task[0].cancelled) |fnc| fnc(c.task[0].context) != 0 else false));
    }

    fn request(user: ?*anyopaque, bytes: [*]const u8, len: usize, reply: *rpc.Reply) callconv(.c) c_int {
        const c: *CancelContext = @ptrCast(@alignCast(user orelse return -1));
        if (len == 0 or len > rpc.max_request or !c.job.rpc_enabled or check(user) != 0) return -1;
        const frame = rpc.Request.parse(bytes[0..len]) orelse return -1;
        const state = c.job.mailbox.poll(bytes[0..len], reply);
        if (state != 1 or reply.*[1] != 0) return state;
        const is_network = std.mem.eql(u8, frame.method, "network.fetch");
        const is_query = std.mem.eql(u8, frame.method, "peer.query");
        const is_peer = std.mem.eql(u8, frame.method, "peer.send") or is_query;
        if (!is_network and !is_peer) return state;
        if (reply.*[2] != 1 or check(user) != 0) return -1;
        const result = if (is_network) blk: {
            if (c.job.mask & plan.network_https == 0 or frame.arg != null) return -1;
            c.job.external_attempted = true;
            break :blk c.job.network.fetch(&check, user);
        } else blk: {
            if (c.job.mask & plan.peer_connect == 0) return -1;
            const value = frame.arg orelse return -1;
            c.job.external_attempted = true;
            break :blk if (is_query) c.job.peer_client.query(value, &check, user) else c.job.peer_client.send(value, &check, user);
        };
        if (check(user) != 0) return -1;
        reply.* = if (result) |v| .{ frame.seq, 0, v[0], v[1], v[2] } else .{ frame.seq, 1, 0, 0, 0 };
        return 1;
    }

    pub fn cancel(user: ?*anyopaque, _: u64) callconv(.c) void {
        const self: *Job = @ptrCast(@alignCast(user orelse return));
        self.cancelled.store(true, .release);
    }

    pub fn work(user: ?*anyopaque, ctx: [*c]const raw.PulseTaskContext) callconv(.c) u32 {
        const self: *Job = @ptrCast(@alignCast(user orelse return raw.PULSE_TASK_FAILED));
        if (ctx == null) return raw.PULSE_TASK_FAILED;
        var cancellation: CancelContext = .{ .job = self, .task = ctx };
        if (check(&cancellation) != 0) return raw.PULSE_TASK_CANCELLED;
        if ((self.mask & plan.file_read != 0) != (self.file.handle != 0) or !self.file.read()) {
            self.code = 9;
            _ = progress.reportFailure(ctx, "Picker-granted file unavailable, changed or exceeds read quota");
            return raw.PULSE_TASK_FAILED;
        }
        if (check(&cancellation) != 0) return raw.PULSE_TASK_CANCELLED;
        _ = progress.report(ctx, "Isolated Lua computation", 0, 0);
        if (comptime builtin.os.tag == .windows and !builtin.is_test) {
            self.code = shelf_lua_run(&self.worker_digest, &self.input, self.input_len, &self.output, self.output.len, &self.output_len, &check, if (self.rpc_enabled) &request else null, &cancellation);
        } else self.code = 3;
        if (self.code == 5 or check(&cancellation) != 0) return raw.PULSE_TASK_CANCELLED;
        if (self.code != 0 or self.output_len > self.output.len) {
            _ = progress.reportFailure(ctx, "Isolated Lua process failed; no action committed");
            return raw.PULSE_TASK_FAILED;
        }
        _ = plan.Plan.decode(self.output[0..self.output_len], self.mask) catch {
            self.code = 7;
            _ = progress.reportFailure(ctx, "Invalid Lua plan; no action committed");
            return raw.PULSE_TASK_FAILED;
        };
        _ = progress.report(ctx, "Lua plan ready for owner admission", 0, 100);
        return raw.PULSE_TASK_COMPLETED;
    }
};

test "worker request copies source and does not admit unbounded snapshots" {
    const j = try std.testing.allocator.create(Job);
    defer std.testing.allocator.destroy(j);
    j.* = .{};
    var text = [_]u8{ 'a', 'b' };
    try std.testing.expect(j.prepare(&text, 1, @splat(1), @splat(2), 1, 2));
    text[0] = 'x';
    try std.testing.expectEqualStrings("PULSE-SHELF-RUNTIME/1\n1\n1\n2\nab", j.input[0..j.input_len]);
    try std.testing.expect(!j.prepare("x", 1, @splat(1), @splat(2), 2, 1));
}
