# Host SDK compatibility evidence

Captured 2026-11-24 on the development machine. This document records what the
installed Pulse host actually exposes, how that differs from the published SDK
revision pinned in `sdk/upstream.toml`, and why the build baseline stays on the
published revision for now.

## Host under test

| Field | Value |
| --- | --- |
| Binary | `C:\Program Files\Pulse\DialogBridge\07bd24ba98cd33130e4c4f5124c05898630a0f8da8a3f9ef61d74b8e72b6403f\pulse.exe` |
| Size | 18,428,928 bytes |
| SHA-256 | `c10bdf77c32c59f1e09ad9fd12f285105a084d1e15a280108381620621f1382a` |
| Product version | 1.0.61 (launcher and app agree) |
| ABI version | 1 |
| SDK preview | 3 (`sdkPreview`) |
| Interfaces | 23 |
| Embedded headers | 19 |
| Catalog SHA-256 | `31d204e96e831bd49d71c60a0f0831ae3f42ec2ae8416b1adb02699f09c8b755` |
| `contractIdentity.sha256` | `ce00eacfa5699d2dd5a67d54d6e26f5e4f717f6a87e277a1e5de2f4561a8e246` |

Discovery command (headless, no GUI, no native code executed):

```powershell
& "<pulse.exe>" --extension-api --extension-check
```

Exit code 0, 141,712 bytes of JSON on stdout, empty stderr. The response embeds
the full text and SHA-256 of every published interface header, so the snapshot
is self-verifying: `scripts/host_sdk.py extract` refuses the snapshot when any
header text does not match its declared digest.

Snapshot and drift check:

```powershell
python scripts/host_sdk.py extract --pulse "<pulse.exe>" --out .local/host-sdk
python scripts/host_sdk.py verify  --pulse "<pulse.exe>" --baseline .local/host-sdk
python scripts/host_sdk.py compare --baseline .local/host-sdk --against .local/sdk/sdk/native
```

## Drift against the published baseline (v1.0.60)

Published revision `b32436831a066e18448b2810bef4bf989024fc68` (tag `v1.0.60`,
current GitHub `main`) exposes 16 interfaces. The installed host exposes 23.

| Change | Detail |
| --- | --- |
| Added | `pulse.diagnostics` v1, `pulse.icons` v2, `pulse.pickers` v1, `pulse.search` v1, `pulse.shell` v1, `pulse.tray` v1, `pulse.workbench` v2 |
| Version bump | `pulse.commands` 1 -> 2, `pulse.dialogs` 1 -> 2 |
| Same version, new content | `pulse.tasks` (task actions, optional progress tail), `pulse.ui.model` (adds `PULSE_UI_MODEL_CANVAS = 41`, `COUNT` 41 -> 42) |
| Reported core compatibility | entry point `PulsePluginEntryV1`, preview export `PulsePluginSdkPreview`, ABI version 1, SDK preview 3; host does not publish `abi.h` for mechanical comparison |

No published branch matches the host: `main` has 16 interfaces and
`sdk/preview3-dialogs` has 20. The 1.0.61 SDK is therefore newer than any
public revision; the host binary is the only authoritative source.

## Current published SDK (2026-11-28)

PR #3 moved main to v1.0.62 (revision edaa34117f76188801e9a90c741924fea31804e3),
SDK Preview 3 / ABI 1, x64 Windows MSVC, with 30 pinned headers.
Full regression and official unsigned candidate packaging passed
[46147067051](https://github.com/strangelion/pulse-extras/actions/runs/46147067051).
The older snapshot-prefix fix passed full regression
[46149347014](https://github.com/strangelion/pulse-extras/actions/runs/46149347014).
The current pin retains host_verified=false: no fresh real-host lifecycle
claim, and no change to the historical 2026-11-24 evidence below.

## Decision (historical 2026-11-24)

- **Build baseline stays on the published v1.0.60 SDK.** It is fetchable,
  hash-pinned, CI-reproducible and licensed for redistribution. No unpublished
  headers are vendored into the repository.
- **Runtime target includes the installed 1.0.61 host.** The host declares the
  append-only rule itself (`stability.prefixTableRule`: existing fields keep
  identical index, name, type, size and byte offset; new fields append at the
  tail with a larger `size` and `version`). Mechanical comparison below verifies
  the available headers only; missing headers and untested interfaces are not
  independently proven compatible by that comparison.
- **The extension asks for V1 tables** and treats newer interfaces through
  capability detection. Upgrading the pin is a separate, evidence-driven change
  once upstream publishes a matching revision.

## Host acceptance run (2026-11-24)

Package and host used for the run:

| Field | Value |
| --- | --- |
| Package | `strangelion.abi-probe` (manifest hash `e0216565eaed814b674cbc72ce9ab5bc033263b631e5b415d117f7a379c5a14d`) |
| Library SHA-256 | `d4d160d674cae00da3a3563ac435b75448b00667d9f687ef6040fcc0d8c3cb80` |
| Build | `zig build -Dtarget=x86_64-windows-msvc -Doptimize=ReleaseSafe` |
| Store | isolated directory, installed with `pulse_ext.py install --allow-native` + `enable` |
| Profile | throwaway `LOCALAPPDATA` plus throwaway `PULSE_TEST_DATA_DIR` |
| Host process | `pulse.exe --test-instance --extension-store <store>` |

Harness: `python scripts/host_acceptance.py --store <store> --out <dir>`. It
opens the host, selects a row, presses the extension shortcut, captures the
screens, reads the DLL log written through `ABI_PROBE_LOG`, and closes the
window.

Observed evidence (all from the same process, thread id in parentheses):

| Step | Evidence |
| --- | --- |
| DLL loaded from the installed package | `entry tid=3348` |
| `pulse.commands` V1 table accepted | `query pulse.commands=0` |
| Command registered | `query register=0` |
| Host surfaces the command | context menu shows `Pulse ABI Probe: Ping` with `Ctrl+Shift+F9` |
| Shortcut dispatches to the plugin | `invoke id=536870912 tid=3348` |
| Screenshots | `<out>/01-launch.bmp` … `<out>/05-context-menu.bmp` |

The host assigns its own namespace to the command id (`536870912` = `0x20000000`
for this package); the plugin never sees its `strangelion.*` string again at
invocation time.

### Full lifecycle run (2026-11-24, second pass)

A command-only package is invoked without `activate`, so the lifecycle needed a
run where the package is opened from its entry. That run is the authoritative
one:

| Field | Value |
| --- | --- |
| Library SHA-256 | `54fad95a0feb4c79dcda2730c8ed373bd82b4718049d8634dc546f306ff7b714` |
| Manifest SHA-256 | `6434ea0c9a5a574e8054107c601bd241297323f50b482f3cc7def056cd8a85ea` |
| Store | isolated `.local/store4` (`pulse_ext.py install --allow-native` + `enable`) |
| Profile | throwaway `LOCALAPPDATA` and `PULSE_TEST_DATA_DIR`, one host process |
| Host | `pulse.exe --test-instance --extension-store <store>` (1.0.61) |

Complete log of the run (`.local/manual2/probe.log`, one process, one thread):

```
entry tid=41584
query pulse.commands=0 tid=41584
query register=0 tid=41584
activate tid=41584
deactivate tid=41584
destroy tid=41584
```

- `activate` fired when the package was opened from the extension card.
- `deactivate` and `destroy` fired when the package was disabled with the card's
  switch, i.e. through `SetPackageEnabled(false)` → `StopPackage` →
  `Session::Stop` → `Drain` → `Module::Close`.
- Unload was checked directly: while the host kept running, the installed
  library file could be opened for read and renamed (`MoveFileEx` returns 1),
  so the image was no longer mapped after `destroy`.

Two findings from this pass:

- An earlier run appeared to skip `deactivate`. That run had **two** host
  processes appending to the same `ABI_PROBE_LOG` file with
  `GENERIC_WRITE` + `SetFilePointerEx(FILE_END)`, which is not atomic; lines
  were lost. The probe now opens the log with `FILE_APPEND_DATA` so appends are
  atomic, and the single-process run above shows the complete sequence.
- Closing the window is not an exit: with "keep running in the background"
  enabled the last window hides to the tray (`CloseMainWindow` →
  `HideMainWindowToTray`). Full exit is the palette/tray command, which posts
  `WM_EXIT_PULSE` (`WM_APP + 72` = `0x8048`) to the window.

### UI panel run (2026-11-24, third pass)

`strangelion.hello-panel` (library `pulse_hello_panel.dll`, manifest revision
`441a22c9…`) was installed into an isolated store and opened from the command
palette row `strangelion.hello-panel · Pulse Hello Panel`, which is the same
path a user takes. The host then called, in order:

```
entry tid=29144
ui.commands=0 tid=29144
register=0 tid=29144
activate tid=29144
ui.model=0 tid=29144
ui.model.create=0 tid=29144
ui.model.subscribe=0 tid=29144
ui.mount=0 tid=29144
panel-open tid=29144
deactivate tid=29144
panel-close tid=29144
destroy tid=29144
```

The panel rendered inside the main window (title, two text rows and a button in
Pulse's own style; screenshot kept in the run archive), and `WM_EXIT_PULSE`
produced `deactivate` → panel close → `destroy`. Two host rules cost real
debugging time and are worth recording:

- Every `PulseUiModelNode` needs a unique `id` matching `[A-Za-z0-9._-]{1,64}`;
  a missing id rejects the whole tree with `PULSE_ERROR_ARGUMENT`.
- The tree, its nodes and the declared command ids must stay alive for the
  duration of the `create` call. Building them in a helper frame that returns
  the `PulseUiModelTree` by value leaves dangling pointers and fails validation.

### Context subscription and sidebar placement (2026-11-24, fourth pass)

The hello panel now reads `pulse.context` and can be mounted in the secondary
sidebar. Verified logs:

```
ui.context=0
ui.model.create=0
placement-request=2    # workspace
ui.mount.set=0
panel-open
panel-refresh=3        # context revision after navigating to 下载
...
deactivate
panel-close
destroy
```

and with `HELLO_PANEL_PLACEMENT=sidebar`:

```
placement-request=1    # sidebar
ui.mount.set=0
panel-refresh=3
```

- The first snapshot arrives synchronously during activation; the subscription
  then coalesces navigation/selection changes and each change re-renders the
  panel through `pulse.ui.model.update`. Strings are copied into plugin-owned
  buffers because the host snapshot is borrowed.
- `pulse.ui.mount.set(panel, sidebar)` is honoured: the panel docked in the
  right-hand sidebar and stayed live across navigation.
- A second `create` in the same activation returns `PULSE_ERROR_STATE` (5):
  this host allows one panel per activation. Multi-panel extensions must create
  panels across separate activations until upstream documents a different rule.

Not claimed:

- Crash containment, hang isolation, or thread guarantees for plugin code.
- That the palette hotkey (`Ctrl+Shift+K`) is usable in every environment: it is
  taken by the Microsoft Pinyin IME soft-keyboard hotkey on this machine
  (`RegisterHotKey` returns `ERROR_HOTKEY_ALREADY_REGISTERED` = 1409).
- Panel behaviour beyond the recorded stack/text/button and secondary-sidebar
  context panel: virtual lists, data tables, DPI/theme variants and resize remain
  unverified. The VCS panel itself has not been built or accepted on the host.

## Gaps (explicit)

- Mechanical proof of the append-only claim for the headers the host does not
  ship: `abi.h`, `dispatch.h`, `ui.h`, `ui_events.h`, `files.h` and
  `resources.h` stay **NOT VERIFIED** (see below).

## ABI prefix check (2026-11-24)

`scripts/verify_abi_prefix.py` compares the pinned v1.0.60 headers with the
headers the installed host publishes through `--extension-api --extension-check`
(12 of 18; the rest fall back to the pinned copies). It translates both sets
with `zig translate-c -target x86_64-windows-msvc` and rejects any change to a
field name, field order, field offset, scalar size/alignment or function-pointer
signature. Appended fields are accepted only because the host keeps a
`*_SIZE_V1` macro for them and existing offsets are unchanged.

```
$ python scripts/verify_abi_prefix.py
host headers: 12 shipped, 6 pinned fallback (abi.h, dispatch.h, ui.h, ui_events.h, files.h, resources.h)
not verifiable (host did not ship that header): 25 structs
prefix compatible: 56 public structs from 12 host headers
```

The subsequently supplied installed 1.0.61 tasks.h confirms append-only
growth of both PulseTaskProgress (step, action_count, linked_operation,
note, detail, assurance, actions, log, result, result_path) and
PulseTaskDescriptor (source, destination, steps, step_count, on_action,
action_user). The size macros guard the 72-byte progress and 64-byte
descriptor prefixes; the x64 full sizes are 192 and 128 respectively.
PulseTaskSnapshot embeds progress as its last field. The previous prefix
check did not identify the descriptor tail; do not replace the pinned
baseline. The pinned host checks minimum sizes and ignores appended data.
Companion declares three static step names for runtime sessions and market
search, and reports their 1-based indices without inventing completion.
Actual 1.0.61 rendering requires retest.

`abi.h` is not published by the host at all, so `PulseHostV1`/`PulsePluginV1`
layout is covered by compile-time asserts and runtime validation, not by this
check.

## Local Preview 3 reference bundle

The optional local SDK bundle is stored under
`.local/reference/pulse-sdk/1.0.61-preview3-20261124/`. Its extraction layout,
header lookup map, archive digest, and Agent instructions are documented in
[Local SDK reference layout](local-reference.md). This bundle is not the
reproducible build pin and does not by itself prove real-host UI acceptance.

### Task snapshot prefix after the 1.0.62 SDK update

The nested task progress structure grows from 72 to 192 bytes, so the enclosing snapshot grows from 96 to 216 bytes. VCS and Companion only read the frozen size/id/state prefix and must accept 96-byte snapshots from 1.0.60. The shared adapter rejects undersized snapshots, mismatched IDs and unknown states without reading the extension. The Zig task lifecycle and independent C Companion fixture cover real 96-byte callback storage and current-layout callbacks. This is compatibility regression coverage, not a new real-host acceptance record.
