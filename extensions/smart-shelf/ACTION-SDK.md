# Smart Shelf declaration SDK 1

This is the S2 declaration contract, not the isolated Lua execution API.
Choose a local directory containing ordinary flat `*.shelf-action` files.
UTF-8, LF or CRLF, exactly ten lines (optional final newline), at most
4096 bytes per definition, at most 24 definitions, no nested discovery.
Filename stems are ASCII letters/digits/underscore/hyphen, up to 64 bytes.
Windows uses ordinary fixed-drive paths (no UNC, device, reparse point or
hardlinked definition); directory length is bounded to 240 UTF-16 units
and 2048 UTF-8 bytes. Long final paths not supported by the OS are rejected.
The stable ID, not filename or index, binds a wheel slot. Example:

```text
PULSE-SHELF-CUSTOM/1
user.copy-name
1
Copy name
Copy selected tray display name
Tray
copy
copy
name
clipboard_write
```

Fields: header/SDK version, ID, positive revision, title (64 UTF-8 bytes),
description (128), category (32), icon (copy/cycle/refresh/none), operation,
typed argument, permission. IDs start with user. and contain only lowercase
letters/digits/dots/underscore/hyphen, max 64 bytes, no consecutive/trailing dots.
The operation/argument/permission must match exactly:

| Operation | Argument | Permission | Result |
| --- | --- | --- | --- |
| copy | path | clipboard_write | Copy one selected path to clipboard |
| copy | name | clipboard_write | Copy selected tray display name |
| select | next | tray_selection | Advance existing selection |
| refresh | none | tray_read | Request and validate tray snapshot |

No shell, arbitrary executables, network, filesystem mutations, raw ABI,
scripts, callbacks or arbitrary permission strings. Broker result is
completed, refused or failed; copy completion requires clipboard success
and refresh completion requires a valid response. Directory loading never
executes actions. Invalid definitions or duplicate IDs fail closed for the
whole catalog. No execution on hover or import.

Management: choose directory, search ID/title/category (case-sensitive
substring), select next matching definition, review metadata/permission,
grant exact definition, enable/disable, revoke, bind current wheel slot,
execute explicitly, copy raw definition, or forget the directory. Edit or
create/delete action source files with your editor or Agent. The plugin
does not overwrite/delete source files or provide an embedded editor.
Win32 change notification triggers background reload while panel is open;
manual reload is available when notification is unavailable. Changes disable
execution until a new snapshot is loaded. Parsed immutable definitions, not
live executable files, are dispatched. Content SHA-256 changes require a
fresh grant; changing directory clears grants. Local HKCU consent stores
directory and digest/enable flags; the portable profile stores only IDs,
never grants. Missing/disabled IDs stay inert, including hidden slots.
Imported profiles cannot grant permissions. Explicit revoke takes effect in
memory; persistence failure is reported (old persisted consent may remain).
File IO is bounded, not a race-free filesystem sandbox.

Task lifecycle: directory scan runs through pulse.tasks, with cancellation
and terminal release before result application; actual invocations are
synchronous bounded operations. No fake long-running progress. No discovery
before explicit panel open, watcher closes with panel. The optional watcher
is a nonblocking 100 ms owner-timer check, not a render or scan loop.

Provider availability: clipboard/selection and tray snapshot are real.
Pulse Commands/Tasks do not expose arbitrary peer invocation or global task
enumeration. Share/VCS calls, arbitrary file/network/script storage APIs
require documented public provider contracts. S3 must negotiate this bounded
allowlist via isolated Lua; the legacy Lua authoring helper remains inert; live execution uses the distinct runtime contract.

Code gates: schema/size/duplicate/permission tests, grant digest invalidation,
stable bindings, local consent roundtrip, mock provider call and native
directory fixture. Real Pulse and external client acceptance is S4.

## Additive SDK 1 host actions

See `PULSE-SDK-BOUNDARIES.md` for all upstream interfaces, versions and methods. The explicit SDK report in Smart Shelf copies actual runtime table availability and pointer counts, without calling methods. New exact pairs:

| Operation | Argument | Permission |
| --- | --- | --- |
| context_copy | directory | context_clipboard |
| context_copy | selection_path | context_clipboard |
| collect | selection_path | context_tray_collect |
| reveal | path | host_reveal |
| search | name | host_search |

Context copy uses the live loaded host directory or exactly one host selected path; copy collection is limited to one ordinary local selected path. Reveal/search use the currently selected tray item and validate the latched wheel selection when invoked from the wheel. `submitted` means host accepted a request, not final completion. SDK table availability is not authorization. Existing definitions remain compatible. Native query coverage is complete for the pinned published ABI; no arbitrary callback, raw pointer or unsupported script capability is exposed.

## Live runtime

The S3 runtime manifest uses `PULSE-SHELF-LUA/1`; see `RUNTIME-SDK.md`. Declarative definitions remain supported, and no portable profile carries consent. The Lua worker returns a bounded plan under AppContainer/Job Object isolation; the owner verifies the plan and exact grant/context again before execution. No raw ABI or interactive script RPC.
