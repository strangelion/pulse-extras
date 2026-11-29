# Lua SDK 3 — staged expansion and capability contract

SDK 2 remains supported, with PULSE-SHELF-LUA/1. SDK 3 uses
PULSE-SHELF-LUA/2, an explicit opt-in to the read-only RPC operations below
plus the same digest-bound plan step allowlist. A header change changes the
definition digest and invalidates its grant. Use pack_runtime.py --sdk 3
and runtime-rpc.lua. The UI displays the SDK version and additional
read-only capabilities before approval.

## Implemented in this increment (source, pending CI)

* Bidirectional transport: the existing read-only initial request file,
  stdout request/final plan stream and a separate read-only inherited reply
  pipe. The worker cannot select transport handles from Lua. The native
  launcher accepts at most 16 RPC requests, max 128 bytes per line,
  one outstanding request and five uint32 little-endian reply words.
  Sequence is strictly monotonic; malformed frames, output excess,
  timeout/cancel, or unsuccessful isolation/cleanup refuse the final plan.
  SDK 3 has a 10-second child execution deadline; SDK 2 remains 5 seconds.
* Single-producer/single-consumer atomic mailbox owned by the task. Host
  queries occur on the owner timer, not worker or arbitrary Lua threads.
  Before and after the query, revalidate owner epoch, selection, grant,
  catalog watcher, cancellation and lifecycle. The mailbox retains only
  bounded value bytes; no host callback/userdata pointer crosses the process.
* Selected safe base functions: assert, error, ipairs, next, pairs, rawequal,
  rawget, rawlen, select, tonumber, tostring, type. Exact whitelist. No
  load/dofile/require, print, pcall/xpcall, debug, os/io, arbitrary module
  filesystem access or raw metatables. Same memory/instruction budgets.
* SDK 3 Lua call shape: sdk.call("method") returns three nonnegative
  integers on success or nil, "unavailable". These queries have no effects.

| Method | Three returned integers |
| --- | --- |
| tray.count | current tray item count, 0, 0 |
| selection.count | current shelf selection count, 0, 0 |
| context.summary | Pulse context selection count, loading flag, nonempty directory flag |
| workbench.appearance | official appearance flags, opacity percent, font scale milli |
| sdk.probe.<tag> | queried table version, non-null method count, total method count |

Tags are exact enum names in shared/pulse/interfaces.zig, e.g. context_v1,
fileops_v4, workbench_v3. All 37 pinned versioned tables are queryable;
querying a table does not invoke methods or imply permission. No path,
content, user identifier or native pointer is returned by these methods.
Unknown methods and unsupported tables return unavailable. No generic
dispatch by function name or fallback to raw ABI.

SDK 2 and 3 both finish with an inert plan and require independent
owner-side validation before any effect. Current six step types are in
RUNTIME-SDK.md; no rollback is promised for partial execution. There is
one runtime task at a time, 24 definitions, 4096-byte definitions, 16 MiB
Lua allocation cap, 128 MiB job/process cap. Larger caps require measured
resource budgets, not simply increasing constants.

## Remaining S3 work — not implemented by interface probes

| Milestone | Required actual behavior and gate |
| --- | --- |
| S3.0 | Existing plan runtime and actual AppContainer/Job Object tests; green exact-SHA CI |
| S3.1 | Duplex value protocol, strict typing, then bounded module bundle loader and coroutine scheduler with shared quotas and cancellation |
| S3.2 | Individual adapters for all upstream methods with applicable permission and owner/worker lifetime; full method inventory, explicit unsupported cases and mock + real-host tests |
| S3.3 | Per-action storage quotas, file handles rooted in explicit grants, network egress proxy with destination consent, opt-in peer protocol with version/capability negotiation; no raw OS APIs |
| S3.4 | UI panels, commands, settings, subscriptions, asynchronous results and long-lived providers with unique per-action handles, queue quotas, revocation, disconnect/cancel and unload cleanup |
| S3.5 | Generated per-method reference and examples, compatibility fixtures, malformed IPC/fuzz, resource stress, fault injection and exact-SHA CI |

For native-only callbacks (preview, UI data, columns, VFS), implement
dedicated registration/retirement brokers rather than passing callback
addresses. Native ABI and UI common types are not callable services.
Host boundaries from PULSE-SDK-BOUNDARIES.md remain authoritative.
File mutation must use the official confirmation/operation contract;
authorization is least privilege, per exact digest, scope and lifetime.
Neither SDK version exposes direct filesystem, network or FFI.

This is a working transport increment, not a claim of all SDK methods or
all S3 milestones. Do not close S3 before the outstanding gates pass.
