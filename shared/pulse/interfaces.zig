//! Public native SDK catalog for the pinned upstream. Typed lookup only;
//! no registration, mutation, or script FFI during discovery.
const raw = @import("pulse_raw");

pub const Policy = enum { native, provider, interactive, mutation, context };
pub const Id = enum {
    context_v1,
    commands_v1,
    commands_v2,
    dispatch_v1,
    preview_v1,
    ui_model_v1,
    ui_data_v1,
    ui_mount_v1,
    ui_events_v1,
    dialogs_v1,
    dialogs_v2,
    directories_v1,
    fileops_v1,
    fileops_v2,
    fileops_v3,
    fileops_v4,
    files_v1,
    resources_v1,
    settings_pages_v1,
    settings_pages_v2,
    staging_v1,
    tasks_v1,
    associations_v1,
    columns_v1,
    diagnostics_v1,
    fileevents_v1,
    icons_v1,
    icons_v2,
    pickers_v1,
    search_v1,
    shell_v1,
    statusbar_v1,
    tray_v1,
    vfs_v1,
    workbench_v1,
    workbench_v2,
    workbench_v3,
};

pub const Spec = struct {
    table: type,
    name: []const u8,
    version: u32,
    methods: []const []const u8,
    policy: Policy,
};

pub fn spec(comptime id: Id) Spec {
    return switch (id) {
        .context_v1 => .{ .table = raw.PulseContextV1, .name = raw.PULSE_CONTEXT_INTERFACE_NAME, .version = 1, .methods = &.{ "get", "subscribe", "unsubscribe", "get_selection" }, .policy = .context },
        .commands_v1 => .{ .table = raw.PulseCommandsV1, .name = raw.PULSE_COMMANDS_INTERFACE_NAME, .version = 1, .methods = &.{ "register_command", "unregister_command" }, .policy = .native },
        .commands_v2 => .{ .table = raw.PulseCommandsV2, .name = raw.PULSE_COMMANDS_INTERFACE_NAME, .version = 2, .methods = &.{ "register_command", "unregister_command", "update_command", "set_command_flags" }, .policy = .native },
        .dispatch_v1 => .{ .table = raw.PulseDispatchV1, .name = raw.PULSE_DISPATCH_INTERFACE, .version = 1, .methods = &.{ "post", "cancel" }, .policy = .native },
        .preview_v1 => .{ .table = raw.PulsePreviewV1, .name = raw.PULSE_PREVIEW_INTERFACE_NAME, .version = 1, .methods = &.{ "register_provider", "unregister_provider" }, .policy = .provider },
        .ui_model_v1 => .{ .table = raw.PulseUiModelV1, .name = raw.PULSE_UI_MODEL_INTERFACE, .version = 1, .methods = &.{ "create", "update", "subscribe_command", "set_states", "get_state", "unsubscribe", "close" }, .policy = .native },
        .ui_data_v1 => .{ .table = raw.PulseUiDataV1, .name = raw.PULSE_UI_DATA_INTERFACE, .version = 1, .methods = &.{ "register_provider", "unregister_provider", "bind", "unbind", "request", "publish" }, .policy = .provider },
        .ui_mount_v1 => .{ .table = raw.PulseUiMountV1, .name = raw.PULSE_UI_MOUNT_INTERFACE, .version = 1, .methods = &.{ "set", "get", "subscribe", "unsubscribe" }, .policy = .native },
        .ui_events_v1 => .{ .table = raw.PulseUiEventsV1, .name = raw.PULSE_UI_EVENTS_INTERFACE_NAME, .version = 1, .methods = &.{ "subscribe_state", "unsubscribe" }, .policy = .native },
        .dialogs_v1 => .{ .table = raw.PulseDialogsV1, .name = raw.PULSE_DIALOGS_INTERFACE_NAME, .version = 1, .methods = &.{ "show", "set_states", "close" }, .policy = .interactive },
        .dialogs_v2 => .{ .table = raw.PulseDialogsV2, .name = raw.PULSE_DIALOGS_INTERFACE_NAME, .version = 2, .methods = &.{ "show", "set_states", "close", "subscribe_command", "unsubscribe_command", "update_model", "get_state" }, .policy = .interactive },
        .directories_v1 => .{ .table = raw.PulseDirectoriesV1, .name = raw.PULSE_DIRECTORIES_INTERFACE_NAME, .version = 1, .methods = &.{ "open", "refresh", "list", "open_entry", "watch", "unwatch", "close", "cancel" }, .policy = .interactive },
        .fileops_v1 => .{ .table = raw.PulseFileOpsV1, .name = raw.PULSE_FILEOPS_INTERFACE_NAME, .version = 1, .methods = &.{ "submit", "get", "cancel" }, .policy = .mutation },
        .fileops_v2 => .{ .table = raw.PulseFileOpsV2, .name = raw.PULSE_FILEOPS_INTERFACE_NAME, .version = 2, .methods = &.{ "submit", "get", "cancel", "submit_to_directory" }, .policy = .mutation },
        .fileops_v3 => .{ .table = raw.PulseFileOpsV3, .name = raw.PULSE_FILEOPS_INTERFACE_NAME, .version = 3, .methods = &.{ "submit", "get", "cancel", "submit_to_directory", "submit_entries" }, .policy = .mutation },
        .fileops_v4 => .{ .table = raw.PulseFileOpsV4, .name = raw.PULSE_FILEOPS_INTERFACE_NAME, .version = 4, .methods = &.{ "submit", "get", "cancel", "submit_to_directory", "submit_entries", "submit_directory_tree", "get_item" }, .policy = .mutation },
        .files_v1 => .{ .table = raw.PulseFilesV1, .name = raw.PULSE_FILES_INTERFACE_NAME, .version = 1, .methods = &.{ "current_directory", "list", "prepare_rename", "commit_rename", "task_get", "task_cancel", "cancel_request" }, .policy = .mutation },
        .resources_v1 => .{ .table = raw.PulseResourcesV1, .name = raw.PULSE_RESOURCES_INTERFACE_NAME, .version = 1, .methods = &.{ "stat", "settings_get", "settings_set", "audit_list", "cancel_request" }, .policy = .native },
        .settings_pages_v1 => .{ .table = raw.PulseSettingsPagesV1, .name = raw.PULSE_SETTINGS_PAGES_INTERFACE_NAME, .version = 1, .methods = &.{ "create", "query", "remove" }, .policy = .native },
        .settings_pages_v2 => .{ .table = raw.PulseSettingsPagesV2, .name = raw.PULSE_SETTINGS_PAGES_INTERFACE_NAME, .version = 2, .methods = &.{ "create", "query", "remove", "create_tab", "set_status", "set_side_preview" }, .policy = .native },
        .staging_v1 => .{ .table = raw.PulseStagingV1, .name = raw.PULSE_STAGING_INTERFACE_NAME, .version = 1, .methods = &.{ "create", "commit", "get", "cancel", "release", "choose_destination" }, .policy = .mutation },
        .tasks_v1 => .{ .table = raw.PulseTasksV1, .name = raw.PULSE_TASKS_INTERFACE_NAME, .version = 1, .methods = &.{ "create", "cancel", "get", "release" }, .policy = .native },
        .associations_v1 => .{ .table = raw.PulseAssociationsV1, .name = raw.PULSE_ASSOCIATIONS_INTERFACE_NAME, .version = 1, .methods = &.{ "query", "apply", "remove", "cancel", "open_chooser", "open_default_apps" }, .policy = .mutation },
        .columns_v1 => .{ .table = raw.PulseColumnsV1, .name = raw.PULSE_COLUMNS_INTERFACE_NAME, .version = 1, .methods = &.{ "register_column", "register_badge", "set_title", "invalidate", "unregister" }, .policy = .provider },
        .diagnostics_v1 => .{ .table = raw.PulseDiagnosticsV1, .name = raw.PULSE_DIAGNOSTICS_INTERFACE_NAME, .version = 1, .methods = &.{ "get_last_error", "clear_last_error" }, .policy = .native },
        .fileevents_v1 => .{ .table = raw.PulseFileEventsV1, .name = raw.PULSE_FILEEVENTS_INTERFACE_NAME, .version = 1, .methods = &.{ "subscribe", "unsubscribe" }, .policy = .native },
        .icons_v1 => .{ .table = raw.PulseIconsV1, .name = raw.PULSE_ICONS_INTERFACE_NAME, .version = 1, .methods = &.{ "register_icon", "update_icon", "unregister_icon", "resolve_builtin" }, .policy = .native },
        .icons_v2 => .{ .table = raw.PulseIconsV2, .name = raw.PULSE_ICONS_INTERFACE_NAME, .version = 2, .methods = &.{ "register_icon", "update_icon", "unregister_icon", "resolve_builtin", "resolve_icon" }, .policy = .native },
        .pickers_v1 => .{ .table = raw.PulsePickersV1, .name = raw.PULSE_PICKERS_INTERFACE_NAME, .version = 1, .methods = &.{ "open_files", "save_file", "pick_folders", "quick_pick", "cancel" }, .policy = .interactive },
        .search_v1 => .{ .table = raw.PulseSearchV1, .name = raw.PULSE_SEARCH_INTERFACE_NAME, .version = 1, .methods = &.{ "query", "cancel" }, .policy = .interactive },
        .shell_v1 => .{ .table = raw.PulseShellV1, .name = raw.PULSE_SHELL_INTERFACE_NAME, .version = 1, .methods = &.{ "get_tag_catalog", "get_path_tags", "set_path_tag", "query_context_menu", "invoke_context_menu", "close_context_menu", "read_preview", "cancel_preview" }, .policy = .mutation },
        .statusbar_v1 => .{ .table = raw.PulseStatusBarV1, .name = raw.PULSE_STATUSBAR_INTERFACE_NAME, .version = 1, .methods = &.{ "add_item", "update_item", "set_visible", "remove_item" }, .policy = .native },
        .tray_v1 => .{ .table = raw.PulseTrayV1, .name = raw.PULSE_TRAY_INTERFACE_NAME, .version = 1, .methods = &.{ "snapshot", "collect", "remove_item", "clear", "release_to_directory", "subscribe", "unsubscribe" }, .policy = .context },
        .vfs_v1 => .{ .table = raw.PulseVfsV1, .name = raw.PULSE_VFS_INTERFACE_NAME, .version = 1, .methods = &.{ "register_mount", "unregister_mount", "invalidate_path", "open_path" }, .policy = .provider },
        .workbench_v1 => .{ .table = raw.PulseWorkbenchV1, .name = raw.PULSE_WORKBENCH_INTERFACE_NAME, .version = 1, .methods = &.{ "show_snack", "show_notice", "reveal_path", "show_text_diff", "set_clipboard_text" }, .policy = .context },
        .workbench_v2 => .{ .table = raw.PulseWorkbenchV2, .name = raw.PULSE_WORKBENCH_INTERFACE_NAME, .version = 2, .methods = &.{ "show_snack", "show_notice", "reveal_path", "show_text_diff", "set_clipboard_text", "open_search", "reveal_path_from_rect", "query_appearance", "subscribe_appearance", "unsubscribe_appearance" }, .policy = .context },
        .workbench_v3 => .{ .table = raw.PulseWorkbenchV3, .name = raw.PULSE_WORKBENCH_INTERFACE_NAME, .version = 3, .methods = &.{ "show_snack", "show_notice", "reveal_path", "show_text_diff", "set_clipboard_text", "open_search", "reveal_path_from_rect", "query_appearance", "subscribe_appearance", "unsubscribe_appearance", "query_locale", "subscribe_locale", "unsubscribe_locale" }, .policy = .context },
    };
}

pub fn Table(comptime id: Id) type {
    return spec(id).table;
}
