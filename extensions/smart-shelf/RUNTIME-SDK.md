# Smart Shelf isolated Lua runtime SDK 2

The authoring-only `sdk.action` compiler remains compatible. Live runtime
definitions use a different header and a separate `--runtime` byte protocol.
No Lua state is embedded in Pulse. The user explicitly chooses an action
directory and approves exact definition bytes (including source, allowed
operations and the worker digest). No execution on scan, import or hover.

## Definition and authoring

Use `runtime-copy.lua` and `pack_runtime.py`. Obtain the approved SHA-256
of pulse-shelf-lua.exe from a verified development package's input-inventory
or official package verification. A checksum proves identity, not trust by
itself. Review the worker source/build and package provenance. Example:

```powershell
python pack_runtime.py --source runtime-copy.lua --out copy-runtime.shelf-action --id user.runtime-copy --title "Copy name (Lua)" --description "Copy one selected name" --icon copy --allow copy.name --worker-sha256 APPROVED_LOWERCASE_SHA256
```

The resulting UTF-8 record contains nine header lines:
PULSE-SHELF-LUA/1, stable ID, positive revision, title, description, category,
icon, comma-separated exact step permissions, approved lowercase 64-digit
worker SHA-256; the remaining bytes are Lua text. Entire record <=4096 bytes
(including metadata), max 24 catalog definitions. External edits invalidate
the definition SHA-256 grant. Worker upgrades require a new approved digest.
No automatic trust in a downloaded binary. The runtime resolves only the
fixed worker name beside its own DLL; other executable paths are not accepted.
The earlier compile_actions.py outputs inert binding plans, not live runtime
definitions; keep those in a separate folder.

## Runtime API

```lua
if sdk.selection_count == 1 then
    return sdk.plan("copy.name", "refresh.none")
end
return sdk.plan()
```

sdk.version = 2; selection_count and tray_count are bounded non-sensitive
integers captured at invocation. sdk.plan takes zero to four exact step names
and returns an array. Only the explicitly declared steps can be emitted.
Duplicates are rejected; select/refresh/reveal/search must be last, so the
plan does not silently retarget after context change. The useful maximum
currently is three distinct steps (two copies plus one final operation).
No freeform arguments, file paths, or host pointers. Lua math/string/table/
utf8 only; string.dump removed; no base, io, os, package, require, load, debug,
coroutine, FFI or network. Conditions, loops, local functions, tables and
bounded pure computation are available. The worker produces an inert plan,
not an immediate RPC or synchronous read/write API.

| Step | Actual broker operation |
| --- | --- |
| copy.path | Clipboard write of the single selected path |
| copy.name | Clipboard write of the single selected display name |
| select.next | Advance selection |
| refresh.none | Refresh tray snapshot |
| reveal.path | Submit reveal of selected tray path |
| search.name | Submit host search of selected tray display name |

The native broker independently checks the entire response and digest grant,
owner epoch, tray revision, selected IDs, capability and current catalog
notification before committing. It preflights the complete plan and rechecks
before each step. A refused/failed step stops remaining steps. No rollback
of already completed effects. Accepted reveal/search is submitted, not
verified completion. Cancel before terminal admission discards the plan.
No generic cross-plugin execution, arbitrary file operations, raw SDK calls,
arbitrary network or script-controlled storage. Other native SDK capabilities
need dedicated reviewed adapters; all upstream table queries are not all
runtime permissions. This is a plan-oriented runtime, not interactive RPC.

## Windows isolation

* SHA-256 of a staged regular worker is checked under a read lock against the
  explicit approved digest. Stage in a fresh random directory with owner/SYSTEM
  access and read/execute-only permission for the newly created AppContainer.
  The Windows account/admin and package provenance remain trust boundaries.
* Fresh AppContainer profile, no requested capabilities; validate child token,
  exact SID and zero capability groups before resume. Start suspended and
  assign to the shared private Job Object with kill-on-close, one process,
  128 MiB process/job commit caps. No unrestricted fallback.
* Empty environment, explicit executable, fixed argument, no shell; inherited
  handle allowlist is read-only request file and one bounded stdout/stderr pipe.
  Runtime request is <=8192 bytes; broker response <=256 bytes. No host handles.
  Lua allocator 16 MiB; instruction hook ~1 million instructions. Child run
  deadline 5 seconds; preparation/cleanup and blocking OS calls are separate.
* Cancel/timeout/crash/output overflow terminate/drain owned job; reject plan
  on nonzero exit, invalid wire response or unconfirmed cleanup. Delete only
  fresh owned staging files/directory and AppContainer profile after drain.
  Abrupt OS/host death may leave owned temporary resources; kill-on-close is
  not proof of cleanup. No silent fallback on unsupported AppContainer hosts.
* AppContainer is an OS isolation layer, not a mathematical guarantee: access
  to OS/package-readable resources and profile-private storage is governed by
  Windows ACLs. Zero requested network capabilities is not an independent
  network penetration-test result. Runtime source cannot use filesystem or
  network APIs. Same-user/admin compromise and kernel vulnerabilities are
  outside this boundary.

## Evidence

The headless worker tests syntax, branching, no-op, permission/ordering,
binary/source errors, memory and instruction limits on both platforms.
The native Windows gate requires the actual AppContainer launch, worker hash
mismatch refusal, cancellation, output cap, timeout and staged-directory
write denial; failure is not skipped. Zig tests independently validate wire
plans, grant invalidation, request ownership and owner-side stale/cancel/
permission refusal using a mock clipboard provider. Actual installed host,
environment-specific isolation and long-running resource measurements are
S4 acceptance, not inferred from fixtures.

## SDK 3 compatibility extension

Use `RUNTIME-SDK-3.md` for the separate opt-in PULSE-SHELF-LUA/2 contract. SDK 2 remains unchanged. SDK 3 adds bounded read-only request/reply calls and an exact base-function whitelist; all effects still use the plan broker. The new duplex transport and actual host queries are pending exact-SHA CI, not evidence of arbitrary SDK method coverage.
