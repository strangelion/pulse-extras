//! Current-user secret protection. No storage paths, global vault, UI,
//! logging or network access. Callers own authorization and persistence.
const std = @import("std");
const builtin = @import("builtin");

pub const Error = error{ Unsupported, InvalidInput, ProtectionFailed, OutOfMemory };
pub const max_bytes: usize = 1024 * 1024;
pub const max_purpose_bytes: usize = 256;

const Blob = extern struct { length: u32, data: ?[*]u8 };
extern "crypt32" fn CryptProtectData(input: *const Blob, description: ?[*:0]const u16, entropy: ?*const Blob, reserved: ?*anyopaque, prompt: ?*anyopaque, flags: u32, output: *Blob) callconv(.winapi) i32;
extern "crypt32" fn CryptUnprotectData(input: *const Blob, description: ?*?[*:0]u16, entropy: ?*const Blob, reserved: ?*anyopaque, prompt: ?*anyopaque, flags: u32, output: *Blob) callconv(.winapi) i32;
extern "kernel32" fn LocalFree(memory: *anyopaque) callconv(.winapi) ?*anyopaque;

/// Best-effort clearing of caller-owned bytes; not a guarantee that OS,
/// compiler temporaries, crash dumps or other copies contain no secret.
pub fn wipe(bytes: []u8) void {
    for (bytes) |*byte| {
        const target: *volatile u8 = byte;
        target.* = 0;
    }
}

pub fn release(allocator: std.mem.Allocator, bytes: []u8) void {
    wipe(bytes);
    allocator.free(bytes);
}

fn blob(bytes: []const u8) Blob {
    return .{ .length = @intCast(bytes.len), .data = @constCast(bytes.ptr) };
}

fn transform(allocator: std.mem.Allocator, bytes: []const u8, purpose: []const u8, limit: usize, decrypt: bool) Error![]u8 {
    if (bytes.len == 0 or bytes.len > max_bytes or purpose.len == 0 or purpose.len > max_purpose_bytes or limit == 0 or limit > max_bytes) return error.InvalidInput;
    if (comptime builtin.os.tag != .windows) return error.Unsupported;
    const input = blob(bytes);
    const entropy = blob(purpose);
    var output: Blob = .{ .length = 0, .data = null };
    // CRYPTPROTECT_UI_FORBIDDEN only; never machine-wide protection.
    const ok = if (decrypt)
        CryptUnprotectData(&input, null, &entropy, null, null, 1, &output)
    else
        CryptProtectData(&input, null, &entropy, null, null, 1, &output);
    defer if (output.data) |ptr| {
        if (output.length <= max_bytes) wipe(ptr[0..output.length]);
        _ = LocalFree(@ptrCast(ptr));
    };
    if (ok == 0 or output.length == 0 or output.length > limit) return error.ProtectionFailed;
    const data = output.data orelse return error.ProtectionFailed;
    return allocator.dupe(u8, data[0..output.length]) catch return error.OutOfMemory;
}

/// Purpose is public, stable optional entropy used for domain separation,
/// not a password, hidden key, or substitute for authorization.
pub fn seal(allocator: std.mem.Allocator, plaintext: []const u8, purpose: []const u8, limit: usize) Error![]u8 {
    return transform(allocator, plaintext, purpose, limit, false);
}

pub fn open(allocator: std.mem.Allocator, sealed: []const u8, purpose: []const u8, limit: usize) Error![]u8 {
    return transform(allocator, sealed, purpose, limit, true);
}

test "reject empty purpose and out-of-bound limits before accessing OS" {
    const a = std.testing.allocator;
    try std.testing.expectError(error.InvalidInput, seal(a, "x", "", 1024));
    try std.testing.expectError(error.InvalidInput, seal(a, "", "test", 1024));
    try std.testing.expectError(error.InvalidInput, open(a, "x", "test", max_bytes + 1));
    if (comptime builtin.os.tag != .windows) try std.testing.expectError(error.Unsupported, seal(a, "x", "test", 1024));
}

test "current-user protection rejects changed purpose and tampering" {
    if (comptime builtin.os.tag != .windows) return error.SkipZigTest;
    const a = std.testing.allocator;
    const payload = "synthetic credential fixture";
    const sealed = try seal(a, payload, "pulse-extras.test.v1", 4096);
    defer release(a, sealed);
    const plain = try open(a, sealed, "pulse-extras.test.v1", 1024);
    defer release(a, plain);
    try std.testing.expectEqualStrings(payload, plain);
    try std.testing.expectError(error.ProtectionFailed, open(a, sealed, "pulse-extras.other.v1", 1024));
    try std.testing.expectError(error.ProtectionFailed, open(a, sealed, "pulse-extras.test.v1", 1));
    sealed[sealed.len / 2] ^= 1;
    try std.testing.expectError(error.ProtectionFailed, open(a, sealed, "pulse-extras.test.v1", 1024));
}
