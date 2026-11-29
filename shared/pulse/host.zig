//! Validated access to the host function table and its queryable interfaces.
//!
//! Rules encoded here (from `pulse/abi.h`):
//! * the plugin never stores pointers handed out by host callbacks;
//! * every interface table is copied by value and must satisfy `size`/`version`;
//! * an unknown or too-small table is a hard failure, never a silent fallback.

const std = @import("std");
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
pub const interfaces = @import("interfaces.zig");

pub const Error = error{
    Argument,
    Abi,
    Unavailable,
    Initialization,
    State,
    Load,
    Entry,
    Permission,
    SdkPreview,
    Unknown,
};

pub fn mapStatus(status: abi.Status) Error!void {
    return switch (status) {
        abi.ok => {},
        abi.error_argument => error.Argument,
        abi.error_abi => error.Abi,
        abi.error_unavailable => error.Unavailable,
        abi.error_initialization => error.Initialization,
        abi.error_state => error.State,
        abi.error_load => error.Load,
        abi.error_entry => error.Entry,
        abi.error_permission => error.Permission,
        abi.error_sdk_preview => error.SdkPreview,
        else => error.Unknown,
    };
}

fn validateTable(comptime T: type) void {
    comptime {
        if (!@hasField(T, "size")) @compileError("interface table needs a `size` field");
        if (!@hasField(T, "version")) @compileError("interface table needs a `version` field");
        if (!@hasField(T, "context")) @compileError("interface table needs a `context` field");
        if (@FieldType(T, "size") != u32) @compileError("interface table `size` must be u32");
        if (@FieldType(T, "version") != u32) @compileError("interface table `version` must be u32");
    }
}

/// A validated host table, held **by value**.
///
/// The ABI only promises that the pointer passed to `PulsePluginEntryV1` stays
/// valid until `destroy`; keeping a copy means a host that reuses or mutates
/// that memory cannot change the function pointers we call. Only the opaque
/// `context` value is shared, and the host owns it for the plugin lifetime.
pub const Host = struct {
    table: abi.HostV1,

    pub fn init(source: *const abi.HostV1) Error!Host {
        if (source.size < @sizeOf(abi.HostV1)) return error.Abi;
        if (source.version != abi.abi_version) return error.Abi;
        if (source.query_interface == null) return error.Unavailable;
        return .{ .table = source.* };
    }

    /// Raw pointer to the copied table, for wrappers that take `*const HostV1`.
    pub fn raw(self: *const Host) *const abi.HostV1 {
        return &self.table;
    }

    /// Requests an interface table by name and version. The returned table is a
    /// by-value copy; the host validates and fills it synchronously.
    pub fn query(self: Host, comptime T: type, name: []const u8, version: u32) Error!T {
        comptime validateTable(T);
        const query_interface = self.table.query_interface orelse return error.Unavailable;
        var out: T = std.mem.zeroes(T);
        try mapStatus(query_interface(
            self.table.context,
            abi.view(name),
            version,
            @ptrCast(&out),
            @intCast(@sizeOf(T)),
        ));
        if (out.size < @sizeOf(T)) return error.Abi;
        if (out.version < version) return error.Abi;
        return out;
    }

    /// Typed access to every public interface version. Native owner code only.
    /// Permission, callback lifetime and thread contracts still apply.
    pub fn sdk(self: Host, comptime id: interfaces.Id) Error!interfaces.Table(id) {
        const entry = comptime interfaces.spec(id);
        return self.query(entry.table, entry.name, entry.version);
    }

    pub const Probe = struct {
        state: enum { available, unavailable, incompatible, denied, error_other },
        version: u32 = 0,
        present: usize = 0,
        total: usize = 0,
    };

    /// A returned table does not imply permission to invoke any method.
    pub fn probeSdk(self: Host, comptime id: interfaces.Id) Probe {
        const entry = comptime interfaces.spec(id);
        const table = self.sdk(id) catch |err| return .{
            .state = switch (err) {
                error.Unavailable => .unavailable,
                error.Abi => .incompatible,
                error.Permission => .denied,
                else => .error_other,
            },
            .total = entry.methods.len,
        };
        var count: usize = 0;
        inline for (entry.methods) |method| {
            if (@field(table, method) != null) count += 1;
        }
        return .{ .state = .available, .version = table.version, .present = count, .total = entry.methods.len };
    }

    /// Explicit diagnostics only: query tables, count method pointers and copy
    /// the summary. No methods, registrations or providers are invoked.
    pub fn sdkReport(self: Host, out: []u8) ![]const u8 {
        @setEvalBranchQuota(100000);
        var len: usize = 0;
        inline for (comptime std.meta.tags(interfaces.Id)) |id| {
            const entry = comptime interfaces.spec(id);
            const probe = self.probeSdk(id);
            const line = try std.fmt.bufPrint(out[len..], "{s} v{d}: {s}; returned={d}; methods={d}/{d}; policy={s}\n", .{ entry.name, entry.version, @tagName(probe.state), probe.version, probe.present, probe.total, @tagName(entry.policy) });
            len += line.len;
        }
        return out[0..len];
    }

    /// Runtime string maps only to a known table, never to a raw pointer.
    pub fn probeSdkByTag(self: Host, tag: []const u8) ?Probe {
        @setEvalBranchQuota(100000);
        inline for (comptime std.meta.tags(interfaces.Id)) |id| {
            if (std.mem.eql(u8, tag, @tagName(id))) return self.probeSdk(id);
        }
        return null;
    }

    pub fn queryOptional(self: Host, comptime T: type, name: []const u8, version: u32) Error!?T {
        return self.query(T, name, version) catch |err| switch (err) {
            error.Unavailable => null,
            error.Abi => null,
            else => err,
        };
    }
};

test "host keeps a by-value copy of the table" {
    const testing = std.testing;
    var table = abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = 1, .context = null, .query_interface = &fakeQuery };
    const host = try Host.init(&table);
    // Mutating the caller's copy must not change what the wrapper calls.
    table.query_interface = null;
    table.version = 99;
    try testing.expect(host.raw().query_interface != null);
    try testing.expectEqual(@as(u32, 1), host.raw().version);
    const fake = try host.query(FakeTable, "pulse.fake", 1);
    try testing.expectEqual(@as(u32, 7), fake.marker);
}

test "query rejects short tables and lower versions" {
    const testing = std.testing;
    var table = abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = 1, .context = null, .query_interface = &shortQuery };
    const host = try Host.init(&table);
    try testing.expectError(error.Abi, host.query(FakeTable, "pulse.fake", 1));

    table.query_interface = &oldVersionQuery;
    const host2 = try Host.init(&table);
    try testing.expectError(error.Abi, host2.query(FakeTable, "pulse.fake", 2));
    try testing.expectEqual(@as(?FakeTable, null), try host2.queryOptional(FakeTable, "pulse.fake", 2));
}

test "queryOptional maps an unavailable interface to null" {
    const testing = std.testing;
    var table = abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = 1, .context = null, .query_interface = &fakeQuery };
    const host = try Host.init(&table);
    try testing.expectEqual(@as(?FakeTable, null), try host.queryOptional(FakeTable, "pulse.missing", 1));
}

fn shortQuery(_: ?*anyopaque, _: abi.StringView, _: u32, out_table: ?*anyopaque, _: u32) callconv(.c) abi.Status {
    const out: *FakeTable = @ptrCast(@alignCast(out_table orelse return abi.error_argument));
    out.* = .{ .size = 8, .version = 1, .context = null, .marker = 0 };
    return abi.ok;
}

fn oldVersionQuery(_: ?*anyopaque, _: abi.StringView, _: u32, out_table: ?*anyopaque, out_size: u32) callconv(.c) abi.Status {
    if (out_size < @sizeOf(FakeTable)) return abi.error_argument;
    const out: *FakeTable = @ptrCast(@alignCast(out_table orelse return abi.error_argument));
    out.* = .{ .size = @sizeOf(FakeTable), .version = 1, .context = null, .marker = 0 };
    return abi.ok;
}

test "host validation rejects short and mismatched tables" {
    const testing = std.testing;
    var table = abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = 1, .context = null, .query_interface = null };
    try testing.expectError(error.Unavailable, Host.init(&table));

    table.query_interface = &fakeQuery;
    try testing.expectError(error.Abi, Host.init(&abi.HostV1{ .size = 4, .version = 1, .context = null, .query_interface = &fakeQuery }));
    try testing.expectError(error.Abi, Host.init(&abi.HostV1{ .size = @sizeOf(abi.HostV1), .version = 2, .context = null, .query_interface = &fakeQuery }));

    const host = try Host.init(&table);
    const fake = try host.query(FakeTable, "pulse.fake", 1);
    try testing.expectEqual(@as(u32, 7), fake.marker);
}

const FakeTable = extern struct {
    size: u32,
    version: u32,
    context: ?*anyopaque,
    marker: u32,
};

fn fakeQuery(_: ?*anyopaque, name: abi.StringView, version: u32, out_table: ?*anyopaque, out_size: u32) callconv(.c) abi.Status {
    const text = abi.slice(name) orelse return abi.error_argument;
    if (!std.mem.eql(u8, text, "pulse.fake") or version != 1) return abi.error_unavailable;
    if (out_size < @sizeOf(FakeTable)) return abi.error_argument;
    const out: *FakeTable = @ptrCast(@alignCast(out_table orelse return abi.error_argument));
    out.* = .{ .size = @sizeOf(FakeTable), .version = 1, .context = null, .marker = 7 };
    return abi.ok;
}

fn sdkProbeQuery(_: ?*anyopaque, name: abi.StringView, version: u32, output: ?*anyopaque, size: u32) callconv(.c) abi.Status {
    const value = abi.slice(name) orelse return abi.error_argument;
    if (!std.mem.eql(u8, value, raw.PULSE_CONTEXT_INTERFACE_NAME) or version != 1) return abi.error_unavailable;
    if (size != @sizeOf(raw.PulseContextV1)) return abi.error_argument;
    const table: *raw.PulseContextV1 = @ptrCast(@alignCast(output orelse return abi.error_argument));
    table.* = .{ .size = @sizeOf(raw.PulseContextV1), .version = 1, .get = &sdkProbeGet };
    return abi.ok;
}

fn sdkProbeGet(_: ?*anyopaque, _: raw.PulseContextChangeFn, _: ?*anyopaque) callconv(.c) abi.Status {
    return abi.error_state;
}

test "all typed SDK versions compile; report queries without calling methods" {
    const host = try Host.init(&.{ .size = @sizeOf(abi.HostV1), .version = 1, .context = null, .query_interface = &sdkProbeQuery });
    const context = host.probeSdk(.context_v1);
    try std.testing.expectEqual(@as(usize, 1), context.present);
    try std.testing.expectEqual(@as(usize, 4), context.total);
    try std.testing.expectEqual(@as(u32, 1), context.version);
    const table = try host.sdk(.context_v1);
    try std.testing.expect(table.get != null and table.get_selection == null);
    try std.testing.expectError(error.Unavailable, host.sdk(.workbench_v3));
    var buffer: [4096]u8 = undefined;
    const report = try host.sdkReport(&buffer);
    try std.testing.expect(std.mem.indexOf(u8, report, "pulse.context v1: available; returned=1; methods=1/4") != null);
    try std.testing.expect(std.mem.indexOf(u8, report, "pulse.fileops v4: unavailable") != null);
    try std.testing.expectEqual(std.meta.tags(interfaces.Id).len, std.mem.count(u8, report, "\n"));
}
