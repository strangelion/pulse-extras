//! Opt-in diagnostics for host test runs.
//!
//! Nothing is written unless the `ABI_PROBE_LOG` environment variable names a
//! file. Lines are appended with `FILE_APPEND_DATA`, which makes each write land
//! atomically at end-of-file, so several host processes can share one log
//! without losing entries. Production packages never set the variable.

const std = @import("std");
const builtin = @import("builtin");

const raw = @import("pulse_raw");
const abi = @import("pulse_abi");
const host_mod = @import("pulse_host");

pub const env_var = "ABI_PROBE_LOG";

// Opt-in structural diagnostics only. Borrowed views are consumed during the
// callback, bounded and stripped of control characters; never log UI states.
fn receiveUiDiagnostic(_: ?*anyopaque, info: [*c]const raw.PulseDiagnosticInfo) callconv(.c) void {
    if (comptime builtin.os.tag != .windows) return;
    if (info == null or info.*.size < @sizeOf(raw.PulseDiagnosticInfo) or info.*.sequence == 0 or info.*.status == abi.ok) return;
    const iface = abi.slice(info.*.interface_name) orelse return;
    if (!std.mem.eql(u8, iface, "pulse.ui.model") and !std.mem.eql(u8, iface, "pulse.settings.pages")) return;
    const operation = abi.slice(info.*.operation) orelse "";
    const subject = abi.slice(info.*.subject) orelse "";
    const field = abi.slice(info.*.field) orelse "";
    const message = abi.slice(info.*.message) orelse "";
    var buffer: [1024]u8 = undefined;
    const line = std.fmt.bufPrint(&buffer, "host-ui status={d} seq={d} interface={s} operation={s} subject={s} field={s} message={s}", .{
        info.*.status, info.*.sequence, iface, operation[0..@min(operation.len, 64)], subject[0..@min(subject.len, 256)], field[0..@min(field.len, 128)], message[0..@min(message.len, 384)],
    }) catch return;
    for (buffer[0..line.len]) |*byte| {
        if (byte.* < 32 or byte.* == 127) byte.* = ' ';
    }
    if (line.len == buffer.len) return;
    buffer[line.len] = '\n';
    append(buffer[0 .. line.len + 1]);
}

fn uiDiagnosticTable(host: host_mod.Host) ?raw.PulseDiagnosticsV1 {
    if (comptime builtin.os.tag != .windows) return null;
    const env = std.process.Environ{ .block = .global };
    if (env.getWindows(std.unicode.wtf8ToWtf16LeStringLiteral(env_var)) == null) return null;
    return host.query(raw.PulseDiagnosticsV1, raw.PULSE_DIAGNOSTICS_INTERFACE_NAME, raw.PULSE_DIAGNOSTICS_VERSION_1) catch null;
}

pub fn clearHostUi(host: host_mod.Host) void {
    const table = uiDiagnosticTable(host) orelse return;
    if (table.clear_last_error) |clear| _ = clear(table.context);
}

pub fn hostUi(host: host_mod.Host) void {
    const table = uiDiagnosticTable(host) orelse return;
    if (table.get_last_error) |get| _ = get(table.context, &receiveUiDiagnostic, null);
}

/// Appends `"<name> tid=<thread>\n"`.
pub fn event(name: []const u8) void {
    if (comptime builtin.os.tag != .windows) return;
    var buffer: [128]u8 = undefined;
    const line = std.fmt.bufPrint(&buffer, "{s} tid={d}\n", .{ name, std.Thread.getCurrentId() }) catch return;
    append(line);
}

/// Appends `"<name>=<value> tid=<thread>\n"`.
pub fn status(name: []const u8, value: anytype) void {
    if (comptime builtin.os.tag != .windows) return;
    var buffer: [160]u8 = undefined;
    const line = std.fmt.bufPrint(&buffer, "{s}={d} tid={d}\n", .{ name, value, std.Thread.getCurrentId() }) catch return;
    append(line);
}

fn append(line: []const u8) void {
    // The diagnostic callback is also analyzed in native Linux test builds.
    if (comptime builtin.os.tag != .windows) return;
    const env = std.process.Environ{ .block = .global };
    const path = env.getWindows(std.unicode.wtf8ToWtf16LeStringLiteral(env_var)) orelse return;
    const handle = CreateFileW(
        path.ptr,
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        null,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        null,
    );
    if (handle == invalid_handle) return;
    defer _ = CloseHandle(handle);
    var written: u32 = 0;
    _ = WriteFile(handle, line.ptr, @intCast(line.len), &written, null);
}

const invalid_handle = @as(usize, @bitCast(@as(isize, -1)));

const FILE_APPEND_DATA: u32 = 0x0000_0004;
const FILE_SHARE_READ: u32 = 0x0000_0001;
const FILE_SHARE_WRITE: u32 = 0x0000_0002;
const OPEN_ALWAYS: u32 = 4;
const FILE_ATTRIBUTE_NORMAL: u32 = 0x0000_0080;

extern "kernel32" fn CreateFileW(
    file_name: [*:0]const u16,
    desired_access: u32,
    share_mode: u32,
    security_attributes: ?*anyopaque,
    creation_disposition: u32,
    flags_and_attributes: u32,
    template_file: ?*anyopaque,
) callconv(.winapi) usize;

extern "kernel32" fn WriteFile(
    file: usize,
    buffer: [*]const u8,
    bytes_to_write: u32,
    bytes_written: ?*u32,
    overlapped: ?*anyopaque,
) callconv(.winapi) i32;

extern "kernel32" fn CloseHandle(handle: usize) callconv(.winapi) i32;

test "line formats the thread id" {
    var buffer: [64]u8 = undefined;
    const line = try std.fmt.bufPrint(&buffer, "{s} tid={d}\n", .{ "entry", @as(u64, 42) });
    try std.testing.expectEqualStrings("entry tid=42\n", line);
}

test "host UI diagnostics are inert on non-Windows" {
    if (comptime builtin.os.tag == .windows) return error.SkipZigTest;
    receiveUiDiagnostic(null, null);
    append("must not write");
}
