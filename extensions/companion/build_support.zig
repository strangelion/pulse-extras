//! Companion product build recipes and real-helper integration target.
//! Build paths are relative to the repository root.
const std = @import("std");

pub const test_sources = [_][]const u8{
    "extensions/companion/main.zig",
    "shared/companion_extension.zig",
    "shared/companion/openpets_protocol.zig",
    "shared/companion/openpets_lease.zig",
    "shared/companion/behavior.zig",
    "shared/companion/pet_assets.zig",
    "shared/companion/pet_activities.zig",
    "shared/companion/pet_wardrobe.zig",
    "shared/companion/pet_package.zig",
    "shared/companion/pet_memory.zig",
    "shared/companion/pet_manager.zig",
    "shared/companion/pet_catalog.zig",
    "shared/companion/pet_history.zig",
    "shared/companion/pet_inventory.zig",
    "shared/companion/pet_recovery_scan.zig",
    "shared/companion/pet_removal_receipt.zig",
    "shared/companion/pet_fingerprint.zig",
    "shared/companion/pet_import.zig",
    "shared/companion/pet_import_helper.zig",
    "shared/companion/pet_market.zig",
    "shared/companion/pet_market_cache.zig",
    "shared/companion/pet_market_download.zig",
    "shared/companion/pet_market_tasks.zig",
    "shared/companion/pet_zip.zig",
    "shared/companion/pet_formats.zig",
    "shared/companion/pet_resources.zig",
    "shared/companion/pet_decode_task.zig",
    "shared/companion/pet_async_bridge.zig",
    "shared/companion/animation.zig",
    "shared/companion/native_dispatch.zig",
};

pub fn add(b: *std.Build, target: std.Build.ResolvedTarget, pet_target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode, dll_imports: []const std.Build.Module.Import, pet_imports: []const std.Build.Module.Import) void {
    // Experimental settings contribution; not a release-ready pet runtime.
    const companion = b.addLibrary(.{
        .name = "pulse_companion",
        .linkage = .dynamic,
        .root_module = b.createModule(.{
            .root_source_file = b.path("extensions/companion/main.zig"),
            .target = target,
            .optimize = optimize,
            .imports = dll_imports,
        }),
    });
    const install_companion = b.addInstallArtifact(companion, .{});
    b.getInstallStep().dependOn(&install_companion.step);
    b.step("companion-dll", "Build and install the Companion host extension DLL").dependOn(&install_companion.step);

    const pet_root = b.createModule(.{
        .root_source_file = b.path("shared/companion/pet_demo.zig"),
        .target = pet_target,
        .optimize = optimize,
        .imports = pet_imports,
        .link_libc = true,
    });
    pet_root.addCSourceFiles(.{
        .files = &.{
            "shared/companion/pet_demo_win32.c",
            "shared/companion/pet_decode_win32.c",
            "shared/companion/pet_surface_win32.c",
            "shared/companion/pet_config_win32.c",
            "shared/companion/pet_crash_watch_win32.c",
            "shared/companion/pet_private_root_win32.c",
            "shared/fs/private_root_win32.c",
            "shared/diagnostics/crash_win32.c",
            "shared/diagnostics/store_win32.c",
        },
    });
    for ([_][]const u8{ "user32", "gdi32", "shell32", "ole32", "windowscodecs", "uuid", "advapi32" }) |lib|
        pet_root.linkSystemLibrary(lib, .{});
    // Optional compilation until release builders stage pinned Vulkan inputs.
    // A Vulkan-enabled helper attempts GPU by default; no runtime opt-in.
    const pet_vulkan = b.option(bool, "pet-vulkan", "Build the Vulkan-first Companion renderer (prepared headers and SPIR-V)") orelse false;
    if (pet_vulkan) {
        pet_root.addCMacro("PULSE_PET_VULKAN", "1");
        pet_root.addCMacro("VK_NO_PROTOTYPES", "1");
        pet_root.addIncludePath(b.path("zig-out/vulkan-headers/include"));
        pet_root.addIncludePath(b.path("zig-out/vulkan/generated"));
        pet_root.addCSourceFiles(.{
            .files = &.{
                "shared/companion/pet_vulkan_win32.c",
                "shared/companion/pet_render_broker_win32.c",
                "shared/render/vulkan/compute.c",
                "shared/render/vulkan/batch2d.c",
                "shared/render/vulkan/lens.c",
                "shared/render/vulkan/interop_win32.c",
                "shared/render/vulkan/session_win32.c",
                "shared/render/vulkan/present_win32.c",
            },
            .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" },
        });
    }
    // Explicit experimental decoder. The default WIC build is unchanged.
    const pet_libwebp = b.option(bool, "pet-libwebp", "Use the pinned static WebP decoder for pulse-pet") orelse false;
    if (pet_libwebp) {
        const source = b.path(".local/deps/libwebp-1.6.0");
        pet_root.addIncludePath(source);
        pet_root.addCMacro("PULSE_PET_LIBWEBP", "1");
        pet_root.addCSourceFiles(.{
            .root = source,
            .files = &.{
                "src/dec/alpha_dec.c",           "src/dec/buffer_dec.c",               "src/dec/frame_dec.c",
                "src/dec/idec_dec.c",            "src/dec/io_dec.c",                   "src/dec/quant_dec.c",
                "src/dec/tree_dec.c",            "src/dec/vp8_dec.c",                  "src/dec/vp8l_dec.c",
                "src/dec/webp_dec.c",            "src/dsp/alpha_processing.c",         "src/dsp/cpu.c",
                "src/dsp/dec.c",                 "src/dsp/dec_clip_tables.c",          "src/dsp/filters.c",
                "src/dsp/lossless.c",            "src/dsp/rescaler.c",                 "src/dsp/upsampling.c",
                "src/dsp/yuv.c",                 "src/dsp/alpha_processing_sse2.c",    "src/dsp/dec_sse2.c",
                "src/dsp/filters_sse2.c",        "src/dsp/lossless_sse2.c",            "src/dsp/rescaler_sse2.c",
                "src/dsp/upsampling_sse2.c",     "src/dsp/yuv_sse2.c",                 "src/dsp/alpha_processing_sse41.c",
                "src/dsp/dec_sse41.c",           "src/dsp/lossless_sse41.c",           "src/dsp/upsampling_sse41.c",
                "src/dsp/yuv_sse41.c",           "src/dsp/lossless_avx2.c",            "src/utils/bit_reader_utils.c",
                "src/utils/color_cache_utils.c", "src/utils/filters_utils.c",          "src/utils/huffman_utils.c",
                "src/utils/palette.c",           "src/utils/quant_levels_dec_utils.c", "src/utils/rescaler_utils.c",
                "src/utils/random_utils.c",      "src/utils/thread_utils.c",
            },
            .flags = &.{"-DWEBP_DSP_OMIT_C_CODE=0"},
        });
        pet_root.addCSourceFiles(.{ .root = source, .files = &.{ "src/demux/anim_decode.c", "src/demux/demux.c" }, .flags = &.{"-DWEBP_DSP_OMIT_C_CODE=0"} });
        pet_root.addCSourceFile(.{ .file = b.path("shared/companion/pet_webp_utils.c"), .flags = &.{"-DWEBP_DSP_OMIT_C_CODE=0"} });
    }
    const pet = b.addExecutable(.{ .name = "pulse-pet", .root_module = pet_root });
    if (pet_libwebp) {
        // Verify before the compiler attempts to open any third-party source.
        // Never download implicitly during a build.
        const verify_webp = b.addSystemCommand(&.{"python"});
        verify_webp.addFileArg(b.path("scripts/install_pet_webp.py"));
        verify_webp.addArg("--check");
        pet.step.dependOn(&verify_webp.step);
    }
    const install_pet = b.addInstallArtifact(pet, .{});
    const pet_step = b.step("pet", "Build and install the standalone Windows companion");
    pet_step.dependOn(&install_pet.step);
    const pet_demo_alias = b.step("pet-demo", "Alias for the standalone Windows companion step");
    pet_demo_alias.dependOn(&install_pet.step);

    // Separate, explicitly invoked crash collector; never installed with the default DLLs.
    const dump_root = b.createModule(.{
        .target = pet_target,
        .optimize = optimize,
        .link_libc = true,
    });
    dump_root.addCSourceFiles(.{
        .files = &.{ "shared/companion/pet_crash_capture_win32.c", "shared/process/job_win32.c", "shared/diagnostics/crash_win32.c" },
        .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" },
    });
    dump_root.linkSystemLibrary("shell32", .{});
    dump_root.linkSystemLibrary("advapi32", .{});
    const dump_capture = b.addExecutable(.{ .name = "pulse-pet-crash-capture", .root_module = dump_root });
    b.step("pet-crash-capture", "Build the opt-in standalone child crash collector").dependOn(&b.addInstallArtifact(dump_capture, .{}).step);

    // Optional GNU supervisor DLL; a versioned C table is the only exported
    // contract. The MSVC settings extension need not link GNU CRT objects.
    const runtime_root = b.createModule(.{
        .target = pet_target,
        .optimize = optimize,
        .link_libc = true,
    });
    runtime_root.addCSourceFiles(.{
        .files = &.{ "shared/companion/pet_supervisor_win32.c", "shared/companion/pet_runtime_bridge_win32.c", "shared/companion/pet_private_root_win32.c", "shared/companion/pet_catalog_store_win32.c", "shared/companion/pet_market_http_win32.c", "shared/fs/private_root_win32.c", "shared/process/image_win32.c", "shared/process/job_win32.c", "shared/process/metrics_win32.c", "shared/network/https_win32.c" },
        .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" },
    });
    if (pet_vulkan) {
        runtime_root.addCMacro("PULSE_PET_BROKER", "1");
        runtime_root.addCSourceFile(.{ .file = b.path("shared/companion/pet_render_host_win32.c"), .flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" } });
    }
    runtime_root.linkSystemLibrary("psapi", .{});
    runtime_root.linkSystemLibrary("user32", .{});
    runtime_root.linkSystemLibrary("advapi32", .{});
    runtime_root.linkSystemLibrary("winhttp", .{});
    const runtime_bridge = b.addLibrary(.{
        .name = "pulse_companion_runtime",
        .linkage = .dynamic,
        .root_module = runtime_root,
    });
    const runtime_step = b.step("companion-runtime-bridge", "Build the experimental versioned native supervisor bridge");
    runtime_step.dependOn(&b.addInstallArtifact(runtime_bridge, .{}).step);

    const bridge_probe = b.addExecutable(.{
        .name = "companion-bridge-probe",
        .root_module = b.createModule(.{
            .root_source_file = b.path("shared/companion_bridge_probe.zig"),
            .target = target,
            .optimize = optimize,
            .imports = dll_imports,
        }),
    });
    b.step("companion-bridge-probe", "Build the isolated MSVC runtime integration probe").dependOn(&b.addInstallArtifact(bridge_probe, .{}).step);
}

pub fn addImportIntegration(b: *std.Build, imports: []const std.Build.Module.Import) void {
    const import_integration = b.step("test-companion-import", "Run Windows real-helper and durable inventory integration");
    if (b.graph.host.result.os.tag == .windows and b.graph.host.result.cpu.arch == .x86_64) {
        const import_root = b.createModule(.{
            .root_source_file = b.path("shared/companion_import_integration.zig"),
            .target = b.graph.host,
            .optimize = .Debug,
            .link_libc = true,
            .imports = imports,
        });
        import_root.addCSourceFiles(.{
            .files = &.{ "shared/companion/pet_catalog_store_win32.c", "tests/companion/pet_catalog_store_fixture.c", "shared/companion/pet_market_http_win32.c", "shared/companion/pet_private_root_win32.c", "shared/fs/private_root_win32.c", "shared/network/https_win32.c" },
            .flags = &.{ "-std=c11", "-Wall", "-Wextra" },
        });
        import_root.linkSystemLibrary("winhttp", .{});
        import_root.linkSystemLibrary("advapi32", .{});
        const import_tests = b.addTest(.{ .root_module = import_root });
        import_integration.dependOn(&b.addRunArtifact(import_tests).step);
    }
}
