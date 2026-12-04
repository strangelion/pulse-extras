//! Bounded declaration SDK 1. Definitions are inert; grants are local and digest-bound.
const std = @import("std");
const runtime_plan = @import("runtime_plan.zig");
pub const max_actions = 24;
pub const max_record = 4096;
pub const scan_capacity = 1 + max_actions * (max_record + 1);
pub const max_directory = 2048;
pub const Digest = [32]u8;
pub const Operation = enum { copy, select, refresh, context_copy, collect, reveal, search, lua_runtime };
pub const Argument = enum { path, name, next, none, directory, selection_path };
pub const Permission = enum { clipboard_write, tray_selection, tray_read, context_clipboard, context_tray_collect, host_reveal, host_search, lua_plan };
pub const Result = enum { completed, refused, failed, submitted };
pub const sdk_version: u32 = 1;

pub fn validId(id: []const u8) bool {
    if (id.len < 6 or id.len > 64 or !std.mem.startsWith(u8, id, "user.")) return false;
    for (id[5..]) |c| {
        if (!((c >= 'a' and c <= 'z') or (c >= '0' and c <= '9') or c == '_' or c == '-' or c == '.')) return false;
    }
    return id[id.len - 1] != '.' and std.mem.indexOf(u8, id, "..") == null;
}
pub fn textValid(value: []const u8, max: usize, empty: bool) bool {
    if ((!empty and value.len == 0) or value.len > max or !std.unicode.utf8ValidateSlice(value)) return false;
    for (value) |ch| {
        if (ch < 32 or ch == 127) return false;
    }
    return true;
}
fn line(lines: *std.mem.SplitIterator(u8, .scalar)) ![]const u8 {
    return std.mem.trimEnd(u8, lines.next() orelse return error.InvalidManifest, "\r");
}
fn field(dest: []u8, value: []const u8) !void {
    if (!textValid(value, dest.len - 1, false)) return error.InvalidManifest;
    @memset(dest, 0);
    @memcpy(dest[0..value.len], value);
}

pub const Entry = struct {
    id: [65]u8 = @splat(0),
    title: [65]u8 = @splat(0),
    description: [129]u8 = @splat(0),
    category: [33]u8 = @splat(0),
    icon: [17]u8 = @splat(0),
    revision: u32 = 1,
    operation: Operation = .refresh,
    argument: Argument = .none,
    permission: Permission = .tray_read,
    digest: Digest = @splat(0),
    raw: [max_record]u8 = undefined,
    raw_len: usize = 0,
    lua_mask: u32 = 0,
    lua_rpc: bool = false,
    lua_worker_auto: bool = false,
    lua_source_offset: usize = 0,
    lua_worker: Digest = @splat(0),
    lua_worker_text: [65]u8 = @splat(0),
    lua_allowed: [576]u8 = @splat(0),

    pub fn luaSource(self: *const Entry) []const u8 {
        return self.raw[self.lua_source_offset..self.raw_len];
    }

    pub fn idText(self: *const Entry) []const u8 {
        return std.mem.sliceTo(&self.id, 0);
    }
    pub fn titleText(self: *const Entry) []const u8 {
        return std.mem.sliceTo(&self.title, 0);
    }
    pub fn descriptionText(self: *const Entry) []const u8 {
        return std.mem.sliceTo(&self.description, 0);
    }
    pub fn categoryText(self: *const Entry) []const u8 {
        return std.mem.sliceTo(&self.category, 0);
    }
    pub fn iconText(self: *const Entry) []const u8 {
        return std.mem.sliceTo(&self.icon, 0);
    }
    pub fn baseId(self: *const Entry) []const u8 {
        return switch (self.operation) {
            .copy => "shelf.copy_path",
            .select => "shelf.select_next",
            .refresh => "shelf.refresh",
            .reveal, .search => "shelf.copy_path",
            .context_copy, .collect, .lua_runtime => "",
        };
    }
    pub fn matches(self: *const Entry, query: []const u8) bool {
        return query.len == 0 or std.mem.indexOf(u8, self.idText(), query) != null or std.mem.indexOf(u8, self.titleText(), query) != null or std.mem.indexOf(u8, self.categoryText(), query) != null;
    }

    fn parseLuaHeaderScript(bytes: []const u8, header: []const u8, source: []const u8) !Entry {
        const prefix = "-- @pulse-shelf ";
        if (!std.mem.startsWith(u8, header, prefix)) return error.InvalidManifest;
        var e: Entry = .{};
        e.revision = 1;
        try field(&e.category, "Lua");
        try field(&e.icon, "none");
        var has_id = false;
        var has_title = false;
        var has_desc = false;
        var has_perm = false;
        var has_worker = false;
        var want_rpc = false;

        var rest = std.mem.trim(u8, header[prefix.len..], " \t");
        while (rest.len > 0) {
            const eq = std.mem.indexOfScalar(u8, rest, '=') orelse return error.InvalidManifest;
            const key = rest[0..eq];
            var after = rest[eq + 1 ..];
            var val: []const u8 = "";
            if (after.len > 0 and after[0] == '"') {
                after = after[1..];
                const close = std.mem.indexOfScalar(u8, after, '"') orelse return error.InvalidManifest;
                val = after[0..close];
                rest = std.mem.trimStart(u8, after[close + 1 ..], " \t");
            } else {
                const sp = std.mem.indexOfAny(u8, after, " \t") orelse after.len;
                val = after[0..sp];
                rest = std.mem.trimStart(u8, after[sp..], " \t");
            }
            if (std.mem.eql(u8, key, "id")) {
                if (has_id or !validId(val)) return error.InvalidManifest;
                try field(&e.id, val);
                has_id = true;
            } else if (std.mem.eql(u8, key, "title")) {
                if (has_title) return error.InvalidManifest;
                try field(&e.title, val);
                has_title = true;
            } else if (std.mem.eql(u8, key, "desc")) {
                if (has_desc) return error.InvalidManifest;
                try field(&e.description, val);
                has_desc = true;
            } else if (std.mem.eql(u8, key, "cat")) {
                try field(&e.category, val);
            } else if (std.mem.eql(u8, key, "perm")) {
                if (has_perm) return error.InvalidManifest;
                try field(&e.lua_allowed, val);
                e.lua_mask = runtime_plan.maskFromText(val) catch return error.InvalidManifest;
                has_perm = true;
            } else if (std.mem.eql(u8, key, "worker")) {
                if (has_worker) return error.InvalidManifest;
                try field(&e.lua_worker_text, val);
                e.lua_worker = runtime_plan.parseDigest(val) catch return error.InvalidManifest;
                has_worker = true;
            } else if (std.mem.eql(u8, key, "rpc")) {
                want_rpc = std.mem.eql(u8, val, "1") or std.mem.eql(u8, val, "true");
            } else return error.InvalidManifest;
        }
        if (!has_id or !has_title or !has_perm) return error.InvalidManifest;
        if (!has_desc) try field(&e.description, e.titleText());
        if (!has_worker) {
            e.lua_worker_auto = true;
            try field(&e.lua_worker_text, "auto");
        }
        if (source.len == 0 or source.len > runtime_plan.max_source or !std.unicode.utf8ValidateSlice(source) or std.mem.indexOfScalar(u8, source, 0) != null) return error.InvalidManifest;
        const needs_rpc = (e.lua_mask & (runtime_plan.runtime_caps & ~(runtime_plan.island_widget | runtime_plan.island_image))) != 0;
        e.lua_rpc = want_rpc or needs_rpc;
        e.operation = .lua_runtime;
        e.argument = .none;
        e.permission = .lua_plan;
        e.lua_source_offset = bytes.len - source.len;
        std.crypto.hash.sha2.Sha256.hash(bytes, &e.digest, .{});
        @memcpy(e.raw[0..bytes.len], bytes);
        e.raw_len = bytes.len;
        return e;
    }

    pub fn parse(bytes: []const u8) !Entry {
        if (bytes.len == 0 or bytes.len > max_record) return error.InvalidManifest;
        var lines = std.mem.splitScalar(u8, bytes, '\n');
        const header = try line(&lines);
        if (std.mem.startsWith(u8, header, "-- @pulse-shelf ")) {
            return parseLuaHeaderScript(bytes, header, lines.rest());
        }
        const rpc = std.mem.eql(u8, header, "PULSE-SHELF-LUA/2");
        const runtime = rpc or std.mem.eql(u8, header, "PULSE-SHELF-LUA/1");
        if (!runtime and !std.mem.eql(u8, header, "PULSE-SHELF-CUSTOM/1")) return error.InvalidManifest;
        var e: Entry = .{};
        const id = try line(&lines);
        if (!validId(id)) return error.InvalidManifest;
        try field(&e.id, id);
        e.revision = std.fmt.parseInt(u32, try line(&lines), 10) catch return error.InvalidManifest;
        if (e.revision == 0) return error.InvalidManifest;
        try field(&e.title, try line(&lines));
        try field(&e.description, try line(&lines));
        try field(&e.category, try line(&lines));
        try field(&e.icon, try line(&lines));
        if (!std.mem.eql(u8, e.iconText(), "copy") and !std.mem.eql(u8, e.iconText(), "cycle") and !std.mem.eql(u8, e.iconText(), "refresh") and !std.mem.eql(u8, e.iconText(), "none")) return error.InvalidManifest;
        if (runtime) {
            const allowed = try line(&lines);
            try field(&e.lua_allowed, allowed);
            e.lua_mask = runtime_plan.maskFromText(allowed) catch return error.InvalidManifest;
            if (!rpc and (e.lua_mask & (runtime_plan.runtime_caps & ~(runtime_plan.island_widget | runtime_plan.island_image))) != 0) return error.InvalidManifest;
            const worker = try line(&lines);
            try field(&e.lua_worker_text, worker);
            e.lua_worker = runtime_plan.parseDigest(worker) catch return error.InvalidManifest;
            const source = lines.rest();
            if (source.len == 0 or source.len > runtime_plan.max_source or !std.unicode.utf8ValidateSlice(source) or std.mem.indexOfScalar(u8, source, 0) != null) return error.InvalidManifest;
            e.lua_rpc = rpc;
            e.operation = .lua_runtime;
            e.argument = .none;
            e.permission = .lua_plan;
            e.lua_source_offset = bytes.len - source.len;
        } else {
            e.operation = std.meta.stringToEnum(Operation, try line(&lines)) orelse return error.InvalidManifest;
            e.argument = std.meta.stringToEnum(Argument, try line(&lines)) orelse return error.InvalidManifest;
            e.permission = std.meta.stringToEnum(Permission, try line(&lines)) orelse return error.InvalidManifest;
            switch (e.operation) {
                .copy => if ((e.argument != .path and e.argument != .name) or e.permission != .clipboard_write) return error.InvalidManifest,
                .select => if (e.argument != .next or e.permission != .tray_selection) return error.InvalidManifest,
                .refresh => if (e.argument != .none or e.permission != .tray_read) return error.InvalidManifest,
                .context_copy => if ((e.argument != .directory and e.argument != .selection_path) or e.permission != .context_clipboard) return error.InvalidManifest,
                .collect => if (e.argument != .selection_path or e.permission != .context_tray_collect) return error.InvalidManifest,
                .reveal => if (e.argument != .path or e.permission != .host_reveal) return error.InvalidManifest,
                .search => if (e.argument != .name or e.permission != .host_search) return error.InvalidManifest,
                .lua_runtime => return error.InvalidManifest,
            }
            if (lines.next()) |tail| {
                if (tail.len != 0 or lines.next() != null) return error.InvalidManifest;
            }
        }
        std.crypto.hash.sha2.Sha256.hash(bytes, &e.digest, .{});
        @memcpy(e.raw[0..bytes.len], bytes);
        e.raw_len = bytes.len;
        return e;
    }
};
pub const Catalog = struct {
    entries: [max_actions]Entry = undefined,
    count: usize = 0,
    ready: bool = false,

    pub fn find(self: *const Catalog, id: []const u8) ?*const Entry {
        if (!self.ready) return null;
        for (self.entries[0..self.count]) |*e| {
            if (std.mem.eql(u8, e.idText(), id)) return e;
        }
        return null;
    }
    pub fn load(self: *Catalog, bytes: []const u8) !void {
        self.ready = false;
        self.count = 0;
        errdefer self.count = 0;
        if (bytes.len == 0 or bytes.len > scan_capacity or bytes[0] != 1) return error.InvalidManifest;
        var pos: usize = 1;
        while (pos < bytes.len) {
            const end = std.mem.indexOfScalar(u8, bytes[pos..], 0) orelse return error.InvalidManifest;
            const e = try Entry.parse(bytes[pos .. pos + end]);
            pos += end + 1;
            if (self.count >= max_actions) return error.InvalidManifest;
            var at: usize = 0;
            while (at < self.count and std.mem.order(u8, self.entries[at].idText(), e.idText()) == .lt) : (at += 1) {}
            if (at < self.count and std.mem.eql(u8, self.entries[at].idText(), e.idText())) return error.DuplicateId;
            var j = self.count;
            while (j > at) : (j -= 1) self.entries[j] = self.entries[j - 1];
            self.entries[at] = e;
            self.count += 1;
        }
        self.ready = true;
    }
};

pub const Grant = struct { digest: Digest, enabled: bool };
pub const Prefs = struct {
    directory: [max_directory]u8 = undefined,
    directory_len: usize = 0,
    grants: [max_actions]Grant = undefined,
    count: usize = 0,

    pub fn path(self: *const Prefs) []const u8 {
        return self.directory[0..self.directory_len];
    }
    pub fn choose(self: *Prefs, dir: []const u8) bool {
        if (!textValid(dir, max_directory, false)) return false;
        if (!std.mem.eql(u8, self.path(), dir)) self.count = 0;
        @memcpy(self.directory[0..dir.len], dir);
        self.directory_len = dir.len;
        return true;
    }
    pub fn index(self: *const Prefs, digest: Digest) ?usize {
        for (self.grants[0..self.count], 0..) |g, j| {
            if (std.mem.eql(u8, &g.digest, &digest)) return j;
        }
        return null;
    }
    pub fn enabled(self: *const Prefs, digest: Digest) bool {
        return if (self.index(digest)) |j| self.grants[j].enabled else false;
    }
    pub fn authorize(self: *Prefs, digest: Digest) bool {
        if (self.index(digest) != null) return true;
        if (self.count >= max_actions) return false;
        self.grants[self.count] = .{ .digest = digest, .enabled = true };
        self.count += 1;
        return true;
    }
    pub fn revoke(self: *Prefs, digest: Digest) void {
        const j = self.index(digest) orelse return;
        self.count -= 1;
        self.grants[j] = self.grants[self.count];
    }
    pub fn prune(self: *Prefs, actions: *const Catalog) void {
        if (!actions.ready) return;
        var j: usize = 0;
        while (j < self.count) {
            var found = false;
            for (actions.entries[0..actions.count]) |*e| {
                if (std.mem.eql(u8, &e.digest, &self.grants[j].digest)) {
                    found = true;
                    break;
                }
            }
            if (found) j += 1 else self.revoke(self.grants[j].digest);
        }
    }
    pub fn encode(self: *const Prefs, out: []u8) ![]const u8 {
        const len = 6 + self.directory_len + self.count * 33;
        if (out.len < len or self.directory_len > max_directory or self.count > max_actions) return error.InvalidPrefs;
        @memcpy(out[0..4], "PSA1");
        out[4] = @truncate(self.directory_len);
        out[5] = @truncate(self.directory_len >> 8);
        @memcpy(out[6 .. 6 + self.directory_len], self.path());
        var pos = 6 + self.directory_len;
        for (self.grants[0..self.count]) |g| {
            @memcpy(out[pos .. pos + 32], &g.digest);
            out[pos + 32] = @intFromBool(g.enabled);
            pos += 33;
        }
        return out[0..pos];
    }
    pub fn decode(self: *Prefs, bytes: []const u8) !void {
        self.directory_len = 0;
        self.count = 0;
        errdefer {
            self.directory_len = 0;
            self.count = 0;
        }
        if (bytes.len < 6 or !std.mem.eql(u8, bytes[0..4], "PSA1")) return error.InvalidPrefs;
        const n = @as(usize, bytes[4]) | (@as(usize, bytes[5]) << 8);
        if (n > max_directory or n > bytes.len - 6 or (bytes.len - 6 - n) % 33 != 0 or (bytes.len - 6 - n) / 33 > max_actions) return error.InvalidPrefs;
        if (n != 0 and !self.choose(bytes[6 .. 6 + n])) return error.InvalidPrefs;
        var pos = 6 + n;
        while (pos < bytes.len) : (pos += 33) {
            const digest: Digest = bytes[pos..][0..32].*;
            if (bytes[pos + 32] > 1 or self.index(digest) != null or n == 0) return error.InvalidPrefs;
            if (!self.authorize(digest)) return error.InvalidPrefs;
            self.grants[self.count - 1].enabled = bytes[pos + 32] == 1;
        }
    }
};
const example = "PULSE-SHELF-CUSTOM/1\nuser.copy-name\n1\nCopy name\nCopy display name\nTray\ncopy\ncopy\nname\nclipboard_write\n";
test "manifest rejects mismatched permission and namespace" {
    const e = try Entry.parse(example);
    try std.testing.expectEqualStrings("user.copy-name", e.idText());
    try std.testing.expectEqual(Argument.name, e.argument);
    try std.testing.expectError(error.InvalidManifest, Entry.parse("PULSE-SHELF-CUSTOM/1\nuser.x\n1\nx\nx\nx\nnone\ncopy\npath\ntray_read\n"));
    try std.testing.expect(!validId("shelf.refresh"));
    try std.testing.expect(!validId("user..x"));
}
test "duplicate catalog fails closed and revision changes invalidate grant" {
    const c = try std.testing.allocator.create(Catalog);
    defer std.testing.allocator.destroy(c);
    c.* = .{};
    try c.load("\x01" ++ example ++ "\x00");
    const first = c.find("user.copy-name").?.digest;
    var prefs: Prefs = .{};
    try std.testing.expect(prefs.choose("C:\\actions"));
    try std.testing.expect(prefs.authorize(first));
    try c.load("\x01PULSE-SHELF-CUSTOM/1\nuser.copy-name\n2\nCopy name\nCopy display name\nTray\ncopy\ncopy\nname\nclipboard_write\n\x00");
    try std.testing.expect(!prefs.enabled(c.find("user.copy-name").?.digest));
    prefs.prune(c);
    try std.testing.expectEqual(@as(usize, 0), prefs.count);
    try std.testing.expectError(error.DuplicateId, c.load("\x01" ++ example ++ "\x00" ++ example ++ "\x00"));
    try std.testing.expect(!c.ready and c.count == 0);
}
test "local consent persistence and disabled state" {
    var prefs: Prefs = .{};
    try std.testing.expect(prefs.choose("C:\\actions"));
    const digest = (try Entry.parse(example)).digest;
    try std.testing.expect(prefs.authorize(digest));
    prefs.grants[0].enabled = false;
    var buffer: [4096]u8 = undefined;
    var restored: Prefs = .{};
    try restored.decode(try prefs.encode(&buffer));
    try std.testing.expectEqualStrings(prefs.path(), restored.path());
    try std.testing.expect(restored.index(digest) != null and !restored.enabled(digest));
    try std.testing.expect(restored.choose("D:\\other"));
    try std.testing.expect(restored.index(digest) == null);
}

test "host action permission pairs are exact" {
    const e = try Entry.parse("PULSE-SHELF-CUSTOM/1\nuser.host-dir\n1\nDirectory\nCopy current directory\nHost\ncopy\ncontext_copy\ndirectory\ncontext_clipboard\n");
    try std.testing.expectEqual(Operation.context_copy, e.operation);
    try std.testing.expectError(error.InvalidManifest, Entry.parse("PULSE-SHELF-CUSTOM/1\nuser.host-dir\n1\nDirectory\nCopy current directory\nHost\ncopy\ncontext_copy\ndirectory\nclipboard_write\n"));
    try std.testing.expectError(error.InvalidManifest, Entry.parse("PULSE-SHELF-CUSTOM/1\nuser.collect\n1\nCollect\nCollect selected item\nHost\ncopy\ncollect\npath\ncontext_tray_collect\n"));
}

test "runtime definition binds exact worker and permissions without executing Lua" {
    const digest = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const prefix = "PULSE-SHELF-LUA/1\nuser.lua\n1\nLua\nRuntime demo\nTray\ncopy\ncopy.name,refresh.none\n" ++ digest ++ "\n";
    const e = try Entry.parse(prefix ++ "if sdk.selection_count == 1 then return sdk.plan('copy.name') end\nreturn sdk.plan()");
    try std.testing.expectEqual(Operation.lua_runtime, e.operation);
    try std.testing.expectEqual(@as(u32, 10), e.lua_mask);
    try std.testing.expectEqualStrings("if sdk.selection_count == 1 then return sdk.plan('copy.name') end\nreturn sdk.plan()", e.luaSource());
    try std.testing.expectError(error.InvalidManifest, Entry.parse(prefix));
    try std.testing.expectError(error.InvalidManifest, Entry.parse("PULSE-SHELF-CUSTOM/1\nuser.lua\n1\nLua\nDemo\nTray\ncopy\nlua_runtime\nnone\nlua_plan\n"));
}

test "SDK 3 opt-in is digest-bound and SDK 2 remains compatible" {
    const body = "\nuser.rpc\n1\nRPC\nRead-only RPC\nTray\ncopy\ncopy.name\n0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\nreturn sdk.plan()";
    const v2 = try Entry.parse("PULSE-SHELF-LUA/1" ++ body);
    const v3 = try Entry.parse("PULSE-SHELF-LUA/2" ++ body);
    try std.testing.expect(!v2.lua_rpc and v3.lua_rpc);
    try std.testing.expect(!std.mem.eql(u8, &v2.digest, &v3.digest));
}

test "session capabilities require SDK 3 and bind the exact definition" {
    const body = "\nuser.session\n1\nSession\nVolatile state\nTray\nnone\nstorage.session,events.tray\n0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\nreturn sdk.plan()";
    try std.testing.expectError(error.InvalidManifest, Entry.parse("PULSE-SHELF-LUA/1" ++ body));
    const e = try Entry.parse("PULSE-SHELF-LUA/2" ++ body);
    try std.testing.expectEqual(runtime_plan.session_caps, e.lua_mask);
}
