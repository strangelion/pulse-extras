//! Owner-local typed action admission shared by UI entry points. This is
//! intentionally not an FFI or a sandbox. Providers retain authorization.
const std = @import("std");
const shelf = @import("pulse_shelf");
const abi = @import("pulse_abi");
const path_syntax = @import("path_syntax");

pub const version: u32 = 1;
pub const Action = enum {
    copy_path,
    select_next,
    refresh,
    copy_name,
    reveal,
    search,
    collect,

    pub fn parse(id: []const u8) ?Action {
        if (std.mem.eql(u8, id, "shelf.copy_path")) return .copy_path;
        if (std.mem.eql(u8, id, "shelf.select_next")) return .select_next;
        if (std.mem.eql(u8, id, "shelf.refresh")) return .refresh;
        if (std.mem.eql(u8, id, "shelf.copy_name")) return .copy_name;
        if (std.mem.eql(u8, id, "shelf.reveal")) return .reveal;
        if (std.mem.eql(u8, id, "shelf.search")) return .search;
        if (std.mem.eql(u8, id, "shelf.collect")) return .collect;
        return null;
    }
};

pub fn validateDrop(paths: []const abi.StringView) bool {
    if (paths.len == 0 or paths.len > 256) return false;
    var total: usize = 0;
    for (paths) |v| {
        const p = abi.slice(v) orelse return false;
        if (p.len == 0 or p.len > 32768 or path_syntax.classify(p) != .windows_drive) return false;
        if (std.mem.indexOfAny(u8, p[3..], ":/*?\"<>|") != null) return false;
        var components = std.mem.splitScalar(u8, p[3..], '\\');
        while (components.next()) |component| {
            if (component.len == 0 or std.mem.eql(u8, component, ".") or std.mem.eql(u8, component, "..")) return false;
        }
        total += p.len;
        if (total > 512 * 1024) return false;
    }
    return true;
}

test "typed dispatch rejects unknown actions and drop rejects device or relative paths" {
    try std.testing.expectEqual(@as(?Action, .copy_path), Action.parse("shelf.copy_path"));
    try std.testing.expect(Action.parse("shell.execute") == null);
    try std.testing.expect(validateDrop(&.{abi.view("C:\\work\\file.txt")}));
    try std.testing.expect(!validateDrop(&.{abi.view("C:\\work\\..\\file.txt")}));
    try std.testing.expect(!validateDrop(&.{abi.view("\\\\server\\share\\x")}));
    try std.testing.expect(!validateDrop(&.{abi.view("C:\\work\\file.txt:stream")}));
    try std.testing.expect(!validateDrop(&.{}));
}
