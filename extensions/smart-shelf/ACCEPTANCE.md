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

Worker-provider SDK gates (NOT RUN in installed host): explicitly approve each provider permission, register and unregister via native SDK, show metadata-only .shelf-action preview; check actual column and badge at threshold, below/above threshold, zero-byte file, folder and batch cancellation. Check cache invalidation, host registration quota/rejection, digest revocation and repeated close/reopen. Preview busy removal must retain userdata and deny new publication; columns unregister drains. VFS list/stat must expose only immutable own value directory, reject traversal and invalid IDs, open only own root on explicit request, refuse unsupported extract/modify, and safely handle an in-flight cancelled callback after unregister. Mock tests do not substitute for real host rendering or callback retirement tests.
