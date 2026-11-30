# Pulse native SDK boundary matrix

Pinned Pulse 1.0.62, SDK preview 3, ABI 1, revision `edaa34117f76188801e9a90c741924fea31804e3`. [Official headers](https://github.com/jimmgreen/pulse/tree/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse). `shared/pulse/interfaces.zig` contains **37 queryable versioned tables** from 28 interfaces; `abi.h` and `ui.h` supply common types, not additional queryable services. Typed native queries validate size/version through Host.sdk; diagnostic report checks presence of function pointers, not authorization or successful execution. All methods remain native-only until individually brokered. Policy labels are local review categories, not official permission strings. Native callers must follow upstream owner-thread, lifetime, size, cancellation, resource and permission rules; method pointer presence never grants rights.

| Header | Scope and boundary | Native versions |
| --- | --- | --- |
| [abi.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/abi.h) | ABI 生命周期、宿主表、版本、状态、借用 UTF-8 字符串。不是可查询服务；禁止脚本持有指针。 | Common types |
| [ui.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/ui.h) | 公共 UI 状态及点击回调类型；没有独立 pulse.ui 服务。 | Common types |
| [context.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/context.h) | 同步读取已加载目录/选择，订阅变化；回调数据借用，虚拟或加载中上下文可能不可用。 | V1 |
| [commands.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/commands.h) | 注册/注销本插件命令；V2 更新描述和 flags；最多 32 个命令/attachment，宿主上下文快捷键，不是任意命令执行器或全局快捷键配置器。 | V1, V2 |
| [dispatch.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/dispatch.h) | 任意线程投递/取消；最多 128 个待处理回调，取消成功阻止回调开始；不暴露函数指针。 | V1 |
| [preview.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/preview.h) | 注册/注销本插件预览提供者（<=16）；不是读取别的插件预览，读取 Shell 预览走 shell。 | V1 |
| [ui_model.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/ui_model.h) | 宿主模型面板、命令订阅、状态；借用数据复制，订阅/关闭同步失效。 | V1 |
| [ui_data.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/ui_data.h) | 数据提供者注册、绑定、请求、发布；除 publish 外为 UI 线程，需处理取消和请求生命周期。 | V1 |
| [ui_mount.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/ui_mount.h) | 移动/查询本插件面板和挂载订阅；不是任意窗口控制。 | V1 |
| [ui_events.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/ui_events.h) | 面板状态事件订阅和注销，通知退出后派发；不是全局键鼠监听。 | V1 |
| [dialogs.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/dialogs.h) | 宿主绘制对话框、状态和关闭；V2 添加命令订阅/更新/读取；必须持有对话框并清理。 | V1, V2 |
| [directories.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/directories.h) | 异步目录打开、分页快照、刷新、条目、监视、取消与关闭；目录 ID 和 snapshot ID 属于本会话。 | V1 |
| [fileops.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/fileops.h) | 受控操作提交、查询、取消；V2 指定目录，V3 指定快照条目，V4 目录树复制与单项结果；必须尊重宿主审核及 operations.own。 | V1, V2, V3, V4 |
| [files.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/files.h) | 当前目录和分页读取；重命名先准备计划，再由宿主真实审核确认；只可查询/取消自己的任务。 | V1 |
| [resources.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/resources.h) | 资源 stat、自己的设置读写、审计列表及取消；不是任意文件读取或任意插件存储。 | V1 |
| [settings_pages.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/settings_pages.h) | 创建本插件设置页、查询其接口、移除；V2 支持最多六个标签、状态、侧预览；不是修改官方快捷键设置页面。 | V1, V2 |
| [staging.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/staging.h) | 创建/选择目标、提交、获取、取消、释放受控 staging 会话；不是绕过确认的文件复制服务。 | V1 |
| [tasks.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/tasks.h) | 创建自有后台任务、查询/取消/释放；不枚举全局或其他插件任务；工作回调不直接访问 UI。 | V1 |
| [associations.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/associations.h) | 异步关联查询/应用/移除，打开 Windows 选择器/默认应用；涉及系统关联变更，应独立显式授权。 | V1 |
| [columns.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/columns.h) | 注册自有列和 badge，更新/失效/注销；提供者在宿主工作线程执行、借用批次、需遵守取消；不是读取任意列。 | V1 |
| [diagnostics.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/diagnostics.h) | 本会话的最近结构化错误读取/清除，不是全局日志或其他插件错误。 | V1 |
| [fileevents.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/fileevents.h) | 只读订阅 Pulse 执行完成的文件操作，不是通用文件系统监控。 | V1 |
| [icons.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/icons.h) | 注册、更新、注销本插件图标，解析内置图标；V2 resolve_icon；<=64 动态图标/会话，不是任意图标像素读取。 | V1, V2 |
| [pickers.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/pickers.h) | 异步文件打开、保存、目录/快速选择及取消；用户选择不等于授予其他文件权限。 | V1 |
| [search.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/search.h) | PulseIndex 有界异步搜索、请求 ID、取消；不是网络检索。 | V1 |
| [shell.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/shell.h) | 颜色标签目录、查询/设置标签、受控 Shell 菜单会话、隔离预览读取；不是任意 shell 命令执行。 | V1 |
| [statusbar.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/statusbar.h) | 添加/更新/显隐/移除本插件状态栏项，点击回调 UI 线程；不接管其他状态栏项。 | V1 |
| [tray.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/tray.h) | 暂存区快照、收集、移除、清空、释放至目录、订阅；写入与移动/释放各自授权，提交不等同实际落盘完成。 | V1 |
| [vfs.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/vfs.h) | 注册自有虚拟挂载、失效和导航；工作线程枚举/物化/修改，宿主临时路径及回调生命周期；不是任意远程文件系统访问。 | V1 |
| [workbench.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/workbench.h) | V1 通知、导航、文本 diff、剪贴板；V2 搜索、矩形来源揭示、主题；V3 语言/订阅。回调和参数按 UI 线程/宿主契约。 | V1, V2, V3 |

## Exact method inventory

- `pulse.context` V1: `get`, `subscribe`, `unsubscribe`, `get_selection`.
- `pulse.commands` V1: `register_command`, `unregister_command`.
- `pulse.commands` V2: `register_command`, `unregister_command`, `update_command`, `set_command_flags`.
- `pulse.dispatch` V1: `post`, `cancel`.
- `pulse.preview` V1: `register_provider`, `unregister_provider`.
- `pulse.ui.model` V1: `create`, `update`, `subscribe_command`, `set_states`, `get_state`, `unsubscribe`, `close`.
- `pulse.ui.data` V1: `register_provider`, `unregister_provider`, `bind`, `unbind`, `request`, `publish`.
- `pulse.ui.mount` V1: `set`, `get`, `subscribe`, `unsubscribe`.
- `pulse.ui.events` V1: `subscribe_state`, `unsubscribe`.
- `pulse.dialogs` V1: `show`, `set_states`, `close`.
- `pulse.dialogs` V2: `show`, `set_states`, `close`, `subscribe_command`, `unsubscribe_command`, `update_model`, `get_state`.
- `pulse.directories` V1: `open`, `refresh`, `list`, `open_entry`, `watch`, `unwatch`, `close`, `cancel`.
- `pulse.fileops` V1: `submit`, `get`, `cancel`.
- `pulse.fileops` V2: `submit`, `get`, `cancel`, `submit_to_directory`.
- `pulse.fileops` V3: `submit`, `get`, `cancel`, `submit_to_directory`, `submit_entries`.
- `pulse.fileops` V4: `submit`, `get`, `cancel`, `submit_to_directory`, `submit_entries`, `submit_directory_tree`, `get_item`.
- `pulse.files` V1: `current_directory`, `list`, `prepare_rename`, `commit_rename`, `task_get`, `task_cancel`, `cancel_request`.
- `pulse.resources` V1: `stat`, `settings_get`, `settings_set`, `audit_list`, `cancel_request`.
- `pulse.settings.pages` V1: `create`, `query`, `remove`.
- `pulse.settings.pages` V2: `create`, `query`, `remove`, `create_tab`, `set_status`, `set_side_preview`.
- `pulse.staging` V1: `create`, `commit`, `get`, `cancel`, `release`, `choose_destination`.
- `pulse.tasks` V1: `create`, `cancel`, `get`, `release`.
- `pulse.associations` V1: `query`, `apply`, `remove`, `cancel`, `open_chooser`, `open_default_apps`.
- `pulse.columns` V1: `register_column`, `register_badge`, `set_title`, `invalidate`, `unregister`.
- `pulse.diagnostics` V1: `get_last_error`, `clear_last_error`.
- `pulse.fileevents` V1: `subscribe`, `unsubscribe`.
- `pulse.icons` V1: `register_icon`, `update_icon`, `unregister_icon`, `resolve_builtin`.
- `pulse.icons` V2: `register_icon`, `update_icon`, `unregister_icon`, `resolve_builtin`, `resolve_icon`.
- `pulse.pickers` V1: `open_files`, `save_file`, `pick_folders`, `quick_pick`, `cancel`.
- `pulse.search` V1: `query`, `cancel`.
- `pulse.shell` V1: `get_tag_catalog`, `get_path_tags`, `set_path_tag`, `query_context_menu`, `invoke_context_menu`, `close_context_menu`, `read_preview`, `cancel_preview`.
- `pulse.statusbar` V1: `add_item`, `update_item`, `set_visible`, `remove_item`.
- `pulse.tray` V1: `snapshot`, `collect`, `remove_item`, `clear`, `release_to_directory`, `subscribe`, `unsubscribe`.
- `pulse.vfs` V1: `register_mount`, `unregister_mount`, `invalidate_path`, `open_path`.
- `pulse.workbench` V1: `show_snack`, `show_notice`, `reveal_path`, `show_text_diff`, `set_clipboard_text`.
- `pulse.workbench` V2: `show_snack`, `show_notice`, `reveal_path`, `show_text_diff`, `set_clipboard_text`, `open_search`, `reveal_path_from_rect`, `query_appearance`, `subscribe_appearance`, `unsubscribe_appearance`.
- `pulse.workbench` V3: `show_snack`, `show_notice`, `reveal_path`, `show_text_diff`, `set_clipboard_text`, `open_search`, `reveal_path_from_rect`, `query_appearance`, `subscribe_appearance`, `unsubscribe_appearance`, `query_locale`, `subscribe_locale`, `unsubscribe_locale`.

## Action exposure

The current declaration broker allows only copy path/name, selection advance, refresh, copy live loaded host directory or exactly one host selection, copy-only collect one host selection, reveal one selected tray path, and open host search for one selected tray display name. The latter three host requests report submission, not actual transfer/navigation/search completion. Host-context operations read a fresh synchronous snapshot at explicit invocation; virtual/loading/multiple-selection contexts fail closed. Separate content-bound permissions are mandatory. No raw tables, callback pointers, provider registration, arbitrary Shell menu verbs, silent file mutations, or cross-plugin task enumeration in user definitions. Asynchronous request/provider wrappers require individual lifecycle and permission implementations; typed table coverage is not action-level coverage. UI Automation and native host acceptance remain distinct.

S3 runtime exposure is a separate explicit plan contract (`RUNTIME-SDK.md`), not a generic ABI adapter. Only the listed six tray-oriented steps are admitted. All other native interface methods remain subject to separate lifecycle and permission review.

SDK 3 read-only RPC probes every pinned table by exact enum tag and returns only version/pointer counts. Individual host method execution still requires dedicated adapters. See RUNTIME-SDK-3.md for implemented metadata queries and outstanding coverage.

SDK 3 additionally has dedicated native broker adapters for commands, panels, settings/statusbar, UI data, Preview V1 metadata preview, Columns V1 size-threshold columns/badges, and VFS V1 read-only scalar mount/list/stat/invalidate/navigation and single-file/bounded sibling extraction. Share/VCS opt-in peer endpoints expose bounded status queries and user-confirmed open hints. Each Lua capability is separately digest-authorized; arbitrary general-purpose VFS modification, arbitrary UI trees and callback script execution remain denied. The method inventory above is not a claim that every method is callable by Lua. See RUNTIME-SDK-3.md for exact admitted RPC names and lifecycle rules.

Additional explicit adapters: Workbench V3 locale, Diagnostics V1 own status/sequence, Commands V2 visibility, native panel/settings scalar update, settings status and statusbar update/visibility. No raw table dispatch, arbitrary host writes or implicit approval.

Writable VFS is an independent vfs.write capability dependent on vfs.mount; it exposes one in-memory scalar file with atomic CAS change/restore. Bounded declarative layouts are four typed scalar cells under the reviewed panel/settings action. See SDK-METHOD-REFERENCE.md for versioned method-level exposure, including intentionally denied operations.
