# Host lifecycle and integration contract

## Boundaries

| Phase | Allowed work | Prohibited assumption |
| --- | --- | --- |
| Registration | Validate tables, register command descriptors | Host startup implies user wants a window |
| Activation | Establish necessary subscriptions and owned state | Every current path is an ordinary local directory |
| Explicit action | Validate context, selection, capability and authorization | Lexical path syntax grants filesystem access |
| Work | Bounded worker, cancellation, owned inputs, redacted result | Dispatch wake means terminal is already published |
| Publication | Owner-thread generation check and mounted UI state update | Callback order guarantees result delivery |
| Deactivation | Disable admission, cancel, drain and release | Cancel request or failed release means drained |

## Shared APIs

- `shared/fs/path_syntax.zig`: `classify`, `parseWindows` and `Kind.filesystem`; preserve borrowed original spelling, classify drive, extended drive, UNC, extended UNC, device and non-filesystem paths. Lexical only: no I/O, device identity, canonicalization or trust. Ordinary UNC file-share semantics are not permission to connect. Product policies still validate reserved names, ADS, traversal, file identity, volume and reparse points.
- `shared/pulse/context.zig`: `Navigation.Ticket.filesystemDirectory(platform)` returns null for non-applicable contexts. Keep `directory()` for consumers explicitly supporting virtual context. Existing generation and drain checks still apply. Do not resolve repositories from a callback.
- `shared/pulse/async_host.zig`: `Task.pollReleasedTerminal()` yields a terminal exactly once after successful release. Call from a bounded owner timer/event loop while occupied; a wake is a hint. A missing/inconsistent snapshot or failed release is not proof of drain. Keep work results and callback userdata alive until released. On successful return the consumer must retain the result for UI publication, including when the surface is unmounted. Generation mismatch suppresses stale UI, not ownership cleanup.
- Share native desktop worker is not a host Task. Poll its synchronized snapshot first; only reap after a terminal state is visible and the OS thread is signaled. No wait on the UI thread.

## Error and mount behavior

Distinguish non-applicable context from invalid explicit action, missing capability, failed authorization, worker failure and UI update rejection. For an explicit action, display a useful reason in a mounted control/notice, never silently return. Keep a bounded owner-side terminal/result until successful publication. Mount must replay current state; use existing host dispatch and polling, not private extra threads. Do not carry credentials or full private paths into logs.

## Regression matrix

- Startup/restart in ordinary folder, loading, store/virtual and missing context. No unsolicited windows or discovery errors.
- Ordinary and extended local paths, UNC, device namespaces and stale selection; preserve original paths through admission, never normalize blindly.
- Worker wake before terminal, no second wake, rejected dispatch, failed release, terminal polling after mount, late old completion and close while busy.
- Repeated activation/deactivation, partial initialization, failed unsubscribe, optional interface absence, teardown under the existing small-stack owner fixture.

Shared automated tests cover lexical/ticket classification and early/late terminal/release cases. Remaining product-specific mount and lifecycle fixtures must be added with the consuming changes. The owner reported a separate local VCS real-host repair; its exact commit was not visible on main during this change. Do not claim that repair is integrated or overwrite it; reconcile the commit and run the final combined CI. Real host results are distinct from mock/ABI tests.

The local VCS repair is now present on remote main at 48c96be (owner-reported installed-host evidence, not independently reproduced here). VCS settings project/browser polling now consumes the shared terminal-release helper, and project navigation consumes shared Windows path syntax before retaining its own strict ordinary-path conversion checks. Corrected the module import inventory (47 entries) after CI #445 reported formatting and missing array element errors. New combined CI and installed-host acceptance remain pending.

### Shared Windows owner timer

The VCS owner timer lives in shared/pulse/owner_timer.zig (build import pulse_owner_timer). It retains 100 ms message-only window/subclass polling on the owner thread. System APIs are resolved from System32; acquire one DLL reference with GetModuleHandleExW(FROM_ADDRESS) before registering any subclass. Failure to acquire that reference fails timer admission without registering a callback. WM_NCDESTROY marks the original HWND destroyed; the next set/close releases its resources outside the callback, without touching a potentially recycled handle. Retryable close keeps the disarmed subclass attached if destruction fails so external destruction remains observable. Final retire first attempts destruction, then detaches if necessary: clean/detached_window_leaked release API and self-module references while the host still owns its DLL reference; callback_retained keeps the disarmed instance and pre-acquired reference if both operations fail. This exceptional containment deliberately retains resources until process exit unless safely retried; it is not a successful cleanup. Tests cover reference-acquisition failure, idempotent reference handling, recycled HWND, retry, detached leak, retained callback and Windows external-destruction/rearm. Real host message-loop acceptance remains separate.
