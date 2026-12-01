//! Typed local-directory import for a verified runtime owner.
//! The caller must hold the approved private-root lease and the approved
//! installation directory. No shell or inherited environment.
const std = @import("std");
const runtime = @import("companion_runtime_owner.zig");
const store = @import("companion_runtime_store.zig");
const importing = @import("companion/pet_import.zig");
const helper_mod = @import("companion/pet_import_helper.zig");
const inventory = @import("companion/pet_inventory.zig");
const process = @import("pulse_process");
const zip = @import("companion/pet_zip.zig");
const formats = @import("companion/pet_formats.zig");
const assets = @import("companion/pet_assets.zig");

pub const Report = struct {
    fault: ?importing.Fault = null,
    cause: ?anyerror = null,
    recovery_id: ?u64 = null,
    cleanup: ?anyerror = null,
    committed: ?Result = null,
};

extern "kernel32" fn GetWindowsDirectoryW([*]u16, u32) callconv(.winapi) u32;
extern "kernel32" fn GetTickCount64() callconv(.winapi) u64;

pub const Result = importing.Result;
pub const Cancel = importing.Cancel;

pub fn run(io: std.Io, owner: *runtime.Owner, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, source: []const u8, source_id: []const u8) !Result {
    return runControlled(io, owner, private, exe, digest, source, source_id, .{});
}

pub fn runControlled(io: std.Io, owner: *runtime.Owner, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, source: []const u8, source_id: []const u8, cancel: Cancel) !Result {
    var report: Report = .{};
    return runReported(io, owner, private, exe, digest, source, source_id, cancel, &report);
}

pub fn runReported(io: std.Io, owner: *runtime.Owner, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, source: []const u8, source_id: []const u8, cancel: Cancel, report: *Report) !Result {
    report.* = .{};
    try cancel.check();
    if (!owner.opened or !owner.lease_opened or !inventory.validSource(source_id)) return error.Invalid;
    if (source.len < 4 or source.len > 4096 or !std.ascii.isAlphabetic(source[0]) or source[1] != ':' or source[2] != '\\' or
        std.mem.indexOfScalar(u8, source, 0) != null or !std.unicode.utf8ValidateSlice(source)) return error.InvalidSource;
    var exe_buf: [4096]u8 = undefined;
    const exe_len = try std.unicode.utf16LeToUtf8(&exe_buf, exe);
    var root_buf: [4096]u8 = undefined;
    const root_len = try std.unicode.utf16LeToUtf8(&root_buf, private);
    const root = root_buf[0..root_len];
    var system_wide: [1024]u16 = undefined;
    const n = GetWindowsDirectoryW(&system_wide, system_wide.len);
    if (n == 0 or n >= system_wide.len) return error.InvalidSystemDirectory;
    var system_buf: [4096]u8 = undefined;
    const system_len = try std.unicode.utf16LeToUtf8(&system_buf, system_wide[0..n]);
    var environ = std.process.Environ.Map.init(std.heap.page_allocator);
    defer environ.deinit();
    try environ.put("SystemRoot", system_buf[0..system_len]);
    try environ.put("TEMP", root);
    try environ.put("TMP", root);
    var runner = process.Runner.init(std.heap.page_allocator, io);
    try runner.configureApproved(.{ .path = exe_buf[0..exe_len], .digest = digest }, 60 * std.time.ns_per_s);
    try runner.configureTree(.windows_job);
    var helper: helper_mod.Helper = .{
        .runner = &runner,
        .exe = exe_buf[0..exe_len],
        .cwd = root,
        .asset_root = root,
        .environ = &environ,
    };
    const coordinator = try std.heap.page_allocator.create(importing.Coordinator);
    defer std.heap.page_allocator.destroy(coordinator);
    coordinator.* = .{};
    _ = try store.loadInventory(owner, &coordinator.index);
    const outcome = store.importPackageControlled(owner, coordinator, &helper, source, source_id, cancel);
    report.fault = coordinator.fault;
    report.recovery_id = coordinator.recovery_id;
    if (outcome) |result| {
        report.committed = result;
    } else |err| {
        report.cause = err;
    }
    runner.checkDrained() catch |err| {
        report.cleanup = err;
        return error.CleanupFailed;
    };
    if (coordinator.fault != null) return error.RecoveryRequired;
    return outcome;
}

fn isDirectImagePath(path: []const u8) bool {
    return formats.isImagePath(path);
}

// Isolate native codecs from the host. Only a cell-sized raw pixel packet
// crosses stdout; the existing package fingerprint path still owns admission.
fn withNativePacket(io: std.Io, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, source: []const u8, is_webp: bool, timeout_ns: u64, context: anytype, comptime consume: anytype) !void {
    var exe_buf: [4096]u8 = undefined;
    const exe_len = try std.unicode.utf16LeToUtf8(&exe_buf, exe);
    var root_buf: [4096]u8 = undefined;
    const root_len = try std.unicode.utf16LeToUtf8(&root_buf, private);
    const root = root_buf[0..root_len];
    var system_wide: [1024]u16 = undefined;
    const n = GetWindowsDirectoryW(&system_wide, system_wide.len);
    if (n == 0 or n >= system_wide.len) return error.InvalidSystemDirectory;
    var system_buf: [4096]u8 = undefined;
    const system_len = try std.unicode.utf16LeToUtf8(&system_buf, system_wide[0..n]);
    var environ = std.process.Environ.Map.init(std.heap.page_allocator);
    defer environ.deinit();
    try environ.put("SystemRoot", system_buf[0..system_len]);
    try environ.put("TEMP", root);
    try environ.put("TMP", root);
    var runner = process.Runner.init(std.heap.page_allocator, io);
    try runner.configureApproved(.{ .path = exe_buf[0..exe_len], .digest = digest }, 60 * std.time.ns_per_s);
    try runner.configureTree(.windows_job);
    const outcome: anyerror!void = blk: {
        var result = runner.run(.{
            .argv = &.{ exe_buf[0..exe_len], if (is_webp) "--import-webp" else "--import-jpeg-still", source },
            .cwd = root,
            .environ_map = &environ,
            .timeout_ns = timeout_ns,
            .stdout_limit = if (is_webp) formats.animation_packet_limit else formats.still_packet_limit,
            .stderr_limit = 16 * 1024,
        }) catch |err| break :blk err;
        defer result.deinit();
        if (!result.succeeded()) break :blk error.UnsupportedFormat;
        consume(context, result.stdout) catch |err| break :blk err;
    };
    try runner.checkDrained();
    return outcome;
}

fn convertNativeStill(io: std.Io, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, source: []const u8, scratch: std.Io.Dir, source_id: []const u8) !void {
    const Context = struct {
        io: std.Io,
        scratch: std.Io.Dir,
        source_id: []const u8,
        fn consume(self: @This(), packet: []u8) !void {
            try formats.convertNativePacketToClassic(self.io, std.heap.page_allocator, packet, self.scratch, self.source_id);
        }
    };
    try withNativePacket(io, private, exe, digest, source, std.ascii.endsWithIgnoreCase(source, ".webp"), 60 * std.time.ns_per_s, Context{ .io = io, .scratch = scratch, .source_id = source_id }, Context.consume);
}

const BatchDecoder = struct {
    io: std.Io,
    private: [:0]const u16,
    exe: [:0]const u16,
    digest: [32]u8,
    scratch: std.Io.Dir,
    work_path: []const u8,
    cancel: Cancel,
    report: *Report,
    started_ms: ?u64 = null,

    fn adapter(self: *BatchDecoder) formats.NativeDecoder {
        return .{ .context = self, .decode = decode };
    }

    fn decode(raw: *anyopaque, allocator: std.mem.Allocator, name: []const u8, bytes: []const u8) anyerror![]u8 {
        const self: *BatchDecoder = @ptrCast(@alignCast(raw));
        try self.cancel.check();
        if (!formats.isNativeImagePath(name) or bytes.len == 0 or bytes.len > formats.max_image_bytes) return error.InvalidFormat;
        const now = GetTickCount64();
        if (self.started_ms == null) self.started_ms = now;
        const elapsed = now -| self.started_ms.?;
        if (elapsed >= 60_000) return error.Timeout;
        const timeout_ns = (60_000 - elapsed) * std.time.ns_per_ms;
        // No archive-provided name reaches the filesystem or command line.
        const leaf = "native-decode.input";
        var path_buf: [4096]u8 = undefined;
        const path = try std.fmt.bufPrint(&path_buf, "{s}\\\\{s}", .{ self.work_path, leaf });
        const file = try self.scratch.createFile(self.io, leaf, .{ .exclusive = true });
        const Copy = struct {
            allocator: std.mem.Allocator,
            packet: ?[]u8 = null,
            fn consume(context: *@This(), packet: []u8) !void {
                context.packet = try context.allocator.dupe(u8, packet);
            }
        };
        var copy: Copy = .{ .allocator = allocator };
        errdefer if (copy.packet) |packet| allocator.free(packet);
        const outcome: anyerror!void = blk: {
            const written = file.writeStreamingAll(self.io, bytes);
            file.close(self.io);
            written catch |err| break :blk err;
            withNativePacket(self.io, self.private, self.exe, self.digest, path, std.ascii.endsWithIgnoreCase(name, ".webp"), timeout_ns, &copy, Copy.consume) catch |err| break :blk err;
        };
        self.scratch.deleteFile(self.io, leaf) catch |err| {
            self.report.cleanup = err;
            return error.CleanupFailed;
        };
        try outcome;
        try self.cancel.check();
        return copy.packet orelse error.InvalidFormat;
    }
};

fn leafName(path: []const u8) []const u8 {
    return if (std.mem.lastIndexOfAny(u8, path, "\\/")) |sep| path[sep + 1 ..] else path;
}

fn readNativeSourceId(io: std.Io, dir: std.Io.Dir, requested: []const u8, out: *[64]u8) ![]const u8 {
    const file = try dir.openFile(io, "pet.json", .{ .follow_symlinks = false });
    defer file.close(io);
    const stat = try file.stat(io);
    if (stat.kind != .file or stat.size == 0 or stat.size > assets.max_metadata_bytes) return error.InvalidMetadata;
    const allocator = std.heap.page_allocator;
    const bytes = try allocator.alloc(u8, @intCast(stat.size));
    defer allocator.free(bytes);
    if ((try file.readPositionalAll(io, bytes, 0)) != bytes.len) return error.InvalidMetadata;
    return assets.discoverSourceId(allocator, bytes, requested, out);
}

fn shouldFallbackZipConvert(extract_err: anyerror, had_owned_root: bool, archive_size: u64) bool {
    if (had_owned_root or archive_size > formats.max_source_bytes) return false;
    return switch (extract_err) {
        // Strict OpenPets inspection rejects single-file GIF/PNG ZIPs (count < 2)
        // and large Shimeji packs (count > max_entries) with ResourceLimit before
        // any extraction begins. Allow bounded non-native conversion in that case.
        error.InvalidArchive, error.UnsupportedArchive, error.UnsafePath, error.DuplicatePath, error.ResourceLimit => true,
        else => false,
    };
}

// A user-selected ZIP, GIF, or PNG is borrowed read-only. All extracted or
// converted files are created exclusively in a private staging directory,
// never beside the source file.
pub fn runArchive(io: std.Io, owner: *runtime.Owner, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, source: []const u8, source_id: []const u8, cancel: Cancel, report: *Report) !Result {
    report.* = .{};
    try cancel.check();
    const direct_image = isDirectImagePath(source);
    var converted_id_buf: [64]u8 = undefined;
    const converted_id = try formats.conversionSourceId(source, source_id, &converted_id_buf);
    const archive = try std.Io.Dir.openFileAbsolute(io, source, .{ .follow_symlinks = false });
    defer archive.close(io);
    const stat = try archive.stat(io);
    const max_bytes: u64 = if (direct_image) formats.max_image_bytes else @max(zip.max_archive_bytes, formats.max_source_bytes);
    if (stat.kind != .file or stat.size == 0 or stat.size > max_bytes) return error.InvalidArchive;
    const work = try owner.createLocalImportWork();
    var path_buf: [4096]u8 = undefined;
    const len = try std.unicode.utf16LeToUtf8(&path_buf, work);
    const path = path_buf[0..len];
    const stage = try std.heap.page_allocator.create(zip.Stage);
    defer std.heap.page_allocator.destroy(stage);
    stage.* = .{};
    var extracted_buf: [4096]u8 = undefined;
    const extracted = try std.fmt.bufPrint(&extracted_buf, "{s}\\unpacked", .{path});
    const outcome: anyerror!Result = blk: {
        const scratch = std.Io.Dir.cwd().openDir(io, path, .{ .follow_symlinks = false }) catch |err| break :blk err;
        defer scratch.close(io);
        var used_converted = false;
        const result: anyerror!Result = inner: {
            var native_id_buf: [64]u8 = undefined;
            var resolved_id = converted_id;
            if (direct_image) {
                used_converted = true;
                if (std.ascii.endsWithIgnoreCase(source, ".jpg") or std.ascii.endsWithIgnoreCase(source, ".jpeg")) {
                    convertNativeStill(io, private, exe, digest, source, scratch, converted_id) catch |err| break :inner err;
                } else {
                    _ = formats.convertSingleFileToClassic(io, std.heap.page_allocator, archive, leafName(source), scratch, converted_id) catch |err| fallback: {
                        if (err != error.UnsupportedFormat or !std.ascii.endsWithIgnoreCase(source, ".webp")) break :inner err;
                        cancel.check() catch |cancel_err| break :inner cancel_err;
                        convertNativeStill(io, private, exe, digest, source, scratch, converted_id) catch |decode_err| break :inner decode_err;
                        break :fallback .webp_atlas;
                    };
                }
            } else if (stage.extract(io, archive, scratch)) |_| {
                const native = scratch.openDir(io, "unpacked", .{ .follow_symlinks = false }) catch |err| break :inner err;
                defer native.close(io);
                resolved_id = readNativeSourceId(io, native, source_id, &native_id_buf) catch |err| break :inner err;
            } else |extract_err| {
                const had_owned_root = stage.root_created;
                stage.cleanup(io, scratch) catch |clean_err| {
                    report.cleanup = clean_err;
                    break :inner error.CleanupFailed;
                };
                // Once strict extraction began, a corrupt/incomplete native package
                // cannot be retried as another format. Oversized archives and I/O
                // failures also must not trigger a second expensive decode attempt.
                if (!shouldFallbackZipConvert(extract_err, had_owned_root, stat.size)) break :inner extract_err;
                used_converted = true;
                var batch: BatchDecoder = .{ .io = io, .private = private, .exe = exe, .digest = digest, .scratch = scratch, .work_path = path, .cancel = cancel, .report = report };
                _ = formats.convertZipWithDecoder(io, std.heap.page_allocator, archive, scratch, converted_id, batch.adapter()) catch |err| break :inner err;
            }
            cancel.check() catch |err| break :inner err;
            break :inner runReported(io, owner, private, exe, digest, extracted, resolved_id, cancel, report);
        };
        if (result) |_| {} else |err| {
            if (report.cause == null) report.cause = err;
        }
        const cleanup_outcome = if (used_converted)
            formats.cleanupConvertedStage(io, scratch)
        else
            stage.cleanup(io, scratch);
        cleanup_outcome catch |err| {
            report.cleanup = err;
            break :blk error.CleanupFailed;
        };
        break :blk result;
    };
    if (report.cleanup == null) {
        owner.finishMarketWork() catch |err| {
            report.cleanup = err;
            return error.CleanupFailed;
        };
    }
    return outcome;
}

fn hasNativeOpenPetsFiles(io: std.Io, dir: std.Io.Dir) bool {
    const meta = dir.openFile(io, "pet.json", .{ .follow_symlinks = false }) catch return false;
    meta.close(io);
    const sheet = dir.openFile(io, "spritesheet.webp", .{ .follow_symlinks = false }) catch return false;
    sheet.close(io);
    return true;
}

// Import a local directory: native OpenPets directories run directly through
// runReported (preserving v1/v2 outfits and activities); Shimeji, GIF, or PNG
// folders are converted into a private Classic v1 staging directory first.
pub fn runDirectoryAuto(io: std.Io, owner: *runtime.Owner, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, source: []const u8, source_id: []const u8, cancel: Cancel, report: *Report) !Result {
    report.* = .{};
    try cancel.check();
    const source_dir = try std.Io.Dir.openDirAbsolute(io, source, .{ .iterate = true, .follow_symlinks = false });
    defer source_dir.close(io);
    var id_buf: [64]u8 = undefined;
    if (hasNativeOpenPetsFiles(io, source_dir)) {
        const native_id = try readNativeSourceId(io, source_dir, source_id, &id_buf);
        try cancel.check();
        return runReported(io, owner, private, exe, digest, source, native_id, cancel, report);
    }
    const resolved_id = try formats.conversionSourceId(source, source_id, &id_buf);
    const work = try owner.createLocalImportWork();
    var path_buf: [4096]u8 = undefined;
    const len = try std.unicode.utf16LeToUtf8(&path_buf, work);
    const path = path_buf[0..len];
    var extracted_buf: [4096]u8 = undefined;
    const extracted = try std.fmt.bufPrint(&extracted_buf, "{s}\\unpacked", .{path});
    const outcome: anyerror!Result = blk: {
        const scratch = std.Io.Dir.cwd().openDir(io, path, .{ .follow_symlinks = false }) catch |err| break :blk err;
        defer scratch.close(io);
        const result: anyerror!Result = inner: {
            var batch: BatchDecoder = .{ .io = io, .private = private, .exe = exe, .digest = digest, .scratch = scratch, .work_path = path, .cancel = cancel, .report = report };
            _ = formats.convertDirectoryWithDecoder(io, std.heap.page_allocator, source_dir, scratch, resolved_id, batch.adapter()) catch |err| break :inner err;
            cancel.check() catch |err| break :inner err;
            break :inner runReported(io, owner, private, exe, digest, extracted, resolved_id, cancel, report);
        };
        if (result) |_| {} else |err| {
            if (report.cause == null) report.cause = err;
        }
        formats.cleanupConvertedStage(io, scratch) catch |err| {
            report.cleanup = err;
            break :blk error.CleanupFailed;
        };
        break :blk result;
    };
    if (report.cleanup == null) {
        owner.finishMarketWork() catch |err| {
            report.cleanup = err;
            return error.CleanupFailed;
        };
    }
    return outcome;
}

// Reuse the approved, job-contained fingerprint helper. No source path is
// accepted from a caller: derive the quarantine name from the leased root.
// The before/after receipt checks catch ordinary stale selection, not every
// same-user race. No deletion, restore, or receipt write occurs here.
pub fn verifyQuarantine(io: std.Io, owner: *runtime.Owner, exe: [:0]const u16, digest: [32]u8, id: u64) !void {
    const expected = try store.cleanupReceipt(owner, id);
    try owner.pinQuarantine(id, .{ .volume = expected.volume, .file_index = expected.file_index });
    const outcome = verifyPinnedQuarantine(io, owner, exe, digest, id, expected);
    try owner.releaseQuarantine();
    return outcome;
}

fn verifyPinnedQuarantine(io: std.Io, owner: *runtime.Owner, exe: [:0]const u16, digest: [32]u8, id: u64, expected: @import("companion/pet_removal_receipt.zig").Receipt) !void {
    const private = std.mem.sliceTo(&owner.lease.path, 0);
    var exe_buf: [4096]u8 = undefined;
    const exe_len = try std.unicode.utf16LeToUtf8(&exe_buf, exe);
    var root_buf: [4096]u8 = undefined;
    const root_len = try std.unicode.utf16LeToUtf8(&root_buf, private);
    const root = root_buf[0..root_len];
    var system_wide: [1024]u16 = undefined;
    const n = GetWindowsDirectoryW(&system_wide, system_wide.len);
    if (n == 0 or n >= system_wide.len) return error.InvalidSystemDirectory;
    var system_buf: [4096]u8 = undefined;
    const system_len = try std.unicode.utf16LeToUtf8(&system_buf, system_wide[0..n]);
    var environ = std.process.Environ.Map.init(std.heap.page_allocator);
    defer environ.deinit();
    try environ.put("SystemRoot", system_buf[0..system_len]);
    try environ.put("TEMP", root);
    try environ.put("TMP", root);
    var runner = process.Runner.init(std.heap.page_allocator, io);
    try runner.configureApproved(.{ .path = exe_buf[0..exe_len], .digest = digest }, 60 * std.time.ns_per_s);
    try runner.configureTree(.windows_job);
    var helper: helper_mod.Helper = .{
        .runner = &runner,
        .exe = exe_buf[0..exe_len],
        .cwd = root,
        .asset_root = root,
        .environ = &environ,
    };
    var source: [4096]u8 = undefined;
    const quarantine = try std.fmt.bufPrint(&source, "{s}\\pet-{x:0>16}.removed", .{ root, id });
    const outcome = helper.probe(quarantine, expected.record.sourceId());
    try runner.checkDrained();
    try expected.verifyPair(try outcome);
    const current = try store.cleanupReceipt(owner, id);
    if (!std.meta.eql(expected, current)) return error.StaleSelection;
    try owner.recheckQuarantine(id, .{ .volume = expected.volume, .file_index = expected.file_index });
}

pub const Detail = helper_mod.Detail;

// Explicit local selection only. The helper checks both fingerprints and
// parses package metadata and emits a bounded preview outside the host process.
pub fn describeManaged(io: std.Io, owner: *runtime.Owner, private: [:0]const u16, exe: [:0]const u16, digest: [32]u8, expected: inventory.Record, cancel: Cancel) !Detail {
    try cancel.check();
    if (try owner.group.remaining() != 0) return error.ActiveInstances;
    const index = try std.heap.page_allocator.create(inventory.Inventory);
    defer std.heap.page_allocator.destroy(index);
    index.* = .{};
    if (!try store.loadInventory(owner, index)) return error.UnknownAsset;
    if (!std.meta.eql(try index.get(expected.id), expected)) return error.StaleSelection;
    const primary = expected.digest orelse return error.UnverifiedAsset;
    const secondary = expected.secondary orelse return error.UnverifiedAsset;
    var exe_buf: [4096]u8 = undefined;
    const exe_len = try std.unicode.utf16LeToUtf8(&exe_buf, exe);
    var root_buf: [4096]u8 = undefined;
    const root_len = try std.unicode.utf16LeToUtf8(&root_buf, private);
    const root = root_buf[0..root_len];
    var system_wide: [1024]u16 = undefined;
    const n = GetWindowsDirectoryW(&system_wide, system_wide.len);
    if (n == 0 or n >= system_wide.len) return error.InvalidSystemDirectory;
    var system_buf: [4096]u8 = undefined;
    const system_len = try std.unicode.utf16LeToUtf8(&system_buf, system_wide[0..n]);
    var environ = std.process.Environ.Map.init(std.heap.page_allocator);
    defer environ.deinit();
    try environ.put("SystemRoot", system_buf[0..system_len]);
    try environ.put("TEMP", root);
    try environ.put("TMP", root);
    var runner = process.Runner.init(std.heap.page_allocator, io);
    try runner.configureApproved(.{ .path = exe_buf[0..exe_len], .digest = digest }, 60 * std.time.ns_per_s);
    try runner.configureTree(.windows_job);
    var helper: helper_mod.Helper = .{
        .runner = &runner,
        .exe = exe_buf[0..exe_len],
        .cwd = root,
        .asset_root = root,
        .environ = &environ,
    };
    var path: [4096]u8 = undefined;
    const source = try std.fmt.bufPrint(&path, "{s}\\pet-{x:0>16}", .{ root, expected.id });
    const outcome = helper.describe(source, expected.sourceId(), .{ .primary = primary, .secondary = secondary });
    try runner.checkDrained();
    try cancel.check();
    return outcome;
}

test "shouldFallbackZipConvert admits bounded pre-extraction format mismatches only" {
    try std.testing.expect(shouldFallbackZipConvert(error.ResourceLimit, false, 1024));
    try std.testing.expect(shouldFallbackZipConvert(error.UnsafePath, false, formats.max_source_bytes));
    try std.testing.expect(!shouldFallbackZipConvert(error.ResourceLimit, false, formats.max_source_bytes + 1));
    try std.testing.expect(!shouldFallbackZipConvert(error.ResourceLimit, true, 1024));
    try std.testing.expect(!shouldFallbackZipConvert(error.Io, false, 1024));
    try std.testing.expect(!shouldFallbackZipConvert(error.CorruptPayload, false, 1024));
}
