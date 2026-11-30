# Lua SDK 3 — staged expansion and capability contract

SDK 2 remains supported, with PULSE-SHELF-LUA/1. SDK 3 uses
PULSE-SHELF-LUA/2, an explicit opt-in to the read-only queries below plus
separately declared session capabilities and the digest-bound plan step
allowlist. A header or capability change changes the definition digest and
invalidates its grant. Use pack_runtime.py --sdk 3 and runtime-rpc.lua.
The UI displays the SDK version and exact declared permissions before approval.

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
| context.selection | official selection entry count (max 256), low/high 32 bits of selection revision |
| tray.summary | official snapshot entry count (max 256), low/high 32 bits of total bytes |
| tray.item (zero-based uint32 index) | item flags, low/high 32 bits of item size in bytes |
| workbench.appearance | official appearance flags, opacity percent, font scale milli |
| workbench.visual | official window effect, accent ARGB, appearance flags |
| workbench.locale | locale flags, effective primary language (2–3 lowercase ASCII bytes packed little-endian), preferred primary language or zero for system |
| diagnostics.last | own session error status as unsigned 32-bit bit pattern, low/high sequence words |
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

## Bounded SDK 3 modules and tasks (source, pending CI)

Indexed methods use `sdk.call("tray.item", index)` with a canonical uint32
argument. Other methods reject arguments. Tray snapshots must match the
invocation revision; stale snapshots and out-of-range indices are refused.
The session capability methods below are additional explicit exceptions to
the no-argument rule.

Use `bundle_runtime.py` to assemble the entry source and up to eight explicitly
named UTF-8 modules, then pass the resulting file to `pack_runtime.py --sdk 3`.
The whole manifest remains at most 4096 bytes and digest-bound. No filesystem
loader or global require is installed. `sdk.require(name)` loads only bundled
text, caches its return value and rejects circular imports. `sdk.run(fn, ...)`
executes up to eight functions cooperatively; `sdk.yield()` yields without
returning values. Tasks share allocation, instruction, RPC and wall-clock
budgets. Nested scheduling, invalid yield, task failure and exhausted resume
quota fail the entire computation. No task or module can survive worker exit.
## Owner-scoped volatile state and tray event subscriptions (source, pending CI)

SDK 3 definitions can separately declare `storage.session` and `events.tray`
in `--allow`; SDK 2 refuses these tokens. They are digest-bound permission
bits, not final-plan steps. State and event subscription changes are staged
in an owner-side draft until the worker exits successfully and the complete
plan passes independent admission. This is not a persistent disk store.

| Method | Argument | Return values |
| --- | --- | --- |
| storage.get | slot 0–15 | present flag, uint32 value, 0 |
| storage.set.0 through storage.set.15 | uint32 value | 1, 0, 0 |
| storage.clear | slot 0–15 | 1, 0, 0 |
| events.subscribe | none | unique nonzero handle, 0, 0 |
| events.handle | none | existing handle or 0, 0, 0 |
| events.pending | own handle | queue length, cumulative dropped count, 0 |
| events.poll | own handle | tray revision low/high words, item count |
| events.unsubscribe | own handle | 1, 0, 0 |

The bank has at most 24 action entries, 16 uint32 slots (64 value bytes) and
one subscription with eight queued events per digest. The existing native
tray callback publishes only changed, validated snapshot metadata; no extra
global subscription, paths, native pointers or automatic worker launch.
Overflow drops the oldest event and increments a saturating counter. Empty
poll, wrong permission, foreign/stale handle or exhausted quota returns
unavailable. Handles are never reused in an Instance, even after cancellation.
The script runs again on explicit invocation to consume queued events.
Closing the panel, catalog rescan/forget, malformed snapshots, disabling or
revoking the grant clear relevant state and subscriptions. Cancellation and
stale revisions discard drafts; reads/polls never acknowledge events until
admission. Session commit precedes final host operations; a subsequent host
operation failure is partial execution, not rollback. Additional native brokers
are documented below; all installed-host acceptance gates remain open.

## Persistent scalar storage (source, pending Windows/Zig validation)

Declare `storage.persist` separately (SDK 3 only). `persist.get(slot)`,
`persist.set.0` through `persist.set.15` (uint32 argument), and
`persist.clear(slot)` use the same value encoding as volatile storage.
Only 16 uint32 slots per digest; 24 records total. The store is a single
bounded, canonical registry binary value under the current user's Smart
Shelf key. The versioned compare-and-set refuses concurrent changes;
nonblocking per-user mutex acquisition and corrupt records fail closed. Absent records use the store clock as their CAS token; revoke and prune advance it even when no row exists, preventing stale absent-draft resurrection. Clock exhaustion refuses mutations; unrelated store updates may conservatively invalidate absent drafts.
Values are not encrypted and are not for passwords or secrets.
No arbitrary registry keys, paths, native handles or access from Lua.
Changes remain staged until the complete plan passes owner admission.
Persistent save failure prevents host effects; subsequent host failure is
reported as partial execution, never rolled back. Normal panel closure
preserves persistent values; revocation, disable, successful rescan/prune,
or forgetting the catalog remove unauthorized records. A failed cleanup
disables persistent storage rather than reauthorizing stale state.

## Native commands and action surfaces (source, pending host acceptance)

Declare `commands.register` and/or `ui.panel` in SDK 3. `commands.register()`
and `panel.open()` are zero-argument RPC methods (via `sdk.call`) returning
logical handles; `commands.handle` / `panel.handle` return the action's
current handle, or zero. `commands.unregister` / `panel.close` require the
action's own handle. Returned handles are provisional until terminal admission.
Native commands use the action's reviewed title and the native host command
palette/context command API. Native model panels contain a bounded title and
one explicit Run action button; they are not general Lua-defined UI trees.
Both callbacks recheck the live digest/grant, owner and catalog before starting
a new isolated execution. At most 24 commands and eight panels can exist.
With explicit `ui.settings` or `ui.statusbar` permission, SDK 3 also offers
`settings.open`, `settings.handle`, `settings.close(handle)` and
`statusbar.register`, `statusbar.handle`, `statusbar.unregister(handle)`.
The settings broker creates a real V2 embedded tab with the reviewed action
title and Run button; the status broker creates a real clickable native item.
Caps: six tabs and two items per package. Both are retired with the catalog
or panel, and no settings callback is released before native removal.
Arbitrary script-defined settings trees remain unsupported. The following staged updates operate only on the same digest's existing or newly staged resource:

| Method | Argument |
| --- | --- |
| commands.visible | 0/1; requires Commands V2 |
| panel.value / settings.value | uint32 displayed in a fixed native text row |
| settings.status | 0 none, 1 working, 2 saved, 3 warning, 4 error |
| statusbar.value | uint32 displayed as Shelf: N |
| statusbar.visible | 0/1 |

These calls never pass a native ID or arbitrary string; close discards pending updates. Hidden command/status callbacks are not admitted. UI updates are terminal effects, not rollbackable transactions.
Close, catalog reload, disable, revoke and unload retire callbacks first and
then unregister/close. Failed native removal retains the resource slot and
owner, rather than risking callback use-after-free. Native call failures or
reentrancy may cause partial effects, explicitly reported without rollback.

## Native UI data provider (source, pending Zig and installed-host tests)

Declare `ui.data`; `provider.open` stages a separate native model panel with a
virtual list and returns its logical handle. `provider.set.0` through
`provider.set.7` stage uint32 cells; `provider.get(slot)` and `provider.clear(slot)`
read/remove cells; `provider.handle` and `provider.close(handle)` manage only the
action's own resource. The host `pulse.ui.data` provider publishes a real bounded
snapshot, with monotonic revision, via the registered request/cancel callbacks.
Values are committed after successful Lua execution, never during calculation.
The provider survives worker exit; it never launches Lua implicitly. Four such
providers per package, eight scalar rows each; no raw callbacks/pointers, paths,
unbounded data or paging. Revocation/disable/close/rescan retire the provider,
unbind and unregister before freeing its panel. A failed unregister retains
userdata and refuses future callbacks. Preview, column/badge and read-only VFS worker providers have separate adapters below.

## Read-only picker grant (source, pending Windows/Zig tests)

Declare `file.read` (SDK 3). Every explicit invocation opens a native picker
identifying the reviewed action; cancellation or changing selection/grant
refuses execution. A host worker opens only the selected ordinary local file,
holds ancestor handles and the final file during bounded snapshot acquisition,
rejects reparse points, alternate streams, remote drives, hard links, oversized
files and changed paths. No write, directory enumeration or script paths.
`file.handle` returns the invocation's logical handle; `file.size(handle)`
returns snapshot length, `file.read.<handle>(offset)` returns 0–4 bytes as
length and little-endian uint32, `file.close(handle)` invalidates the handle.
Maximum snapshot 64 KiB, shared 16-call quota; no native HANDLE reaches Lua.
The snapshot is cleared after terminal task release and never persists across
invocations. Disk reads occur off the UI thread; synchronous OS disk calls
may delay cancellation. This is not a writable or directory-root grant.

## Hostname-consented HTTPS read (source, pending Windows/Zig tests)

Declare one exact `network.https.example.com` permission; the approved hostname
is displayed verbatim and included in the definition digest. `network.fetch`
requires current owner admission, then runs at most one GET to `https://example.com/`
on the task worker with platform TLS verification. No redirect, proxy, auth,
cookie, custom URL/port/headers, request body or script data. Hostnames are
canonical lowercase DNS names, not IP literals. DNS resolution is not a fixed
IP allowlist; approve only trusted destinations. HTTP status and <=16 KiB 2xx
body are copied; `network.status` and `network.read(offset)` return scalar
results. Failure/overflow/cancel fail closed. A GET already sent cannot be
rolled back if Lua later fails. WinHTTP has per-operation timeouts and a
5-second checked deadline, not a hard preemption of all blocking OS calls.
This is deliberately a narrow egress broker, not arbitrary HTTP or sockets.

## Opt-in same-host peer protocol (source, pending Windows/Zig tests)

One `peer.listen.<channel>` and one `peer.connect.<channel>` permission per
definition; exact names are visible before digest approval. `peer.listen`
stages a unique listener handle, `peer.listener` retrieves it, `peer.pending`
and `peer.poll` require the action's own handle, `peer.close` retires it.
The owner timer advances a bounded local named-pipe server; no server starts
on discovery/activation. Four listeners, eight queued uint32 values each;
full queues refuse new messages. Poll consumption commits only after successful
Lua admission. `peer.send(value)` requires owner permission and the worker
performs one negotiated scalar exchange, up to four attempts per invocation.
Both sides verify they are in the same native host process (not just the same
user), reject remote clients, and negotiate version 1 plus scalar capability.
Result 1 means accepted/queued, 2 means full; no ACK means unknown, never
confirmed failure to deliver. An already queued message is not rolled back.
Share and VCS use the same native transport and shared endpoint, with explicit session opt-in. Version 2 negotiates a separate read-only scalar query capability; `peer.query(key)` returns `(1, value, 0)` or unavailable, sharing the four-attempt budget with send. No fallback to V1 on query failure. Key 0 is snapshot schema 1, key 1 is Share usable tray count (unavailable until ready) or VCS panel-open flag, key 2 is Share tray-ready or VCS active flag, key 3 is pending open hint. Other keys are unavailable. `peer.connect.share` or `peer.connect.vcs` grants exactly one channel. V1 value 1 queues a coalesced open hint; other values are discarded. The receiver must explicitly confirm via Share settings or the VCS review command. Confirmation opens the ordinary empty Share window or normal VCS panel, not a transfer or Git operation. Opt-in is reset at deactivate/destroy. Separate-process hosts are unsupported. Same-process native code
is trusted; other local processes may cause denial of service but are refused
before negotiation. Close/revoke/disable/rescan/unload close pipes and queues.

## Native preview, column/badge and read-only VFS worker providers

SDK 3 declares `preview.register`, `columns.register`, `badges.register` and/or
`vfs.mount` independently. All requests use `sdk.call`; handles are logical,
digest-bound and provisional until successful worker exit and terminal admission.

| Method | Argument | Behavior |
| --- | --- | --- |
| preview.register / preview.handle / preview.unregister | none / none / own handle | Metadata-only UI model for .shelf-action files; no file contents, thumbnail or script callback |
| column.limit / badge.limit | uint32 bytes | Set threshold for a new registration before register; default 1 MiB |
| column.register / badge.register | none | Native Details column showing file bytes / threshold or warning badge for files above threshold |
| column.handle / badge.handle | none | Own handle or zero |
| column.refresh / badge.refresh | own handle | Invalidate this provider's cache; no other column or badge |
| column.unregister / badge.unregister | own handle | Retire and unregister |
| vfs.value | uint32 | Set immutable scalar for a new mount before open |
| vfs.open / vfs.handle / vfs.close | none / none / own handle | Register, retrieve, retire a native read-only metadata mount |
| vfs.refresh / vfs.navigate | own handle | Invalidate own root / open own root in a new tab |

VFS exposes a root with one read-only directory named `value-N` and one `value.txt` containing the decimal scalar plus newline. Listing, stat and single-file extraction are real native operations. The host supplies the extraction destination; Lua cannot supply a destination path. Windows accepts only a new ordinary fixed-drive file with verified non-reparse ancestors, refuses overwrite and attempts handle-based cleanup on failure. `extract_items` accepts either or both distinct root siblings in an existing host-owned destination directory, creates only new entries, rejects unknown/duplicate/traversal paths and reports failure. On file failure it attempts handle-based removal of the newly created empty directory; host retains responsibility for temporary-output cleanup if removal fails. Default read-only mounts still never advertise modify. A separately approved writable mount is described below.
Registering does not automatically navigate. Configuration is immutable for
a registration; close and register a new handle in a later invocation to change it.

Worker callbacks only use bounded host metadata and cooperative cancellation.
They never query owner-thread SDKs, launch Lua, retain host pointers, or access
file contents. Preview STATE means still busy: deactivate the atomic admission
bit, retain userdata and retry owner-side removal on existing owner ticks or
reactivation, never interpret STATE as success. No dedicated idle retry timer. Column/badge unregister drains active batches per upstream. VFS
unregister is asynchronous: callback data is derived from the canonical
immutable mount ID, never from an Instance/slot pointer. Cancellation is
checked before publishing. Quotas are one preview, four columns, four badges,
four VFS mounts, with the shared 44-entry native-resource ceiling. Failed
retirement occupies its slot. The full adapter set is not installed-host tested.

Example (separate reviewed SDK 3 definition; allow columns.register,badges.register):
```lua
assert(sdk.call("column.limit", 1048576))
assert(sdk.call("badge.limit", 1048576))
assert(sdk.call("column.register"))
assert(sdk.call("badge.register"))
return sdk.plan()
```

Example (allow vfs.mount):
```lua
assert(sdk.call("vfs.value", 42))
local handle = assert(sdk.call("vfs.open"))
assert(sdk.call("vfs.navigate", handle))
return sdk.plan()
```

## Writable scalar mount and bounded declarative layouts

A definition must declare both `vfs.mount,vfs.write`. Before `vfs.open`,
call `sdk.call("vfs.writable", 1)`; default is read-only. The writable mount
initially exposes one virtual `value.txt` file. PUT imports a host-selected
ordinary local text file containing one canonical uint32 (optional LF/CRLF);
DELETE and RENAME affect only this virtual file; RESTORE undoes the last
successful transaction once. Names are restricted to `value.txt` or
`value-<lowercase letters/digits/underscore>.txt` (max 31 bytes). At most
four changes per transaction and one file per mount. Concurrent transactions
use a revision CAS; cancellation, invalid changes, stale version and retired
mount refuse the entire state change. The four-entry DLL registry uses
nonreused identifiers, a short lock, and copies state before filesystem or
host work. No owner userdata is dereferenced by VFS worker callbacks.
Contents are volatile; no direct write to imported sources or arbitrary
host paths. Export uses the existing CREATE_NEW no-overwrite broker.

Panel/settings layouts may be configured after their own open:
`panel.layout` / `settings.layout` (0 stack, 1 two-column grid),
`panel.cell.0` through `panel.cell.3` and corresponding settings methods.
Each uint32 packs type in the high two bits and data in low 30 bits:
0 removes cell; 1 text; 2 badge; 3 progress (0–100 only).
Stable native IDs, four cells max, fixed reviewed title and Run button,
no script-supplied callbacks or URLs. This is a bounded declarative subset,
not arbitrary native UI markup. Updates are staged and committed only after
terminal admission.

Example: `assert(sdk.call("panel.open")); assert(sdk.call("panel.layout",1));
assert(sdk.call("panel.cell.0",0x40000000+42));
assert(sdk.call("panel.cell.1",0xc0000000+75)); return sdk.plan()`.
See generated SDK-METHOD-REFERENCE.md for every pinned method's explicit
coverage classification. Unmapped methods are denied, not silently routed.

## Remaining S3 work — not implemented by interface probes

| Milestone | Required actual behavior and gate |
| --- | --- |
| S3.0 | Existing plan runtime and actual AppContainer/Job Object tests; green exact-SHA CI |
| S3.1 | Duplex value protocol, strict typing, then bounded module bundle loader and coroutine scheduler with shared quotas and cancellation |
| S3.2 | Individual adapters for all upstream methods with applicable permission and owner/worker lifetime; full method inventory, explicit unsupported cases and mock + real-host tests |
| S3.3 | Per-action storage quotas, file handles rooted in explicit grants, network egress proxy with destination consent, opt-in peer protocol with version/capability negotiation; no raw OS APIs |
| S3.4 | UI panels, commands, settings, subscriptions, asynchronous results and long-lived providers with unique per-action handles, queue quotas, revocation, disconnect/cancel and unload cleanup |
| S3.5 | Generated per-method reference and examples, compatibility fixtures, malformed IPC/fuzz, resource stress, fault injection and exact-SHA CI |

Native-only callbacks (preview, UI data, columns, VFS) use dedicated
registration/retirement brokers rather than passing callback addresses.
The supported operations above are narrow adapters, not arbitrary callbacks. Native ABI and UI common types are not callable services.
Host boundaries from PULSE-SDK-BOUNDARIES.md remain authoritative.
File mutation must use the official confirmation/operation contract;
authorization is least privilege, per exact digest, scope and lifetime.
Neither SDK version exposes direct filesystem, network or FFI.

This is a working transport increment, not a claim of all SDK methods or
all S3 milestones. Do not close S3 before the outstanding gates pass.

## Final hardening: ownership and failure recovery

A per-user native lifetime lease admits only one Smart Shelf Instance to the cached catalog grants and persistent store. It is acquired before loading action consent and held until confirmed retirement. A second instance cannot load or mutate action grants while the owner holds the lease. This is not a migration guarantee against older builds that lack the lease, and registry write failures still require explicit error handling. VFS bulk directory creation uses a single create-new operation relative to the verified parent handle; cleanup targets only the directory handle returned by that operation. No reopen-by-name fallback. Runtime navigation snapshots the original selected item and validates admission after wheel closure and SDK query, before invoking the native operation. UI data tracks the published revision separately from desired revision, so failed publication is retryable even with identical values. Retired resources retry on existing owner ticks or reactivation; uncertain native retirement is never treated as success. The C peer header generates the Zig numeric wire constants, checked in CI; independent codecs remain necessary for the CRT-free sibling DLL build. Network I/O recomputes the remaining timeout budget before blocking operations, but synchronous WinHTTP is not a strict hard deadline. Peer send/query and HTTPS requests remain immediate, explicitly authorized exchanges; terminal status warns that an attempted external exchange may already have been delivered even if Lua fails. No rollback is claimed.

### Session recovery and callback hardening

A durable dirty-session marker is flushed on a retained host worker after the user explicitly opens Smart Shelf, before loading any persisted action consent. The built-in shelf remains available while custom action admission is disabled. A clean explicit shelf close schedules a worker to flush consent and clear the marker; activation, deactivation and destruction do not call the flush functions. If the host stops before the clean checkpoint completes, including normal application exit with the shelf still open, the marker remains dirty and the next session requires reapproval. No synchronous fallback, independent thread or wait is introduced. A dirty or malformed marker requires fresh approval; recovery clears prior grants and attempts to erase old action storage. A failed grant or revocation write leaves the marker dirty at shutdown. Clean deactivation releases the per-user lease only after confirmed retirement; unconfirmed callbacks retain their backing storage. Nested owner timer deliveries are suppressed. Host callback depth delays destruction, while native Win32 callback stacks conservatively retain resources when teardown cannot be proven. Read-only and writable VFS share a bounded registry of nonreused mount IDs; retirement revokes the ID before native unregister. Export rechecks the registry at cancellation checkpoints; already completed writes are not rolled back. Cleanup retries only transient errors on owned handles. Provider page cursors bind the current revision and slot offset; changes during pagination request a fresh stream. Synchronous WinHTTP still has cooperative cancellation, not a guaranteed hard deadline. No unsafe forced thread termination is used.
