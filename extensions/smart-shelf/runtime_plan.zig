//! Runtime wire contract; independent of Lua and native process APIs.
const std = @import("std");
const runtime_net = @import("runtime_net.zig");
const runtime_peer = @import("runtime_peer.zig");
pub const max_steps = 4;
pub const max_output = 512;
pub const max_source = 4096;
pub const max_island_badge = 48;
pub const max_island_detail = 96;
pub const Step = enum(u3) { copy_path, copy_name, select_next, refresh, reveal, search };
pub const names = [_][]const u8{ "copy.path", "copy.name", "select.next", "refresh.none", "reveal.path", "search.name" };

pub fn token(s: []const u8) ?Step {
    for (names, 0..) |name, i| {
        if (std.mem.eql(u8, name, s)) return @fromBackingInt(@intCast(i));
    }
    return null;
}
pub fn bit(step: Step) u32 {
    return @as(u32, 1) << @as(u5, @intCast(@backingInt(step)));
}
// Additional SDK permissions are not plan steps. The worker and owner
// independently enforce this separation.
pub const storage_session: u32 = 1 << 6;
pub const events_tray: u32 = 1 << 7;
pub const session_caps = storage_session | events_tray;
pub const storage_persist: u32 = 1 << 8;
pub const commands_register: u32 = 1 << 9;
pub const ui_panel: u32 = 1 << 10;
pub const ui_settings: u32 = 1 << 11;
pub const ui_statusbar: u32 = 1 << 12;
pub const ui_data: u32 = 1 << 13;
pub const preview_register: u32 = 1 << 18;
pub const columns_register: u32 = 1 << 19;
pub const badges_register: u32 = 1 << 20;
pub const vfs_mount: u32 = 1 << 21;
pub const vfs_write: u32 = 1 << 22;
pub const island_widget: u32 = 1 << 23;
pub const island_image: u32 = 1 << 24;
pub const worker_provider_caps = preview_register | columns_register | badges_register | vfs_mount;
pub const writable_caps = vfs_write;
pub const surface_caps = commands_register | ui_panel | ui_settings | ui_statusbar | ui_data | worker_provider_caps | writable_caps;
pub const file_read: u32 = 1 << 14;
pub const network_https: u32 = 1 << 15;
pub const peer_listen: u32 = 1 << 16;
pub const peer_connect: u32 = 1 << 17;
pub const runtime_caps = session_caps | storage_persist | surface_caps | file_read | network_https | peer_listen | peer_connect | island_widget | island_image;

pub fn peerChannel(permissions: []const u8, listen: bool) ?[]const u8 {
    var items = std.mem.splitScalar(u8, permissions, ',');
    while (items.next()) |item| {
        if (runtime_peer.permissionChannel(item, if (listen) runtime_peer.listen_prefix else runtime_peer.connect_prefix)) |name| return name;
    }
    return null;
}

pub fn networkHost(permissions: []const u8) ?[]const u8 {
    var items = std.mem.splitScalar(u8, permissions, ',');
    while (items.next()) |item| {
        if (runtime_net.permissionHost(item)) |host| return host;
    }
    return null;
}
const step_mask: u32 = (@as(u32, 1) << names.len) - 1;
pub fn validMask(mask: u32) bool {
    return mask != 0 and mask & ~(step_mask | runtime_caps) == 0 and (mask & vfs_write == 0 or mask & vfs_mount != 0);
}
pub fn maskFromText(s: []const u8) !u32 {
    var it = std.mem.splitScalar(u8, s, ',');
    var mask: u32 = 0;
    while (it.next()) |item| {
        const flag = if (token(item)) |step| bit(step) else if (std.mem.eql(u8, item, "storage.session")) storage_session else if (std.mem.eql(u8, item, "events.tray")) events_tray else if (std.mem.eql(u8, item, "storage.persist")) storage_persist else if (std.mem.eql(u8, item, "commands.register")) commands_register else if (std.mem.eql(u8, item, "ui.panel")) ui_panel else if (std.mem.eql(u8, item, "ui.settings")) ui_settings else if (std.mem.eql(u8, item, "ui.statusbar")) ui_statusbar else if (std.mem.eql(u8, item, "ui.data")) ui_data else if (std.mem.eql(u8, item, "preview.register")) preview_register else if (std.mem.eql(u8, item, "columns.register")) columns_register else if (std.mem.eql(u8, item, "badges.register")) badges_register else if (std.mem.eql(u8, item, "vfs.write")) vfs_write else if (std.mem.eql(u8, item, "vfs.mount")) vfs_mount else if (std.mem.eql(u8, item, "island.widget")) island_widget else if (std.mem.eql(u8, item, "island.image")) island_image else if (std.mem.eql(u8, item, "file.read")) file_read else if (runtime_net.permissionHost(item) != null) network_https else if (runtime_peer.permissionChannel(item, runtime_peer.listen_prefix) != null) peer_listen else if (runtime_peer.permissionChannel(item, runtime_peer.connect_prefix) != null) peer_connect else return error.InvalidPlan;
        if (mask & flag != 0) return error.InvalidPlan;
        mask |= flag;
    }
    if (!validMask(mask)) return error.InvalidPlan;
    return mask;
}
pub fn parseDigest(s: []const u8) ![32]u8 {
    if (s.len != 64) return error.InvalidDigest;
    var out: [32]u8 = undefined;
    for (&out, 0..) |*b, j| {
        const pair = s[j * 2 ..][0..2];
        for (pair) |ch| {
            if (!((ch >= '0' and ch <= '9') or (ch >= 'a' and ch <= 'f'))) return error.InvalidDigest;
        }
        b.* = std.fmt.parseInt(u8, pair, 16) catch return error.InvalidDigest;
    }
    return out;
}
fn validText(s: []const u8, max_len: usize) bool {
    if (s.len == 0 or s.len > max_len or !std.unicode.utf8ValidateSlice(s)) return false;
    for (s) |ch| {
        if (ch < 32 or ch == 127) return false;
    }
    return true;
}
fn parseHexRgb(s: []const u8) ?u32 {
    if (s.len != 6) return null;
    for (s) |ch| {
        if (!((ch >= '0' and ch <= '9') or (ch >= 'A' and ch <= 'F') or (ch >= 'a' and ch <= 'f'))) return null;
    }
    const rgb = std.fmt.parseInt(u32, s, 16) catch return null;
    return rgb & 0x00FFFFFF;
}
pub const Plan = struct {
    steps: [max_steps]Step = undefined,
    len: usize = 0,
    island_set: bool = false,
    island_clear: bool = false,
    island_badge: [max_island_badge]u8 = @splat(0),
    island_badge_len: usize = 0,
    island_detail: [max_island_detail]u8 = @splat(0),
    island_detail_len: usize = 0,
    island_progress: i32 = -1,
    island_accent_set: bool = false,
    island_accent: u32 = 0,
    island_image_set: bool = false,
    island_image_slot: u32 = 0,
    island_refresh_set: bool = false,
    island_refresh_sec: u32 = 0,

    pub fn islandBadge(self: *const Plan) []const u8 {
        return self.island_badge[0..self.island_badge_len];
    }

    pub fn islandDetail(self: *const Plan) []const u8 {
        return self.island_detail[0..self.island_detail_len];
    }

    pub fn decode(bytes: []const u8, mask: u32) !Plan {
        if (bytes.len > max_output or !validMask(mask) or !std.mem.endsWith(u8, bytes, "\n")) return error.InvalidPlan;
        var lines = std.mem.splitScalar(u8, bytes, '\n');
        if (!std.mem.eql(u8, lines.next() orelse return error.InvalidPlan, "PULSE-SHELF-RUNTIME-RESULT/1")) return error.InvalidPlan;
        var p: Plan = .{};
        var used: u32 = 0;
        var last_only = false;
        while (lines.next()) |line| {
            if (line.len == 0) {
                if (lines.next() != null) return error.InvalidPlan;
                return p;
            }
            if (std.mem.eql(u8, line, "island.clear")) {
                if ((mask & island_widget) == 0 or p.island_clear or p.island_set or p.island_image_set or p.island_refresh_set) return error.InvalidPlan;
                p.island_clear = true;
                continue;
            }
            if (std.mem.startsWith(u8, line, "island.badge=")) {
                const value = line["island.badge=".len..];
                if ((mask & island_widget) == 0 or p.island_clear or p.island_badge_len != 0 or !validText(value, max_island_badge)) return error.InvalidPlan;
                @memcpy(p.island_badge[0..value.len], value);
                p.island_badge_len = value.len;
                p.island_set = true;
                continue;
            }
            if (std.mem.startsWith(u8, line, "island.detail=")) {
                const value = line["island.detail=".len..];
                if ((mask & island_widget) == 0 or p.island_clear or p.island_detail_len != 0 or !validText(value, max_island_detail)) return error.InvalidPlan;
                @memcpy(p.island_detail[0..value.len], value);
                p.island_detail_len = value.len;
                p.island_set = true;
                continue;
            }
            if (std.mem.startsWith(u8, line, "island.progress=")) {
                const value = line["island.progress=".len..];
                if ((mask & island_widget) == 0 or p.island_clear or p.island_progress >= 0) return error.InvalidPlan;
                const pv = std.fmt.parseInt(i32, value, 10) catch return error.InvalidPlan;
                if (pv < 0 or pv > 100) return error.InvalidPlan;
                p.island_progress = pv;
                p.island_set = true;
                continue;
            }
            if (std.mem.startsWith(u8, line, "island.accent=")) {
                const value = line["island.accent=".len..];
                if ((mask & island_widget) == 0 or p.island_clear or p.island_accent_set) return error.InvalidPlan;
                p.island_accent = parseHexRgb(value) orelse return error.InvalidPlan;
                p.island_accent_set = true;
                p.island_set = true;
                continue;
            }
            if (std.mem.startsWith(u8, line, "island.image=")) {
                const value = line["island.image=".len..];
                if ((mask & island_image) == 0 or p.island_clear or p.island_image_set) return error.InvalidPlan;
                const slot = std.fmt.parseInt(u32, value, 10) catch return error.InvalidPlan;
                if (slot > 4) return error.InvalidPlan;
                p.island_image_slot = slot;
                p.island_image_set = true;
                continue;
            }
            if (std.mem.startsWith(u8, line, "island.refresh=")) {
                const value = line["island.refresh=".len..];
                if ((mask & island_widget) == 0 or p.island_clear or p.island_refresh_set) return error.InvalidPlan;
                const sec = std.fmt.parseInt(u32, value, 10) catch return error.InvalidPlan;
                if (sec != 0 and (sec < 10 or sec > 3600)) return error.InvalidPlan;
                p.island_refresh_sec = sec;
                p.island_refresh_set = true;
                continue;
            }
            const step = token(line) orelse return error.InvalidPlan;
            if (last_only or p.len >= max_steps or (mask & bit(step)) == 0 or (used & bit(step)) != 0) return error.InvalidPlan;
            used |= bit(step);
            p.steps[p.len] = step;
            p.len += 1;
            // Context-changing or submitted operations must be last.
            last_only = step != .copy_path and step != .copy_name;
        }
        return error.InvalidPlan;
    }
};

test "owner independently rejects escalation, repeats, trailing bytes and context changes" {
    const header = "PULSE-SHELF-RUNTIME-RESULT/1\n";
    const mask = try maskFromText("copy.path,copy.name,refresh.none");
    const valid = try Plan.decode(header ++ "copy.name\nrefresh.none\n", mask);
    try std.testing.expectEqual(@as(usize, 2), valid.len);
    try std.testing.expectEqual(Step.copy_name, valid.steps[0]);
    try std.testing.expectEqual(@as(usize, 0), (try Plan.decode(header, mask)).len);
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "select.next\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "copy.path\ncopy.path\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "refresh.none\ncopy.name\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "copy.name\n\n", mask));
    try std.testing.expectError(error.InvalidPlan, maskFromText("copy.path,copy.path"));
    try std.testing.expectError(error.InvalidDigest, parseDigest("0000"));
}

test "session permission bits never become plan steps" {
    const mask = try maskFromText("storage.session,events.tray");
    try std.testing.expectEqual(session_caps, mask);
    const header = "PULSE-SHELF-RUNTIME-RESULT/1\n";
    try std.testing.expectEqual(@as(usize, 0), (try Plan.decode(header, mask)).len);
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "storage.session\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "copy.path\n", mask));
    try std.testing.expectError(error.InvalidPlan, maskFromText("events.tray,events.tray"));
    try std.testing.expect(!validMask(1 << 25));
    try std.testing.expectEqual(peer_listen | peer_connect, try maskFromText("peer.listen.shelf,peer.connect.share"));
    try std.testing.expectError(error.InvalidPlan, maskFromText("peer.listen.shelf,peer.listen.other"));
    try std.testing.expectError(error.InvalidPlan, maskFromText("peer.connect.../x"));
    try std.testing.expectEqual(network_https, try maskFromText("network.https.example.com"));
    try std.testing.expectError(error.InvalidPlan, maskFromText("network.https.example.com,network.https.other.com"));
    try std.testing.expectError(error.InvalidPlan, maskFromText("network.https.example.com/hidden"));
    try std.testing.expectEqual(file_read, try maskFromText("file.read"));
    try std.testing.expectEqual(surface_caps, try maskFromText("commands.register,ui.panel,ui.settings,ui.statusbar,ui.data,preview.register,columns.register,badges.register,vfs.mount,vfs.write"));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "commands.register\n", commands_register));
    try std.testing.expectEqual(worker_provider_caps, try maskFromText("preview.register,columns.register,badges.register,vfs.mount"));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "vfs.mount\n", vfs_mount));
    try std.testing.expectError(error.InvalidPlan, maskFromText("vfs.write"));
    try std.testing.expectEqual(vfs_mount | vfs_write, try maskFromText("vfs.mount,vfs.write"));
    try std.testing.expectEqual(storage_persist, try maskFromText("storage.persist"));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "storage.persist\n", storage_persist));
    const iw = try maskFromText("island.widget,island.image");
    try std.testing.expectEqual(island_widget | island_image, iw);
    const decoded = try Plan.decode(header ++ "island.badge=专注中\nisland.detail=距离休息 12 分钟\nisland.progress=75\nisland.accent=4FC3F7\nisland.image=2\nisland.refresh=60\n", iw);
    try std.testing.expect(decoded.island_set and !decoded.island_clear);
    try std.testing.expectEqualStrings("专注中", decoded.islandBadge());
    try std.testing.expectEqualStrings("距离休息 12 分钟", decoded.islandDetail());
    try std.testing.expectEqual(@as(i32, 75), decoded.island_progress);
    try std.testing.expect(decoded.island_accent_set and decoded.island_accent == 0x4FC3F7);
    try std.testing.expect(decoded.island_image_set and decoded.island_image_slot == 2);
    try std.testing.expect(decoded.island_refresh_set and decoded.island_refresh_sec == 60);
    const cleared = try Plan.decode(header ++ "island.clear\n", iw);
    try std.testing.expect(cleared.island_clear and !cleared.island_set);
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "island.badge=NoGrant\n", mask));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "island.image=1\n", island_widget));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "island.image=5\n", iw));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "island.progress=101\n", iw));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "island.refresh=5\n", iw));
    try std.testing.expectError(error.InvalidPlan, Plan.decode(header ++ "island.badge=Bad\x07Text\n", iw));
}
