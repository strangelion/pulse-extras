//! Lexical classification of borrowed host paths. No filesystem I/O,
//! prefix stripping, canonicalization, trust decision or volume admission.
const std = @import("std");

pub const Platform = enum { windows, posix };
pub const Kind = enum {
    empty,
    invalid,
    windows_drive,
    windows_extended_drive,
    windows_unc,
    windows_extended_unc,
    device_namespace,
    posix_absolute,
    other,

    pub fn filesystem(self: Kind, platform: Platform) bool {
        return switch (platform) {
            .windows => switch (self) {
                .windows_drive, .windows_extended_drive, .windows_unc, .windows_extended_unc => true,
                else => false,
            },
            .posix => self == .posix_absolute,
        };
    }
};

pub const Windows = struct {
    kind: Kind,
    tail: []const u8,
    server: []const u8 = "",
    share: []const u8 = "",
};

fn validText(path: []const u8) bool {
    if (!std.unicode.utf8ValidateSlice(path)) return false;
    for (path) |c| if (c < 32 or c == 127) return false;
    return true;
}

fn drive(path: []const u8) bool {
    return path.len >= 3 and std.ascii.isAlphabetic(path[0]) and path[1] == ':' and path[2] == '\\';
}

fn unc(rest: []const u8, kind: Kind) ?Windows {
    const split = std.mem.indexOfScalar(u8, rest, '\\') orelse return null;
    const server = rest[0..split];
    const suffix = rest[split + 1 ..];
    const end = std.mem.indexOfScalar(u8, suffix, '\\') orelse suffix.len;
    const share = suffix[0..end];
    if (server.len == 0 or share.len == 0 or std.mem.eql(u8, server, ".") or std.mem.eql(u8, server, "?") or std.mem.eql(u8, server, "..") or std.mem.eql(u8, share, ".") or std.mem.eql(u8, share, "..")) return null;
    if (std.mem.indexOfAny(u8, server, "/:*?\"<>|") != null or std.mem.indexOfAny(u8, share, "/:*?\"<>|") != null) return null;
    return .{ .kind = kind, .tail = if (end == suffix.len) "" else suffix[end + 1 ..], .server = server, .share = share };
}

/// Returned slices borrow the input. A valid spelling is NOT evidence
/// that it is a safe path, accessible, local, or an ordinary file.
pub fn parseWindows(path: []const u8) ?Windows {
    if (!validText(path)) return null;
    if (std.mem.startsWith(u8, path, "\\\\?\\")) {
        const rest = path[4..];
        if (drive(rest)) return .{ .kind = .windows_extended_drive, .tail = rest[3..] };
        if (rest.len >= 4 and std.ascii.eqlIgnoreCase(rest[0..4], "UNC\\")) return unc(rest[4..], .windows_extended_unc);
        return null;
    }
    if (std.mem.startsWith(u8, path, "\\\\.\\")) return null;
    if (drive(path)) return .{ .kind = .windows_drive, .tail = path[3..] };
    if (std.mem.startsWith(u8, path, "\\\\")) return unc(path[2..], .windows_unc);
    return null;
}

pub fn classify(path: []const u8) Kind {
    if (path.len == 0) return .empty;
    if (!validText(path)) return .invalid;
    if (parseWindows(path)) |parsed| return parsed.kind;
    if (std.mem.startsWith(u8, path, "\\\\?\\") or std.mem.startsWith(u8, path, "\\\\.\\") or std.mem.startsWith(u8, path, "\\??\\")) return .device_namespace;
    if (std.mem.startsWith(u8, path, "\\\\")) return .invalid;
    if (path[0] == '/' and !std.mem.startsWith(u8, path, "//")) return .posix_absolute;
    return .other;
}

test "classifies ordinary extended network and non-filesystem spellings without rewriting" {
    const cases = [_]struct { path: []const u8, kind: Kind }{
        .{ .path = "", .kind = .empty },
        .{ .path = "C:\\", .kind = .windows_drive },
        .{ .path = "\\\\?\\C:\\项目\\file", .kind = .windows_extended_drive },
        .{ .path = "\\\\nas\\share", .kind = .windows_unc },
        .{ .path = "\\\\?\\UNC\\nas\\share\\file", .kind = .windows_extended_unc },
        .{ .path = "\\\\.\\C:\\file", .kind = .device_namespace },
        .{ .path = "\\\\?\\Volume{abc}\\file", .kind = .device_namespace },
        .{ .path = "shell:extensions", .kind = .other },
        .{ .path = "pulse://store", .kind = .other },
        .{ .path = "C:relative", .kind = .other },
        .{ .path = "/tmp/repo", .kind = .posix_absolute },
        .{ .path = "C:\\a\x00b", .kind = .invalid },
        .{ .path = "\\\\nas", .kind = .invalid },
    };
    for (cases) |case| try std.testing.expectEqual(case.kind, classify(case.path));
    const parsed = parseWindows("\\\\?\\UNC\\nas\\share\\目录").?;
    try std.testing.expectEqualStrings("目录", parsed.tail);
    try std.testing.expectEqualStrings("nas", parsed.server);
    try std.testing.expectEqualStrings("share", parsed.share);
    try std.testing.expect(!classify("/tmp/repo").filesystem(.windows));
    try std.testing.expect(!classify("pulse://store").filesystem(.windows));
    try std.testing.expect(classify("\\\\?\\C:\\repo").filesystem(.windows));
}
