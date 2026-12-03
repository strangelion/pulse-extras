const std = @import("std");
const share_build = @import("extensions/share/build_support.zig");
const shelf_build = @import("extensions/smart-shelf/build_support.zig");
const vcs_build = @import("extensions/vcs-panel/build_support.zig");
const companion_build = @import("extensions/companion/build_support.zig");

const Modules = struct {
    raw: *std.Build.Module,
    abi: *std.Build.Module,
    host: *std.Build.Module,
    commands: *std.Build.Module,
    context: *std.Build.Module,
    ui_model: *std.Build.Module,
    ui_mount: *std.Build.Module,
    diagnostics: *std.Build.Module,
    process: *std.Build.Module,
    text: *std.Build.Module,
    vcs_capabilities: *std.Build.Module,
    vcs_identity: *std.Build.Module,
    vcs_risk: *std.Build.Module,
    vcs_detect: *std.Build.Module,
    vcs_provider: *std.Build.Module,
    vcs_cli: *std.Build.Module,
    vcs_snapshot: *std.Build.Module,
    vcs_git: *std.Build.Module,
    vcs_jj: *std.Build.Module,
    vcs_svn: *std.Build.Module,
    vcs_hg: *std.Build.Module,
    all: [60]std.Build.Module.Import = undefined,

    fn add(b: *std.Build, target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode, vcs_test_config: *std.Build.Module, companion_config: *std.Build.Module) Modules {
        const raw = b.createModule(.{
            .root_source_file = b.path("shared/pulse/raw/pulse_all.zig"),
            .target = target,
            .optimize = optimize,
        });
        const abi = b.createModule(.{
            .root_source_file = b.path("shared/pulse/abi.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{.{ .name = "pulse_raw", .module = raw }},
        });
        const host = b.createModule(.{
            .root_source_file = b.path("shared/pulse/host.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
            },
        });
        const tray = b.createModule(.{
            .root_source_file = b.path("shared/pulse/tray.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
            },
        });
        const commands = b.createModule(.{
            .root_source_file = b.path("shared/pulse/commands.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
            },
        });
        const text_mod = b.createModule(.{
            .root_source_file = b.path("shared/pulse/text.zig"),
            .target = target,
            .optimize = optimize,
        });
        const path_syntax = b.createModule(.{
            .root_source_file = b.path("shared/fs/path_syntax.zig"),
            .target = target,
            .optimize = optimize,
        });
        const context_mod = b.createModule(.{
            .root_source_file = b.path("shared/pulse/context.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "path_syntax", .module = path_syntax },
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
                .{ .name = "pulse_text", .module = text_mod },
            },
        });
        const ui_model = b.createModule(.{
            .root_source_file = b.path("shared/pulse/ui_model.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
            },
        });
        const owner_timer = b.createModule(.{
            .root_source_file = b.path("shared/pulse/owner_timer.zig"),
            .target = target,
            .optimize = optimize,
        });
        const async_host = b.createModule(.{
            .root_source_file = b.path("shared/pulse/async_host.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
            },
        });
        const task_progress = b.createModule(.{
            .root_source_file = b.path("shared/pulse/task_progress.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
            },
        });
        const pickers = b.createModule(.{
            .root_source_file = b.path("shared/pulse/pickers_compat.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
            },
        });
        const dialogs_v2 = b.createModule(.{
            .root_source_file = b.path("shared/pulse/dialogs_v2_compat.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
            },
        });
        const ui_mount = b.createModule(.{
            .root_source_file = b.path("shared/pulse/ui_mount.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
            },
        });
        const diagnostics = b.createModule(.{
            .root_source_file = b.path("shared/diagnostics/probe_log.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
            },
        });
        const runtime_retention = b.createModule(.{
            .root_source_file = b.path("shared/runtime/retention.zig"),
            .target = target,
            .optimize = optimize,
        });
        const runtime_budget = b.createModule(.{
            .root_source_file = b.path("shared/runtime/budget.zig"),
            .target = target,
            .optimize = optimize,
        });
        const runtime_allocator = b.createModule(.{
            .root_source_file = b.path("shared/runtime/allocator.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{.{ .name = "runtime_budget", .module = runtime_budget }},
        });
        const runtime_group = b.createModule(.{
            .root_source_file = b.path("shared/runtime/group.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{.{ .name = "runtime_allocator", .module = runtime_allocator }},
        });
        const runtime_fifo_task = b.createModule(.{
            .root_source_file = b.path("shared/runtime/fifo_task.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{.{ .name = "runtime_group", .module = runtime_group }},
        });
        const runtime_event_log = b.createModule(.{
            .root_source_file = b.path("shared/runtime/event_log.zig"),
            .target = target,
            .optimize = optimize,
        });
        const runtime_temp_store = b.createModule(.{
            .root_source_file = b.path("shared/runtime/temp_store.zig"),
            .target = target,
            .optimize = optimize,
        });
        const process_windows_tree = b.createModule(.{
            .root_source_file = b.path("shared/process/windows_tree.zig"),
            .target = target,
            .optimize = optimize,
        });
        const process_trust = b.createModule(.{
            .root_source_file = b.path("shared/process/trust.zig"),
            .target = target,
            .optimize = optimize,
        });
        const runtime_latest_task = b.createModule(.{
            .root_source_file = b.path("shared/runtime/latest_task.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{.{ .name = "runtime_group", .module = runtime_group }},
        });
        const process_mod = b.createModule(.{
            .root_source_file = b.path("shared/process/run.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "runtime_budget", .module = runtime_budget },
                .{ .name = "runtime_allocator", .module = runtime_allocator },
                .{ .name = "process_windows_tree", .module = process_windows_tree },
                .{ .name = "process_trust", .module = process_trust },
                .{ .name = "runtime_event_log", .module = runtime_event_log },
            },
        });
        const vcs_capabilities = b.createModule(.{
            .root_source_file = b.path("shared/vcs/capabilities.zig"),
            .target = target,
            .optimize = optimize,
        });
        const vcs_identity = b.createModule(.{
            .root_source_file = b.path("shared/vcs/identity.zig"),
            .target = target,
            .optimize = optimize,
        });
        const vcs_risk = b.createModule(.{
            .root_source_file = b.path("shared/vcs/risk.zig"),
            .target = target,
            .optimize = optimize,
        });
        const vcs_detect = b.createModule(.{
            .root_source_file = b.path("shared/vcs/detect.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{.{ .name = "vcs_identity", .module = vcs_identity }},
        });
        const vcs_provider = b.createModule(.{
            .root_source_file = b.path("shared/vcs/provider.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_detect", .module = vcs_detect },
            },
        });
        const vcs_cli = b.createModule(.{
            .root_source_file = b.path("shared/vcs/cli.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_test_config", .module = vcs_test_config },
            },
        });
        const vcs_snapshot = b.createModule(.{
            .root_source_file = b.path("shared/vcs/snapshot.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{.{ .name = "vcs_identity", .module = vcs_identity }},
        });
        const vcs_session = b.createModule(.{
            .root_source_file = b.path("shared/vcs/session.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "runtime_latest_task", .module = runtime_latest_task },
                .{ .name = "runtime_group", .module = runtime_group },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_snapshot", .module = vcs_snapshot },
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_detect", .module = vcs_detect },
            },
        });
        const vcs_panel = b.createModule(.{
            .root_source_file = b.path("shared/vcs/panel.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_session", .module = vcs_session },
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_detect", .module = vcs_detect },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_ui_model", .module = ui_model },
            },
        });
        const vcs_host_query = b.createModule(.{
            .root_source_file = b.path("shared/vcs/host_query.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_ui_mount", .module = ui_mount },
                .{ .name = "pulse_task_progress", .module = task_progress },
                .{ .name = "pulse_diagnostics", .module = diagnostics },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
                .{ .name = "pulse_context", .module = context_mod },
                .{ .name = "pulse_async_host", .module = async_host },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_panel", .module = vcs_panel },
                .{ .name = "pulse_ui_model", .module = ui_model },
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_detect", .module = vcs_detect },
            },
        });
        const vcs_host_integrations = b.createModule(.{
            .root_source_file = b.path("shared/vcs/host_integrations.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_host", .module = host },
                .{ .name = "pulse_diagnostics", .module = diagnostics },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_panel", .module = vcs_panel },
                .{ .name = "vcs_host_query", .module = vcs_host_query },
            },
        });
        const vcs_git = b.createModule(.{
            .root_source_file = b.path("shared/vcs/providers/git.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_detect", .module = vcs_detect },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_session", .module = vcs_session },
                .{ .name = "vcs_panel", .module = vcs_panel },
                .{ .name = "pulse_ui_model", .module = ui_model },
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_test_config", .module = vcs_test_config },
            },
        });
        const vcs_jj = b.createModule(.{
            .root_source_file = b.path("shared/vcs/providers/jj.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_detect", .module = vcs_detect },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_session", .module = vcs_session },
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_test_config", .module = vcs_test_config },
            },
        });
        const vcs_svn = b.createModule(.{
            .root_source_file = b.path("shared/vcs/providers/svn.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_detect", .module = vcs_detect },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_session", .module = vcs_session },
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_test_config", .module = vcs_test_config },
            },
        });
        const vcs_hg = b.createModule(.{
            .root_source_file = b.path("shared/vcs/providers/hg.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_capabilities", .module = vcs_capabilities },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_detect", .module = vcs_detect },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_session", .module = vcs_session },
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_test_config", .module = vcs_test_config },
            },
        });
        const vcs_approval = b.createModule(.{
            .root_source_file = b.path("shared/vcs/approval.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_detect", .module = vcs_detect },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_git", .module = vcs_git },
                .{ .name = "vcs_host_query", .module = vcs_host_query },
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "process_trust", .module = process_trust },
                .{ .name = "vcs_test_config", .module = vcs_test_config },
                .{ .name = "pulse_async_host", .module = async_host },
                .{ .name = "pulse_abi", .module = abi },
            },
        });
        const vcs_windows_evidence = b.createModule(.{
            .root_source_file = b.path("shared/vcs/windows_evidence.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_approval", .module = vcs_approval },
                .{ .name = "vcs_provider", .module = vcs_provider },
            },
        });
        const vcs_git_index_transaction = b.createModule(.{
            .root_source_file = b.path("shared/vcs/git_index_transaction.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_approval", .module = vcs_approval },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_windows_evidence", .module = vcs_windows_evidence },
                .{ .name = "process_trust", .module = process_trust },
                .{ .name = "vcs_cli", .module = vcs_cli },
            },
        });
        const vcs_git_commit_transaction = b.createModule(.{
            .root_source_file = b.path("shared/vcs/git_commit_transaction.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_approval", .module = vcs_approval },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_windows_evidence", .module = vcs_windows_evidence },
                .{ .name = "process_trust", .module = process_trust },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_git_index_transaction", .module = vcs_git_index_transaction },
            },
        });
        const vcs_git_workspace_transaction = b.createModule(.{
            .root_source_file = b.path("shared/vcs/git_workspace_transaction.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_approval", .module = vcs_approval },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_windows_evidence", .module = vcs_windows_evidence },
                .{ .name = "process_trust", .module = process_trust },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_git_index_transaction", .module = vcs_git_index_transaction },
                .{ .name = "vcs_git_commit_transaction", .module = vcs_git_commit_transaction },
            },
        });
        const vcs_git_remote_sync = b.createModule(.{
            .root_source_file = b.path("shared/vcs/git_remote_sync.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_process", .module = process_mod },
                .{ .name = "vcs_provider", .module = vcs_provider },
                .{ .name = "vcs_approval", .module = vcs_approval },
                .{ .name = "vcs_identity", .module = vcs_identity },
                .{ .name = "vcs_windows_evidence", .module = vcs_windows_evidence },
                .{ .name = "process_trust", .module = process_trust },
                .{ .name = "vcs_cli", .module = vcs_cli },
                .{ .name = "vcs_git_index_transaction", .module = vcs_git_index_transaction },
                .{ .name = "vcs_git_commit_transaction", .module = vcs_git_commit_transaction },
            },
        });
        const secret_protection = b.createModule(.{
            .root_source_file = b.path("shared/security/secret_protection.zig"),
            .target = target,
            .optimize = optimize,
        });
        const companion_library = b.createModule(.{
            .root_source_file = b.path("shared/companion_extension.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "runtime_retention", .module = runtime_retention },
                .{ .name = "runtime_budget", .module = runtime_budget },
                .{ .name = "runtime_group", .module = runtime_group },
                .{ .name = "runtime_temp_store", .module = runtime_temp_store },
                .{ .name = "process_trust", .module = process_trust },
                .{ .name = "pulse_process", .module = process_mod },
            },
        });
        const shelf_model = b.createModule(.{
            .root_source_file = b.path("shared/shelf/model.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "pulse_tray", .module = tray },
                .{ .name = "path_syntax", .module = path_syntax },
            },
        });
        const shelf_action = b.createModule(.{
            .root_source_file = b.path("shared/shelf/action.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "shelf_model", .module = shelf_model },
            },
        });
        const shelf_geometry = b.createModule(.{
            .root_source_file = b.path("shared/shelf/geometry.zig"),
            .target = target,
            .optimize = optimize,
        });
        const shelf_motion = b.createModule(.{
            .root_source_file = b.path("shared/shelf/motion.zig"),
            .target = target,
            .optimize = optimize,
        });
        const shelf_reducer = b.createModule(.{
            .root_source_file = b.path("shared/shelf/reducer.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "shelf_model", .module = shelf_model },
                .{ .name = "shelf_action", .module = shelf_action },
                .{ .name = "shelf_geometry", .module = shelf_geometry },
            },
        });
        const pulse_shelf = b.createModule(.{
            .root_source_file = b.path("shared/shelf/shelf.zig"),
            .target = target,
            .optimize = optimize,
            .imports = &.{
                .{ .name = "pulse_abi", .module = abi },
                .{ .name = "pulse_raw", .module = raw },
                .{ .name = "shelf_model", .module = shelf_model },
                .{ .name = "shelf_action", .module = shelf_action },
                .{ .name = "shelf_geometry", .module = shelf_geometry },
                .{ .name = "shelf_motion", .module = shelf_motion },
                .{ .name = "shelf_reducer", .module = shelf_reducer },
            },
        });
        const sdk_peer_endpoint = b.createModule(.{ .root_source_file = b.path("shared/process/sdk_peer_endpoint.zig"), .target = target, .optimize = optimize });
        const render_style = b.createModule(.{ .root_source_file = b.path("shared/render/style_config.zig"), .target = target, .optimize = optimize });
        var modules = Modules{ .raw = raw, .abi = abi, .host = host, .commands = commands, .context = context_mod, .ui_model = ui_model, .ui_mount = ui_mount, .diagnostics = diagnostics, .process = process_mod, .text = text_mod, .vcs_capabilities = vcs_capabilities, .vcs_identity = vcs_identity, .vcs_risk = vcs_risk, .vcs_detect = vcs_detect, .vcs_provider = vcs_provider, .vcs_cli = vcs_cli, .vcs_snapshot = vcs_snapshot, .vcs_git = vcs_git, .vcs_jj = vcs_jj, .vcs_svn = vcs_svn, .vcs_hg = vcs_hg };
        modules.all = .{
            .{ .name = "render_style", .module = render_style },
            .{ .name = "companion_library", .module = companion_library },
            .{ .name = "secret_protection", .module = secret_protection },
            .{ .name = "companion_config", .module = companion_config },
            .{ .name = "pulse_raw", .module = raw },
            .{ .name = "pulse_abi", .module = abi },
            .{ .name = "pulse_host", .module = host },
            .{ .name = "pulse_commands", .module = commands },
            .{ .name = "pulse_tray", .module = tray },
            .{ .name = "pulse_context", .module = context_mod },
            .{ .name = "path_syntax", .module = path_syntax },
            .{ .name = "pulse_owner_timer", .module = owner_timer },
            .{ .name = "sdk_peer_endpoint", .module = sdk_peer_endpoint },
            .{ .name = "pulse_task_progress", .module = task_progress },
            .{ .name = "pulse_async_host", .module = async_host },
            .{ .name = "pulse_pickers", .module = pickers },
            .{ .name = "pulse_dialogs_v2", .module = dialogs_v2 },
            .{ .name = "pulse_ui_model", .module = ui_model },
            .{ .name = "pulse_ui_mount", .module = ui_mount },
            .{ .name = "pulse_diagnostics", .module = diagnostics },
            .{ .name = "runtime_retention", .module = runtime_retention },
            .{ .name = "runtime_budget", .module = runtime_budget },
            .{ .name = "runtime_allocator", .module = runtime_allocator },
            .{ .name = "runtime_latest_task", .module = runtime_latest_task },
            .{ .name = "runtime_group", .module = runtime_group },
            .{ .name = "runtime_fifo_task", .module = runtime_fifo_task },
            .{ .name = "runtime_event_log", .module = runtime_event_log },
            .{ .name = "runtime_temp_store", .module = runtime_temp_store },
            .{ .name = "process_windows_tree", .module = process_windows_tree },
            .{ .name = "process_trust", .module = process_trust },
            .{ .name = "pulse_process", .module = process_mod },
            .{ .name = "pulse_text", .module = text_mod },
            .{ .name = "shelf_model", .module = shelf_model },
            .{ .name = "shelf_action", .module = shelf_action },
            .{ .name = "shelf_geometry", .module = shelf_geometry },
            .{ .name = "shelf_motion", .module = shelf_motion },
            .{ .name = "shelf_reducer", .module = shelf_reducer },
            .{ .name = "pulse_shelf", .module = pulse_shelf },
            .{ .name = "vcs_capabilities", .module = vcs_capabilities },
            .{ .name = "vcs_identity", .module = vcs_identity },
            .{ .name = "vcs_risk", .module = vcs_risk },
            .{ .name = "vcs_detect", .module = vcs_detect },
            .{ .name = "vcs_provider", .module = vcs_provider },
            .{ .name = "vcs_cli", .module = vcs_cli },
            .{ .name = "vcs_snapshot", .module = vcs_snapshot },
            .{ .name = "vcs_session", .module = vcs_session },
            .{ .name = "vcs_panel", .module = vcs_panel },
            .{ .name = "vcs_host_query", .module = vcs_host_query },
            .{ .name = "vcs_host_integrations", .module = vcs_host_integrations },
            .{ .name = "vcs_git", .module = vcs_git },
            .{ .name = "vcs_approval", .module = vcs_approval },
            .{ .name = "vcs_windows_evidence", .module = vcs_windows_evidence },
            .{ .name = "vcs_git_index_transaction", .module = vcs_git_index_transaction },
            .{ .name = "vcs_git_commit_transaction", .module = vcs_git_commit_transaction },
            .{ .name = "vcs_git_workspace_transaction", .module = vcs_git_workspace_transaction },
            .{ .name = "vcs_git_remote_sync", .module = vcs_git_remote_sync },
            .{ .name = "vcs_jj", .module = vcs_jj },
            .{ .name = "vcs_svn", .module = vcs_svn },
            .{ .name = "vcs_hg", .module = vcs_hg },
            .{ .name = "vcs_test_config", .module = vcs_test_config },
        };
        return modules;
    }

    fn imports(self: *const Modules) []const std.Build.Module.Import {
        return &self.all;
    }
};

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{ .default_target = .{
        .cpu_arch = .x86_64,
        .os_tag = .windows,
        .abi = .msvc,
    } });
    const optimize = b.standardOptimizeOption(.{});

    const vcs_test_options = b.addOptions();
    const environ = &b.graph.environ_map;
    vcs_test_options.addOption([]const u8, "path", environ.get("PATH") orelse "");
    vcs_test_options.addOption([]const u8, "system_root", environ.get("SystemRoot") orelse environ.get("SYSTEMROOT") orelse "");
    vcs_test_options.addOption(bool, "require_git", std.mem.eql(u8, environ.get("PULSE_REQUIRE_GIT") orelse "", "1"));
    vcs_test_options.addOption(bool, "require_jj", std.mem.eql(u8, environ.get("PULSE_REQUIRE_JJ") orelse "", "1"));
    vcs_test_options.addOption(bool, "require_svn", std.mem.eql(u8, environ.get("PULSE_REQUIRE_SVN") orelse "", "1"));
    vcs_test_options.addOption([]const u8, "svn_working_copy", environ.get("PULSE_TEST_SVN_WC") orelse "");
    vcs_test_options.addOption(bool, "require_hg", std.mem.eql(u8, environ.get("PULSE_REQUIRE_HG") orelse "", "1"));
    vcs_test_options.addOption([]const u8, "hg_working_copy", environ.get("PULSE_TEST_HG_WC") orelse "");
    const vcs_test_config = vcs_test_options.createModule();

    const companion_options = b.addOptions();
    const runtime_digest = b.option([]const u8, "companion-runtime-sha256", "Approved runtime DLL digest for bundled Companion") orelse "";
    const helper_digest = b.option([]const u8, "companion-helper-sha256", "Approved bundled helper digest") orelse "";
    for ([_][]const u8{ runtime_digest, helper_digest }) |digest| {
        if (digest.len == 0) continue;
        if (digest.len != 64 or !isHexDigest(digest)) {
            @panic("companion digest options must be exactly 64 hex characters; a trailing CR from a CRLF file silently disables the pin");
        }
    }
    companion_options.addOption([]const u8, "runtime_sha256", runtime_digest);
    companion_options.addOption([]const u8, "helper_sha256", helper_digest);
    const companion_config = companion_options.createModule();

    var dll_modules = Modules.add(b, target, optimize, vcs_test_config, companion_config);
    const dll = b.addLibrary(.{
        .name = "pulse_abi_probe",
        .linkage = .dynamic,
        .root_module = b.createModule(.{
            .root_source_file = b.path("extensions/abi-probe/main.zig"),
            .target = target,
            .optimize = optimize,
            .imports = dll_modules.imports(),
        }),
    });
    b.installArtifact(dll);

    const hello_panel = b.addLibrary(.{
        .name = "pulse_hello_panel",
        .linkage = .dynamic,
        .root_module = b.createModule(.{
            .root_source_file = b.path("extensions/hello-panel/main.zig"),
            .target = target,
            .optimize = optimize,
            .imports = dll_modules.imports(),
        }),
    });
    b.installArtifact(hello_panel);

    // Product recipes own their artifact and native-library declarations.
    // The common module registry, options and test orchestration stay here.
    const desktop_target = b.resolveTargetQuery(.{ .cpu_arch = .x86_64, .os_tag = .windows, .abi = .gnu });
    const desktop_modules = Modules.add(b, desktop_target, optimize, vcs_test_config, companion_config);
    const share_config = share_build.add(b, target, desktop_target, optimize, dll_modules.imports(), desktop_modules.imports(), &isHexDigest);
    var shelf_native: std.ArrayList([]const u8) = .empty;
    discoverFiles(b, "extensions/smart-shelf", &.{ "_win32.c", "_win32.cpp" }, &shelf_native);
    var shelf_c: std.ArrayList([]const u8) = .empty;
    var shelf_cpp: std.ArrayList([]const u8) = .empty;
    shelf_c.append(b.allocator, "extensions/smart-shelf/win32_surface.c") catch @panic("OOM");
    for (shelf_native.items) |path| {
        const list = if (std.mem.endsWith(u8, path, ".cpp")) &shelf_cpp else &shelf_c;
        list.append(b.allocator, path) catch @panic("OOM");
    }
    const shelf_vulkan = b.option(bool, "shelf-vulkan", "Build opt-in experimental Smart Shelf Vulkan lens (requires prepared headers/SPIR-V)") orelse false;
    shelf_build.add(b, target, optimize, dll_modules.imports(), shelf_c.items, shelf_cpp.items, shelf_vulkan);
    vcs_build.add(b, target, optimize, dll_modules.imports());

    const pet_target = b.resolveTargetQuery(.{ .cpu_arch = .x86_64, .os_tag = .windows, .abi = .gnu });
    const pet_modules = Modules.add(b, pet_target, optimize, vcs_test_config, companion_config);
    companion_build.add(b, target, pet_target, optimize, dll_modules.imports(), pet_modules.imports());

    // Every module also runs its own tests on the host target, so the wrappers
    // are checked even when the probe does not use them yet.
    var host_modules = Modules.add(b, b.graph.host, .Debug, vcs_test_config, companion_config);
    const locked_source = b.createModule(.{
        .root_source_file = b.path("extensions/vcs-panel/locked_source.zig"),
        .target = b.graph.host,
        .optimize = .Debug,
        .imports = host_modules.imports(),
    });
    companion_build.addImportIntegration(b, host_modules.imports());
    const registered_test_sources = [_][]const u8{
        "extensions/abi-probe/main.zig",
        "extensions/hello-panel/main.zig",
        "shared/security/secret_protection.zig",
        "shared/diagnostics/probe_log.zig",
        "shared/process/run.zig",
        "shared/process/sdk_peer_endpoint.zig",
        "shared/runtime/budget.zig",
        "shared/runtime/retention.zig",
        "shared/runtime/allocator.zig",
        "shared/runtime/latest_task.zig",
        "shared/runtime/group.zig",
        "shared/runtime/fifo_task.zig",
        "shared/runtime/event_log.zig",
        "shared/runtime/temp_store.zig",
        "shared/process/windows_tree.zig",
        "shared/process/trust.zig",
        "shared/pulse/abi.zig",
        "shared/pulse/text.zig",
        "shared/pulse/host.zig",
        "shared/pulse/commands.zig",
        "shared/pulse/tray.zig",
        "shared/pulse/context.zig",
        "shared/fs/path_syntax.zig",
        "shared/pulse/async_host.zig",
        "shared/pulse/owner_timer.zig",
        "shared/pulse/task_progress.zig",
        "shared/pulse/pickers_compat.zig",
        "shared/pulse/dialogs_v2_compat.zig",
        "shared/pulse/ui_model.zig",
        "shared/pulse/ui_mount.zig",
        "shared/render/style_config.zig",
    } ++ share_build.test_sources ++ shelf_build.test_sources ++ vcs_build.test_sources ++ companion_build.test_sources;
    var test_sources: std.ArrayList([]const u8) = .empty;
    test_sources.appendSlice(b.allocator, &registered_test_sources) catch @panic("OOM");
    // Track the existing parent so creating an optional product directory
    // also invalidates configuration. Missing children are not dependencies.
    b.dependOnDirectoryContents(b.path("tests"));
    for ([_][]const u8{ "tests/share", "tests/shelf", "tests/vcs", "tests/companion", "tests/shared" }) |dir| {
        discoverFiles(b, dir, &.{"_test.zig"}, &test_sources);
    }
    const test_step = b.step("test", "Run native ABI, wrapper and lifecycle regression tests");
    const companion_tests = b.step("test-companion", "Run companion unit and shared runtime tests");
    const vcs_tests = b.step("test-vcs", "Run VCS unit and shared runtime tests");
    const test_desktop_digest = b.addOptions();
    test_desktop_digest.addOption([]const u8, "sha256", "");
    const share_tests = b.step("test-share", "Run Share transfer and native UI foundation tests");
    const shelf_tests = b.step("test-shelf", "Run Smart Shelf interaction core and provisional adapter tests");
    for (test_sources.items) |source| {
        const unit_tests = b.addTest(.{
            .root_module = b.createModule(.{
                .root_source_file = b.path(source),
                .target = b.graph.host,
                .optimize = .Debug,
                .imports = host_modules.imports(),
            }),
        });
        if (std.mem.eql(u8, source, "extensions/smart-shelf/main.zig") and b.graph.host.result.os.tag == .windows) shelf_build.addNative(unit_tests.root_module, shelf_c.items, shelf_cpp.items);
        if (std.mem.eql(u8, source, "extensions/share/main.zig")) {
            unit_tests.root_module.addImport("share_config", share_config);
            unit_tests.root_module.addOptions("share_desktop_digest", test_desktop_digest);
        }
        if (std.mem.eql(u8, source, "extensions/vcs-panel/main.zig")) {
            unit_tests.root_module.addImport("vcs_native_source", locked_source);
        }
        const run = b.addRunArtifact(unit_tests);
        test_step.dependOn(&run.step);
        if (std.mem.startsWith(u8, source, "tests/share/") or std.mem.startsWith(u8, source, "shared/share/") or std.mem.startsWith(u8, source, "extensions/share/") or std.mem.startsWith(u8, source, "shared/fs/") or std.mem.eql(u8, source, "shared/pulse/async_host.zig") or std.mem.eql(u8, source, "shared/pulse/owner_timer.zig") or std.mem.eql(u8, source, "shared/pulse/context.zig") or std.mem.eql(u8, source, "shared/pulse/tray.zig"))
            share_tests.dependOn(&run.step);
        if (std.mem.startsWith(u8, source, "tests/shelf/") or std.mem.startsWith(u8, source, "shared/shelf/") or std.mem.startsWith(u8, source, "extensions/smart-shelf/") or std.mem.startsWith(u8, source, "shared/fs/") or std.mem.startsWith(u8, source, "shared/render/") or std.mem.eql(u8, source, "shared/pulse/tray.zig") or std.mem.eql(u8, source, "shared/pulse/owner_timer.zig"))
            shelf_tests.dependOn(&run.step);
        const runtime = std.mem.startsWith(u8, source, "shared/runtime/") or std.mem.startsWith(u8, source, "shared/process/") or std.mem.startsWith(u8, source, "shared/security/") or std.mem.startsWith(u8, source, "shared/fs/") or std.mem.eql(u8, source, "shared/pulse/async_host.zig") or std.mem.eql(u8, source, "shared/pulse/owner_timer.zig") or std.mem.eql(u8, source, "shared/pulse/context.zig");
        if (runtime or std.mem.startsWith(u8, source, "tests/companion/") or std.mem.startsWith(u8, source, "shared/companion/") or std.mem.eql(u8, source, "extensions/companion/main.zig") or std.mem.eql(u8, source, "shared/companion_extension.zig"))
            companion_tests.dependOn(&run.step);
        if (runtime or std.mem.startsWith(u8, source, "tests/vcs/") or std.mem.eql(u8, source, "shared/pulse/ui_mount.zig") or std.mem.startsWith(u8, source, "shared/vcs/") or std.mem.startsWith(u8, source, "extensions/vcs-panel/"))
            vcs_tests.dependOn(&run.step);
    }
}

/// Build-time validation for approved-digest options: exactly 64 hex characters.
fn isHexDigest(value: []const u8) bool {
    for (value) |c| if (!std.ascii.isHex(c)) return false;
    return true;
}

// Only opt-in suffixes in caller-owned, nonrecursive directories.
// No arbitrary executables, dependencies or source-tree walk.
// Directory entries are borrowed until next(); copy the path into the build arena.
fn discoverFiles(b: *std.Build, root: []const u8, suffixes: []const []const u8, sources: *std.ArrayList([]const u8)) void {
    const io = b.graph.io;
    // Zig 0.17.1: Cache.Path replaces the removed Build.build_root/pathFromRoot.
    var dir = b.root.openDir(io, root, .{ .iterate = true, .follow_symlinks = false }) catch |err| switch (err) {
        error.FileNotFound => return,
        else => std.debug.panic("cannot scan {s}: {s}", .{ root, @errorName(err) }),
    };
    defer dir.close(io);
    // Only register a directory once it has been opened successfully.
    b.dependOnDirectoryContents(b.path(root));
    var it = dir.iterate();
    var found: std.ArrayList([]const u8) = .empty;
    while (it.next(io) catch |err| std.debug.panic("cannot enumerate {s}: {s}", .{ root, @errorName(err) })) |entry| {
        const matches = for (suffixes) |suffix| {
            if (std.mem.endsWith(u8, entry.name, suffix)) break true;
        } else false;
        if (!matches) continue;
        if (entry.kind != .file) std.debug.panic("discovered source must be a regular file: {s}/{s}", .{ root, entry.name });
        if (found.items.len >= 256) @panic("too many discovered source files");
        found.append(b.allocator, b.fmt("{s}/{s}", .{ root, entry.name })) catch @panic("OOM");
    }
    std.mem.sort([]const u8, found.items, {}, lessPath);
    for (found.items) |path| {
        for (sources.items) |previous| {
            if (std.mem.eql(u8, previous, path)) std.debug.panic("duplicate discovered source: {s}", .{path});
        }
        sources.append(b.allocator, path) catch @panic("OOM");
    }
}

fn lessPath(_: void, left: []const u8, right: []const u8) bool {
    return std.mem.lessThan(u8, left, right);
}
