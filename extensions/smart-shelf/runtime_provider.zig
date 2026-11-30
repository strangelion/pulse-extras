//! Bounded native UI data provider. All control and callbacks run on the owner
//! thread; publish copies the page synchronously and never calls plugin code.
//! Lua supplies only eight scalar values. No Lua closure or ABI pointer escapes.
const std = @import("std");
const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");
const rpc = @import("runtime_rpc.zig");

pub const node_id = "shelf.lua.provider.rows";
pub const selection_key = "shelf.lua.provider.selection";
pub const max_rows = 8;
pub const Digest = [32]u8;
pub const Gate = *const fn (*anyopaque, Digest) bool;
pub const Values = struct {
    present: u8 = 0,
    data: [max_rows]u32 = @splat(0),

    pub fn call(self: *Values, request: rpc.Request) ?[3]u32 {
        const arg = request.arg orelse return null;
        if (std.mem.eql(u8, request.method, "provider.clear") or std.mem.eql(u8, request.method, "provider.get")) {
            if (arg >= max_rows) return null;
            const bit = @as(u8, 1) << @as(u3, @intCast(arg));
            if (std.mem.eql(u8, request.method, "provider.clear")) {
                self.present &= ~bit;
                self.data[arg] = 0;
                return .{ 1, 0, 0 };
            }
            return .{ @intFromBool(self.present & bit != 0), self.data[arg], 0 };
        }
        const prefix = "provider.set.";
        if (!std.mem.startsWith(u8, request.method, prefix)) return null;
        const index = request.method[prefix.len..];
        if (index.len != 1 or index[0] < '0' or index[0] >= '0' + max_rows) return null;
        const slot = index[0] - '0';
        self.present |= @as(u8, 1) << @as(u3, @intCast(slot));
        self.data[slot] = arg;
        return .{ 1, 0, 0 };
    }
};

pub const Provider = struct {
    table: ?raw.PulseUiDataV1 = null,
    id: u64 = 0,
    panel: u64 = 0,
    request_id: u64 = 0,
    request_page_size: u32 = max_rows,
    request_offset: usize = 0,
    revision: u64 = 1,
    published_revision: u64 = 0,
    bound: bool = false,
    active: bool = false,
    unresolved: bool = false,
    values: Values = .{},
    digest: Digest = @splat(0),
    owner: ?*anyopaque = null,
    gate: ?Gate = null,

    fn authorized(self: *const Provider) bool {
        return self.active and (if (self.gate) |gate| gate(self.owner orelse return false, self.digest) else false);
    }

    // Registration and binding deliberately remain separate: the caller owns
    // the surrounding native panel and revalidates after each host call.
    pub fn register(self: *Provider, host: host_mod.Host, panel: u64, digest: Digest, owner: *anyopaque, gate: Gate, values: Values) bool {
        if (self.table != null or panel == 0) return false;
        const t = host.sdk(.ui_data_v1) catch return false;
        const create = t.register_provider orelse return false;
        if (t.unregister_provider == null or t.bind == null or t.unbind == null or t.request == null or t.publish == null) return false;
        self.* = .{ .table = t, .panel = panel, .digest = digest, .owner = owner, .gate = gate, .values = values };
        var id: u64 = 0;
        host_mod.mapStatus(create(t.context, &onRequest, &onCancel, self, &id)) catch {
            self.* = .{};
            return false;
        };
        if (id == 0) {
            // A malformed success may have installed callbacks. Do not free
            // their userdata without a native ID proving retirement.
            self.unresolved = true;
            return false;
        }
        self.id = id;
        return true;
    }

    pub fn bind(self: *Provider) bool {
        const t = self.table orelse return false;
        if (self.id == 0 or self.bound) return false;
        var binding = std.mem.zeroes(raw.PulseUiDataBinding);
        binding.size = @sizeOf(raw.PulseUiDataBinding);
        binding.page_size = max_rows;
        host_mod.mapStatus(t.bind.?(t.context, self.panel, abi.view(node_id), self.id, &binding)) catch return false;
        self.bound = true;
        return true;
    }

    pub fn refresh(self: *Provider) bool {
        if (!self.authorized() or !self.bound) return false;
        const t = self.table orelse return false;
        host_mod.mapStatus(t.request.?(t.context, self.panel, abi.view(node_id), @intCast(raw.PULSE_UI_DATA_REFRESH))) catch return false;
        return self.authorized();
    }

    pub fn update(self: *Provider, values: Values) bool {
        if (!self.authorized()) return false;
        if (!std.meta.eql(self.values, values)) {
            if (self.revision == std.math.maxInt(u64)) return false;
            self.values = values;
            self.revision += 1;
        }
        if (self.published_revision == self.revision) return true;
        // A rejected publication leaves the desired revision dirty. A retry
        // with identical values must publish again, not report false success.
        if (self.request_id == 0 or self.request_offset != 0 or self.request_page_size < max_rows) return self.refresh();
        return self.publish(self.request_id, self.request_page_size, 0);
    }

    fn publish(self: *Provider, request: u64, page_size: u32, offset: usize) bool {
        const t = self.table orelse return false;
        if (!self.authorized() or request == 0 or self.request_id != request or page_size == 0 or page_size > 256 or offset >= max_rows) return false;
        var rows: [max_rows]raw.PulseUiModelRow = @splat(std.mem.zeroes(raw.PulseUiModelRow));
        var labels: [max_rows][48]u8 = undefined;
        var ids: [max_rows][16]u8 = undefined;
        var count: usize = 0;
        var next: ?usize = null;
        for (offset..max_rows) |slot| {
            if (self.values.present & (@as(u8, 1) << @as(u3, @intCast(slot))) == 0) continue;
            if (count == page_size) {
                next = slot;
                break;
            }
            const id = std.fmt.bufPrint(&ids[count], "slot-{d}", .{slot}) catch unreachable;
            const label = std.fmt.bufPrint(&labels[count], "Slot {d}: {d}", .{ slot, self.values.data[slot] }) catch unreachable;
            rows[count].size = @sizeOf(raw.PulseUiModelRow);
            rows[count].id = abi.view(id);
            rows[count].text = .{ .present = 1, .value = abi.view(label) };
            count += 1;
        }
        var revision: [24]u8 = undefined;
        var page = std.mem.zeroes(raw.PulseUiDataPage);
        page.size = @sizeOf(raw.PulseUiDataPage);
        page.status = @intCast(raw.PULSE_UI_DATA_READY);
        page.mode = @intCast(raw.PULSE_UI_DATA_SNAPSHOT);
        page.progress = 100;
        page.revision = abi.view(std.fmt.bufPrint(&revision, "{d}", .{self.revision}) catch unreachable);
        page.rows = if (count == 0) null else &rows;
        page.row_count = @intCast(count);
        var cursor: [32]u8 = undefined;
        if (next) |slot| page.next_cursor = abi.view(std.fmt.bufPrint(&cursor, "{d}:{d}", .{ self.revision, slot }) catch unreachable);
        const revision_sent = self.revision;
        host_mod.mapStatus(t.publish.?(t.context, request, &page)) catch |err| {
            if (err == error.State) self.request_id = 0;
            return false;
        };
        self.published_revision = revision_sent;
        return true;
    }

    fn cursorOffset(cursor: []const u8, revision: u64) ?usize {
        if (cursor.len == 0) return 0;
        if (cursor.len > 32) return null;
        var parts = std.mem.splitScalar(u8, cursor, ':');
        const rev = std.fmt.parseInt(u64, parts.next() orelse return null, 10) catch return null;
        const offset = std.fmt.parseInt(usize, parts.next() orelse return null, 10) catch return null;
        if (rev != revision or offset == 0 or offset >= max_rows or parts.next() != null) return null;
        var canonical: [32]u8 = undefined;
        const expected = std.fmt.bufPrint(&canonical, "{d}:{d}", .{ revision, offset }) catch return null;
        return if (std.mem.eql(u8, cursor, expected)) offset else null;
    }

    fn onRequest(user: ?*anyopaque, req: [*c]const raw.PulseUiDataRequest) callconv(.c) void {
        const self: *Provider = @ptrCast(@alignCast(user orelse return));
        if (!self.authorized() or req == null or req[0].size < @sizeOf(raw.PulseUiDataRequest) or req[0].provider != self.id or req[0].panel != self.panel or req[0].request == 0) return;
        if (!std.mem.eql(u8, abi.slice(req[0].node) orelse return, node_id)) return;
        self.request_id = req[0].request;
        self.request_page_size = req[0].page_size;
        const cursor = abi.slice(req[0].cursor) orelse @as([]const u8, "");
        if (cursorOffset(cursor, self.revision)) |offset| {
            self.request_offset = offset;
            if (self.publish(req[0].request, req[0].page_size, offset)) return;
        }
        // Explicit terminal error for unsupported paging or rejected snapshot.
        const t = self.table orelse return;
        var page = std.mem.zeroes(raw.PulseUiDataPage);
        page.size = @sizeOf(raw.PulseUiDataPage);
        page.status = @intCast(raw.PULSE_UI_DATA_ERROR);
        page.@"error" = abi.view("Provider page unavailable");
        _ = t.publish.?(t.context, req[0].request, &page);
        self.request_id = 0;
        self.published_revision = 0;
    }

    fn onCancel(user: ?*anyopaque, request: u64) callconv(.c) void {
        const self: *Provider = @ptrCast(@alignCast(user orelse return));
        if (request == self.request_id) self.request_id = 0;
    }

    pub fn retire(self: *Provider) bool {
        self.active = false;
        self.request_id = 0;
        if (self.unresolved) return false;
        const t = self.table orelse return true;
        if (self.bound) {
            host_mod.mapStatus(t.unbind.?(t.context, self.panel, abi.view(node_id))) catch |err| switch (err) {
                error.State => {},
                else => return false,
            };
            self.bound = false;
        }
        if (self.id != 0) {
            host_mod.mapStatus(t.unregister_provider.?(t.context, self.id)) catch |err| switch (err) {
                error.State => {},
                else => return false,
            };
        }
        self.* = .{};
        return true;
    }
};

test "provider values are bounded, preserve zero and reject foreign fields" {
    var values: Values = .{};
    try std.testing.expectEqual(@as([3]u32, .{ 0, 0, 0 }), values.call(.{ .seq = 1, .method = "provider.get", .arg = 7 }).?);
    try std.testing.expectEqual(@as([3]u32, .{ 1, 0, 0 }), values.call(.{ .seq = 2, .method = "provider.set.7", .arg = 0 }).?);
    try std.testing.expectEqual(@as([3]u32, .{ 1, 0, 0 }), values.call(.{ .seq = 3, .method = "provider.get", .arg = 7 }).?);
    try std.testing.expect(values.call(.{ .seq = 4, .method = "provider.set.8", .arg = 1 }) == null);
    try std.testing.expect(values.call(.{ .seq = 5, .method = "provider.set.00", .arg = 1 }) == null);
    _ = values.call(.{ .seq = 6, .method = "provider.clear", .arg = 7 }).?;
    try std.testing.expectEqual(@as(u8, 0), values.present);
}

const Fixture = struct {
    allowed: bool = true,
    published: u32 = 0,
    removed: u32 = 0,
    fail_remove: bool = false,
    fail_publish: bool = false,
    expected: u32 = 42,

    fn gate(user: *anyopaque, _: Digest) bool {
        const self: *Fixture = @ptrCast(@alignCast(user));
        return self.allowed;
    }
    fn publish(user: ?*anyopaque, id: u64, page: [*c]const raw.PulseUiDataPage) callconv(.c) abi.Status {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (page == null or id != 9 or page[0].row_count != 1 or page[0].rows == null) return abi.error_argument;
        var buf: [48]u8 = undefined;
        const expected = std.fmt.bufPrint(&buf, "Slot 0: {d}", .{self.expected}) catch return abi.error_argument;
        if (!std.mem.eql(u8, abi.slice(page[0].rows[0].text.value) orelse return abi.error_argument, expected)) return abi.error_argument;
        if (self.fail_publish) return abi.error_unavailable;
        self.published += 1;
        return abi.ok;
    }
    fn unbind(_: ?*anyopaque, _: u64, _: abi.StringView) callconv(.c) abi.Status {
        return abi.ok;
    }
    fn remove(user: ?*anyopaque, _: u64) callconv(.c) abi.Status {
        const self: *Fixture = @ptrCast(@alignCast(user orelse return abi.error_argument));
        if (self.fail_remove) return abi.error_unavailable;
        self.removed += 1;
        return abi.ok;
    }
};

test "native provider publishes only authorized snapshots and retains failed retirement" {
    var fixture: Fixture = .{};
    var table = std.mem.zeroes(raw.PulseUiDataV1);
    table.context = &fixture;
    table.publish = &Fixture.publish;
    table.unbind = &Fixture.unbind;
    table.unregister_provider = &Fixture.remove;
    var provider: Provider = .{ .table = table, .id = 2, .panel = 3, .bound = true, .active = true, .owner = &fixture, .gate = &Fixture.gate };
    _ = provider.values.call(.{ .seq = 1, .method = "provider.set.0", .arg = 42 }).?;
    var req = std.mem.zeroes(raw.PulseUiDataRequest);
    req.size = @sizeOf(raw.PulseUiDataRequest);
    req.provider = 2;
    req.panel = 3;
    req.node = abi.view(node_id);
    req.page_size = max_rows;
    req.request = 9;
    Provider.onRequest(&provider, &req);
    try std.testing.expectEqual(@as(u32, 1), fixture.published);
    Provider.onCancel(&provider, 8);
    try std.testing.expectEqual(@as(u64, 9), provider.request_id);
    Provider.onCancel(&provider, 9);
    try std.testing.expectEqual(@as(u64, 0), provider.request_id);
    fixture.allowed = false;
    Provider.onRequest(&provider, &req);
    try std.testing.expectEqual(@as(u32, 1), fixture.published);
    fixture.fail_remove = true;
    try std.testing.expect(!provider.retire());
    try std.testing.expect(!provider.active and provider.id == 2);
    fixture.fail_remove = false;
    try std.testing.expect(provider.retire());
    try std.testing.expectEqual(@as(u32, 1), fixture.removed);
    try std.testing.expectEqual(@as(u64, 0), provider.id);
}

test "failed native publication remains dirty and identical update retries" {
    var fixture: Fixture = .{};
    var table = std.mem.zeroes(raw.PulseUiDataV1);
    table.context = &fixture;
    table.publish = &Fixture.publish;
    var provider: Provider = .{ .table = table, .id = 2, .panel = 3, .bound = true, .active = true, .owner = &fixture, .gate = &Fixture.gate, .request_id = 9 };
    var values: Values = .{};
    _ = values.call(.{ .seq = 1, .method = "provider.set.0", .arg = 42 }).?;
    fixture.fail_publish = true;
    try std.testing.expect(!provider.update(values));
    const revision = provider.revision;
    try std.testing.expect(provider.published_revision != revision);
    fixture.fail_publish = false;
    try std.testing.expect(provider.update(values));
    try std.testing.expectEqual(revision, provider.published_revision);
    try std.testing.expectEqual(@as(u32, 1), fixture.published);
    try std.testing.expect(provider.update(values));
    try std.testing.expectEqual(@as(u32, 1), fixture.published);
}

test "page cursors are canonical, revision-bound and bounded" {
    try std.testing.expectEqual(@as(?usize, 0), Provider.cursorOffset("", 4));
    try std.testing.expectEqual(@as(?usize, 7), Provider.cursorOffset("4:7", 4));
    try std.testing.expect(Provider.cursorOffset("3:7", 4) == null);
    try std.testing.expect(Provider.cursorOffset("4:8", 4) == null);
    try std.testing.expect(Provider.cursorOffset("4:01", 4) == null);
    try std.testing.expect(Provider.cursorOffset("4:0", 4) == null);
}

test "native provider publishes one-row pages with matching revision" {
    const PageFixture = struct {
        count: usize = 0,

        fn gate(_: *anyopaque, _: Digest) bool {
            return true;
        }
        fn publish(user: ?*anyopaque, id: u64, page: [*c]const raw.PulseUiDataPage) callconv(.c) abi.Status {
            const self: *@This() = @ptrCast(@alignCast(user orelse return abi.error_argument));
            if (page == null or page[0].row_count != 1 or page[0].rows == null or self.count > 1) return abi.error_argument;
            const row_id: []const u8 = if (self.count == 0) "slot-0" else "slot-2";
            const cursor: []const u8 = if (self.count == 0) "1:2" else "";
            if (id != 9 + self.count or !std.mem.eql(u8, abi.slice(page[0].rows[0].id) orelse return abi.error_argument, row_id)) return abi.error_argument;
            if (!std.mem.eql(u8, abi.slice(page[0].next_cursor) orelse @as([]const u8, ""), cursor)) return abi.error_argument;
            if (!std.mem.eql(u8, abi.slice(page[0].revision) orelse return abi.error_argument, "1")) return abi.error_argument;
            self.count += 1;
            return abi.ok;
        }
    };
    var fixture: PageFixture = .{};
    var table = std.mem.zeroes(raw.PulseUiDataV1);
    table.context = &fixture;
    table.publish = &PageFixture.publish;
    var provider: Provider = .{ .table = table, .id = 2, .panel = 3, .bound = true, .active = true, .owner = &fixture, .gate = &PageFixture.gate };
    _ = provider.values.call(.{ .seq = 1, .method = "provider.set.0", .arg = 42 }).?;
    _ = provider.values.call(.{ .seq = 2, .method = "provider.set.2", .arg = 7 }).?;
    var req = std.mem.zeroes(raw.PulseUiDataRequest);
    req.size = @sizeOf(raw.PulseUiDataRequest);
    req.provider = 2;
    req.panel = 3;
    req.node = abi.view(node_id);
    req.page_size = 1;
    req.request = 9;
    Provider.onRequest(&provider, &req);
    try std.testing.expectEqual(@as(usize, 1), fixture.count);
    Provider.onCancel(&provider, 9);
    req.request = 10;
    req.cursor = abi.view("1:2");
    Provider.onRequest(&provider, &req);
    try std.testing.expectEqual(@as(usize, 2), fixture.count);
}
