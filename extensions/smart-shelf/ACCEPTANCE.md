# Smart Shelf installed-host acceptance — NOT RUN

Stage with scripts/stage_shelf_test.py and the exact pinned Zig and official
Pulse author tools. Install only into a fresh isolated extension store/profile.
Record host version, commit SHA, package SHA-256 and CI run. Do not use normal
user data. A CI artifact or mocked host does not count as installed acceptance.

| Case | Evidence required |
| --- | --- |
| Default activation | no independent windows, hooks, script workers or clipboard access |
| Wheel | 2, 6, 10 and 16 slots per ring; no gaps; disabled slots; mouse, keys, scroll; cancel |
| DPI | 96/144/192 DPI, negative monitor origin, edge clipping, display change, high contrast |
| Profile | save, restart, restore hidden slots, clipboard round-trip, invalid record unchanged |
| Island | compact/expanded, counts, explicit wheel opening, normal tray unchanged |
| Drop | Explorer file/folder, multi-item, reject invalid/oversize/virtual/network, copy reference only |
| Lua | example emits binding; import remains inert; click invokes actual capability-checked action |
| Lifecycle | repeat open/close 100 times, deactivate and unload, no orphan windows/timers/COM callbacks |
| Resources | capture idle/active CPU, working set, private bytes, handles, GDI and USER objects, thread count |
| Sustained | 30-minute active/idle cycle with Share/VCS/Companion coexistence, compare initial/final resource samples |

Keep measured results, log files and exact revision together in the ignored
local acceptance workspace. Report unsupported behavior separately. No pass
claim until the installed candidate is exercised.

Animation acceptance: record a rapid expand/collapse reversal mid-transition, a wheel hover pass across consecutive sectors, press/cancel behavior, reduced-motion/high-contrast behavior, and verify no timer-driven repaint after settling. Compare GDI/USER object counts after repeated transitions. GPU acceleration is not assumed.

S1 additions: visual editor clicks must never execute an action; legacy and V2 profile migration, picker cancel/failure/no-overwrite, local-only imported trigger, hotkey conflict and retirement, middle button scoped to island, keyboard navigation, motion/theme/opacity/icon changes, drag enter/leave/submission vs failure and clipboard result feedback. Confirm no callback remains after deactivation. Full UIA and outbound drag are separate incomplete gates.

V3 acceptance: record Ctrl/Alt combinations, test conflict rollback, host-context Commands V2 availability and built-in precedence, modifier validation, cancel/retry file task, terminal-only profile application, no idle task animation, finite exit and immediate teardown during fade. Verify no shortcut registration through the official settings page is claimed.

Additional native gates: drag selected local file to Explorer with COPY only, cancellation/close during OLE modal loop, reject stale/unsupported selection, inspect CF_HDROP data, Narrator and Accessibility Insights names/roles/disabled states/keyboard actions on both surfaces; ensure retained accessibility objects cannot dispatch after teardown. MSAA bridge does not imply a complete custom UIA fragment provider.

Advanced animation/UIA gates: spring overshoot ≤8%, exact terminal settle, reverse mid-flight without velocity discontinuity, snap with reduced motion, no idle repaint, geometry/work-area limits; direct UIA root/fragment navigation, names/types, enabled/disabled, focus, bounds, runtime ID, Invoke and structure notifications, rejected stale/retired providers, screen reader and Accessibility Insights on actual installed host. Automated fixture tests provider contracts directly; actual external UIA client compatibility is NOT RUN.

S2: choose fresh action directory, create/edit/remove externally, duplicate IDs and invalid permission/argument/SDK version fail closed, notification reload, exact digest authorization, disable/revoke, search and select, stable hidden-slot binding across profile load, export raw definition without consent, real copy name/path and selection/refresh under stale/missing contexts, cancel scan, close/reopen during task. Confirm no scan before explicit panel open, watcher retirement, no action execution on discovery, missing ID inert. No arbitrary Share/VCS or runtime Lua exposure.

SDK matrix: compare 37 typed versioned tables/28 interface names and two common headers to pinned upstream; report supported/denied/incompatible/partial method tables without invoking methods. Verify live context path copy, copy-only collection, reveal/search submission, virtual/loading/multi-selection refusal, revoked digest, stale wheel selection and host interface absence. No claim of all individual method execution or installed host acceptance.

S3 gates: approve runtime definition and independently verified worker SHA-256, conditional/no-op/ordered plans and real broker invocation, reject forged output/unsupported permission/mismatched worker/changed definition/stale selection, cancellation before commit, dead loop, excessive Lua allocation, oversized output, timeout, crash, close/deactivate/reopen while task occupied. Native fixture requires AppContainer token with zero capabilities, job assignment before resume, deny write to staged executable directory, cleanup and refusal on failure. Record installed-host isolation, package location/ACL compatibility, network and filesystem boundary review, repeated task/handle/memory measurements in S4; no uncontained fallback. No claim that a green fixture proves complete OS containment.

SDK 3 gate: verify SDK2 compatibility, distinct digest opt-in, real duplex AppContainer response, cancellation/timeout while waiting, strict sequence and method grammar, no second outstanding request, response quota, stale/revoked/closed owner rejection, unsupported method, safe base whitelist and no loader/pcall. Verify SDK query results match actual host versions, context and appearance. Module bundles, coroutine scheduler, effectful RPC, provider/event/storage/network and peer broker acceptance remain open.

SDK 3 session increment (not yet accepted): test per-digest storage isolation, 16-slot quota, absent vs zero, uint32 maximum, separate SDK 3 grants, and forged final-plan permission rejection. Register a tray subscription, change the actual tray revision, explicitly rerun the action and poll its own handle; verify no automatic Lua worker starts. Test overflow/drop count, cancelled poll (event remains queued), revoked/disabled definition, catalog rescan, malformed/overflowed snapshot, close/reopen and unload. Confirm storage and queued events are volatile, no arbitrary filesystem/network access, no raw callback/host handles, and no reuse of retired handles. Persistent storage, file grants, network, peer protocol, UI/command/settings and long-lived providers remain separate outstanding gates.

Persistent scalar storage and native command/panel gates (NOT RUN): restart/reopen and read the same digest; reject other digests, concurrent CAS conflict, corrupt registry record, 25th record, invalid slot and disabled/revoked storage. Confirm cancellation discards draft, save failure blocks host effects, and normal close preserves only persistent values. Explicitly register and invoke an action's native command, open and click its action panel, then revoke, rescan and unload; verify no retained callback invokes a retired action, forced unregister/close failure is reported and retains owner, and cancellation never creates a native resource. Settings V2 tabs and status items (NOT RUN): test registration, permission independence, click admission, max six/two, host rejection, revoke/unload and failed removal. General custom UI trees remain unsupported; the worker-provider increment below adds narrow preview/column/badge/VFS adapters. File/network/peer and UI-data sources below require separate installed-host gates.

Additional broker gates (NOT RUN on Windows): select exactly one file per invocation, refuse cancel/changed selection or grant, remote/reparse/hard-linked/oversized files, reject foreign handle and clear the snapshot on terminal release. Verify the actual file opened corresponds to the selected ordinary path; a replacement before handle acquisition is not an identity guarantee. Exercise HTTPS to a controlled authorized test endpoint, invalid certificate, redirect, timeout, response overflow, duplicate fetch and cancellation; no script-controlled outbound content. Verify peer handshake, queue full, same-process PID checks, channel collision, disconnect, malformed version/capability, revocation and unload. Exercise a real UI-data list, request/cancel/refresh, stale requests, bounded snapshot revisions and failed unregister retention. Verify exact-SHA CI and installed-host resource counts before marking S3.4 complete.

Worker-provider SDK gates (NOT RUN in installed host): explicitly approve each provider permission, register and unregister via native SDK, show metadata-only .shelf-action preview; check actual column and badge at threshold, below/above threshold, zero-byte file, folder and batch cancellation. Check cache invalidation, host registration quota/rejection, digest revocation and repeated close/reopen. Preview busy removal must retain userdata and deny new publication; columns unregister drains. VFS list/stat must expose only its immutable value directory and value.txt, reject traversal and invalid IDs, open only own root on explicit request, materialize the scalar only to a new SDK-supplied ordinary destination, reject overwrite, and safely handle an in-flight cancelled callback after unregister. Bulk extraction now has native fixtures for both siblings, duplicate/unknown paths, cancellation, overwrite refusal and rollback of a newly created empty directory on file conflict. Writable scalar mount has separate permission and fixtures; verify PUT/DELETE/RENAME/RESTORE against actual host operation, CAS conflict, cancellation, revoked mount and no source-file modification. Mock tests do not substitute for real host rendering or callback retirement tests.

Peer integration gates (installed host pending): activate Smart Shelf, Share and VCS in the same process; verify both endpoints are initially closed, explicit opt-in opens only the chosen channel, V2 schema and readiness are correct including zero, unknown key fails, V1 open hint does not launch until receiver confirmation, and deactivation/revocation drops state. Exercise connection collision, cancellation, queue limit and cross-process refusal. Native CI tests protocol/transport independently; installed-host interaction is not implied.

S2/S3 completion increment (CI pending on new commit): locale/diagnostic scalar summaries, staged UI updates, absent-record CAS fencing, terminal reentrancy and VFS bulk extraction. Installed-host checks must still exercise actual rendering, native callbacks and real file operation lifecycle; the mock/native fixtures do not certify S4. Keep old evidence separate from the exact new commit.

Writable VFS and declarative UI acceptance (NOT RUN in installed host): exercise real user-confirmed virtual PUT, DELETE, RENAME and undo; verify invalid second change leaves original untouched, concurrency refuses stale commit, deactivation invalidates in-flight snapshots, and no native user file is modified. Test both layout orientations, cell removal, progress limits, title/Run preservation and native host rendering. The generated method matrix distinguishes implemented narrow brokers from denied methods. CI is necessary but does not certify installed-host or long-duration resource behavior.

Final hardening acceptance: attempt concurrent Smart Shelf activation under the same Windows account (second owner must fail closed), then destroy the first cleanly and retry. Verify failed publication remains dirty and identical update retries, partial unregister clears only confirmed IDs, and a retained callback never accesses freed data. Inject selection changes during SDK query and wheel closure; navigation must not retarget. Verify VFS create-new directory conflicts preserve the existing directory and failure cleanup uses the newly created handle only. Exercise delayed HTTPS and cancellation, peer acknowledgement loss and terminal failure messaging. CI does not replace real-host lifecycle and long-duration checks.

Additional recovery gates: dirty consent marker on abandoned session, clean marker round-trip, denied read-only VFS lookup after drop, no writable CAS on read-only key, one-row provider pages and stale cursor refusal, and in-flight timer retirement with deferred release. Validate real-host reentrant destruction, persistent-write fault recovery, slow-network cancellation and retained callback resources separately; native fixtures alone cannot establish leak-free unload.

Consent durability review gate: activation must not create a consent task; explicit open creates one retained begin job; no catalog admission before terminal release. Test refused/failed/cancelled begin, repeated open, close while begin or profile task is pending, close checkpoint, reopen during checkpoint, stop while either task is running, and destroy after host drain. A clean checkpoint is best effort before stop; interrupted or uncheckpointed sessions require reapproval. Real slow-storage and unload checks remain NOT RUN.

Independent settings and gesture acceptance (NOT RUN in real Pulse): verify opening one resizable native settings window, left navigation, tab/keyboard, settings synchronization and closing without stopping the shelf. Test old profile migration, all four confirmation modes, no movement and edge-clamped origin, disabled and center targets, cancellation, stale selection, repeated shortcuts and sensitive Lua exclusion from dwell/gesture. Test 100/150/200% DPI, clear text and antialiased transparent edges, alpha fallback, high contrast and reduced motion. Test hover/drop/count/wheel animations and idle timer cessation, repeated open/close/unload and resource measurements. Deterministic C policy and isolated native fixtures are code gates, not installed-host evidence.

Rendering cache acceptance: exercise native fixture reuse, rejected oversized buffers, padded mask stride, nested paint, shrink after large-to-small transition and deferred retirement; installed-host checks must separately record actual frame timing, GDI count and working set across repeated wheel/island cycles at 100/150/200% DPI, high contrast, reduced motion and fallback. A green fixture is not a GPU or installed-host acceptance claim.

R0 gates: portable renderer policy fixture, explicit system-loader diagnostic (missing Vulkan is not a failure), cache byte/peak/frame counters and existing native lifecycle checks. Loader availability is not device readiness. Direct2D/DirectWrite, DirectComposition, Vulkan device/interop and installed-host measurement remain NOT RUN.

R1 wheel gates: actual DC sector pixel, cached geometry reuse, label clipping/trimming, high contrast and GDI fallback; monitor interval arithmetic tested, installed-host pacing/visual validation remains NOT RUN.

GPU fixture: report hardware versus WARP, exact D3D texture clear/readback result, DirectComposition premultiplied surface creation, and Vulkan instance/physical/logical device and graphics queue results separately. A loader or device smoke result is not live-window rendering, performance, external-memory or device-loss acceptance.

Additional rendering gates: target recreation retains factory/format; alpha-only reuse rejects invalid/pending images and defers destruction; GPU fixture reports DXGI vector drawing, premultiplied pixel, DComp surface draw and commit independently, and Vulkan VkResult per attempted operation. Installed-host GPU visual attachment and performance are not yet accepted.

R2 HWND fixture reports attach, update/reuse, resize, detach/reattach independently; hidden fixture is not visible-host acceptance. Vulkan extension advertisement alone must never set interop readiness. Live alpha mask interior/stride checks remain required.

Experimental live GPU acceptance: launch Pulse with PULSE_SHELF_GPU=1; verify wheel/island appearance and click-through corners, focus, drag/drop, opacity, mixed DPI, resize and close; test forced present failure and remote/high contrast fallback. CI exercises the actual island and simulated failure, but hardware availability on CI is optional; no default activation until visible host validation.

GPU recovery recreates a layered HWND instead of changing its redirection flags. Verify old HWND is retired, replacement paints, island expansion/count survive, controls remain usable and wheel gesture is disarmed. Active outbound drag/closing is not recovered in-place.

GPU morph regression checks same-bucket surface identity and allocation counters, logical backing estimate, CPU-side submit statistics and forced layered-window recovery. Native timer requests are coalesced per HWND and refreshed on display/DPI changes. Physical GPU performance/VRAM, visible Pulse host and Vulkan shared handles remain real-machine acceptance items.

Island placement: check Advanced dropdown all nine anchors and live repositioning on a negative-coordinate secondary monitor, DPI and taskbar work area changes, and anchor stability during expand/collapse. Save profile and reload V5; V1–V4 default to top center. No monitor picker or arbitrary coordinates in this revision.

V6: verify every advanced control, free drag click-vs-drag, disconnected monitor fallback, normalization after screen changes, scaled hit and accessibility bounds, radius zero/full, all six styles and all palettes on CPU and opt-in GPU. Glass and acrylic are simulated, not backdrop blur. Vulkan material rendering remains pending. Explicit Save persists changes.

V7: verify Auto/Economy/Standard/High/Ultra settings, actual CPU supersampling and GPU mip sampling at native output, budget fallback, wheel hit invariance, real DWM acrylic against moving desktop content, corners/opacity/contrast, disabled OS transparency and battery saver. CI logs API admission only; actual desktop blur and optical refraction are not verified; refraction is not implemented. Save configuration explicitly.

Real liquid lens: CI synthetic ramp must show edge displacement while center remains stable; selecting/importing style 8 alone must never start capture. Verify confirmation, revoke, hide, close, screen-lock/access-loss behavior, capture exclusion, live motion behind island, corner clipping, multi-GPU/rotated fallback and GPU resources on physical Windows. The effect requires explicit consent, is not persisted as permission, and does not collect images on the CPU, disk or network. Real desktop and recording compatibility are pending real-machine acceptance.

Edge continuity: move in small increments over a static desktop and during expand/collapse; test negative-coordinate monitors, all four display edges, corner radius zero/full, crop misses and access loss. Verify the lens blends in without stale screenshot trails; 180ms entry fade respects disabled animation. Cross-monitor capture is re-established rather than stretching pixels. No visible desktop validation in CI.

Shared surface/motion migration: native ABI and paint semantics must remain unchanged. Verify layout cache hit on position/color-only change, miss on width change, invalidate on font change, bounded eviction, teardown, and CPU/GPU recovery. Other extensions may consume the public headers but are not yet migrated.

Shared device: validate two HWNDs using one D3D11 device and context, independent targets, nested paint deferred, pool budget downgrade, first renderer recovery while second continues, final release and physical GPU resource profiling. No cross-thread/cross-DLL sharing or Companion migration claimed.

Idle source texture cache: verify exact-size cross-window identity, clearing, private/failed exclusion, budget eviction and last owner release. Adaptive sample ceiling: deterministic portable pressure/hysteresis tests; physical GPU timing and refresh pacing remain pending. No captured desktop textures enter the pool.

Verify nonblocking timestamp query retirement, unsupported/disjoint fallback, separate CPU/GPU pressure ceilings, and actual GPU timing on hardware. Material transition portable tests cover interrupted retarget, repeated target and reduced motion. Visible light/dark, fast reversal, system-backdrop changes and capture revocation require real host testing; no stale captured texture crossfade.

V8 optics: verify all parameter endpoints, old-profile defaults, live updates without shader recompilation, adaptive idle/motion and pressure behavior, crop margin growth at screen edges, permission unchanged after import, and no leaked timer on revoke/close. Real-machine visual acceptance remains pending.

Optional Vulkan compute: verify actual SPIR-V dispatch, deterministic synthetic ramp, edge clipping and odd workgroups, rejected bounds/aliasing, pending fence ownership, no blocking in runtime, clean teardown. Linux software driver does not establish Windows hardware or external-memory interoperability. No live Vulkan backend selection until those checks pass.

Vulkan Windows bridge: require exact DXGI LUID and importable BGRA8, dedicated NT-handle memory, EXTERNAL ownership and keyed mutex roundtrip twice, checked pixel readback in fixture, busy destruction rejection. Distinguish SKIP from PASS; require compatible physical Windows hardware before enabling live renderer. No desktop capture or runtime CPU readback in bridge. Shader-output buffer must have TRANSFER_SRC and be synchronized on caller queue; the optional live lens requires installed-host acceptance.

Require full bidirectional D3D11/Vulkan lens fixture on a physical compatible device: D3D11 uploads synthetic ramp, Vulkan input transfer and shader dispatch use device-local storage, output transfer returns through independent keyed mutex; baseline and refraction differ at edge, center stable. CI SKIP is not PASS. The optional compute backend uses dynamically resolved device commands and the same validated SPIR-V across both CI platforms.

### Consolidated remaining renderer acceptance

- Current D3D11/CPU path: real desktop motion, DPI/monitor edges, optics consent, visual quality, frame timing, and teardown.
- Optional Vulkan: download `windows-vulkan-hardware-fixture` from Vulkan CI, run `dx-interop.exe lens.spv` on a compatible Windows GPU. Require actual PASS (not SKIP), including session submit/poll/copy, two sessions sharing a device, busy/drop, and pending close. Test the live opt-in renderer separately on the same device.
- Other consumers: migrate as a single integration milestone, profile memory/latency and stress under real workloads; no claim of universal frontend renderer yet.

Common 2D batch: require verified ordered premultiplied compositing, clipped atlas sprites, rounded edge and empty clear; reject overflow without GPU submission. Linux fixture exercises 100 visible synthetic sprites in one dispatch, not 100 independently managed desktop pets. Physical profiling, text/path support and actual integration remain within the two existing milestones.

Batch primitives and presenter: verify grayscale mask upload with padded stride and invalid bounds, antialiased geometry, clip/tint/gradient, hidden DComp commit on compatible hardware, then actual visible window and fallback in application integration. Caller retains ownership of arbitrary text shaping/path generation. No extra stage beyond current two milestones.

For the experimental Smart Shelf build, set `PULSE_SHELF_VULKAN=1` and grant
separate liquid consent on a compatible Windows GPU. Verify that continuous
desktop updates still publish Vulkan frames. Require exact view geometry and
optics, and reject delayed results over 100 ms after the source advances.
Verify D3D fallback when the Vulkan result is unusable. For a fresh DXGI
frame with protected pixels already blacked out, check that D3D11 preserves
the mask and discards older lens output. A masked pointer-only event cannot
refresh the crop. Verify Solid when no usable frame is available. Include
DPI/crop changes, revocation
and closing while work is pending. Record which backend actually drew the
lens, and measure frame timing and resource release on the installed build.
The experimental DLL is unsigned. An unresponsive driver can keep a bounded
number of retired resources alive.

Capture idle: verify pointer-only duplication notifications do not trigger texture copy or shader work for an unchanged covered crop; protected or uncovered frames must not reuse stale pixels. Companion scaled sprites: compare premultiplied output to independent reference, verify no atlas bleed and no added persistent resources. Independent HWNDs are not a 100-pet GPU batch; visible hardware validation remains required.
