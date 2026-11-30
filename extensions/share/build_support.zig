//! Share product build recipes (adapter, desktop, local worker).
//! Build paths are relative to the repository root.
const std = @import("std");

pub const test_sources = [_][]const u8{
    "extensions/share/main.zig",
    "shared/share/transfer.zig",
    "extensions/share/owner_protocol.zig",
};

pub fn add(b: *std.Build, target: std.Build.ResolvedTarget, desktop_target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode, dll_imports: []const std.Build.Module.Import, desktop_imports: []const std.Build.Module.Import, isHexDigest: *const fn ([]const u8) bool) *std.Build.Module {
    const share_options = b.addOptions();
    const share_lan_digest = b.option([]const u8, "share-lan-sha256", "Approved bundled Share LAN executable digest") orelse "";
    const share_local_digest = b.option([]const u8, "share-local-sha256", "Approved bundled Share local supervisor digest") orelse "";
    const share_worker_digest = b.option([]const u8, "share-worker-sha256", "Approved bundled Share worker digest") orelse "";
    const share_pake_digest = b.option([]const u8, "share-pake-sha256", "Approved bundled Share CPace executable digest") orelse "";
    for ([_][]const u8{ share_lan_digest, share_local_digest, share_worker_digest, share_pake_digest }) |digest| {
        if (digest.len != 0 and (digest.len != 64 or !isHexDigest(digest))) @panic("Share digest must be exactly 64 hex characters");
    }
    share_options.addOption([]const u8, "lan_sha256", share_lan_digest);
    share_options.addOption([]const u8, "local_sha256", share_local_digest);
    share_options.addOption([]const u8, "worker_sha256", share_worker_digest);
    share_options.addOption([]const u8, "pake_sha256", share_pake_digest);
    const share_config = share_options.createModule();

    const desktop_root = b.createModule(.{
        .root_source_file = b.path("extensions/share/desktop.zig"),
        .target = desktop_target,
        .optimize = optimize,
        .imports = desktop_imports,
        .link_libc = true,
    });
    desktop_root.addImport("share_config", share_config);
    desktop_root.addCSourceFile(.{ .file = b.path("extensions/share/desktop_win32.c"), .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" } });
    desktop_root.addWin32ResourceFile(.{ .file = b.path("extensions/share/desktop.rc"), .include_paths = &.{b.path("extensions/share")} });
    for ([_][]const u8{ "user32", "gdi32", "comctl32", "shell32", "ole32", "uuid", "iphlpapi", "bcrypt" }) |lib|
        desktop_root.linkSystemLibrary(lib, .{ .use_pkg_config = .no });
    const desktop = b.addExecutable(.{
        .name = "pulse-share-desktop",
        .root_module = desktop_root,
        .win32_manifest = b.path("extensions/share/desktop.manifest"),
    });
    desktop.subsystem = .windows;
    const desktop_digest = b.addSystemCommand(&.{"python"});
    desktop_digest.addFileArg(b.path("extensions/share/desktop_digest.py"));
    desktop_digest.addFileArg(desktop.getEmittedBin());
    const desktop_digest_source = desktop_digest.addOutputFileArg("desktop-digest.zig");

    // Share is experimental and intentionally absent from the default install.
    const share = b.addLibrary(.{
        .name = "pulse_share",
        .linkage = .dynamic,
        .root_module = b.createModule(.{
            .root_source_file = b.path("extensions/share/main.zig"),
            .target = target,
            .optimize = optimize,
            .imports = dll_imports,
        }),
    });
    share.root_module.addImport("share_config", share_config);
    if (target.result.os.tag == .windows) {
        share.root_module.addCSourceFile(.{ .file = b.path("extensions/smart-shelf/runtime_peer_win32.c"), .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" } });
        share.root_module.link_libc = true;
    }
    share.root_module.addAnonymousImport("share_desktop_digest", .{ .root_source_file = desktop_digest_source });
    const share_dev = b.step("share-dev", "Build the Share desktop application and Pulse adapter");
    share_dev.dependOn(&b.addInstallArtifact(desktop, .{}).step);
    share_dev.dependOn(&b.addInstallArtifact(share, .{}).step);

    // Explicit Share worker/harness only. No automatic network listener,
    // normal install or release registration.
    const share_worker_root = b.createModule(.{
        .root_source_file = b.path("shared/share/worker.zig"),
        .target = desktop_target,
        .optimize = optimize,
        .link_libc = true,
    });
    share_worker_root.addCSourceFiles(.{
        .files = &.{"shared/share/worker_win32.c"},
        .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" },
    });
    share_worker_root.linkSystemLibrary("shell32", .{});
    const share_worker = b.addExecutable(.{ .name = "pulse-share-worker", .root_module = share_worker_root });
    const share_local_root = b.createModule(.{
        .target = desktop_target,
        .optimize = optimize,
        .link_libc = true,
    });
    share_local_root.addCSourceFiles(.{
        .files = &.{
            "shared/share/local_copy_win32.c",
            "shared/process/image_win32.c",
            "shared/process/job_win32.c",
        },
        .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" },
    });
    for ([_][]const u8{ "shell32", "bcrypt", "advapi32" }) |lib|
        share_local_root.linkSystemLibrary(lib, .{});
    const share_local = b.addExecutable(.{ .name = "pulse-share-local", .root_module = share_local_root });
    const share_local_step = b.step("share-local", "Build the isolated Share worker and local developer harness");
    share_local_step.dependOn(&b.addInstallArtifact(share_worker, .{}).step);
    share_local_step.dependOn(&b.addInstallArtifact(share_local, .{}).step);

    return share_config;
}
