# Smart Shelf / 智能暂存区与快捷轮盘

Status: **foundation implemented in source** (`shared/shelf/` + opt-in provisional
`extensions/smart-shelf/`, built via `zig build smart-shelf-dev` and tested via
`zig build test-shelf`), independent follow-up after the current Share release
acceptance. Excluded from the default production install. Native wheel/island rendering,
OLE drop handling and configuration persistence are implemented in source;
official packaging and installed-host acceptance remain pending. The pinned source SDK is Pulse 1.0.62 (Preview 3,
revision `edaa34117f76188801e9a90c741924fea31804e3`).

## 1. Product goal and boundaries

Make the existing Pulse tray a small contextual interaction surface, not another
file manager or desktop dashboard. The user collects content once and invokes
the appropriate existing action with minimal pointer travel. Use the host
StagingTray as the source of truth; no duplicate clipboard/shelf history, hidden
filesystem scans, independent storage catalog, or second transfer engine.
An optional native floating surface and mouse radial menu are two views of the
same actions. Default off; existing host tray and Share behavior remain intact.
Do not delay the current Share candidate for new features.

## 2. Existing capabilities versus gaps

| Capability | Status |
| --- | --- |
| Share tray snapshot, subscription, count, command show/hide | Implemented in `extensions/share/main.zig`; owner observed command visibility |
| Explicit send-tray handoff | Implemented; earlier installed handoff failure still requires H16 retest |
| Shared pure-Zig interaction core (`shared/shelf/*`: model, action registry, DIP geometry, motion scheduler, orthogonal reducer) | Implemented and unit-tested (`zig build test-shelf`); renderer-independent |
| Provisional opt-in Pulse adapter (`extensions/smart-shelf/main.zig`, `zig build smart-shelf-dev`) | Implemented with default-off lifecycle, optional `pulse.tray` V1 degradation, and owner-local actions (`shelf.copy_path`, `shelf.select_next`, `shelf.refresh`, `shelf.close`); mock-host tested only (NOT HOST PASS) |
| SDK collect/remove/clear/release | Public `pulse.tray` V1 supports them; Share write not implemented |
| Item-level selection and verified receive-to-tray | Core `SelectionTicket` implemented; verified receive-to-tray collect flow planned |
| All named shelves / typed text, link, image / native renderer actions | Not exposed by the current tray contract; request upstream only if needed |
| Unified task progress | Own-provider activity model implemented; cross-plugin enumeration not assumed |
| Win32 custom floating island & radial wheel renderer + OLE drop target | Native wheel/island and bounded OLE implemented in source; installed-host smoke pending |

Official contract: [tray.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/tray.h).
`pulse.staging` is the separate transactional publication API, not the visible
tray. Borrowed snapshot data expires at callback return; all tray calls are on
the host owner UI thread. `collect` accepts at most 256 paths per call and
copy/move intent, not ownership transfer. Snapshot exposes active tray entries,
revision, IDs, flags and paths; there is no selection, rich-content type or
all-shelves enumeration contract. Do not infer those capabilities from private
host implementation. Treat missing or in-flight entries as non-actionable.

## 3. First usable slice

- Reuse/extract the existing Share adapter into a small shared Zig module only
  where a second consumer needs it: optional ABI negotiation, bounded owned
  snapshot, subscription lifetime, revision/ID-based selection and explicit
  collect. Keep real filesystem identity and authorization in each provider.
- A compact action list for selected entries (single/multiple); display count,
  file/folder distinction, and unavailable reason. No implicit transfer on
  snapshot updates. If no explicit selection, show scope and ask before using
  the whole tray. Never silently truncate oversized selections.
- Share: send to a previously approved device, enqueue explicitly, inspect
  transfer progress/stop, receive verified published files into the tray only
  after explicit approval. No move/delete originals, no implicit tray clear,
  no automatic receipt-driven removal. Preserve paths until the owning user
  explicitly removes/cleans them; host collect is not a file ownership handoff.
- VCS: open existing repository status/diff only for admitted paths, reuse
  provider context; no automatic Git stage, push or remote writes.
- Useful common actions only: copy path, reveal file, explicit digest check if
  not already supplied, invoke host-supported file operations. Reuse host
  previews/archive tools rather than implement replacements. No empty buttons
  for absent providers; no generic command runner.
- One optional compact native surface: hidden/collapsed when idle, expanded by
  explicit click/hotkey, displays selection and contextual actions, then shows
  bounded progress for its own tasks. Status indicators must distinguish
  accepted, active, verified, uncertain, failed and cancelled. Do not claim
  task completion from send bytes, queue admission, or host commit submission.

## 4. Mouse radial menu (鼠标轮盘 / pie menu)

A fast alternative to opening the full panel, particularly useful when dragging
files, working with the tray or performing repeated actions. It is a command
selector, not a separate tray or global input system.

### Invocation and interaction

- Default trigger: explicit configured keyboard shortcut or supported Pulse
  command; open at the cursor when invoked from a valid host context. Optional
  middle-button press/hold or modifier + mouse button only while an owned
  surface has focus, unless an explicit later opt-in and input-conflict review
  establishes a safe global trigger. Do not intercept ordinary scroll, middle
  click, autoscroll, text selection, system shortcuts or other apps by default.
  Preserve touchpad/touch and keyboard-only routes.
- Center dead zone cancels; move cursor into a sector to highlight it; release
  the held trigger or click to confirm the selected action. Esc, focus loss,
  outside click, timeout, closing the host, or stale context cancels without
  executing. Hover alone never authorizes operations. Optional scroll within
  an open wheel changes pages only, never triggers actions.
- Prefer 4–6 primary sectors, at most 8 per level and at most two levels.
  Keep positions stable for muscle memory; disabled sectors explain why.
  Common entries: Send / Queue / Reveal / Copy path / Verify / More. VCS
  read-only actions appear only for valid repository selections. "More" opens
  a normal list, not endlessly nested wheels. No action duplicates existing
  host functionality unless it merely invokes the existing action.
- Explicit scope in center (selected items count, source or no selection).
  Latch snapshot revision + selected item IDs on open; before invocation
  revalidate IDs, current paths, selection, feature permission and provider
  availability. If context changed, refresh or cancel instead of acting on a
  stale item. Keep preview/list and radial actions consistent.
- Sensitive actions (remote transfer, new grant, deletion, move, overwrite,
  clipboard replacement or code execution) must retain existing explicit
  approval and policy checks; wheel can open confirmation, never bypass it.
  Do not expose destructive actions in initial wheel; copy rather than move.
- Render within monitor work area, DPI-aware, adjust wheel center near
  screen edges, support multi-monitor and high contrast; accessible keyboard
  arrows/number keys + Enter, readable labels, focus return. No mandatory
  animations; respect reduced motion. A normal menu is the fallback for
  small displays and accessibility.

## 5. Optional floating surface, inspired by Dynamic Island

Compact state: counts or one active task; expanded state: bounded item list
and contextual actions; task state: progress, error, cancel and open provider.
Avoid always-on notifications, fullscreen obstruction, accidental activation
during drag, and an always-running overlay. Native Win32/Zig and existing UI
primitives first; event-driven repaint, stop animations on idle, no Electron,
WebView, screen capture or global mouse polling. Use SDK event subscriptions,
coalesced updates, bounded snapshots, on-demand visible previews and explicit
resource disposal; no disk I/O on host callbacks. Release subscriptions,
timers, windows, hooks (if ever approved) and pending provider calls before
unload. Support optional user-controlled placement and independent enable
switches for surface and wheel. Do not auto-open at activation or boot.

Current SDK cannot mount custom buttons into the built-in tray renderer.
Use a host-supported command/panel first; an explicitly enabled independent
native window is a fallback, not a fake modification of the host UI.
Any future native tray action registration or selection events require a
documented versioned SDK extension.

### Motion and transitions

Wheel appearance, sector hover/switch, submenu/back, confirmation and
dismissal use short interruptible transitions; the island shares the same
motion tokens. Opening/highlight never delay input, closing immediately
retires input ownership, and confirmation indicates accepted intent rather
than completed work. The wheel's actionable geometry stays stationary
while decorative fill/opacity animates. Reopen cancels a stale close using
generation tickets. Respect system reduced motion and offer a disable switch.
See [motion contract](smart-shelf-architecture.md#motion-contract-wheel-and-island-transitions)
for exact durations, scheduling, geometry, lifecycle and tests.

## 6. Follow-up only if the first slice is useful

- Remote shelf: opt-in per peer, share explicitly approved item references,
  opaque IDs and minimal metadata, pull on demand using Share's existing
  authenticated queue/transfer; no broad automatic file sync or remote
  deletion. Independent grant/revoke, stale-item handling, loop suppression,
  size and bandwidth limits, durable publication and local approval.
  Browser receives only separately authorized content/queue, never generic
  local tray, clipboard, control credentials or paths. Existing loopback
  browser access does not imply remote phone availability.
- Item-level results and a few justified additional actions from real
  providers (e.g. conversion or checksum); no generic cross-plugin IPC
  until an actual consumer and lifecycle/security contract exist.
- Upstream requests, in priority order: register contextual tray actions
  with explicit selection snapshot; typed content/ownership semantics;
  optional selection/drag/expand events and task-provider integration.
  All-shelf management only if a use case proves it necessary.

## 7. Scope removed or deferred

Do not build music/lyrics controls, focus timers, battery/CPU dashboard,
wallpaper/widgets, pet duplication, AI chat, OCR/translation suite, universal
clipboard history, automatic file organizer, redundant archive/preview UI,
new VPN/relay or a general macro/gesture system for this product. Do not
introduce separate Convert, Inspect, Data, DevKit or Compare packages solely
to fill the wheel; retain existing design history but admit only verified
non-duplicative user demand. Do not copy an Apple visual identity or external
assets. Keep Share/VCS/Companion as existing independent products.

## 8. References and reuse

Research leads only; repository metadata and stated licenses were checked on
2026-11-29, not code/dependency/asset audit or measured performance.

| Project | Useful ideas | Avoid |
| --- | --- | --- |
| [DropSpace](https://github.com/airanluo-dot/DropSpace) (Apache-2.0) | File shelf/drop targets and contextual interaction | Duplicate shelf storage/history |
| [Oyenza Studio](https://github.com/lucacadalora/oyenza-studio) (MIT) | Compact native notch and phone file-drop flow | Media/timer/system dashboard |
| [Ada](https://github.com/Yemresalcan/ada-notch) (Apache-2.0) | Event-driven idle rendering and feature switches | Treating advertised resource numbers as measurements |
| [Islet](https://github.com/goprocker/Islet) (MIT) | Contextual actions and task summaries | Electron runtime, generic notifications and widgets |

Use original UI implementation and assets; check license and pinned revision
before any code reuse. No third-party dependency is selected.

## 9. Concrete source-reviewed implementation framework

See [implementation architecture](smart-shelf-architecture.md) for pinned source-level review of CursorPie, Kando, StarPie, Ada and DropSpace; module boundaries, input state machine, shared hit-test/render geometry, action/provider contract, bounded owner events, animation scheduling, drop lifetime, resource budgets and deterministic fixtures. The pinned CommandsV2/TasksV1 APIs do not allow arbitrary cross-plugin invocation or global task enumeration; only working providers are exposed.

## 10. Exit criteria and evidence

One consolidated vertical slice, not separate placeholder milestones.
Unit/ABI fixtures: optional/older host, borrowed data copying, malformed
snapshot/limits, stale revision/ID, missing/in-flight, action admission,
menu dead zone/cancel and keyboard behavior, focus loss/reentry, failed
subscription/unsubscribe, verified receive path and no ownership assumption.
Native smoke: normal host tray unchanged, keyboard/middle-click/scroll
conflict checks, no unintended action on hover, edge/DPI/multi-monitor,
accessibility, repeated open/close and unload while a task runs; no orphan
window, hook, timer, task or handle. Measure idle CPU/RSS, visible and active
CPU/RSS, handles/threads and sustained growth on actual host, including
coexistence with Share, VCS and Companion. No idle continuous frame loop.
Report exact installed SDK/host, package hash and matching CI. New features
remain NOT RUN until implemented and tested; H16 retest for the current
candidate is separate.

### Experimental native wheel

Open Smart Shelf from the host command, then choose Open wheel. Inner and
outer counts can be independently cycled from 2 to 16, choose a slot and
cycle its real local action, and toggle separator lines. Unbound slots are
disabled. The wheel uses contiguous annuli, the center returns to the
configuration panel, arrow keys/wheel navigate, Enter or a matching click
executes, and Escape/focus loss closes it. Explicit profile persistence and native island are described below. No automatic windows, global hooks or host-dispatched Lua execution are enabled. The installed-host acceptance is still NOT RUN.

The wheel settings can now be saved and restored explicitly; first panel open reads the saved profile. Export copies the versioned profile text to the clipboard; import validates that text without running any action. Save after importing to persist the imported configuration. This is clipboard-based import/export, not a file picker. Dynamic Lua execution, motion refinement and real Pulse host acceptance remain pending.

For a cross-host experimental build use `zig build smart-shelf-dev -Dtarget=x86_64-windows-gnu -Doptimize=ReleaseSafe`. Do not change the production DLL target.

### Native island and OLE slice

The panel explicitly opens/closes a separate Win32 top-of-monitor island. Click to expand, view counts and open the wheel; close via the expanded control or Escape. It uses bounded system-animation-aware reveal, no idle timer, and an optional OLE CF_HDROP copy-reference target. Drops are complete bounded batches of ordinary drive-path references, never move/delete or virtual-file extraction. The existing tray API owns final admission; no new file store or automatic transfer. Native fixture exercises repeated windows on a separate desktop and reports GDI/working-set observations, not installed-host acceptance. The action SDK currently implements a typed owner-local broker for three real actions and drop input validation. Lua runtime, general versioned cross-process SDK, full motion scheduler hookup, accessibility and installed-host acceptance remain NOT RUN / incomplete.

### Lua action authoring and packaging

The standalone, hash-pinned Lua 5.4.9 worker compiles reviewed Lua source into one inert allowlisted action binding. Import via the panel's Import action plan button, then save the profile; execution still occurs only when an enabled slot is explicitly clicked. The worker uses a bounded allocator and instruction hook, no OS or host libraries, and is not an OS sandbox. The development artifact and official staging script include AGENTS.md, copy-path.lua, ACCEPTANCE.md, and Lua's license notice. Dynamic per-click Lua execution and a general external SDK remain incomplete. Installed-host evidence remains NOT RUN.

The development tools now discover reviewed Lua sources in a user-selected local directory and compile them into inert action binding files; import a selected binding explicitly. No plugin rebuild for changing those source files. This is not live in-host Lua execution or automatic action registration. See packaged AGENTS.md. Standalone test roots use the common build discovery convention.

Native visual refinement: smooth reversible island resize and initial fade, wheel hover cross-fade and pressed feedback, DPI-scaled labels, bounded GDI double buffering, no idle animation loop. Explicit cancellation/teardown remains immediate. The installed-host motion and resource gates remain NOT RUN.

### S1 native interaction refinement

The host panel now has direct visual wheel editing (click a sector to cycle its binding; center completes editing, no action execution), versioned V2 visual profiles (V1 import retained), explicit Pulse file/folder pickers with a fresh fixed-name export and no overwrite, and user-selectable motion, themes, opacity, icons and triggers. Imported profiles never enable a global shortcut automatically. Middle-click is scoped to the island; Ctrl+Alt+Space is an opt-in RegisterHotKey while the island is open, no hooks. Island shows finite real drop/operation feedback, distinguishes submitted from completed, includes keyboard navigation and respects reduced motion/high contrast. Actual task progress requires a real provider; outbound drag, a complete UI Automation provider, exit animation, customizable spring curves and GPU composition are not implemented. Installed-host evidence remains NOT RUN. File IO is bounded and explicit but synchronous local picker-result IO is not a race-free sandbox or a measured latency guarantee.

S1 follow-up: V3 profiles preserve V1/V2 import and add editable key/modifiers and decorative effects. Record a Ctrl/Alt combination on the explicitly opened island; a global chord is registered only while it is open. Conflicts keep the previous chord. Optional Pulse-context shortcut uses the public Commands V2 update interface, not the built-in shortcut settings page. Profile file IO is a host-owned task with cancellation, terminal observation and bounded data copied from the picker; owner polls only while active. Island shows indeterminate work and terminal feedback. Escape and explicit native close use finite exit fades after input revocation. Decorative glow/corner morph does not change authoritative hit geometry. Outbound drag, full UI Automation, measured true spring/scale effects and host verification remain open.

Native outbound drag now supports an explicitly selected ordinary local path: drag the selection row in the expanded island beyond the system threshold. The independent CF_HDROP IDataObject exposes only COPY, never moves or deletes, and the result indicates target acceptance rather than verified file publication. Window close revokes drag admission and retained COM objects cannot access the plugin instance. Both native surfaces expose real MSAA child names, states, focus, location and default actions through Windows' LegacyIAccessible UI Automation bridge; posted actions recheck the live owner/selection. This is not a bespoke full UIA fragment provider. CI tests CF_HDROP data and accessible object retrieval; Explorer drag-out, Narrator/UIA client behavior, and actual host acceptance remain NOT RUN.

### S1 spring and direct UI Automation

The optional effect mode now evaluates a real underdamped oscillator (damping ratio 0.66, natural frequency scaled to duration), preserving sampled position and velocity on reversal. Island size can overshoot by at most 8% before settling; monitor work-area clamps and settled-only action admission remain. Wheel hover uses the same oscillator for decorative glow, with fixed hit geometry. Reduced motion/high contrast snap immediately; all finite tracks have a deadline and stop the timer. Native UI Automation clients receive IRawElementProviderSimple, Fragment, FragmentRoot and Invoke directly through WM_GETOBJECT/UiaReturnRawElementProvider; MSAA remains as compatibility fallback. Provider children expose name/type/enabled/focus/bounds/runtime ID, navigation and invoke, with snapshot generation checks and bounded reference ownership. Native fixtures cover physical overshoot, reversal/velocity and terminal snap, plus provider interface/navigation/property/invoke and rejection after retirement. No claim of installed Narrator/Accessibility Insights validation until S4.

### S2 action catalog

See packaged `ACTION-SDK.md`. The declaration SDK adds live local action discovery, exact-content consent, stable custom IDs and typed copy/select/refresh operations. Native panel exposes search, permission review/grant/revoke, enable/disable, bind, explicit invoke and export. Edit sources externally; the plugin never overwrites or deletes them. No arbitrary provider or script API is advertised. Actual host acceptance remains deferred.

### S3 isolated Lua runtime

Runtime definitions use `PULSE-SHELF-LUA/1` with reviewed source, allowed step names and approved worker SHA-256; the panel displays the exact capability list. Execute on click via one retained Pulse task. The packaged `pack_runtime.py` generates inert records and `RUNTIME-SDK.md` defines the versioned API. Isolated Lua returns a bounded plan; the owner checks grant, epoch, tray revision and selected IDs before actual broker operations. Independent process uses AppContainer with zero requested capabilities and private Job Object; no uncontained fallback. Runtime definitions use the 4096-byte catalog bound. Actual installed-host and isolation acceptance remain open.

## Smart Shelf management, shortcuts, and window materials

The Pulse context-menu action opens one movable, resizable 5-tab Smart Shelf
window starting on `总览与托盘 / Overview` (`总览与托盘`, `轮盘与交互`,
`灵动岛与组件`, `外观与材质`, `动作与配置`). Closing the Settings window
keeps the Dynamic Island, radial wheel, and configured shortcut running whenever
the Island is open (click `⚙ 设置` on the expanded Island or the host command to
reopen Settings); use the explicit `退出灵动架` control to stop all Smart Shelf
surfaces and hotkeys together.

Out-of-the-box inner wheel slots are pre-populated with real built-in actions
(`shelf.copy_path`, `shelf.copy_name`, `shelf.select_next`, `shelf.reveal`,
`shelf.search`, `shelf.collect`) plus `shelf.refresh` on the outer ring. In the
visual wheel editor, clicking a sector cycles its binding live in-place without
closing the wheel; clicking the center (`完成编辑`) finishes editing. Ring-aware
gesture confirmation settles briefly on the inner ring so fast outward flicks
reach outer-ring actions reliably, and hovered dwell/gesture candidates display
a live radial progress fill.

The expanded Dynamic Island uses a compact 3-tab layout (`总览` / `暂存架 (N)` /
`工具`), an inline tray item switcher (`◀` / `▶`), a 2×2 visual file shelf grid
with asynchronous Windows Shell file thumbnails (`IShellItemImageFactory`,
`thumb_win32.c` / `thumb_job.zig`), drag-out from any card, explicit tray clear
(`tray.clearAll`), mouse wheel tray switching / Core Audio volume control, an
anti-aliased Direct2D per-pixel layered custom right-click context menu
(`island_menu.h` with vector icons, replacing stock Win32 menus and `SetWindowRgn`),
and explicitly toggleable owner-requested modules stored in backward-compatible
V13 profiles (preserving V1–V12 import):

- **Local Clock (`widget_clock`)**: minute-aligned `GetLocalTime` display (`HH:MM`
  in compact pill, date/weekday in expanded header); zero network, no 60 FPS idle
  loop.
- **GSMTC Live Media Card, Real Audio Spectrum & Live System HUD (`widget_media`)**:
  host-managed asynchronous Windows WinRT GSMTC session reader (`media_win32.c` /
  `media_job.zig`) with WIC 48×48 PBGRA album art, track/artist metadata,
  interactive click-to-seek progress bar, transport controls (`⏮`, `⏯`, `⏭`),
  real-time Core Audio peak spectrum (`IAudioMeterInformation` in `native_audio.h`),
  live endpoint volume/mute HUD (`IAudioEndpointVolume` with `SendInput` fallback),
  and battery/AC power HUD (`WM_POWERBROADCAST` + `GetSystemPowerStatus`).
- **Focus Timer (`widget_timer`)**: local Pomodoro countdown on the Island header
  and Tools tab (`5/15/25/45` min presets, left-click start/pause, right-click or
  context menu to switch mode, completion HUD + `MessageBeep`).
- **Hover-Peek (`hover_expand`)**: opt-in hover auto-expand (220 ms) and leave
  auto-collapse (450 ms) unless pinned by an explicit click.
- **Top-Edge Auto-Hide / Anti-Overlap (`auto_hide`)**: when docked top-center and
  idle, smoothly tucks into a low-profile 8 DIP top-edge handle so browser/IDE
  tabs remain unobstructed; glides back out on top-edge hover, file drag-enter,
  or Live System HUD events.
- **Multi-Monitor Follow Cursor (`island_monitor == 258`)**: shared
  `PULSE_MONITOR_FOLLOW_CURSOR` in `shared/render/window_win32.h` debounces cursor
  screen changes (220 ms) and relocates the Island to the active monitor.
- **Weather (`widget_weather`, default OFF)**: privacy-first opt-in background
  host task querying only allowlisted `api.open-meteo.com` using a fixed
  compile-time table of 24 city coordinates (`weather_city`, never
  auto-geolocated; no redirects, cookies, or authentication; bounded 4 KiB
  response) with apparent temperature and relative humidity detail in the Tools
  tab.
- **Fullscreen Auto-Hide (`hide_fullscreen`)**: automatically hides the topmost
  Island while a fullscreen application occupies the monitor, restoring it when
  exited.
- **Dynamic Island Lua Extensions (`island.widget`) & Pre-Import Risk Scan**:
  sandboxed Lua workers (`lua_action_worker.c`, AppContainer + Job Object, no
  `pcall`/`xpcall` budget bypass) expose read-only `sdk.time()`, `sdk.island_set`
  / `sdk.island_clear` (gated on `island.widget`), 4000-tick instruction budget,
  and 32-call RPC quota. Before import/authorization, `lua_risk.zig` and
  `pack_runtime.py` statically scan capabilities and raw Lua source for risky
  permissions, obfuscation, or sandbox-escape tokens, surfacing a clear warning
  and requiring two-step confirmation for high-risk definitions.

Window Effects (`外观与材质`) unifies theme, palette, opacity, motion, render
quality, five material preview cards (`纯色`, `亚克力`, `Mica`, `Mica Alt`,
`液态玻璃`), liquid consent, and optics controls with conditional enablement and
system dark-mode scroll/combo theming (`DarkMode_Explorer`), while the Overview
tab displays the active rendering backend (`Vulkan 计算 + D3D11`,
`D3D11 + DirectComposition`, `DWM 系统材质`, or `Direct2D / CPU 分层`). Portable
style configuration and presets live in `shared/render/style_config.{h,zig}` for
reuse by other applications. Tab 1 provides a full-width Pulse-style keycap
shortcut viewer & direct in-place recorder supporting keyboard chords, mouse side
buttons (`XBUTTON1`/`XBUTTON2`), and middle-click without needing the Island open;
when the Island is active, global mouse side/middle-button modes register
event-driven Win32 Raw Input (`RIDEV_INPUTSINK`, removed on mode change/close) so
the radial wheel triggers globally outside the Island as well.

Shared renderers (`shared/render/` and `shared/render/vulkan/`) and Island chrome
address latency, frame pacing, and GPU compatibility: Desktop Acrylic omits
`WS_SYSMENU`/caption box flags so Windows 11 never draws a phantom top-right `×`;
animations use QPC millisecond clocks (`pulse_window_now_ms`) with C2 quintic
easing (`pulse_motion_smoother`), frame-paced free-drag throttling, and
`SWP_NOREDRAW` morph resizing; Liquid Glass raises capture padding to 64 px,
isolates its D3D11 lens pipeline via `ID3D11DeviceContext1::SwapDeviceContextState`,
retains the last valid refracted frame across transient DXGI/resize waits, avoids
hover width wobble, and keeps active 16 ms refraction for 350 ms on motion or
desktop changes; DirectWrite applies `NATURAL_SYMMETRIC` grayscale rendering and
Direct2D draws crisp vector icons (`pulse_d2d_icon`); when built with
`PULSE_ENABLE_VULKAN`, shared Vulkan Liquid Glass compute is enabled by default
(opt-out via `PULSE_SHELF_VULKAN=0`, 80 ms stability warm-up) and shared Vulkan 2D
batching exposes premultiplied BGRA8 texture upload (`pulse_batch_atlas_pbgra` /
`pulse_vk_scene_upload_pbgra`) for WIC, Shell thumbnail, and D2D interop alongside
automatic D3D11/CPU fallback.

Real-host polish and Lua 2.0 additions:
- **Liquid Glass, Vulkan device reuse & Expand/Collapse stability**: unified
  `GetTickCount64()` timestamps across `liquid_win32.h` and
  `shared/render/vulkan/live_win32.c`, raised `LIVE_MAX_DELAY_MS` to 300 ms above
  idle poll intervals, kept the Vulkan instance/device open across resizes
  (recycling only `PulseVkDxSession` after a 250 ms animation settle window to
  eliminate UI-thread driver re-init stalls), preserved valid capture input across
  collapse shrinks (eliminating 1-frame opaque flashes), locked Liquid Glass
  surface scale (`q=1`), kept `hover_track` neutral under Liquid Glass, drove
  expand/collapse morph frames via lockstep `UpdateWindow` with continuous
  `expansion.current` cross-fade, and added outside-click and mouse-leave
  auto-collapse.
- **Zero-stutter audio cache & silent background jobs**: `native_audio.h` caches
  `IAudioEndpointVolume` and `IAudioMeterInformation` per Island window (with a
  3 s failure backoff and 2 s volume poll cadence) so 55 ms spectrum ticks never
  issue UI-thread `CoCreateInstance`/`Activate` COM RPCs; `bg_work_win32.c` /
  `bg_work.zig` execute silent internal UI jobs (weather, GSMTC media, Shell
  thumbnails, Photo Frame decode) via one-shot OS Win32 Threadpool work items
  with module pinning and SRWLOCK-protected WinHTTP request abort, keeping
  routine refreshes completely out of Pulse's user-visible Task Progress dialog.
- **File Shelf Shell drag-out, dynamic Tools tab & weather proxy**: outbound drag
  normalizes local paths (`/` / `\\?\` / trailing `\`), ignores self-drop while
  dragging, and binds a real Windows Shell `IShellItem` `BHID_DataObject` (copy-only
  with `CF_HDROP` fallback); disabled tool rows vanish completely from Tab 2 (and the
  Tools tab hides when all three tools are off); weather fetching tries explicit user
  IE/manual proxy before automatic/direct fallback and backs off cleanly on failure
  without retrying in a loop.
- **Lua 2.0 (Safe Photo Frame, Rich Widgets & Simplified `.lua` Import)**:
  - Users pick up to 4 local photos via Pulse's `pickers.open_files` in Settings;
    the host decodes and scales them safely on a background task to bounded `64×64`
    PBGRA frames (`photo_job.zig` / `thumb_win32.c`). Sandboxed Lua scripts never
    see raw file paths or image bytes and only select opaque slots `1..4` via
    `sdk.island_image(slot)` under the `island.image` capability.
  - `sdk.island_set(badge, detail [, progress [, accent_hex]])`, `sdk.island_refresh(sec)`
    (clamped `>= 10s`), `sdk.context()`, and read-only RPC `island.photo_count` /
    `island.media` power progress bars, custom accents, and periodic refreshes on
    the Dynamic Island card (plus compact-pill photo thumbnail preview).
  - `catalog_win32.c` and `catalog.zig` scan both `*.shelf-action` and `*.lua`
    scripts starting with `-- @pulse-shelf id=user.* title=... perm=...`,
    auto-binding companion `pulse-shelf-lua.exe` SHA-256 via BCrypt when `worker=`
    is omitted while preserving AppContainer + Job Object isolation, `lua_risk.zig`
    pre-import scanning, and explicit user authorization.
- **Zero-Latency DWM `HostBackdropBrush` Liquid Glass, Renderer Selector & Pulse Settings Page (`PULSE-SHELF/14`)**:
  - Default Liquid Glass renders via `shared/render/host_backdrop_win32.h`
    (`Windows.UI.Composition` `HostBackdropBrush` + `RoundedRectangleGeometry` +
    `GeometricClip` on `isTopmost = FALSE` of the `WS_EX_NOREDIRECTIONBITMAP`
    Island HWND) layered beneath `PulseCompPresenter` Fresnel specular rim &
    bevel highlights (`isTopmost = TRUE`), delivering 0 ms latency, zero screen
    capture, and zero flicker while keeping optional Vulkan/D3D11 optical
    refraction opt-in with `HostBackdropBrush` as a flicker-free floor.
  - Users can select the preferred rendering backend (`render_backend`:
    `0 = Vulkan 优先（默认）`, `1 = D3D11 + DirectComposition`, `2 = CPU 软件渲染`)
    in Settings Tab 3 or the Pulse Settings Page; test and release packages build
    Smart Shelf with `-Dshelf-vulkan=true` and embedded validated `lens.spv` by
    default.
  - `activate()` registers a passive native Pulse settings page
    (`pulse.settings.pages` V1, `"Smart Shelf · 灵动架"`, removed cleanly in
    `deactivate()`, never auto-opening independent windows) offering 1-click
    controls to open/hide the Island, open Settings, open the radial wheel,
    import Lua scripts, open the private scripts directory, and switch renderer.
  - Catalog scanning runs silently via `bg_work.Slot` with post-scan directory
    watch arming and 1000 ms debounce (fixing continuous rescan churn), auto-initializes
    the private managed scripts folder `%LOCALAPPDATA%\PulseExtras\SmartShelf\scripts\`,
    provides a clickable Tab 4 action ListBox, and supports three script import
    paths (file picker multi-import, Settings window `WM_DROPFILES` drag-and-drop,
    and direct folder access for users or agents) while preserving SHA-256 consent
    and `lua_risk.zig` scanning.

Installed-host acceptance remains deferred (NOT RUN) and tracked in the
[final host acceptance record](final-host-acceptance.md).
