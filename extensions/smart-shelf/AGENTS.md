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


## Action directory workflow

The development package includes compile_actions.py. It automatically
discovers ordinary *.lua files in one user-selected local directory, sorted
by filename, up to 32. Add/change/remove source files without editing
build.zig. The worker path and its approved SHA-256 are explicit:

    python compile_actions.py --actions .\actions --worker .\pulse-shelf-lua.exe --sha256 APPROVED_SHA256 --out .\compiled

Use a fresh output directory for each reviewed batch. The output consists
of inert *.shelf-action files. Copy one file's text and use Import action
plan in the panel; save the binding explicitly. The compiler does not run
an action in Pulse. Directory discovery is an authoring tool, not a live
in-host script registry, and only reviewed Lua source should be compiled.
The worker wire protocol uses binary stdin/stdout on Windows (LF output);
the importer also accepts CRLF.

Profile V2 wraps the V1 body with a first line PULSE-SHELF/2 and a comma-separated motion,theme,opacity,trigger,icons line. Use V1 for compatibility; the panel exports V2. Values: motion 0–3, theme 0–2, opacity 180–255, trigger 0–2, icons 0–1. A file/clipboard import cannot enable a global hotkey automatically. File export creates SmartShelf.shelf-profile in a chosen directory and refuses overwrite. No new script capabilities are granted.

Profile V3 adds key, modifiers and effect to the V2 fields: motion,theme,opacity,trigger,icons,hotkey_key,hotkey_mods,effect. Ctrl or Alt required; letters/digits/F1–F24/Space for global shortcuts. Host context command does not accept Space. Trigger 3 uses Commands V2; official Settings > Shortcuts registration is not exposed. External profile imports cannot enable global/host shortcut automatically. Effect 0 simple, 1 decorative morph. File tasks are host-owned, cancellation is not rollback.

## Declaration SDK 1 (S2)

Read packaged `ACTION-SDK.md` and `copy-name.shelf-action`. Author inert UTF-8 action definitions in the chosen local directory; new/edited files are scanned without rebuilding DLL. Approval is per exact SHA-256; external definitions and portable profiles never grant permissions. Use only documented typed operations. Separate Lua authoring helper remains unchanged until S3.

For upstream interface authoring read `PULSE-SDK-BOUNDARIES.md`; `pulse_host.Host.sdk` is the shared typed native adapter, and `probeSdk`/`sdkReport` only query tables. Never expose raw ABI or generic FFI to actions. Use documented additive SDK 1 operation/argument/permission pairs, retain owner lifetime and do not equate accepted requests to terminal completion.

## Live Lua runtime SDK 2 (S3)

Read `RUNTIME-SDK.md`, `runtime-copy.lua`, and `pack_runtime.py`. The legacy SDK 1 authoring worker remains inert; the distinct runtime manifest is approved by exact definition/worker digest. Only `sdk.selection_count`, `sdk.tray_count`, `sdk.version`, `sdk.plan(...)` and bounded pure libraries are exposed. Use documented step names and explicit permissions. No generic Pulse ABI, filesystem/network, raw RPC, arbitrary executable, or automatic approval. Review verified worker digest and use the action directory. On unsupported AppContainer or denied permission, refuse; never launch outside isolation.

SDK 3 opt-in: `RUNTIME-SDK-3.md`, `runtime-rpc.lua`, `pack_runtime.py --sdk 3`. Read-only `sdk.call` methods are exact; probe only reports table availability. No automatic promotion of SDK 2, no raw ABI, no generic RPC or direct file/network. Respect outstanding S3 milestones and resource caps.
