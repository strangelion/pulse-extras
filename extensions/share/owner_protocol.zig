//! Private managed-owner messages. No UI, process or host dependencies.
const std = @import("std");

fn loopback(value: []const u8) bool {
    const prefix = "127.0.0.1:";
    if (!std.mem.startsWith(u8, value, prefix)) return false;
    const port = value[prefix.len..];
    if (port.len == 0 or port.len > 5 or port[0] == '0') return false;
    for (port) |ch| {
        if (!std.ascii.isDigit(ch)) return false;
    }
    return (std.fmt.parseInt(u16, port, 10) catch return false) != 0;
}

pub const Ready = struct {
    endpoint: []const u8,
    secret: []const u8,

    pub fn parse(line: []const u8) !Ready {
        if (!std.mem.startsWith(u8, line, "OWNERREADY ")) return error.InvalidOwnerResponse;
        var parts = std.mem.splitScalar(u8, line["OWNERREADY ".len..], ' ');
        const endpoint = parts.next() orelse return error.InvalidOwnerResponse;
        const secret = parts.next() orelse return error.InvalidOwnerResponse;
        if (parts.next() != null or !loopback(endpoint) or secret.len != 64) return error.InvalidOwnerResponse;
        for (secret) |ch| {
            if (!((ch >= '0' and ch <= '9') or (ch >= 'a' and ch <= 'f'))) return error.InvalidOwnerResponse;
        }
        return .{ .endpoint = endpoint, .secret = secret };
    }
};

pub const Web = struct {
    url: [64]u8 = @splat(0),
    url_len: usize = 0,
    code: [8]u8 = @splat(0),
    seconds: u32 = 0,

    pub fn address(self: *const Web) []const u8 {
        return self.url[0..self.url_len];
    }

    pub fn parse(allocator: std.mem.Allocator, line: []const u8) !?Web {
        if (line.len == 0 or line.len > 512) return error.InvalidOwnerResponse;
        const Wire = struct { url: []const u8 = "", code: []const u8 = "", code_seconds: u32 = 0 };
        const parsed = try std.json.parseFromSlice(Wire, allocator, line, .{});
        defer parsed.deinit();
        const v = parsed.value;
        if (v.url.len == 0 and v.code.len == 0 and v.code_seconds == 0) return null;
        if (v.url.len <= 8 or v.url.len > 64 or !std.mem.startsWith(u8, v.url, "http://") or !std.mem.endsWith(u8, v.url, "/") or !loopback(v.url[7 .. v.url.len - 1]) or v.code.len != 8 or v.code_seconds == 0 or v.code_seconds > 120) return error.InvalidOwnerResponse;
        for (v.code) |ch| {
            if (!std.ascii.isDigit(ch)) return error.InvalidOwnerResponse;
        }
        var result: Web = .{ .url_len = v.url.len, .seconds = v.code_seconds };
        @memcpy(result.url[0..v.url.len], v.url);
        @memcpy(&result.code, v.code);
        return result;
    }
};

test "owner ready only accepts numeric loopback and exact hexadecimal secret" {
    const secret = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const value = try Ready.parse("OWNERREADY 127.0.0.1:1234 " ++ secret);
    try std.testing.expectEqualStrings("127.0.0.1:1234", value.endpoint);
    try std.testing.expectEqualStrings(secret, value.secret);
    try std.testing.expectError(error.InvalidOwnerResponse, Ready.parse("OWNERREADY localhost:1234 " ++ secret));
    try std.testing.expectError(error.InvalidOwnerResponse, Ready.parse("OWNERREADY 127.0.0.1:0 " ++ secret));
    try std.testing.expectError(error.InvalidOwnerResponse, Ready.parse("OWNERREADY 127.0.0.1:1234 " ++ secret ++ " extra"));
}

test "web ticket keeps leading zero and refuses external URL or credentials" {
    const ticket = (try Web.parse(std.testing.allocator, "{\"url\":\"http://127.0.0.1:1234/\",\"code\":\"00001234\",\"code_seconds\":120}")).?;
    try std.testing.expectEqualStrings("00001234", &ticket.code);
    try std.testing.expectEqualStrings("http://127.0.0.1:1234/", ticket.address());
    try std.testing.expect((try Web.parse(std.testing.allocator, "{}")) == null);
    try std.testing.expectError(error.InvalidOwnerResponse, Web.parse(std.testing.allocator, "{\"url\":\"http://\",\"code\":\"00001234\",\"code_seconds\":120}"));
    try std.testing.expectError(error.InvalidOwnerResponse, Web.parse(std.testing.allocator, "{\"url\":\"http://127.0.0.1:1234/other\",\"code\":\"00001234\",\"code_seconds\":120}"));
    try std.testing.expectError(error.InvalidOwnerResponse, Web.parse(std.testing.allocator, "{\"url\":\"http://example.com/\",\"code\":\"00001234\",\"code_seconds\":120}"));
}
