//! Pre-import static risk scanner for Smart Shelf custom & Lua definitions.
//! Inspects declared capabilities and raw Lua source before user authorization
//! so risky permissions, obfuscation, or sandbox-escape attempts trigger an
//! immediate warning and two-step confirmation for high-risk entries.
const std = @import("std");
const plan = @import("runtime_plan.zig");

pub const Level = enum(u8) { low, medium, high };

pub const Flag = struct {
    pub const net_cap: u32 = 1 << 0;
    pub const vfs_write_cap: u32 = 1 << 1;
    pub const peer_cap: u32 = 1 << 2;
    pub const file_read_cap: u32 = 1 << 3;
    pub const persist_cap: u32 = 1 << 4;
    pub const island_cap: u32 = 1 << 5;
    pub const os_exec_token: u32 = 1 << 6;
    pub const sandbox_probe_token: u32 = 1 << 7;
    pub const obfuscation_token: u32 = 1 << 8;
    pub const loop_token: u32 = 1 << 9;
    pub const external_url_token: u32 = 1 << 10;
    pub const sensitive_token: u32 = 1 << 11;
    pub const island_image_cap: u32 = 1 << 12;
};

pub const Report = struct {
    level: Level = .low,
    flags: u32 = 0,
    finding_count: u8 = 0,

    pub fn formatSummary(self: Report, out: []u8) []const u8 {
        var pos: usize = 0;
        const head = switch (self.level) {
            .low => "安全扫描：低风险（仅本地受限能力）",
            .medium => "安全扫描：中风险 — ",
            .high => "⚠ 高风险提醒（需二次确认）— ",
        };
        pos = append(out, pos, head);
        if (self.level == .low) return out[0..pos];
        var first = true;
        const labels = [_]struct { bit: u32, text: []const u8 }{
            .{ .bit = Flag.os_exec_token, .text = "疑似系统/文件逃逸调用" },
            .{ .bit = Flag.sandbox_probe_token, .text = "疑似沙箱/调试探测" },
            .{ .bit = Flag.obfuscation_token, .text = "疑似混淆/编码载荷" },
            .{ .bit = Flag.net_cap, .text = "HTTPS 联网权限" },
            .{ .bit = Flag.vfs_write_cap, .text = "虚拟卷写入权限" },
            .{ .bit = Flag.peer_cap, .text = "跨进程通信权限" },
            .{ .bit = Flag.external_url_token, .text = "源码含外部网址" },
            .{ .bit = Flag.sensitive_token, .text = "源码含敏感路径/凭据词" },
            .{ .bit = Flag.loop_token, .text = "含死循环结构" },
            .{ .bit = Flag.file_read_cap, .text = "读取授权文件" },
            .{ .bit = Flag.persist_cap, .text = "持久化存储" },
            .{ .bit = Flag.island_cap, .text = "灵动岛挂件写入" },
            .{ .bit = Flag.island_image_cap, .text = "灵动岛照片/相框展示" },
        };
        for (labels) |item| {
            if (self.flags & item.bit != 0) {
                if (!first) pos = append(out, pos, "、");
                pos = append(out, pos, item.text);
                first = false;
            }
        }
        return out[0..pos];
    }
};

fn append(out: []u8, pos: usize, text: []const u8) usize {
    if (pos >= out.len) return pos;
    const n = @min(text.len, out.len - pos);
    @memcpy(out[pos .. pos + n], text[0..n]);
    return pos + n;
}

fn containsIgnoreCase(haystack: []const u8, needle: []const u8) bool {
    if (needle.len == 0 or needle.len > haystack.len) return false;
    var i: usize = 0;
    while (i + needle.len <= haystack.len) : (i += 1) {
        var matched = true;
        for (needle, 0..) |nc, j| {
            if (std.ascii.toLower(haystack[i + j]) != std.ascii.toLower(nc)) {
                matched = false;
                break;
            }
        }
        if (matched) return true;
    }
    return false;
}

fn countSubstring(haystack: []const u8, needle: []const u8) usize {
    if (needle.len == 0 or needle.len > haystack.len) return 0;
    var count: usize = 0;
    var pos: usize = 0;
    while (std.mem.indexOfPos(u8, haystack, pos, needle)) |idx| {
        count += 1;
        pos = idx + needle.len;
    }
    return count;
}

pub fn scan(source: []const u8, mask: u32, is_lua: bool) Report {
    var report: Report = .{};
    var high = false;
    var medium = false;

    if (is_lua) {
        if (mask & plan.network_https != 0) {
            report.flags |= Flag.net_cap;
            high = true;
        }
        if (mask & plan.vfs_write != 0) {
            report.flags |= Flag.vfs_write_cap;
            high = true;
        }
        if (mask & (plan.peer_listen | plan.peer_connect) != 0) {
            report.flags |= Flag.peer_cap;
            high = true;
        }
        if (mask & plan.file_read != 0) {
            report.flags |= Flag.file_read_cap;
            medium = true;
        }
        if (mask & plan.storage_persist != 0) {
            report.flags |= Flag.persist_cap;
            medium = true;
        }
        if (mask & plan.island_widget != 0) {
            report.flags |= Flag.island_cap;
            medium = true;
        }
        if (mask & plan.island_image != 0) {
            report.flags |= Flag.island_image_cap;
            medium = true;
        }

        const os_tokens = [_][]const u8{
            "os.execute", "io.popen", "io.open", "loadfile", "dofile", "package.loadlib", "ffi.",
        };
        for (os_tokens) |tok| {
            if (containsIgnoreCase(source, tok)) {
                report.flags |= Flag.os_exec_token;
                high = true;
                break;
            }
        }

        const probe_tokens = [_][]const u8{
            "debug.", "getfenv", "setfenv", "_g[", "rawset", "loadstring", "string.dump", "setmetatable",
        };
        for (probe_tokens) |tok| {
            if (containsIgnoreCase(source, tok)) {
                report.flags |= Flag.sandbox_probe_token;
                high = true;
                break;
            }
        }

        if (containsIgnoreCase(source, "string.char(") or countSubstring(source, "\\x") >= 4 or countSubstring(source, "\\0") >= 4) {
            report.flags |= Flag.obfuscation_token;
            high = true;
        }

        if (containsIgnoreCase(source, "while true") or containsIgnoreCase(source, "while(true)")) {
            report.flags |= Flag.loop_token;
            medium = true;
        }

        if (containsIgnoreCase(source, "http://") or containsIgnoreCase(source, "https://")) {
            report.flags |= Flag.external_url_token;
            medium = true;
        }

        const sensitive_tokens = [_][]const u8{
            "password", "apikey", "api_key", "secret", "appdata", "system32", "hkey_", "powershell", "cmd.exe",
        };
        for (sensitive_tokens) |tok| {
            if (containsIgnoreCase(source, tok)) {
                report.flags |= Flag.sensitive_token;
                high = true;
                break;
            }
        }
    }

    report.finding_count = @intCast(@popCount(report.flags));
    report.level = if (high) .high else if (medium) .medium else .low;
    return report;
}

test "static risk scanner flags dangerous Lua patterns and high-risk capabilities before import" {
    const clean = scan("local h, m = sdk.time()\nreturn sdk.plan('copy.name')", plan.bit(.copy_name), true);
    try std.testing.expectEqual(Level.low, clean.level);
    try std.testing.expectEqual(@as(u8, 0), clean.finding_count);

    const island = scan("sdk.island_set('专注', '工作中')\nreturn sdk.plan()", plan.island_widget, true);
    try std.testing.expectEqual(Level.medium, island.level);
    try std.testing.expect(island.flags & Flag.island_cap != 0);

    const evil = scan("os.execute('calc.exe')\nlocal s = string.char(65,66)\nreturn sdk.plan()", plan.bit(.copy_name), true);
    try std.testing.expectEqual(Level.high, evil.level);
    try std.testing.expect(evil.flags & Flag.os_exec_token != 0);
    try std.testing.expect(evil.flags & Flag.obfuscation_token != 0);

    const net = scan("return sdk.plan()", plan.network_https, true);
    try std.testing.expectEqual(Level.high, net.level);
    try std.testing.expect(net.flags & Flag.net_cap != 0);

    var buf: [256]u8 = undefined;
    const summary = evil.formatSummary(&buf);
    try std.testing.expect(std.mem.indexOf(u8, summary, "高风险") != null);
    try std.testing.expect(std.mem.indexOf(u8, summary, "逃逸") != null);
}
