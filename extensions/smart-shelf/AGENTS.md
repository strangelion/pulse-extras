# AGENTS.md — Smart Shelf action authoring

This file is shipped beside the development DLL and the Lua action worker.
Do not install, launch, sign, or publish an extension without user approval.

## Supported contract (SDK v1)

Use Lua source to produce one **inert action binding**, not a script that
executes inside Pulse. The standalone worker accepts UTF-8 text on stdin
(maximum 64 KiB) and emits exactly two lines on success:

    PULSE-SHELF-ACTION/1
    shelf.copy_path

The only currently supported action IDs are:

| ID | Meaning | Admission |
| --- | --- | --- |
| shelf.copy_path | Copy a selected file or folder path | exactly one valid selection |
| shelf.select_next | Cycle selection | at least one usable item |
| shelf.refresh | Refresh current tray | tray provider available |

Use sdk.version (integer 1) and sdk.action(id). Return the result of
sdk.action. Do not invent API namespaces, fake providers, or request
unsupported permissions. Math, string, table and utf8 are the only
standard libraries exposed; no io, os, package, debug, FFI, dynamic loaders,
external process execution, filesystem or network. A bounded allocator
and instruction hook limit resource usage. This worker is a separate
process, **not** an OS-level sandbox. Run only trusted or reviewed source,
under an appropriate external process timeout. It has no host handles.

## Workflow

1. Edit a .lua file (see copy-path.lua).
2. Review its source and run the bundled worker in a terminal. PowerShell:
       Get-Content -Raw -Encoding UTF8 .\copy-path.lua | .\pulse-shelf-lua.exe
3. Review the emitted binding. On a successful exit, copy the two lines to
   the clipboard. In the Smart Shelf panel choose the inner or outer slot,
   click Import action plan, then Save profile to persist it.
4. Only explicitly clicking the enabled slot performs its action in Pulse.
   The host rechecks capability, owner, selection and revision. Import never
   executes the action and never accepts raw Lua source.

For shell-based testing, redirect the source into the worker and verify exit
status and exact output. Invalid syntax, unknown IDs, excessive memory,
infinite loops, binary chunks, and OS access should fail with no stdout.

## Profile format

PULSE-SHELF/1, inner count (2–16), outer count (2–16), separators (0/1),
then exactly 16 inner and 16 outer action-ID lines; empty lines mean disabled
slots. Hidden slots are retained. The last newline is permitted.
Profile import is whole-record validation; save separately after review.

## Current limits

This version does not execute Lua dynamically on every click, and does not
expose a general cross-plugin SDK or Quicker compatibility. Those require
a digest-bound asynchronous host worker, permission broker and OS isolation.
Never substitute arbitrary shell execution or raw Pulse ABI pointers.
