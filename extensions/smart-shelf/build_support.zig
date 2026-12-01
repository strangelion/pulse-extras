//! Smart Shelf product build recipe and native linking policy.
//! Build paths are relative to the repository root.
const std = @import("std");

pub const test_sources = [_][]const u8{
    "extensions/smart-shelf/main.zig",
    "extensions/smart-shelf/lua_risk.zig",
    "shared/shelf/model.zig",
    "shared/shelf/action.zig",
    "shared/shelf/geometry.zig",
    "shared/shelf/motion.zig",
    "shared/shelf/reducer.zig",
    "shared/shelf/shelf.zig",
};

pub fn add(b: *std.Build, target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode, imports: []const std.Build.Module.Import, c_sources: []const []const u8, cpp_sources: []const []const u8, vulkan: bool) void {
    // Smart Shelf is provisional and intentionally absent from the default install.
    const smart_shelf = b.addLibrary(.{
        .name = "pulse_smart_shelf",
        .linkage = .dynamic,
        .root_module = b.createModule(.{
            .root_source_file = b.path("extensions/smart-shelf/main.zig"),
            .target = target,
            .optimize = optimize,
            .imports = imports,
        }),
    });
    if (target.result.os.tag == .windows) {
        addNative(smart_shelf.root_module, c_sources, cpp_sources);
        if (vulkan) {
            smart_shelf.root_module.addCMacro("PULSE_ENABLE_VULKAN", "1");
            smart_shelf.root_module.addCMacro("VK_NO_PROTOTYPES", "1");
            smart_shelf.root_module.addIncludePath(b.path("zig-out/vulkan-headers/include"));
            smart_shelf.root_module.addIncludePath(b.path("zig-out/vulkan/generated"));
            smart_shelf.root_module.addCSourceFiles(.{
                .files = &.{
                    "shared/render/vulkan/compute.c",
                    "shared/render/vulkan/lens.c",
                    "shared/render/vulkan/interop_win32.c",
                    "shared/render/vulkan/session_win32.c",
                    "shared/render/vulkan/live_win32.c",
                },
                .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" },
            });
        }
    }
    const smart_shelf_dev = b.step("smart-shelf-dev", "Build the provisional Smart Shelf Pulse extension DLL");
    smart_shelf_dev.dependOn(&b.addInstallArtifact(smart_shelf, .{}).step);
}

pub fn addNative(module: *std.Build.Module, c_sources: []const []const u8, cpp_sources: []const []const u8) void {
    module.addCSourceFiles(.{ .files = c_sources, .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" } });
    module.addCSourceFiles(.{ .files = &.{ "shared/process/appcontainer_win32.c", "shared/process/job_win32.c" }, .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" } });
    if (cpp_sources.len != 0) {
        module.addCSourceFiles(.{ .files = cpp_sources, .flags = &.{ "-std=c++17", "-Wall", "-Wextra", "-Werror" } });
        module.link_libcpp = true;
    }
    for ([_][]const u8{ "user32", "gdi32", "comctl32", "advapi32", "bcrypt", "userenv", "ole32", "oleacc", "oleaut32", "shell32", "uuid", "winhttp" }) |lib| module.linkSystemLibrary(lib, .{ .use_pkg_config = .no });
    module.link_libc = true;
}
