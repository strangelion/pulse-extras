//! VCS product build recipe, including reviewed approval provisioning.
//! Build paths are relative to the repository root.
const std = @import("std");

pub const test_sources = [_][]const u8{
    "extensions/vcs-panel/main.zig",
    "extensions/vcs-panel/default_source.zig",
    "shared/vcs/capabilities.zig",
    "shared/vcs/identity.zig",
    "shared/vcs/git_index_transaction.zig",
    "shared/vcs/risk.zig",
    "shared/vcs/detect.zig",
    "shared/vcs/provider.zig",
    "shared/vcs/cli.zig",
    "shared/vcs/snapshot.zig",
    "shared/vcs/session.zig",
    "shared/vcs/panel.zig",
    "shared/vcs/host_integrations.zig",
    "shared/vcs/host_query.zig",
    "shared/vcs/approval.zig",
    "shared/vcs/windows_evidence.zig",
    "shared/vcs/providers/git.zig",
    "shared/vcs/providers/jj.zig",
    "shared/vcs/providers/svn.zig",
    "shared/vcs/providers/hg.zig",
};

pub fn add(b: *std.Build, target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode, imports: []const std.Build.Module.Import) void {
    // Optional trusted provisioning implementation compiled into the DLL.
    // The default is always locked. Never load an arbitrary runtime source.
    const source_path = b.option([]const u8, "vcs-approval-source", "Trusted reviewed approval provisioning Zig source (relative to repository)") orelse "extensions/vcs-panel/default_source.zig";
    const native_source = b.createModule(.{
        .root_source_file = b.path(source_path),
        .target = target,
        .optimize = optimize,
        .imports = imports,
    });
    const vcs_panel_dll = b.addLibrary(.{
        .name = "pulse_vcs_panel",
        .linkage = .dynamic,
        .root_module = b.createModule(.{
            .root_source_file = b.path("extensions/vcs-panel/main.zig"),
            .target = target,
            .optimize = optimize,
            .imports = imports,
        }),
    });
    vcs_panel_dll.root_module.addImport("vcs_native_source", native_source);
    if (target.result.os.tag == .windows) {
        vcs_panel_dll.root_module.addCSourceFile(.{ .file = b.path("extensions/smart-shelf/runtime_peer_win32.c"), .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" } });
        vcs_panel_dll.root_module.link_libc = true;
    }
    b.installArtifact(vcs_panel_dll);
}
