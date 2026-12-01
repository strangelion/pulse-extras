# Smart Shelf — implementation architecture / 源码参考与实现框架

Status: foundation implemented in source (`shared/shelf/*` and opt-in provisional
`extensions/smart-shelf/`), not a release gate for the current Share candidate.
Companion and Share retain their independent product/runtime boundaries. This
document refines [the product scope](smart-shelf.md). Review date: 2026-11-29.
Source revisions below are immutable research pins; no source, dependency,
binary, artwork or theme has been imported.

## 1. Source review: concrete mechanisms and decisions

| Project / exact source | Observed mechanism | Adaptation |
| --- | --- | --- |
| CursorPie MIT — [geometry.rs](https://github.com/sebastvnd/cursorpie/blob/0157f1ad8ae6af01b442ed8b5bca1114fa76b96c/src/geometry.rs) | Pure OS-independent logical-point geometry shared by input and drawing; inner dead zone and common slice layout | Single deterministic geometry model for hit testing, draw paths and keyboard sectors |
| CursorPie — [gesture.rs](https://github.com/sebastvnd/cursorpie/blob/0157f1ad8ae6af01b442ed8b5bca1114fa76b96c/src/tap/gesture.rs), [pie_clicks.rs](https://github.com/sebastvnd/cursorpie/blob/0157f1ad8ae6af01b442ed8b5bca1114fa76b96c/src/tap/pie_clicks.rs), [windows.rs](https://github.com/sebastvnd/cursorpie/blob/0157f1ad8ae6af01b442ed8b5bca1114fa76b96c/src/tap/windows.rs) | Explicit gesture states; matched down/up suppression even after pie closes; tests for lost releases; Windows hook watchdog | Explicit input ownership and paired-event ledger; owner-local input first, no always-on global hook/watchdog |
| Kando — [math/index.ts](https://github.com/kando-menu/kando/blob/6df468a66695ac504afebfff2c581a42296511b4/src/common/math/index.ts), [gesture-detector.ts](https://github.com/kando-menu/kando/blob/6df468a66695ac504afebfff2c581a42296511b4/src/menu-renderer/input-methods/gesture-detector.ts) | Circular angle normalization, fixed angles, dead zone, minimum motion/jitter, direction change and pause detection | Stable slots and hysteresis. Marking/submenu shortcuts can be optional later; a pause or corner never executes an action by itself |
| Kando — [menu.ts](https://github.com/kando-menu/kando/blob/6df468a66695ac504afebfff2c581a42296511b4/src/menu-renderer/menu.ts), [action-type-registry.ts](https://github.com/kando-menu/kando/blob/6df468a66695ac504afebfff2c581a42296511b4/src/common/action-type-registry.ts) | Menu/input/theme/action concerns separated, clamped submenu center | Typed descriptors + renderer-independent action model; no Electron/JS runtime, macro execution or remote command actions |
| StarPie MIT — [GestureController.cs](https://github.com/Star-Pie/StarPie/blob/b759736f20afdea7742eeacad755c71dd012790b/WinPieGestures/GestureController.cs), [FixedRingGeometry.cs](https://github.com/Star-Pie/StarPie/blob/b759736f20afdea7742eeacad755c71dd012790b/WinPieGestures/FixedRingGeometry.cs) | Generation guards for long-press/release callbacks, coalesced highlights; cached outline geometry | Generation-ticketed timers and coalescing; avoid a multi-thousand-line controller, deep rings and unconstrained caches |
| Ada Apache-2.0 — [shell.rs](https://github.com/Yemresalcan/ada-notch/blob/12e4819fec541c10c86103fff6c9e8aefe0d22a9/src/shell.rs), [droptarget.rs](https://github.com/Yemresalcan/ada-notch/blob/12e4819fec541c10c86103fff6c9e8aefe0d22a9/src/droptarget.rs) | Separate target geometry/spring state; animation timer stops after settling; native message loop and OLE drop target | Event-driven native surface, bounded time step, teardown on owner thread. Ada also arms separate periodic feature timers; do not copy those timers or claim zero CPU based on its README |
| DropSpace Apache-2.0 — [ItemActionRegistry.cs](https://github.com/airanluo-dot/DropSpace/blob/7f71b7b378fc9430d61305d79ca6fcc212beb644/src/DropSpace.Infrastructure/Actions/ItemActionRegistry.cs) | Stable action IDs, selection-dependent capability, active execution admission, shutdown drains through output registration | Typed capability evaluator and active-job ledger; reject duplicate IDs instead of choosing an arbitrary provider; retain terminal results until published |
| DropSpace — [OverlayFramePacer.cs](https://github.com/airanluo-dot/DropSpace/blob/7f71b7b378fc9430d61305d79ca6fcc212beb644/src/DropSpace.Core/Overlay/OverlayFramePacer.cs), [OverlayWindow.xaml.cs](https://github.com/airanluo-dot/DropSpace/blob/7f71b7b378fc9430d61305d79ca6fcc212beb644/src/DropSpace.App/OverlayWindow.xaml.cs) | Monotonic frame epoch, skips missed deadlines instead of replaying frames, separate motion/region/lifetime collaborators | A single dirty-surface scheduler; no continuous idle rendering, no animation catch-up burst |
| DropSpace — [OleDragDropService.cs](https://github.com/airanluo-dot/DropSpace/blob/7f71b7b378fc9430d61305d79ca6fcc212beb644/src/DropSpace.App/Services/OleDragDropService.cs) | Drag classification, reject stale callback generations, owner-thread registration/disposal, actual drop acceptance | Admit only ordinary file/folder drop; drag hover is not authorization, revalidate actual Drop payload, reject reentrant retired generations |

Kando's repository license metadata reports NOASSERTION; this is not a license
conclusion. Only independent architectural ideas are used. Any actual code reuse
requires checking exact file-level license, notices and compatibility with
AGPL-3.0-only before incorporation. The reviewed projects' stated performance
is not our measurement. No WPF/WinUI/Electron/egui/Rust runtime dependency
is introduced by this design.

## 2. Existing Pulse boundaries (verified, not guessed)

Reuse `shared/pulse/owner_timer.zig` for bounded owner ticks and safe
retirement, `async_host.zig` for retained task IDs and terminal/release,
`task_progress.zig` for progress, `ui_mount.zig` for supported panel
placement and `shared/fs/path_syntax.zig` for lexical path admission.
`extensions/share/main.zig` already implements the native tray subscription
and path handoff; extract the working parts and retain its mock host tests.

The pinned `PulseCommandsV2` table only registers/unregisters/updates commands
and flags; it does not discover or invoke arbitrary other extensions' commands.
`PulseTasksV1` creates/cancels/gets/releases an identified task, not a global
task enumeration or subscription. Never treat an ID from another extension
as owned. Tray V1 has no selection callbacks or native renderer slots.
A cross-DLL function pointer registry or shared global state is not provided.

Accordingly build the pure interaction core as source shared by products,
first wire the real Share-owned handoff/progress in its own adapter. A distinct
Smart Shelf extension may own native tray actions and the optional surface;
cross-plugin actions must be hidden unless an actual supported command
handoff or separately reviewed versioned provider bridge exists. No fake
Share/VCS buttons, invocation via window messages, private memory inspection,
generic execution endpoint, compulsory service or dependency on another DLL.
VCS provider integration is conditional on this bridge, not a promise that
current commands can be remotely invoked. Do not invent a host ABI.

## 3. Proposed module layout and data flow

Names are design targets; use existing runtime primitives instead of creating
duplicate modules for small helpers. Move to shared only when a real second
consumer exists.

```text
shared/pulse/tray.zig              # extracted optional SDK wrapper
shared/shelf/
  model.zig                        # owned selection, revision, bounded views
  action.zig                       # descriptor, capability, request, result
  reducer.zig                      # deterministic interaction transitions
  geometry.zig                     # wheel, panel, hit regions, monitor placement
  motion.zig                       # bounded monotonic animation/frame policy
  tests/                           # headless traces/property cases
extensions/smart-shelf/            # provisional package; not registered yet
  main.zig                        # optional interfaces, command/lifecycle
  controller.zig                  # owner event queue and surface orchestration
  win32_surface.zig               # window/input/DPI/paint/drop adapter
  providers.zig                   # only available owned or reviewed providers
```

```text
Tray callback / explicit input / provider progress
       -> owned bounded event + generation
       -> owner reducer
       -> immutable ViewModel + shared Layout
       -> panel / wheel / compact island (same action descriptors)
       -> explicit selection intent (once)
       -> revalidate current selection/capability + provider policy
       -> existing approved task/Share owner
       -> terminal result + optional approved tray collect
```

Separate selection/model, input, layout, renderer and operation admission.
No renderer callback starts a worker directly. No file I/O in hit-test,
draw, hook, SDK subscription or drag-hover callback. Heavy path/identity/hash
checks run with existing bounded task and worker contracts. The owner UI
thread owns state and all SDK/Win32 calls requiring affinity. Worker receives
only copied immutable request; it returns bounded redacted result and ticket.
Use existing owner dispatch as hint and retained terminal polling until
published; wake failure is not lost completion.

### Data contract (internal, no ABI commitment)

| Value | Required fields and ownership |
| --- | --- |
| TrayView | host epoch, revision, item ID, batch ID, flags, size, owned path/name; copied in callback, immutable until replaced |
| SelectionTicket | owner epoch, surface generation, snapshot revision, selected IDs and approved source identities; no raw host pointers |
| ActionDescriptor | stable namespaced ID, label/icon key, fixed slot, supported selection types, required capability/risk class |
| Capability | enabled or disabled reason; pure cached decision, not permission or final validation |
| ActionRequest | ticket + typed action ID + explicit selection scope + invocation ID; provider-owned validation |
| Activity | own task/transaction ID, generation, phase, verified bytes, total known/unknown, cancellable flag, redacted failure |
| ActionResult | completed / partial / uncertain / failed / cancelled, verified published paths only when relevant; cancellation is not rollback |

Use stable action IDs, never menu index as a business identity. Reject
duplicate registration; preserve wheel slots on capability changes rather
than sliding actions around during a gesture. Re-evaluate provider and
selection at commit, not just when rendering. No authorization from a
button's enabled state; existing Share peer/grant checks remain authoritative.
Copy path uses only the explicitly selected path; never silently overwrites
clipboard or exposes tray to browser/peer.

## 4. Deterministic interaction machine

Keep orthogonal state (lifecycle, gesture, presentation, task activity);
do not enumerate all their Cartesian combinations.

| Machine | States / transition |
| --- | --- |
| Lifecycle | inactive -> active -> stopping -> drained; no new intents while stopping |
| Gesture | idle -> armed -> wheel-open -> highlighted -> committing/cancelled -> idle |
| Surface | hidden -> compact -> expanded; drag-target is a temporary mode, not a new window per event |
| Task | admitted -> running -> cancelling -> terminal -> published/released |

An invocation latches one input token and one selection ticket. Each new
gesture increments generation; delayed timer and async update must match
both owner epoch and gesture generation. Allow at most one commit for a
token; duplicate release, repeated WM messages, timer after cancel, lost
capture and stale callback produce no action. Keyboard/click fallback is
explicit. Trigger release in dead zone cancels. Esc, WM_CANCELMODE, capture
loss, deactivation, monitor/session change and shutdown retire the gesture.
A swallowed down requires its corresponding up to be handled by the
same input owner (including after wheel close). Never swallow an unmatched
release, synthesize clicks into another process or replay an unrelated event.
Initially restrict capture to the owned window/explicit shortcut; a global
mouse hook is NOT part of the first slice. Ordinary scrolling is passed
through when wheel is closed. If wheel is open, scrolling only navigates
pages, without executing. Optional middle-click hold inside the owned
surface must preserve normal short clicks; if conflict cannot be resolved
without interception, disable that trigger. No input on fullscreen by default.

## 5. Layout and rendering rules

One Layout value computed in monitor-local DIPs from validated work area
and DPI; same center, sector boundaries, gaps and visible shapes consumed by
paint, hit test and accessibility. Convert screen pixels exactly once.
Reject invalid/non-finite geometry and unreasonable DPI, clamp to monitor
work area (including negative-origin monitors); if a ring cannot fit,
show ordinary action list. Do not warp pointer or change other apps' DPI
awareness. Clamp window center first, then derive hit-test center from the
actual rendered geometry; if invocation point falls outside the inner
zone due to clamping, do not preselect a sector on opening. Require fresh
intentional movement or click. No target outside drawn sector. Initial wheel
uses up to six fixed slots: Send, Queue, Reveal, Copy path, Verify, More.
Unavailable slots remain stable/disabled; list may omit unavailable actions.

Initial geometry proposal: 120 DIP outer radius, 36 DIP dead zone,
small visual gaps, 4 DIP radial and 4-degree angular hysteresis for active
highlight only. Use half-open angular intervals and a deterministic boundary
rule; no commit in center, gap, disabled slot or outside the outer radius.
Hysteresis must not turn an invalid hit into an executable action. Mouse
and keyboard share the same action IDs. Accessibility fallback uses normal
focusable controls, explicit labels and Escape; no icon-only actions.
At most eight sectors and two levels; More opens a list. No automatic
marking activation; assess Kando-style directional submenu navigation later
only if usability evidence justifies it.

Use native Win32 window/paint with existing proven native UI primitives
first; Direct2D/DirectWrite optional if an actual rendering need is measured.
Use one immutable theme/token set for light, dark, system and high contrast.
No continuous blur/screen sampling; composition only if resource evidence
supports it. Hit region follows the same presented layout; never leave a
transparent full-screen intercepting window. On DPI/display change rebuild
layout and generation; on device loss discard device resources and recover
or fall back to ordinary panel. Do not change process-wide host settings.

Frame scheduling: dirty on state/model/layout change; request at most one
pending repaint per surface; animate only while visible and unsettled.
Use monotonic time; cap delta at 33 ms, skip missed frames, no catch-up loop.
60 FPS maximum for initial animation, progress visual updates at most 10 Hz
with immediate terminal/error publication; disable animations for reduced
motion. Stop animation timer when settled/hidden; separate bounded owner
task tick exists only while required for lifecycle. Zero idle animation
frames is an acceptance target, not a claim of zero total process CPU.

### Motion contract: wheel and island transitions

Reference Kando's [menu show/hide lifecycle](https://github.com/kando-menu/kando/blob/6df468a66695ac504afebfff2c581a42296511b4/src/menu-renderer/menu.ts), which cancels a pending hide on reopen; Ada's [spring targets and animation stop](https://github.com/Yemresalcan/ada-notch/blob/12e4819fec541c10c86103fff6c9e8aefe0d22a9/src/shell.rs); and DropSpace's [motion orchestrator](https://github.com/airanluo-dot/DropSpace/blob/7f71b7b378fc9430d61305d79ca6fcc212beb644/src/DropSpace.App/Services/OverlayMotionOrchestrator.cs) and pinned frame pacer above. Independently implement the bounded motion policy; do not copy their runtime, timer frequency, assets or feature dashboards.

| Transition | Default duration (tunable) | Visual channel |
| --- | --- | --- |
| Wheel open | 120–180 ms (150 default) | alpha and decorative radial reveal from 0.86 to 1 |
| Highlight / sector switch | 70–100 ms (80 default) | independent color, opacity, accent stroke; optional inner decorative scale <=1.04 |
| Submenu / back | 120–160 ms (140 default) | content crossfade and inward/outward reveal; fixed geometry per current level |
| Confirmation | 80–120 ms (100 default) | one subtle accent pulse; means intent accepted, not transfer success |
| Cancel / close | 90–140 ms (110 default) | fade and decorative inward shrink; immediately non-interactive |
| Compact / expanded island | 180–240 ms (210 default) | width, height, radius and content opacity; clamp to work area |
| Provider terminal state | <=120 ms | change accent/status; publish actual terminal state immediately |

**Logical state is authoritative.** Opening and highlighting do not wait for
animation completion; the accepted wheel Layout (center, radii, gaps, slots)
is committed atomically before accepting selection. Draw a stationary
hit-boundary/sector guide immediately, even during opening. Animate only
decorative fill, opacity, labels, and inner accent transforms; the actionable
sector does not grow, move, or rotate. Hit-testing and accessible geometry
continue to use that exact stationary Layout. Do not use visual scale to
extend an executable hit region or allow a hidden/disabled sector to execute.
If an alternative future animation physically moves an actionable region,
derive paint and hit geometry from the same presented Layout on each frame.
No pointer warp. A fresh intentional move/click is still required after
open, screen-edge clamping or submenu transition. Confirmation occurs only
once on explicit valid release/click/keyboard intent, never a frame callback.
Close immediately retires gesture and capture; a fade-out window is click
through and cannot process a second action. On fast reopen, cancel previous
hide, assign a fresh generation and retarget from the current visual state.
Old animation completion cannot hide the new surface or dispatch operations.

Motion data belongs to the owner controller, not providers or the business
reducer. Suggested pure Zig value types: MotionPreset (duration/easing),
MotionTrack (start/current/target/time, epoch/generation), and MotionFrame
(visual channels plus dirty/settled). One bounded scheduler coalesces
invalidations and advances visible tracks using monotonic time. Default
ease-out cubic for appearance/highlight, ease-in for closing; island size may
use a critically damped spring with bounded delta and no work-area overshoot
if a later measured UX warrants it. A retarget samples current visual values,
then replaces the target; no accumulating animations or delayed jobs.
Use the existing owner timer lifecycle; no new thread, busy wait, per-sector
timer, 1 ms global timer or replay of missed frames. Clamp numeric values,
guard non-finite parameters, cap visible rendering at 60 FPS, and terminate
a transition at a finite deadline even after a long scheduling stall. Snap
exactly to target on completion. Repaint only dirty visible surfaces;
progress keeps its separate coalesced <=10 Hz update policy.

Settings: independent Motion enabled toggle, System/Reduced/Off modes,
optional duration scale bounded to 0.5–1.5. Reduced/Off snaps geometry and
opacity immediately (no decorative pulse, no delay in input), respect
system animation/high-contrast settings and do not change host-wide
preferences. No motion blur, continuous glow, particles, backdrop capture,
or always-on animation in first slice. Theme and animation tokens are
shared across compact/list/wheel views. User custom themes remain deferred
until a real need is established.

Deterministic tests using fake monotonic time: opening and early release
commit at most once; stationary boundaries and disabled slots at every
sample; rapid sector A/B/A retarget without discontinuity; close/reopen
before fade ends; stale end callback; rapid submenu/back; capture loss,
Esc and unload during transition; reduced motion enabled mid-flight; DPI
change invalidates layout and gesture; long stall settles without catch-up
burst; no pending animation timer after idle/hide. Native acceptance:
record first response and p50/p95 frame times, confirm ordinary scroll/click
unaffected, no full-screen interception, stable idle resource plateau and
no leaked GDI objects, timer or window after repeated open/close cycles.

## 6. Drop, output and lifecycle safety

OLE/COM registration only on the existing owner apartment/thread; no
process-wide COM changes, balanced own initialization and cleanup. Classify
supported payload cheaply on DragEnter, keep generation; DragOver only
updates effect/highlight. Drop revalidates actual bounded CF_HDROP payload,
copies ordinary paths before return; reparse points, unsupported virtual
files and stale selections fail explicitly. Copy intent only. Show success
only after real collect/operation result; do not acknowledge a Move or
delete source data. No private Pulse snippet folder scan. DragLeave and
reentrant disposal clear only matching generation. Never block host callback
waiting for network/file copy; unsupported async materialization is deferred.

Receive to tray: publish via verified durable existing Share destination,
check exact published identities and grant, request explicit collect on
owner thread, re-read snapshot to establish visible outcome if available.
If collect fails, retain verified file and show "saved, not collected";
no destructive rollback. For later optional per-item removal revalidate
item ID, batch, path and state; never clear unrelated user items.

Shutdown: stop admission and hide surfaces, invalidate epochs/tickets,
cancel gestures/timers/drop registrations, unsubscribe callbacks and
retire windows on owner, request cancellation of owned jobs, retain
references until providers drain and terminal outcome is published/released;
only then free buffers and unload. If cleanup fails, use existing host
retirement rules, never free uncertain callback userdata. No force terminate
host or unload module with live callback; no independent competing Share
engine or bypass of the 32-lane owner.

## 7. Initial budgets (proposed, measure before release)

| Resource | Ceiling / target |
| --- | --- |
| Owned tray snapshot | 256 items, 512 KiB combined copied strings; explicit overflow result, no partial send |
| Wheel | 8 sectors, depth 2, one active gesture, one active surface per controller |
| Action descriptors | 32 static typed descriptors; no dynamic arbitrary code loading |
| Owner events | 32 bounded control events; latest-only slots for pointer/progress; never drop terminal or cancel; on overflow refuse new intents and recover via retained result |
| Visible preview cache | optional, <=16 images and <=8 MiB requested bytes; off in first slice if host preview suffices |
| Core allocation | proposed <=2 MiB requested owned model/events excluding existing provider work and optional cache; use checked allocation, heap large buffers |
| Progress / paint | 10 Hz progress, <=60 FPS visible animation, 0 continuous idle animation frames |
| Owner callbacks | reuse repository 512 KiB fixture and ordinary <=16 KiB fixed-frame design; no new baseline exemptions |
| Task admission | initially one owned interactive action at once; Share queue/owner retains existing limits |

Limits are engineering proposals, not measurements or new global limits on
Pulse's actual tray. The snapshot may exceed our UI capacity; report count
and explicit overflow and offer a smaller valid selection, never send a
silent subset. Control cancellation and terminal state are retained out of
band if event queue is full. Limit memory by bytes as well as item count.

## 8. Validation and delivery

Pure geometry: angle wrap, gaps, center/boundary, hysteresis, all sectors,
negative screen origins, 96/144/192 DPI and tiny work area, randomized finite
inputs; assert every executable hit corresponds to displayed enabled region.
Reducer: table-driven input traces, down/up ordering, duplicate/lost
release, no hover commit, Escape/timeout/capture loss, stale generation,
overflow, provider absence, selection change, drop failure, unload during
task. Use fake monotonic clock; no sleep-based gesture tests. Frame pacing:
settled/hidden stops timer, long stall produces one repaint, no burst,
reduced motion instant state, DPI/renderer recreation.

SDK/C harness: table size/version, borrowed strings invalid after callback,
malformed entry count/flags, missing and in-flight paths, unsubscribe failure,
repeated activate/deactivate, SDK absent, exact handoff and collect failure.
Test provider-level reauthorization and verified publication separately.
Native smoke: DPI/multi-monitor edges, normal middle-click/scroll/keyboard,
drag-copy with unsupported payload, high contrast/reduced motion, focus
return, no fullscreen obstruction, task cancellation and safe unload.
Measure first-open p50/p95 latency, active frame times, idle CPU and private
bytes, handles/GDI objects/threads, repeated 100 open/close cycles and
long-run plateau with Share/VCS/Companion; capture actual host/version/hash.
No numerical performance success claim until measured.

Delivery: one coherent first useful slice (existing adapter extraction,
context wheel + compact view, real provider action, safe lifecycle, tests,
docs); capability absence degrades to normal host commands, not dummy
features. If cross-plugin dispatch is blocked, document exact SDK gap and
retain a working Share-owned surface; do not fabricate integration.
No release packaging or host tests are completed by this document.

Implementation checkpoint:
- `shared/pulse/tray.zig` is the common optional V1 wrapper consumed by Share and Smart Shelf.
- `shared/shelf/` (`model.zig`, `action.zig`, `geometry.zig`, `motion.zig`, `reducer.zig`, `shelf.zig`) implements the renderer-independent bounded tray snapshot view, selection tickets, static typed action registry, logical-DIP wheel/island geometry with hover-only hysteresis, monotonic motion scheduler, and orthogonal deterministic interaction reducer with paired down/up ledger and out-of-band cancel/terminal retention (`zig build test-shelf`).
- `extensions/smart-shelf/main.zig` provides the provisional opt-in Pulse extension DLL (`zig build smart-shelf-dev`, intentionally excluded from default production install) with default-off activation, graceful optional `pulse.tray` degradation, heap-resident panel frame, owner-local actions (`shelf.copy_path`, `shelf.select_next`, `shelf.refresh`, `shelf.close`), and mock-host lifecycle tests.
- Remaining work: native interaction refinement, verified receive-to-tray integration, and actual installed-host acceptance + resource measurements (NOT RUN). See Share physical acceptance for the current real-host retest.

### Foundation hardening

Explicit selection is preserved by stable item ID across tray reordering; a vanished item leaves the selection empty until the user cycles it. Duplicate actionable IDs fail snapshot admission, and stale owner/surface/revision tickets cannot dispatch an action. Panel command callbacks must match the currently mounted panel ID; deactivation stops admission before unregistering. Clipboard copy uses a temporary message-only owner window rather than OpenClipboard(NULL). The adapter initializes its heap-resident instance from a static template and populates native UI nodes individually. The mock-host selection lifecycle runs on a 512 KiB owner thread; full CI builds the experimental DLL in a separate prefix and collects its initial native stack inventory without changing production stack baselines. The provisional inventory checks oversized exports but does not establish a per-symbol baseline until the first measured report is reviewed. Actual installed-host rendering, native clipboard acceptance and independent C ABI lifecycle coverage remain pending.

### Native dual-ring wheel slice

The experimental panel now exposes an explicit native wheel command and
session-local inner/outer count (2–16 each), slot binding to real registered
actions, and separator toggle. Both rings cover the full annulus with
half-open boundaries, a shared radial split, and no dead gaps. The center is
an explicit settings/return target, never a release-at-invocation action.
The default configuration is six inner and ten outer slots; empty slots
are disabled. The shared layout sizes the wheel to the current monitor work
area in DIPs; too-small areas retain the host panel. The GDI surface receives
the same angles/radii and uses the Zig hit model; click requires matching
down/up, keyboard and scroll only navigate enabled slots until explicit
confirmation. Escape, focus loss, display/DPI changes and deactivation
retire the native surface. No global hooks or idle frame loop. Native
rendering is experimental; no installed-host performance or DPI evidence yet.

Lua and a provider SDK remain a separate implementation obligation: slot
bindings reference stable action IDs, not executable text or raw ABI pointers.
No unimplemented Share/VCS/script action is exposed. Profile persistence/import/export, native island/OLE, motion and the restricted authoring worker are described in subsequent implementation sections.

### Versioned profile storage

The experimental panel now saves a bounded versioned profile into a single HKCU SmartShelf value on explicit Save, loads it on the first explicit panel open, and supports explicit clipboard text export/import. Counts, separators and all 32 bindings (including hidden slots) round-trip. Imported data is validated as a whole before replacing live configuration; unknown IDs, oversized records, unsupported versions and truncated records fail closed. Only currently supported static local action IDs are accepted; no imported code, paths, or authority. No registry access occurs on activation and test fixtures do not touch the user's registry. Small synchronous registry operations and clipboard reads occur only during explicit panel operations; actual Windows resource and responsiveness measurements remain pending. Import does not automatically persist until Save. This is not a general-purpose action SDK or Lua runtime.

### Cross-build target

Build the provisional native Smart Shelf DLL with `zig build smart-shelf-dev -Dtarget=x86_64-windows-gnu -Doptimize=ReleaseSafe`. Like Share Desktop, this uses the pinned Zig toolchain's Windows GNU system import libraries on both Windows and Linux runners; the C-compatible Pulse entry ABI remains unchanged. Production DLLs retain the existing MSVC target. The isolated Smart Shelf build and stack inventory remain required.

### Native island / OLE and typed local dispatch

The optional island owns a single native window, an optional reference-counted IDropTarget, and a finite one-shot reveal timer honoring system animation/high-contrast settings. Closing revokes the drop target, clears weak owner access and pins the callback module if external COM references survive. The OLE callback accepts only CF_HDROP with COPY available, bounds total UTF-8 bytes and count, rejects partial batches, and calls the existing tray collectCopy API after lexical admission. It does not read file contents or claim canonical/verified filesystem identity. Window counts reflect the same tray snapshot; no separate storage. The wheel dispatches via a typed action broker; no raw arbitrary SDK calls or script execution are exposed. An isolated desktop C fixture exercises repeated native open/expand/close and records GDI and working-set numbers. This is not the installed-host gate. Full shared motion tracks, a stable external SDK, restricted Lua process and actual Pulse host DPI/resource measurement remain open, rather than shipping an unsafe in-process interpreter.

### Lua authoring worker and wheel reveal

Wheel opacity is advanced by the existing Zig motion scheduler through native 16 ms ticks only while the opening track is active; geometry remains fixed. On teardown the timer is killed. Island reveal remains the finite native effect, not the complete shared motion track contract. Lua 5.4.9 source is hash-pinned from lua.org; a separate authoring executable accepts text on stdin, provides SDK v1 action-ID validation, enforces 64 KiB source/16 MiB allocator/1M VM instruction limits, and returns one inert binding. The host validates it before binding; it never launches the helper. This is a restricted authoring environment, not dynamic runtime or OS isolation. Full external SDK, click-time Lua and installed-host acceptance remain pending. Stage with the existing official package verifier and include Agent instructions and the upstream Lua header/license notice.

The Lua worker uses binary standard input/output on Windows for canonical LF byte protocol. The authoring batch scanner bounds source count/size, rejects nonordinary entries and checks the explicitly approved worker digest before each launch. Its output is an inert file, not a permission grant. Automatic in-host discovery, dynamic Lua execution, external SDK and complete host acceptance remain open.

### Native presentation improvements

References (behavior only; no copied source): Kando (https://github.com/kando-menu/kando), Ada (https://github.com/Yemresalcan/ada-notch), Dynamic Island for Windows (https://github.com/jatinkeswani/dynamic-island-for-windows), and Dyno (https://github.com/xtpm/dyno). Reuse finite interruptible transitions, zero idle animation frames and native rendering; DirectComposition remains an optional later backend, not a current dependency. Native island interpolates width/height over 210 ms from the current sampled progress, initial opacity over 150 ms, supports reversal without snapping, respects reduced motion/high contrast, and stops its 16 ms timer at rest. Wheel retains shared Zig opening opacity, adds native 90 ms cross-fade between hover sectors and pressed feedback, with unchanged hit geometry. Both use bounded temporary compatible GDI buffers (maximum 4M pixels, direct-paint fallback), release all paint objects, and use DPI-scaled fonts; wheel labels respect sector chord length. Closing/deactivation remains immediate to revoke admission. Native C fixture covers deterministic reversal, reduced motion and repeated open/expand/reverse/close; actual installed host evidence still pending. No claim of GPU acceleration or full dynamic Lua/SDK completion.

S1 implementation: V2 profile wrapper retains the validated V1 wheel body and adds validated visual settings; import clamps global trigger to local-only. Native wheel edit mode permits empty sectors and only edits bindings, never dispatches. Host picker request IDs and cancellation are retained across failed retirement; file export uses CREATE_NEW, local lexical/reparse checks and <=4096 bytes, no overwrite. Native visual preferences are shared C/Zig ABI; island finite feedback and opt-in hotkey cleanup. Full UIA, outbound drag, richer exit/spring/real-provider task animations, asynchronous file IO and real-host measurements remain open.

S1 follow-up: public commands.h exposes context-local descriptor virtual_key/modifiers and V2 update, not a global settings-page extension API. V3 preferences add validated key/modifier and effect fields, global shortcuts remain explicit. Host-owned profile task reuses shared async_host.Task and owner_timer, copies borrowed picker path into heap-resident Instance, applies only after observed terminal and release; cancellation is not rollback. Decorative finite exit revokes input/target before fading. Full UIA and outbound drag still open.

Native accessibility/drag source: initial-member COM conversions, bounded copied CF_HDROP data, copy-only DoDragDrop, nested-loop reentry retention on close, snapshot-only MSAA child objects with owner-posted validated actions. The built-in UIA LegacyIAccessible bridge provides accessibility, not a custom UIA fragment tree. No file publication or external transfer success is inferred from drop acceptance.

Native presentation uses the closed-form damped harmonic oscillator (not numerical time stepping), bounded overshoot and a finite deadline. C/Zig motion layouts are asserted. Direct UIA is served by native COM providers over refcounted snapshots, dynamically loaded System32 UIAutomationCore; node count is capped at 128 per snapshot, child generation changes invalidate old action targets, owner messages recheck token, slot and lifecycle. MSAA stays available; retained providers cannot reach freed Instance memory. Structure and focus notifications are coalesced, no UIA call while snapshot lock is held for notifications. Real client/platform validation remains pending.

S2 declaration SDK: catalog.zig owns bounded manifest definitions and local digest grants, catalog_win32.c reads ordinary flat definitions in a retained host task, catalog_job.zig owns data and notification handle until terminal release. The existing owner timer checks change notifications only while panel is open. Wheel owns stable ID bytes separately from borrowed profile/catalog memory. Missing, changed, disabled or unauthorized custom actions cannot dispatch; portable profiles contain no consent. Supported provider operations are copy path/display name, selection advance and tray refresh. Real dynamic Lua is S3.

Shared native typed SDK registry is `shared/pulse/interfaces.zig` via `pulse_host.Host.sdk`. It covers every published queryable version, with by-value validated table lookup and pointer-count diagnostics. Individual action brokers validate typed argument, digest grant, live owner context, and host capability; no arbitrary raw table access from user code. Direct host navigation/search/collection acceptance reports submitted. See packaged PULSE-SDK-BOUNDARIES.md for native provider/callback and permission boundaries.

S3 implementation: shared/process/appcontainer_win32.{c,h} combines the existing job_win32 containment primitive with a fresh zero-capability AppContainer, validated token/SID, digest-locked private staged executable, explicit inherited request/output handles, bounded output and deadline, drain and owned-resource cleanup. Runtime task owns source request and result until terminal release. `runtime_plan.zig` independently decodes permission-bounded wire plans; owner rejects canceled/stale/changed/unauthorized results, preflights and revalidates every step. Synchronous broker operations may have partial effects, no rollback claim. No direct Lua FFI, interactive RPC, arbitrary file/network/storage, or privilege fallback.

SDK 3 uses a separate inherited read-only reply pipe with fixed 20-byte little-endian replies and at most 16 bounded request lines. Atomic single-producer/single-consumer mailbox transfers only copied values; owner queries real SDK tables/context/appearance with epoch/grant/cancel guards. SDK2 remains one-way. All effects still use independently validated plans. No arbitrary API method dispatch. See RUNTIME-SDK-3.md.

### Independent native settings and confirmation follow-up

The settings HWND is owner-owned and resizable with standard Windows controls and native accessibility; only the window layout is separate, never the action catalog or profile state. V4 profile adds bounded confirmation mode, dwell duration and gesture distance; older V1–V3 profiles migrate. Native confirmation polls only while the foreground wheel is armed (maximum 30 s); no hooks, no idle global input polling. Pure one-shot policy tracks origin, movement, candidate dwell and release, with terminal selection tickets rechecked in Zig. Dwell/gesture admit only existing low-risk actions. Window rendering uses bounded 2x supersampling with grayscale text and a premultiplied native-size alpha mask, falling back to region/GDI if presentation fails. No GPU rendering claim. Temporary color and alpha surfaces are bounded to 20 MiB combined, released after each paint. Finite island tracks react to hover/drop/count/wheel state and stop at rest. Native window teardown disables callbacks first and retains uncertain native storage. Real visual quality, timing, DPI and long-term resource measurements are still NOT RUN.

### Native motion and resource lifecycle follow-up

Behavior references (independent implementation, no imported code): [NotchKit](https://github.com/duongductrong/NotchKit) for continuous shape morphing, [DynamicNotchKit](https://github.com/MrKai77/DynamicNotchKit) for configurable opening/closing transitions, [Fly-Pie](https://github.com/Schneegans/Fly-Pie) for explicit marking-mode cancellation and selection, and [Microsoft Direct2D resource guidance](https://learn.microsoft.com/en-us/windows/win32/learnwin32/drawing-with-direct2d) for resource lifetime and reuse. The existing finite tracks retain their deadlines on duplicate targets; island text transitions use smoothstep, and the task indicator returns continuously before repeating. The alpha mask skips edge coverage calculations in the opaque interior. Settings explicitly detach their owned font before child destruction; the isolated fixture checks actual font deletion and post-warm-up GDI growth. No renderer dependency, new hooks, GPU acceleration, or installed-host acceptance is implied. Direct2D/DirectComposition resource caching and measured high-DPI frame pacing remain separate follow-up work.

### Settings resource regression and wheel transitions

CI #540 reports the settings fixture's post-delete private-font handle assertion. Standard controls now borrow DEFAULT_GUI_FONT and never allocate or delete a private font; layout remains DPI-scaled, and per-monitor typography parity requires installed-host validation. The fixture checks the borrowed stock handle and continued post-warm-up GDI growth, with expression diagnostics. The wheel starts at its initial visible opacity, animates decorative label travel without modifying hit geometry, and begins dismissal at its current opacity rather than flashing fully opaque. Repeated dismissal is idempotent. No GPU backend or installed-host acceptance is claimed.

### HWND-local rendering resource reuse

Wheel and island now share an owner-thread HWND-property cache of two explicit 32-bit DIB surfaces and a DPI/scale-keyed font. Capacity is bucketed in 64-pixel steps and both buffers together are limited to 20 MiB per HWND; the previous capacity is released before growth. Active drawing and alpha coverage use the actual client bounds, with explicit DIB stride. Each frame restores its DC state. Allocation failures fall back to direct painting, and HWND destruction removes the cache. The isolated fixture exercises reuse, growth rejection, padded stride, and cleanup. No public ABI or new graphics dependency is introduced; this remains CPU GDI presentation, not a Direct2D/DirectComposition GPU implementation. Real host performance and high-DPI measurements remain pending.

### Cache lifetime and idle drawing follow-up

Retirement detaches the HWND property immediately and defers destruction if a paint has borrowed the cache; a reentrant paint validates its update region without presenting or switching the layered-window mode. Capacity shrinks when the cached pixel area is more than four times the new bucket, with the original 20 MiB bound unchanged. Repeated unchanged wheel sectors reuse the already painted base disks, and reduced-motion confirmation polling no longer redraws settled hover weights. Closing freezes the decorative label reveal at the sampled opening position, so interrupted transitions do not jump. The native fixture covers nested paint, shrink and deferred retirement. CPU/GDI only; real-host performance and GPU backend remain separate.

### R0 shared rendering policy and optional loader diagnostics

`shared/render/policy.h` defines backend admission separately from loader presence, bounded bitmap allocation and saturating per-surface frame statistics. The live wheel/island cache uses the shared budget and records allocations, skips, presentation/fallback counts and CPU paint elapsed time (QPC; not GPU or DWM frame latency). This is internal instrumentation, not a public API or persistent logger. `shared/render/probe_win32.h` queries system DLL exports and Vulkan loader API version only in the explicit regression diagnostic. It creates no instance/device, changes no host DLL search policy and loads nothing at activation. Missing loaders are valid; no ready bit is inferred from a loader. Current live renderer is GDI. Future Direct2D/DirectWrite and DirectComposition must pass device/alpha tests before admission; Vulkan additionally requires explicit advanced-effect demand and verified transparent-window interop where applicable.

References: Khronos Vulkan Loader application interface (https://github.com/KhronosGroup/Vulkan-Loader/blob/main/docs/LoaderApplicationInterface.md) and Microsoft LoadLibraryExW (https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryexw).

### R1 initial live island Direct2D/DirectWrite path and scoped CI

The island draws a single shared scene through either a dynamically loaded Direct2D software DC target with DirectWrite grayscale text, or the existing GDI path. Whole-frame fallback on initialization/EndDraw failure, high contrast, remote session, oversized target or legacy presentation. The target is disposed before bitmap replacement or window retirement; the existing premultiplied alpha presenter is unchanged. The extra internal DC target is admitted only up to 1,048,576 physical pixels (nominal 4 MiB, excluding opaque OS/runtime overhead). This is real vector and text rendering, not GPU composition. The native fixture checks actual color pixels and logs fallback availability. Wheel geometry, GPU composition, Vulkan devices, installed-host performance remain separate. CI now recognizes exact shared render files used only by Smart Shelf; unknown shared files, mixed-product changes and CI infrastructure changes retain full coverage. Revisit the allowlist before adding another consumer.

### R1 shared live vector rendering and monitor-aware wheel pacing

The wheel now shares the island's Direct2D/DirectWrite software DC path, with true circular arc geometry, 64-entry bounded immutable sector cache, reusable brush, single-line text trimming and whole-scene GDI fallback. Hit regions and action admission stay unchanged. Wheel timer requests are derived from the active display and clamped to 10–33 ms (WM_TIMER is not synchronized to refresh). Native fixtures verify actual pixels, geometry reuse and pacing policy. The GPU compositor and Vulkan interop remain separate from this DC path.

### R2/R3 isolated GPU device and resource smoke

The explicit Windows renderer fixture dynamically loads D3D11, attempts hardware device creation and then WARP, clears a 4x4 BGRA texture and verifies a staging readback pixel. On success it tests creation of a premultiplied DirectComposition surface. Separately, the Vulkan 1.0 loader creates an instance, enumerates a bounded number of devices/queue families, attempts a logical device and obtains a graphics queue, then releases all resources. These are diagnostics outside the host, not renderer readiness: missing hardware/driver is valid, and neither GPU composition to the live HWND nor external memory/semaphore sharing has been implemented. The tiny D3D staging readback is fixture-only; no per-frame readback is introduced. The Vulkan minimal ABI is restricted to Windows x64 and checked with compile-time sizes. No driver initialization at activation, no arbitrary user shaders or Lua handles.

The DComp smoke uses an explicit COM vtable prefix including all three IUnknown slots because some MinGW C header declarations omit inherited slots. The prefix is limited to the documented IDCompositionDevice methods through CreateSurface; no arbitrary COM dispatch. The GPU smoke header is explicitly scoped to Smart Shelf until another consumer adopts it.

CI #546/#547 fix: include DirectWrite before Direct2D, restore the MinGW DECLARE_INTERFACE macro immediately after d2d1.h, and call typed DirectWrite C vtables instead of translation-unit-dependent COBJMACROS. This preserves shell COM typedefs and compiles the shared header even in settings translation units that do not opt into COBJMACROS. No warning suppression or test removal.

### GPU texture-to-composition fixture and live transition efficiency

R1 preserves the device-independent D2D factory, immutable arc paths, DirectWrite factory and format when a DC backing bitmap grows or shrinks; only the DC target and brush are detached before bitmap retirement. Wheel dismissal freezes the scene after a final redraw and reuses the premultiplied alpha bitmap for opacity-only ticks when no update region is pending; failures return to WM_PAINT, and reentrant retirement is deferred. Island dismissal samples current opacity rather than flashing to full, and island scheduling uses the monitor interval. The GPU fixture draws directly into a DXGI texture using Direct2D, validates the premultiplied pixel via staging readback, and copies the texture into a DirectComposition surface using BeginDraw's atlas offset before EndDraw/Commit. Vulkan fixture logs attempted/result pairs for instance, enumeration and device creation. GPU surface operations are isolated diagnostics, not live HWND presentation, and do not yet attach a visual tree or share Vulkan memory. No per-frame CPU/GPU readback added to the live UI. CI #550 baseline confirmed actual D2D drawing, D3D hardware device and DComp surface; Vulkan loader present but instance unavailable.

### R2 HWND composition presenter and R4 extension admission

`shared/shelf/composition_win32.h` now owns a real DirectComposition HWND target, root visual and premultiplied surface. It accepts same-device BGRA D3D11 textures, performs GPU-only atlas-offset copies, reuses the surface for unchanged dimensions, replaces it only after a successful size-changing commit, rejects invalid sizes/foreign devices and detaches its visual tree on retirement. The existing GPU fixture uses a hidden non-layered `WS_EX_NOREDIRECTIONBITMAP` HWND, exercises attachment, same-size update, invalid-size rejection, resize, detach and reattach, and reports each result. Device-loss/commit failure latches the presenter until caller teardown. This is a reusable presenter implementation, not yet enabled in the Pulse wheel/island; their hit testing, window styles and opacity behavior still need real-host integration. Vulkan checks the selected graphics device for advertised Win32 external memory and semaphore extensions; advertisement is not successful import/export, adapter matching or synchronization. CI #551 proved GPU texture drawing and surface commit, with Vulkan instance returning -9. The live ULW path additionally skips corner coverage calculations for opaque rows and uses BitBlt at native scale, preserving its premultiplied alpha contract.

### Experimental live GPU wheel and island

The same scene functions now draw directly to a hardware Direct2D DXGI target when `PULSE_SHELF_GPU=1` is explicitly set in the launching process. No production default changed. A bounded bucketed D3D11 texture feeds DirectComposition with no staging readback; rounded geometry and a group-opacity layer preserve premultiplied alpha. Existing native window regions and interaction geometry remain intact. Remote session/high contrast, missing hardware, invalid sizes, device loss or presentation failure detach the visual tree, release resources and restore layered-window CPU drawing on the next WM_PAINT. If the window style cannot be restored safely the window is closed instead of leaving a stale overlay. The owner-thread HWND cache defers retirement during rendering. Per-window logical texture admission is 4 MiB; DirectComposition surfaces, layers, driver allocations and resizing overhead are additional. The isolated real island fixture explicitly opts in, reports success or unavailable fallback, and forces presentation failure to verify restoration where GPU creation succeeds. Visible Pulse host acceptance, performance and Vulkan interop remain pending.

CI #553 found that the forced live GPU failure did not restore the layered window style. Recovery now latches GPU disabled on the current HWND before resource release, ends WM_PAINT before the style change, clears NOREDIRECTIONBITMAP and applies LAYERED as distinct verified transitions, and logs the exact test assertion and style/mode at each attempted repaint. No new GPU device can be initialized after the fault. The existing strict fallback assertion remains; Windows regression must confirm the actual transition.

CI #554: the first forced-failure repaint destroyed the HWND. Recovery now creates a separate hidden layered HWND before retiring the DirectComposition HWND instead of mutating redirection flags. WM_NCDESTROY retires GPU resources, invalidates accessibility and revokes OLE/hotkey registrations; the replacement receives a fresh subclass and cache. Island count/expansion survive; transient hover/capture/drag state is cleared. Wheel confirmation is disarmed to prevent unintended actions. An active outbound drag or closing window is closed rather than recreating during teardown. The strict fixture checks a different valid HWND, old HWND retired, CPU paint, preserved state and continued interaction.

### GPU morph capacity reuse and animation timer coalescing

CI #555 verified real island GPU draw and CPU reconstruction after an injected failure. The GPU source texture and DComp surface now share one bounded capacity bucket instead of reallocating the composition surface for every logical size change. The entire bucket is cleared to transparent and copied each frame, including padding, to prevent stale pixels after shrink; window/region clipping is unchanged. A pure capacity policy rejects overflow, enforces the 1 Mi-pixel limit and shrinks at >4x bucket area. Same-bucket resize regression checks actual surface identity and allocation counters. GPU frame telemetry records CPU-side submission time, not scanout/GPU duration; logical backing estimate (texture + surface, 8 bytes/pixel) excludes driver/atlas/layer/mask overhead. One HWND timer is reused across frequent interaction updates instead of enumerating monitor mode and resetting countdown on each event; island display/DPI/settings changes rearm it. No default GPU activation or Vulkan interoperability claim.

### Island position preferences

Independent settings → Advanced includes a native accessible dropdown for nine island anchors (top center default, top left/right, middle left/center/right, bottom left/center/right). Selection immediately updates the existing island and preserves the anchor as the window morphs. Placement uses the current monitor work area and DPI-scaled margins clamped to available space. The monitor is initially chosen from the cursor when opening, then follows the island's current monitor; no display-index persistence. Profile V5 serializes the position and rejects out-of-range anchors; V1–V4 decode to top center. Existing explicit Save profile persists the selection, and export/import carries it. Native and Zig fixtures verify selector events, all anchors and legacy compatibility.

### Shared appearance and free island placement (V6)

Backend-neutral palette, material IDs, radius clamp, scale and normalized position rules live in shared/render/policy.h. Win32 monitor resolution and work-area placement live in shared/render/window_win32.h. D3D11/D2D and composition presenters move to shared/render, with compatibility forwarding headers at previous paths. Other extensions can reuse these modules; Vulkan can consume the same material and geometry contract, but no Vulkan material renderer or live interop is implemented. The independent Advanced page provides nine anchors plus free drag, monitor choice, five sliders and separate palette/style selectors. DISPLAYn is a Windows session identifier, not a physical monitor ID. Missing selected monitor falls back to primary without overwriting selection. Free drag uses the header, not the file drag region; event 7 copies normalized position back to Zig. Save profile persists V6, V1–V5 decode with defaults. Width and height are 75–150% of logical design dimensions; vertical layout, hit and accessibility regions scale consistently. Radius is 0–80 DIP, clamped to half the shorter side. Glass/acrylic are explicitly simulated using foreground gradient, highlight, outline and opacity; no desktop capture, real refraction or background blur. High contrast takes precedence. Direct2D caches the gradient brush per target/colors; GDI fallback uses bounded bands. Real mixed-DPI, multi-monitor and visible host validation remains required.

### V7 rendering precision and DWM system backdrop

Public DWM system backdrop API (`DWMWA_SYSTEMBACKDROP_TYPE`, transient window/desktop acrylic, Windows 11 22621+) and extended frame are requested on a separate ordinary redirected HWND when either real-background style is selected. Existing owner-thread DirectComposition foreground is translucent and leaves the OS-managed backdrop visible; the client is black-cleared for extended frame. Window reconstruction preserves the logical island; on unavailable system API, remote/high contrast, GPU error or DWM composition loss the old layered fallback remains available. API success and CI hidden/isolated HWND tests are not proof of visible acrylic: the OS may suppress it and rounded regions/host composition need real desktop testing. No desktop capture, no undocumented accent policy, no real optical displacement shader. System glass is an acrylic backdrop plus highlight, not true refraction. Quality settings V7 are shared by wheel and island: auto CPU2x/GPU1x, economy or standard native 1x, high CPU/GPU2x, ultra CPU3x/GPU4x; lower sample counts when dimensions, memory budget or GPU mip autogen support require. Hardware downsampling uses premultiplied BGRA D3D11 mip generation, copies the requested mip to the native-size DirectComposition surface, no CPU readback. Mip chain and source each respect the 1Mi-pixel top-level cap; logical backing is accounted separately and excludes driver allocations. GPU fixture tests the admitted quality and source/target dimensions, system request acceptance only. V1–V6 default to auto. User-selectable precision does not alter hit geometry.

### Explicitly authorized real-background liquid lens

The shared render/liquid_win32.h implements a native D3D11 fullscreen-triangle pass on a cropped DXGI desktop duplication texture. A rounded-rectangle signed distance field determines surface normals, bevel displacement, weighted blur taps, RGB dispersion and directional Fresnel-like edge highlights. The result is shared with Direct2D on the same GPU and composited under the scene within its existing rounded opacity mask. Shader compilation uses the system D3DCompiler_47 DLL, not a new dependency or downloaded shader. All GPU resources are bounded; only the visible island vicinity (+24px maximum padding) is copied and retained, never mapped to CPU or encoded in runtime. DXGI itself acquires a whole-output frame transiently, releases it immediately, and refuses frames with masked protected content. Explicit user consent is session-only, separate from V7 persisted material selection. WDA_EXCLUDEFROMCAPTURE is required and checked; this affects recordings of the island. User-visible behavior of exclusion is not guaranteed on every capture implementation; confirm against a real desktop before release. Without consent, system backdrop is requested, with ordinary material fallback. Only visible, owner-thread, unrotated single-output captures on the chosen D3D adapter are admitted. Unsupported output/device, high contrast, RDP, protected content, affinity failure, shader failure and access loss use the ordinary scene or system fallback. No attempt to bypass protected content. Closing, hiding, or revoking stops sampling and retires the capture. Timer caps refresh at ~15/30 Hz, non-blocking AcquireNextFrame(0); no idle capture in other modes. The synthetic CI fixture checks actual shader pixel distortion without desktop capture, separate from visible desktop validation. True optical behavior is an approximate shader model, not physical ray tracing. Vulkan still needs a real texture import/export and shader backend; shared material ID and policy are reusable, not a claim of Vulkan support.

The authorization button is a separate explicit action with on-control disclosure, not a nested MessageBox loop in a plugin HWND callback. Revocation removes the admission property before any deferred native window replacement, so ongoing dragging cannot extend capture permission. Cached shader output is reused on unchanged desktop frames and additional animation paints within the refresh interval. Window hiding and closing release the capture and stop sampling; new sampling requires an explicit current-session grant after close.

### Edge motion continuity

The desktop lens reprojects a still-valid cached crop in desktop coordinates when the HWND moves or morphs within its optical margin; it never stretches the old rendered window. Required 16px and desired 24px margins are clipped to the physical display bounds, with negative coordinates and overflow-safe arithmetic. At a true crop miss it discards visible refraction and requests a fresh frame with a bounded reconnect after 120ms, at most once per 500ms. The shader smoothly attenuates displacement/dispersion near unavailable source pixels and caps blur radius, rather than relying solely on clamped edge pixels. Input and output allocations are independent; output resize alone does not invalidate input. A new valid lens fades over the ordinary material in 180ms (motion disabled snaps); invalid/protected/access-loss content never fades out using stale desktop pixels. Free drag clamps in exact pixels, invalidates on actual movement, and protects live coordinates from unrelated host refreshes. Normalized storage may round on final settle; physical multi-monitor handoff and DWM presentation latency require real testing. Synthetic GPU fixture checks desktop-space offset on a static ramp and portable tests check clipping and transition endpoints.

### Public renderer ownership and text layout reuse

The actual bounded native CPU/GPU presenter now lives in `shared/render/surface_win32.h` (PulseSurfaceCache/Paint, begin/end/present/cache_destroy). It owns DIBs, anti-aliased premultiplied rounded masks, D2D/DC and hardware surface state, frame telemetry, nested-paint retirement and layered fallback. `shared/render/motion.h` exposes the portable, ABI-compatible reversible motion track. `window_win32.h` owns anchors, DPI and coalesced timer helpers. Smart Shelf's native_visuals.h is a compatibility adapter with aliases; the backend does not consume the extension profile or action state. New consumers must own one HWND cache, pair begin/end and destroy at NCDESTROY; do not share a presenter between threads or HWNDs. DirectWrite uses 32 FIFO entries, exact UTF-16 length/content and dimensions, 128 code units per cached string; position and brush color are not layout keys. Format change clears layouts; render-target-only recreation preserves them. Long text or failed allocation uses DrawText directly. No unbounded map or per-frame text layout allocations on cache hits. Existing consumers are Smart Shelf only; Companion and other extension migrations are separate acceptance work. CI currently scopes exact headers to Smart Shelf, and must expand when another consumer is added.

### Shared owner-thread D3D11 device group

`PulseGpuPool` is explicitly reference counted, never process-global or shared across UI threads. `pulse_surface_share_device(new, peer)` binds an existing ready peer pool before first paint; Smart Shelf links the wheel and island on opening. Each HWND independently owns its DirectComposition device/target, D2D scene, texture and capture permissions. A single immediate-context lease excludes nested cross-window paint; skipped paint is invalidated for retry. A 64 MiB group logical reservation covers source texture, mip chain, composition backing and 8 MiB reserved for admitted lens textures per window. It tries smaller retained capacity and then lower sample count before falling back to CPU. Estimates exclude driver/atlas/layer allocations and temporary resize overlap; no claim of total VRAM or global process budget. Refcount cap 128, last owner releases device and DLLs, no idle global device. DComp copy verifies atlas/context device identity and sample count. Real Windows fixture uses two HWNDs on one device, checks independent targets, nested-paint exclusion, budget accounting, and second window survives forced recovery of first. Other extensions can explicitly share a group within their own owner thread/module; no cross-DLL pointers or shared texture pooling yet.

### Bounded idle source texture cache and adaptive sampling

The owner-thread GPU device group retains up to four ordinary BGRA source textures (8 MiB idle maximum, counted together with active reservations against the 64 MiB logical group budget). Exact-size reuse transfers ownership and every retired texture is GPU-cleared before storage; the next draw clears the full capacity again. Mip chains, DComp surfaces and capture textures are not pooled. A renderer that ever admits liquid sampling is permanently excluded from idle retirement, even after permission revocation. Failed/in-flight renderers are excluded. Idle entries age out after 1.5s on the next pool access, are evicted before pressure, and all are released with the final owner; no new background timer. Windows fixture checks actual texture identity across sequential peer windows and excludes a simulated private renderer. CPU submission EWMA (not GPU execution time) uses display interval measured when the renderer starts. Eight sustained over-budget warm frames halve the quality ceiling; 120 sustained low-pressure warm frames restore one level. Cold texture/surface creation/reuse frames are excluded; changing the selected quality resets adaptation. The chosen quality remains the maximum; memory budget can further reduce sampling. This is a bounded adaptive sampling policy, not a measured GPU timestamp or adaptive vsync implementation.

### Nonblocking hardware timing and material parameter transitions

`shared/render/timing_win32.h` uses up to four timestamp/disjoint query triplets per renderer on its owner-thread D3D11 context. GPU commands are bracketed from post-resource allocation through native composition submission; no Flush, waiting or synchronous readback, and no timing query is reused while pending. A full ring skips instrumentation. Disjoint or invalid measurements are discarded; failed query support disables timing without disabling rendering. Warm GPU samples and CPU submission time have independent pressure ceilings; use the lower ceiling. Quality changes/idle >2s reset the ceilings and invalidate older pressure samples by epoch. GPU timestamps do not measure scanout or full DWM composition latency. MaterialVisual/Transition in shared policy provide continuous palette, gradient strength, outline, highlight, opacity and glow parameters, retargeting from the sampled state and avoiding deadline restart. Smart Shelf drives a 220ms transition (respecting motion preference) with the existing animation timer. During transitions use bounded gradient bands rather than rebuilding gradient brushes per frame; high contrast bypasses material styling. System-backdrop mode or capture authorization changes still reconstruct HWNDs when required; no old desktop texture is retained to crossfade. CPU and GPU both use the same material parameters. Text foreground selects a contrasting endpoint for light/dark changes rather than blending into gray. Real presentation cadence and visual quality remain physical desktop acceptance items.

### V8 optics and adaptive backdrop refresh

A separate native Optics page exposes 0–20 source-pixel refraction, 0–12 source-pixel blur tap radius, 0–4 source-pixel dispersion and 0–200% highlight, plus adaptive/economy/normal/fast sampling. The portable `PulseLensOptions` contract clamps all fields and derives the optical margin, plus eight pixels of movement slack. The crop never extends beyond the output. No additional permission is granted by these controls or V8 profile import; existing V1–V7 migrate with default optics. Live options are passed to the existing GPU pass and use the same constant buffer, never recompile the shader for settings changes. Adaptive polling backs off on unchanged desktop frames, restores the active interval on motion/present updates, and reduces rate under CPU/GPU submission pressure; fixed modes also obey pressure. Native timer changes are coalesced and removed on close; capture polling stays nonblocking. Rates are approximate, not guaranteed vsync. Actual optical intensity and motion latency require visible desktop verification.

### Optional Vulkan compute lens

`shared/render/vulkan/lens.{h,c}` and `lens.comp` implement the same bounded rounded lens displacement, blur, dispersion, edge attenuation and highlight model using Vulkan 1.0 storage-buffer compute. Official Vulkan headers and loader are required only for this optional module, not for the shipping Win32 DLLs. The renderer accepts caller-owned nonoverlapping BGRA8 buffers; it owns one reusable pipeline, descriptor set, command buffer and fence. Submit and poll are nonblocking, with one job in flight, bounded dimensions and byte ranges. The caller must serialize queue access, manage buffer ownership/visibility, and keep the device and buffers alive until completion. No desktop capture or host readback is performed by the module. The isolated Linux fixture uses host-visible coherent buffers for synthetic test pixels and a bounded fence wait, validates actual shader distortion, movement, odd dimensions and maximum optical controls on Mesa software Vulkan. A path-filtered workflow compiles/validates SPIR-V and executes the fixture; distribution dependencies are test-only, not bundled. This is a functional offscreen compute kernel, not a Windows Vulkan presentation backend. Win32 external-memory/semaphore import, adapter matching, physical GPU profiling, capture and HWND integration are still separate admission gates. Existing D3D renderer remains unchanged and no Vulkan readiness flag is granted by this fixture.

### Optional Windows Vulkan/D3D11 external image bridge

`shared/render/vulkan/interop_win32.{h,c}` checks Vulkan 1.1, exact DXGI adapter LUID and single-node device, importable optimal BGRA8 image format and required external-memory/keyed-mutex extensions before admission. The caller enables those extensions and owns the Vulkan device/queue. One NT-handle D3D11 texture is imported into dedicated Vulkan memory; the NT handle is closed after import. A reusable command buffer copies tightly packed GPU buffer output (TRANSFER_SRC usage) directly into the shared image with GENERAL layout and EXTERNAL queue ownership barriers. A keyed mutex sequence 0→1→0 plus fence poll prevents D3D reading pending Vulkan commands or Vulkan overwriting a D3D-held image. No runtime CPU map or synchronous fence wait. Calls remain owner-thread-only, and caller must flush D3D copies before returning ownership, serialize queue use, and keep source/device alive. A mutex release failure keeps ownership latched rather than silently freeing possibly held resources; isolate/retire the failed group. This is optional code, not linked to the existing Smart Shelf DLL and not yet used by the lens renderer. New Windows CI builds against pinned upstream Vulkan-Headers v1.4.341 commit and tests two synthetic Vulkan buffer-to-D3D texture transfers (CPU readback only in fixture) on a compatible hardware device; a missing ICD or capability explicitly logs SKIP, not a successful interop. Actual Windows GPU pass is required before live readiness. No external semaphore path or cross-adapter copying implemented; no capture consent changes.

### Bidirectional optional Vulkan lens path

The bridge has explicit direction (TO_D3D / FROM_D3D), with a separate shared image per direction and inverted keyed-mutex handoff. The input copy uses vkCmdCopyImageToBuffer and transfer-to-compute visibility; the output remains buffer-to-image. The lens compute module now resolves all device commands through vkGetDeviceProcAddr, enabling optional Windows loading without a Vulkan import library. The isolated Windows fixture consumes exactly the SPIR-V validated on Linux in the same workflow and performs a D3D11 synthetic texture upload -> shared image -> device-local Vulkan storage buffer -> lens shader -> second shared image -> D3D11 readback. Two output passes verify the actual displacement while the center stays stable. No runtime CPU pixel mapping or cross-API CPU copy is used; only the isolated fixture uploads a synthetic ramp and reads results. The bridge and lens APIs are still optional and not integrated into live Smart Shelf; physical Windows GPU ICD admission remains mandatory. Ownership and caller synchronization restrictions from the previous section continue to apply.

### Consolidated Vulkan session and acceptance boundary

`session_win32.{h,c}` provides a reusable optional Windows device group and fixed-capacity rendering session. The group resolves the system Vulkan loader, matches DXGI LUID, admits a graphics+compute queue, enables required extensions, owns the D3D immediate-context reference, and supports at most eight sessions with a combined 64 MiB logical image/actual storage-buffer reservation. Each session owns two device-local buffers, two directional bridges and a reusable lens pipeline. Submit validates same-device BGRA8 crop, copies the source on D3D11 and queues input transfer, compute and output transfer on the same Vulkan queue; no intermediate CPU fence wait or host image mapping. Poll collects all three fences, and copy transfers finished output to a caller-owned D3D11 destination. Busy frames are rejected rather than queued; close stops admission and polls pending work without waiting. The group cannot close while sessions remain; partial allocation failures unwind. Ambiguous keyed-mutex ownership remains retained. The session is optional; it is not enabled by default or wired into the existing shelf paint path. CI exports a Windows hardware fixture and matching validated SPIR-V as an artifact for local execution. A physical-device PASS is required before integrating it into live capture/presentation. The remainder of this effort is tracked as two acceptance milestones only: (1) actual Windows GPU session and live backend integration with automatic D3D fallback; (2) multi-consumer performance and long-run acceptance. Do not subdivide these into new implementation stages unless a blocking defect requires it.

### Common tiled Vulkan 2D batch renderer

`compute.{h,c}` consolidates descriptor/pipeline/command/fence reuse for lens and batch effects with 2–4 storage bindings, bounded dispatch and nonblocking retirement. `batch2d.{h,c,comp}` accepts ordered solid/rounded rectangles and premultiplied BGRA atlas sprites with per-item clipping, tint, region-clamped bilinear filtering and source-over composition. CPU binning uses caller-provided scratch and prefix offsets; each 8×8 GPU workgroup reads only its tile's ordered items. Limits: 4096 primitives, 256 items/tile, 262144 tile references, one MiPixel target and atlas each; over-budget scenes fail admission, not partial draw. A simple guarded row atlas allocator avoids per-sprite texture allocations. The output buffer is compatible with the existing GPU-to-D3D image bridge when created with TRANSFER_SRC. This is an offscreen batch kernel, not a full font/shaping or vector/path renderer. Linux software Vulkan fixture exercises 100 sprites, transparent clearing, clipping, compositing, rounded edge, atlas bounds and overload rejection. Windows CI cross-compiles the shared executor and batch module; physical GPU and live app integration remain pending. Existing D3D UI remains unchanged.

### Common 2D primitives and optional HWND presenter

The batch ABI retains its 64-byte stride and adds alpha-only atlas masks (caller-rasterized glyphs or paths), ellipses, inward rounded strokes, round-ended segments and vertical premultiplied gradients. The mask upload helper checks explicit source byte capacity, destination dimensions and stride. Font shaping and arbitrary path rasterization remain caller-side responsibilities; Windows may use DirectWrite/Direct2D. Linux shader tests verify coverage-mask tint, glyph region isolation, geometry and color blending. The optional `present_win32` adapter uses a same-device output bridge and existing DirectComposition presenter, with fixed logical resource budget, nonblocking poll, busy rejection, checked teardown and failure reported for D3D/CPU fallback. The Windows fixture commits a hidden HWND on compatible hardware, independently of the existing lens test. Current applications have not yet adopted it; CI ICD absence is SKIP, not proof of actual display. No new acceptance milestone.

### Experimental application integration (not stable release)

`zig build smart-shelf-dev -Dshelf-vulkan=true` builds an optional Windows DLL against the pinned headers in `zig-out/vulkan-headers/include` and an embedded, previously validated Vulkan 1.0 lens shader generated by `scripts/embed_vulkan_shader.py`. No runtime shader search, no external Vulkan DLL except the system loader. The ordinary build stays unchanged. Vulkan CI builds and exports the experimental DLL, not a signed package. Start Pulse with `PULSE_SHELF_VULKAN=1` and separately enable the existing explicit liquid capture consent. The existing D3D renderer remains active whenever Vulkan is unavailable, pending, dimension-changing or fails. Geometry must stay stable for 250ms before creating a session. The consumer copies only the admitted crop, tracks frame generation and exact geometry/optics, discards mismatched completed results, and never shows stale Vulkan pixels. Runtime does not CPU-map the image. Revocation/close stops admission and discards output; pending GPU work is retired on an owner-thread timer with a module pin and a global four-slot ceiling. On stalled driver/timer failure, bounded resources may remain until process exit; no additional capture occurs. This is an opt-in experiment requiring hardware validation, not a measured speedup or a replacement for the native fallback. The public batch and HWND APIs are still separately reusable; Companion and full batch scene integration remain the second milestone. Do not enable stable packages until physical-GPU behavior, consent revocation and teardown are validated.

### Companion shared sprite sampling and capture idle optimization

The independent Companion layered HWND path now consumes `shared/render/sprite.h`: exact native-size RGBA to premultiplied BGRA conversion, pixel-center fixed-point bilinear sampling for scaled cells, clamp to cell bounds (no adjacent frame bleed), interpolation in premultiplied space (no transparent-color halos), no retained extra atlas or frame allocation, checked sizes and overlap. Existing layered HWND hit testing, resource accounting, separate pet processes and transactional resize are preserved. This does not migrate multiple independent windows into one GPU surface; that would change input/window semantics and require explicit physical validation. Native tests compare scaled output against independent floating-point reference across five scales and verify native-size exactness. Liquid capture now reuses covered cached desktop pixels for mouse-only duplication notifications, but invalidates protected/missing content and copies when desktop pixels change; failed capture reconnect cadence backs off. No performance improvement is claimed without measurement. Shared paths remain full-scope CI.

### Shared Vulkan sprite scene (Companion migration)

The reusable `PulseVkScene` in `shared/render/vulkan/present_win32.h` joins a bounded coherent upload page, existing Batch2D compute, device-local output and nonblocking DComp presentation. Uploads and scene replacement are rejected while a frame is in flight; close retires pending GPU work before freeing buffers. This is a single-page, owner-thread primitive, not the Companion runtime or a cross-process cache. It requires a non-layered HWND. Existing Companion layered-window input and CPU presentation remain unchanged until transparent hit testing and fallback transitions can be validated. The Windows fixture exercises the scene on compatible hardware (hidden window); a hardware skip is not physical acceptance.
