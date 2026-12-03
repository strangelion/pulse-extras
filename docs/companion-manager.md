# Companion Manager / Pulse 桌宠管理器

**Current scope:** native Windows x64 Companion, experimental branch.
This is the current implementation/acceptance index, not a release claim.
For detailed design history, previous fixes, exact contracts and earlier
CI evidence, use the [immutable pre-consolidation document](https://github.com/strangelion/pulse-extras/blob/78a33f1a54cabb6e880687023692a07aba44163c/docs/companion-manager.md).
History remains in Git rather than repeating implementation logs here.
See [runtime and IPC](openpets-spike.md), [shared runtime](shared-runtime.md),
[host test instructions](companion-host-smoke.md), [CI](testing.md),
[performance evidence](performance.md) and [release rules](release.md).

## Maintenance status (2026-11-26)

Companion 1.0.0 is available as an [unsigned preview](https://github.com/strangelion/pulse-extras/releases/tag/companion/v1.0.0).
Owner decision (2026-11-26): ordinary Companion functional development is
accepted complete, including import/download; do not reopen these stages
for unrelated work. Dedicated open items: actual managed-instance capacity
up to 1024 with resource measurements, long-running memory/handle leak
testing, and image/thumbnail/fallback review after verifying Pulse 1.0.61
SDK behavior. All remaining installed host cases are consolidated into the
final test round. This is owner acceptance of development scope, not an
exact-artifact measurement or a claim that every host case was run. See [roadmap](roadmap.md#c--companion-maintenance-previous-feasibility-stages).

## Current capability and boundary

| Area | Candidate implementation / remaining boundary |
| --- | --- |
| Native settings | Library, Running, Market, Global; public UI model, bounded native controls and async collection. Preview 3 IMAGE probe/fallback; actual rendering NOT VERIFIED. |
| Asset library | Classic V1/V2 data-only import and bounded Shimeji/GIF/PNG-to-Classic V1 conversion, folder/file selection, validation, fingerprints, managed catalog, search/tags/favorites, profiles, quarantine/restore and explicit verified cleanup. External sources untouched; no arbitrary execution. |
| Market | Explicit official HTTPS search/filter/detail, base/full install, eight-item queue, bounded concurrency and verified staging; serialized catalog publication. Real network and cancellation/cleanup behavior need acceptance. |
| Runtime | Digest-pinned helper/runtime, independent Job Object per renderer, 1024 storage slots, configured count/commit budget, readiness ACK, bounded polling, stable session IDs, hide/show, per-instance/all stop. No arbitrary PID attach/kill or automatic restart. |
| Policy | Saved bounded startup plans, activation opt-in, host-owned login startup, minimize compatibility probe, manual visibility override, configurable batch/grace/deadline. Default off for automatic/minimize/history/dumps. |
| Diagnostics | Numeric-only export, opt-in PDH1 history, separate full-memory collector and experimental managed watcher/retention. Managed synthetic startup/capture/rotation regression passed at 6d63439; actual Pulse integration remains unverified. |
| Menu | Public Win32 radio/check semantics, mnemonic escaping and theme/DPI invalidation. Exact Pulse Fluent rendering unsupported by pinned public SDK. |
| Distribution | Existing dev manifest and official multi-file smoke packer. Test and formal acceptance pending; no formal release. |

No new speculative product features in D. Close blocking safety/correctness
defects, verify existing features, document unsupported SDK capabilities
instead of adding private hooks. The cross-add-on binary runtime remains
[deferred RT2+](shared-runtime.md#deferred-shared-binary-dependency-multi-add-on-coexistence).

## Local formats and import (2026-11-28)

From Library → Import, choose an existing folder or select a ZIP, GIF or PNG
file; an absolute path is also supported. The file selector is an approved
separate helper (60-second limit), not COM inside the Pulse DLL. Leave the source ID blank to identify native OpenPets from the bounded
pet.json metadata or derive an ID for converted inputs from the source
filename/folder. A nonempty explicit native ID must match the metadata.
Non-ASCII-only converted names and reserved builtin fall back to pet-import. Stable numeric inventory IDs and content fingerprints remain
separate from the slug.

| Source | Current implementation boundary |
| --- | --- |
| OpenPets Classic V1/V2 directory or supported native ZIP | Existing validated package route; native V2 wardrobe/activity metadata is preserved where supported. |
| VPet-style timed PNG sequence (selected folder or ZIP) | Recognizes one contiguous `<prefix>_<index:D3>_<milliseconds>.png` sequence, including empty prefix; preserves frame duration and loops it using Companion timeline. Character-root folder containing `Default/Nomal/1` imports that default variant, plus optional `WORK/Calligraphy/Nomal/B`, `Sleep/B_Nomal` and `Touch_Head/{A,B,C}_Nomal` groups. These map to Pulse work, wait and one-shot interaction reactions; missing groups use idle. Other VPet modes/actions and LPS behavior are not imported. |
| Shimeji image set (directory or ZIP) | Recognizes numbered shimeji1.png–shimeji46.png / shime1.png–shime46.png; maps available poses onto Classic V1. No Java application, XML action interpreter or original Shimeji behavior engine is executed. |
| Animated GIF (file, directory or ZIP) | Bounded frame decoding and mapping to Classic V1 animation rows; original GIF timing/behavior is not a guaranteed exact reproduction. |
| APNG (file, directory or ZIP) | Bounded animation-frame conversion to Classic V1, detected by acTL as well as .apng; supports frame rectangles, SOURCE/OVER blending and NONE/BACKGROUND/PREVIOUS disposal. Frame delays and play counts are retained in Companion-owned timeline metadata, within the documented limits. |
| PNG (file, directory or ZIP) | Direct 1536×1872 Classic V1 PNG atlas, naturally sorted frame sequence, or single static image; supports 8-bit and 16-bit (downscaled to 8-bit) as well as non-interlaced and Adam7 interlaced PNGs, skipping macOS `__MACOSX`/`._*` archive metadata. |

When running on Pulse 1.0.62+, Companion prefers the official `pulse.pickers` v1
`open_files` API (retaining the isolated Win32 helper fallback), exposes both
folder and file browse commands inside `pulse.dialogs` v2, and publishes a
header status pill plus read-only contextual side preview via
`pulse.settings_pages` v2 (gracefully skipped on V1-only hosts). Pure error
translation and formatting helpers live in `extensions/companion/format_errors.zig`.

Conversion produces pet.json and a 1536×1872 lossless VP8L spritesheet.webp
in exclusively owned private staging, then goes through the same approved
package validation, fingerprinting and inventory transaction as native
imports. Source files are read-only. Unsupported images or entries can be
skipped or rejected; the picker extension filter alone is not proof of
validity. Limits for the conversion path: 64 MiB source/collected encoded
image bytes, 16 MiB per image, PNG dimensions up to 2048×2048, GIF up to
1024×1024, at most 64 animation frames, 512 ZIP entries inspected and at
most 80 image blobs retained, folder traversal at most two nested levels.
The conversion also caps retained decoded RGBA frame bytes at 64 MiB;
this is not a total process memory ceiling (encoded inputs, atlas, temporary
decode buffers and metadata also occupy memory). Deflate windows use bounded
heap storage and allocation/resource failures propagate instead of silently
retrying a different format.
VPet sequence conversion writes one decoded PNG at a time into sequential atlas cells and releases it immediately; encoded inputs and the final atlas remain bounded by the existing budgets. Select a single action folder/ZIP or the character-root directory (not the entire game mod/archive). Character-root import packs only the exact supported normal-mode paths into one atlas, with a shared limit of 64 frames and 64 MiB encoded input; larger sets fail rather than silently truncating. Touch plays A/B/C once, not a hold-controlled VPet state machine. Work and sleep use their loop segments; no start/end transitions for these two actions. The optional actionFrames metadata array stores four counts (idle/work/wait/touch) in that order; existing single-animation packages retain their previous playback. Multiple timed groups, gaps and duplicate frame numbers are rejected; frame numbers start at zero or one. No VPet executables, .NET runtime, LPS scripts or third-party artwork are bundled. Naming/layout references: https://github.com/LorisYounger/VPet/blob/main/VPet-Simulator.Core/Graph/PNGAnimation.cs and https://github.com/LorisYounger/VPet/blob/main/VPet-Simulator.Tool/Program.cs.

The shared Vulkan broker starts with a 384×416 compute-output scene (four 100% cells) instead of the former fixed 768×832 allocation. A request above the native cell dimensions expands the scene once to maximum capacity, only after all compute/crop fences retire. Cache validity is reset at replacement; the renderer keeps expanded capacity until broker exit. This saves 1,916,928 logical output-buffer bytes at ordinary scales, plus smaller tile lists and scratch; not a measured private-byte reduction. A failed expansion exits the broker and uses the existing child fallback. No extra device or thread is created.

The desktop loop computes its wait from absolute monotonic frame, gaze, wardrobe, idle and test deadlines after presentation work, avoiding additional relative-delay drift and underflow on overdue deadlines. Stationary neutral cursor samples skip window geometry queries. Approved adaptive groups publish a bounded population hint in a second read-only state-channel word; the first reaction word and acknowledgments are unchanged. Legacy/local-query adaptive gaze uses 100 ms through 8 instances, 200 ms through 32, 350 ms through 64 and 500 ms above 64, with a stable per-process phase at larger populations. Shared V3 physical-coordinate readers use phased 64 ms moving/100 ms stationary intervals through 64 instances, and 96 ms moving/150 ms stationary above 64, with a 250 ms recent-motion window. Standalone and legacy clients retain 100 ms. The population is refreshed with native admission statistics. V3 adaptive clients in per-monitor DPI mode consume physical cursor coordinates from a serialized supervisor pump with 32 ms moving and 100 ms stationary target intervals, independent of the full lifecycle sweep. Observed HWND bounds are cached and invalidated on window geometry, DPI/display/settings changes and HWND replacement. Existing read-only state pages carry an odd/even publication sequence and 350 ms expiration. Missing, stale or inconsistent samples suspend gaze instead of simultaneous fallback queries. Legacy and non-per-monitor clients retain their coordinate-correct local query. No extra events, hooks or threads. Direction classification uses quadrant-symmetric vector component comparisons without atan2 or division; differential tests compare the old formula on a dense integer grid. This is scalar vector math, not cross-instance SIMD. The native-size alpha-only hit-test update and Vulkan atlas upload now reuse four-pixel SSE2 routines with scalar tails and portable fallback. The broker builds a 63-bit readiness snapshot during lifecycle scanning, skipping additional idle mailbox scans; submit still revalidates all selected requests. Clang/GCC mailbox reads use acquire loads instead of locked read-modify-write. Broker diagnostics now reuse a bounded 100 ms reporting cadence while busy, flushing before an indefinite wait; no extra timer or thread is created. GPU pet windows track exact one-bit alpha coverage with three bounded masks (14,976 bytes per 100%-scale instance). Queue replacement, in-flight and installed shapes are distinct; identical coverage skips region construction and SetWindowRgn, while changed coverage retains the exact opacity threshold, including fully transparent frames. Region ownership is transferred only after successful SetWindowRgn. The private broker registration v3 duplicates only EVENT_MODIFY_STATE access to each child's existing auto-reset wake event. Broker admission, frame, idle, paused and failure publication signal that event after updating the authoritative mailbox. Stable shared-light consumers with a working notification use a 64 ms watchdog rather than short-period completion polling. When notification is unavailable or fails, the original 8/16/24 ms polling remains; first presentation, local GPU, texture fallback, stop and input retain their existing paths. No additional wait object in the child or thread is needed. Broker-side fence polling and existing frame timeouts remain. This avoids repeated slot scans and shared counter writes at every GPU poll without delaying the render protocol. No change to composition target count, frame rate, or GPU budgets; actual interaction latency still requires measurement. Actual pointer latency and compositor overhead require interactive testing. The GPU path also skips SetWindowPos when the observed HWND position already matches the requested frame position; actual moves, replacements and display/DPI invalidation preserve placement. These measures target redundant desktop/input work, not a proven diagnosis of all pointer lag; 100-instance interactive latency remains unvalidated. Per-instance diagnostics label an active static gaze pose; actual present counts are not animation target FPS. Classic idle is six frames per 5500 ms, and a gaze pose may hold one cell until cursor movement or expiry. These changes do not force redraws or establish a measured FPS gain.

The running manager optionally queries gaze latency through a separate size-checked v1 export. Each live V3 physical-coordinate child tracks 64 bounded counters (256 bytes) in its private diagnostic mapping. A successful changed gaze frame carries its cursor sample timestamp through queued and pending GPU state; overwritten, duplicate, failed and fallback-restored frames are not counted as completed gaze samples. Normal CPU presentation and successful GPU confirmation record elapsed monotonic tick time. The aggregate reports nearest-rank P50/P95/P99 bucket lower bounds in 16 ms steps; 1008 represents 1008 ms or more. It measures sampled cursor to software presentation confirmation, not physical mouse motion to display scanout; the aggregate excludes reaped children and unpresented requests. Driver-independent tests exercise percentile/overflow handling and event semantics; the live broker fixture waits for its own notification during actual state transitions on compatible hardware. Interactive P50/P95/P99 and compositor/pointer behavior remain to be measured on real desktops.

Within a broker compute batch, requests with the same byte-verified pinned atlas cell, dimensions and opacity now share one output tile. Per-client crop transfers, keyed-mutex ownership, independent swap chains and acknowledgements are preserved. The dispatch extent is based on distinct tiles; Sprite diagnostics still count serviced client requests, not unique compute tiles. Backpressured shared composition slots retain an individual 8 ms retry deadline, so unrelated IPC wakeups cannot repeatedly call AcquireSync or Present on a stalled slot. The original 500 ms presentation watchdog remains. These changes reduce duplicate computation and redundant presentation attempts, not the number of HWNDs or required cross-API texture copies. Physical GPU/desktop performance must still be measured.

Approved adaptive-group builtin pets now borrow one anonymous read-only RGBA section generated and validated by the native supervisor. The owner drops its writable view and handle before publication, passes only SECTION_MAP_READ via the explicit inherited handle list, and charges the 14,057,472-byte section once in native admission. Each child keeps its own read-only mapped view, with normal CPU/Vulkan paths unchanged; it falls back to its private procedural atlas if mapping fails. Last group reap or close releases the owner handle; the kernel retains any still-live views. No named mapping, persistent cache or third-party pixel sharing is used. Working-set sums can double-count shared pages; compare private bytes and system commit, including the section once. Legacy singleton, unapproved test, smoke and imported-package launches remain on the old path.

Timed V1 imports (GIF/APNG/animated WebP/VPet) now retain only ceil(frameCount/8) RGBA atlas rows in the live desktop helper, after full canonical decode and validation. The original package and fingerprint are unchanged. CPU presentation, live resizing and GPU frame submission use the same compact row geometry; ordinary Classic V1/V2 and activity strips retain exact full dimensions. On compact allocation failure the full atlas remains usable. This reduces steady-state decoded atlas bytes, not peak decoding memory, and does not share pixels between processes. A one-row atlas retains 1,277,952 bytes rather than 11,501,568 (9.75 MiB saved); an eight-row atlas saves 1,277,952 bytes.

PNG inflate now streams into two scanline buffers rather than allocating a full inflated image; the RGBA output and existing dimension limits remain. APNG reuses the PNG decoder, with a bounded canvas and rectangle-only PREVIOUS backup.

A standalone static 1536×1872 Classic V1 WebP atlas (including a single-image directory/ZIP conversion) can be staged byte-for-byte after strict RIFF/header preflight and the normal package admission path. This does not validate every compressed pixel or support arbitrary-sized or animated WebP. GIF PREVIOUS disposal now allocates and restores only the changed rectangle, and other disposal modes allocate no backup.

Standalone JPEG/JPG and general-size static WebP (up to 2048×2048, 16 MiB encoded) now use the digest-approved, job-contained pulse-pet helper. JPEG uses the Windows JPEG codec; static WebP uses the existing WIC codec where available or the pinned libwebp build. The helper scales to at most 176×192 RGBA and emits a bounded IMG1 packet; the host validates dimensions and exact byte count before converting to a Classic V1 atlas and applying normal package admission. EXIF orientation/color metadata is not preserved. JPEG and static WebP inside folders/ZIPs now share the native decode adapter, with natural filename ordering for mixed still-image sequences. A single animated WebP in a folder/ZIP uses its animation packet; mixed animated WebP and still-image sequences are not flattened silently. Each native decode runs serially, with cancellation checked between requests and a shared 60-second native-decode admission window. Archive names never become temporary paths: only an exclusive fixed-name file in the owned work directory is used, removed after each decode. A failed removal retains the work directory for recovery. Animated WebP is accepted by the pinned libwebp build; new release candidates explicitly enable that decoder. WIC-only local builds retain JPEG and system-dependent static WebP support. The helper composites at most 64 frames on a canvas up to 1024×1024 and streams bounded cell-sized RGBA frames; the host borrows them directly from the verified packet without extra copies. New GIF, APNG and animated WebP imports use Companion-owned companionTimeline metadata and sequential atlas cells (up to 64). Per-frame delays are rounded to milliseconds and normalized to 10–600,000 ms; total play count is retained (zero=infinite; GIF without loop metadata plays once). Finite animations hold their last frame; reduced motion displays the first. Playback samples monotonic elapsed time independently of Classic reactions without a catch-up queue. Existing imported packages must be reimported to recover original timing; older helpers reject the new field. Classic OpenPets and still sequence behavior remains unchanged. The release composer requires the exact upstream COPYING and PATENTS notices and binds them in the official manifest; binary digest pins remain mandatory. Real packaged-host acceptance remains pending. Arbitrary executable/script pets and
full Shimeji engine compatibility are not promised. See [runtime](openpets-spike.md).

The 4564d23 candidate also adds the file picker command, fixes COM
initialization handling, startup-batch readiness, settings state and
renderer lifecycle paths. The subsequent ceacae8 fix retains ownership on
failed teardown and invalidates loaded settings on failed SET; these are
correctness requirements, not permission to bypass host errors.
The bundled helper is now pulse-pet.exe, built with zig build pet
(pet-demo remains a build-step alias only). Existing published 1.0.0
packages do not retroactively gain these changes.

The 1.0.62 candidate full regression and package passed
[46147067051](https://github.com/strangelion/pulse-extras/actions/runs/46147067051);
the format module has VP8L preflight, GIF frame and source-ID unit tests.
Installed-host acceptance must additionally cover permitted Shimeji ZIP
and folder, direct animated GIF, static PNG, PNG atlas/sequence, native V2
wardrobe preservation, malformed/oversized inputs, duplicate import,
cancellation/cleanup, actual playback and resource peak. Do not claim
every real format/asset has passed just from green unit tests.

## Safety and resource contracts

- UI thread publishes copied bounded model snapshots; serialized workers own
  native handles, catalog transactions and child lifecycle. No borrowed UI
  pointers across callbacks; cancel/drain before unload, retain ownership
  until confirmed exit. Unknown/failed/pending is not zero or ready.
- Pinned executable and package hashes, canonical paths, least inherited
  handles, private verified ACL/lease, isolated Job with kill-on-close and
  one process per Job. No unrelated process termination, broad inherited
  environment, arbitrary arguments or silent unmonitored fallback.
- Normal renderer: 128 MiB OS committed-memory reservation, 48 MiB tracked
  allocator quota; these are not working set or measured consumption.
  Defaults 8 instances / 1024 MiB group budget, actual limit depends on
  count, budget, 1024 storage slots and system headroom. With full dumps
  opted in, reserve 256 MiB per renderer/watcher pair, maximum four.
- Runtime policy: default `0:4:500:2000:10000`; 1–16 batch, 100–3000 ms
  interval, 0–5000 ms grace, total deadline at least grace+2000 and at most
  10000 ms; up to eight distinct asset plan entries. Optional flags:
  minimize, history, crash capture; older values remain readable.
  27 model states; native controls or legacy text fallback.
- History: 16 numeric rows / 30 days on append, corruption-checked PDH1
  (1192 bytes max). Managed dump candidate: 4 × 256 MiB completed dumps,
  one transaction slot, verified identity records and exclusive lock,
  30-day retention on capture, 30-second watchdog plus polling latency.
  Preserve ambiguous files; never delete user exports; default off.
  Full memory dumps may contain secrets and remain private. Never replace
  Pulse's own crash handler or capture host memory.
- Writable assets, cache, quarantine and history are under verified
  `%LOCALAPPDATA%\PulseExtras-Companion`; dumps under
  `%LOCALAPPDATA%\PulseExtras-Diagnostics`. Host store/profile separation
  alone does not isolate native data. Use a disposable test account/VM.
  No user-directory sweeps or destructive migration.

## C closeout — automatic regression passed

[Run 45671169009](https://github.com/strangelion/pulse-extras/actions/runs/45671169009)
on code commit 6d63439 passed all six jobs (scope, Windows/Linux checks,
Windows IPC/desktop and Regression gate). The managed watcher startup,
actual child readiness, full dump and four-slot retention tests passed,
along with standalone capture, bundled ABI, WebP and import tests.
This resolves the previously failing regression; actual Pulse UI and
real-host performance are still NOT VERIFIED. See Git history for the
canonical path and debugger suspension corrections.

## Stage D: official test/formal packaging and real-host acceptance

Status: D1 package preparation. C automatic regression passed at 6d63439;
require current full regression for every new candidate. Then prepare a
verified test package and perform actual Windows/Pulse acceptance before
a formal candidate. No production publication or shared binary work.

### D0: official package contract and two profiles

Authoritative references (recheck against the actual host/SDK at build):
[Native packages](https://github.com/jimmgreen/pulse/blob/b32436831a066e18448b2810bef4bf989024fc68/docs/native-packages.md),
[SDK quickstart](https://github.com/jimmgreen/pulse/blob/b32436831a066e18448b2810bef4bf989024fc68/docs/extensions-sdk-quickstart.md)
and [registry contribution guide](https://github.com/jimmgreen/pulse-extensions/blob/main/CONTRIBUTING.md).

Both profiles MUST use the official pulse_ext.py native-manifest, pack
and verify flow and native v2 .pulse-ext archive, not a custom ZIP format.
Use the pinned x64 MSVC entry ABI (PulsePluginEntryV1), GNU x64 helper
and runtime, and ReleaseSafe for representative testing. The manifest
template is restricted to official fields; no custom channel/version
fields in the closed native schema. Version/channel/source SHA live in
the release descriptor, archive name and evidence as appropriate.
The author tool generates manifest.json/package.json and binds exact
file bytes with SHA-256. Declare every private DLL, helper and notice
via repeated --file, flat ASCII filenames, no aliases or extra entries.
The pinned contract limits the manifest to 64 KiB, package metadata to
16 KiB, 64 MiB per payload file, 256 MiB total payload, 2–66 members,
and rejects ZIP64, encryption, traversal, links and duplicate names.
Recheck limits, official verify and native consent policy at packaging.
Signing covers exact manifest bytes; no regeneration after signing.

| Item | Test / local acceptance | Formal / production candidate |
| --- | --- | --- |
| Extension ID | Existing strangelion.companion-dev | Proposed strangelion.companion, validate with official tooling/registry |
| Display name | Pulse Companion (Development) | Pulse Companion |
| Build | ReleaseSafe, same feature and safety checks | ReleaseSafe; matching approved source/backend |
| Members | Entry DLL, matching runtime DLL and helper EXE, required notices | Same verified member set, no test fixture or probe logs |
| Version | Candidate/source SHA in evidence and archive filename | Independent committed SemVer, immutable published versions |
| Defaults | Auto-start/history/crash capture off, explicitly enable for tests | Same safe defaults |
| Signatures | Unsigned only with explicit isolated native consent; optional test key | Protected publisher signature, official verification and consent |
| Distribution | Local verified artifact or bounded CI artifact; no registry entry | Verified .pulse-ext + .sig.json + notices/source access per release.md |
| Installation | Dedicated test user/VM and isolated host store/profile | Normal user installation after acceptance and explicit authorization |

Do not rename a dev archive into a formal package, install one over the
other, or assume simultaneous same-process operation. The current
runtime owner/loader has process-local singleton and module-name
constraints. Use separate host processes and test accounts until
coexistence is proven. No production key, tag, registry submission,
or public release in the test path. Formal preview/stable channels
remain separate from local test identity.

### D1: reproducible test artifact and data isolation

Reuse scripts/companion_host_smoke.py, not a new packer. Build helper and
runtime first, record hashes, embed the two exact hashes into the entry
DLL, stage only fixed allowlisted files (including pinned libwebp
COPYING/PATENTS if selected), generate manifest, pack, verify, record
package and manifest/member hashes, exact source revision, toolchain,
SDK/host fingerprint and backend. Keep package-only as default, no
install/launch without explicit authorization. Preserve safety bounds.
Use clean source for acceptance; identify dirty builds as ineligible.
Do not package test fault executables, dumps, private keys, or user data.
D1 implementation candidate adds exact-artifact reuse with a required
expected SHA-256, official re-verification, manifest/entry/member evidence
binding and exclusive bounded copy. Clean build evidence records pinned Zig,
SDK pin, host/catalog and author-tool digests. Launch requires explicit
dedicated-test-user acknowledgement; this flag is not OS isolation.
Portable fixture tests passed with full regression at 6d63439. CI no longer produces packages: composition and packaging are local via scripts/package_release.py with the pinned official tool, and the archive is unsigned/unpublished with evidence stating it. First documented package run and real-host installation remain to verify; no host installation of Companion or real-host acceptance in CI.

IMPORTANT: isolated Pulse --store/--profile alone does NOT isolate
native data. The entry/runtime use real Windows LocalAppData
PulseExtras-Companion and the watcher uses PulseExtras-Diagnostics;
market storage is under the companion private root. First test in a
disposable Windows VM or dedicated Windows test user with no production
Companion data, plus a fresh isolated store/profile. Do not run writable
tests against ordinary existing inventory/dumps. No automatic root
deletion or migration. If same-user testing is needed later, implement
and test a distinct fixed trusted namespace throughout the entry DLL,
native bridge, helper, market/history/dump stores; no arbitrary path
from environment or UI. This isolation is not implemented by the
current dev manifest alone.

Existing package-only command, in the dedicated test environment:

~~~powershell
python scripts/companion_host_smoke.py --pulse "C:\Path\To\pulse.exe" --sdk-root "C:\Path\To\PulseSdk" --out ".local\companion-d-test-01" --prepare-helper wic --bundle-runtime
~~~

It generates companion-dev.pulse-ext and build-evidence.json. For the
pinned libwebp backend run scripts/install_pet_webp.py first and select
libwebp instead of wic; use the intended formal backend for acceptance.
For actual installation, prefer reusing the exact verified archive with
`--reuse-from`, `--expected-sha256`, a fresh `--out`,
`--launch --confirm-isolated-user`; see [runbook](companion-host-smoke.md).
Reuse requires the matching host/catalog/author-tool identity, not a
rebuild. A combined build/launch remains explicit. Successful host launch
or package verification alone does not prove acceptance.

### D2: real-host functional acceptance matrix

**Canonical D acceptance register** (statuses apply to the stated workload,
not to the latest unverified build). Update each row with source SHA,
artifact SHA where applicable, run/host evidence and date; never infer PASS
from implemented tests, a green docs gate or a historical benchmark.

| Acceptance item | Current status |
| --- | --- |
| Zig unit tests and formatting | Established; current full CI required |
| Windows native ABI tests | Established; not real Pulse acceptance |
| IPC communication regression | Established |
| 100 independent hidden processes | Historical PASS ([recorded data](performance.md#companion-paired-100-process-baseline)) |
| 100 independent visible pets | Owner-accepted feature scope; included in final staged performance test; no measured PASS |
| High-count instances managed by Pulse (toward 1024) | OPTIONAL benchmark — not a routine release gate; no measured capacity claim |
| Long-running stability and resource leaks | Representative normal-use/teardown required; dedicated extended soak OPTIONAL |
| Crash injection and abnormal recovery | Standalone and managed synthetic fixtures passed at 6d63439; real-host abnormal recovery pending |
| Real market parallel downloads | Owner-accepted development complete; final host regression deferred, no exact measured throughput claim |
| SDK image rendering, material thumbnails and fallback | DEFERRED — inspect verified 1.0.61 SDK/host first |
| Complete plugin install, upgrade, rollback and uninstall | HOST DEFERRED — final consolidated package acceptance |
| Formal packaging and signing | Pending |
| Open-source licenses and asset authorization review | Pending |
| Formal Release publication | Unsigned 1.0.0 preview published; stable signing/registry separately authorized |

**Critical distinction:** 100 independent hidden renderer processes on
a historical hosted runner do NOT establish performance of 100 visible
pets, or of 100 instances supervised by one actual Pulse host. Independent
visible and host-managed high-count workloads are separate tests.

Record PASS/FAIL/NOT RUN/UNSUPPORTED with expected/observed behavior,
actual host and package hash, screenshots and redacted logs where useful.
Start with one built-in pet and then a small mixed asset session.

| Area | Required cases |
| --- | --- |
| Install and lifecycle | Official verify, clean install/enable, activate, settings navigation, disable/re-enable/reload, normal host exit; invalid/missing helper/runtime digest rejects startup. |
| Library | Empty test inventory, permitted synthetic/licensed assets, import/fingerprint, search, tags/favorites, profiles, cancel, duplicate, malformed asset, quarantine/restore and explicit cleanup confined to test fixtures. |
| Market | Explicit live HTTPS search/filter/detail, base/full install, queue, cancel, offline/timeout/invalid ZIP; actual image diagnostic and supported text fallback. No automatic installation. |
| Runtime | First-frame ACK, targeted stop, hide/show, manual vs policy hide, startup batches/cancel, persisted policy, actual pet windows. |
| Host/system | Minimize/restore, tray/multi-window, Pulse-owned login startup, native menu keyboard/high contrast/theme/DPI/multiple monitors. Exact Fluent remains unsupported by pinned public SDK; no private renderer. |
| Diagnostics | Numeric report without paths/tokens; opt-in history; complete dump/rotation with separately controlled synthetic fault fixtures only; disabled capture, forced stop, bounded storage and no orphan watchers. No deliberate crash injection into real Pulse/production helper. |
| Persistence | Save/reopen, exit/relaunch, disable during async work, stop when hidden/menu open, no stale callbacks, handles or jobs after confirmed unload. |
| Upgrade/rollback | Two test versions, supported official update and rollback flow with consent, verify settings/data compatibility and preserve failed evidence. |

### D3: real resource and stability measurements

Record Windows/Pulse versions, hardware, build/backend, baseline host
CPU/private bytes/working set/handles, renderer and watcher metrics
separately, visible/hidden CPU, first-frame and shutdown latency, disk
use and repeated lifecycle. Required routine checks: representative 3–5 visible pets, normal interaction and cleanup. The following are OPTIONAL dedicated benchmarks, not release gates: 10 start/stop cycles, 30-minute and 2-hour visible/hidden
soak; increase normal pets from 1/2/4/8 through 16/32/64/100/128/256/512 toward
1024 only where measured headroom and responsiveness permit. Separately measure
independent visible pets and the actual Pulse-managed workload, with
frame-time p50/p95/p99 and GPU/VRAM where available. Record the last safe
count and explicit resource rejection if a target cannot be reached; that is
not a 1024-pet PASS. Crash-monitor pairs remain capped at four. Stop
escalation for sustained unresponsiveness, resource failure, leak trend
or unconfirmed cleanup. Do not launch 1024 real pets merely because
storage supports that many. Agree measured release ceilings from
evidence; do not invent universal performance thresholds.

### D4: repair and evidence

Full code CI/stress on exact candidate revision, real-host case report
tied to archive SHA, member/manifest hashes, SDK/host/toolchain,
fixture provenance and explicit gaps. After a code fix, rebuild and
reverify, rerun full CI and affected acceptance cases. Do not reuse an
earlier green run for changed code or silently treat a rebuilt archive
as the tested artifact. Keep private full memory dumps local; share
reviewed redacted evidence only. No skipped failures or deletion of
user-owned exports. Mark host acceptance NOT VERIFIED until exercised.

### D5: formal candidate, then separately authorized publication

After test acceptance, generate the formal ID manifest with official
tooling, independent version descriptor and exact file hashes. Verify
the exact formal artifact in an isolated environment, including
install/activation, update/rollback and uninstall. Recheck permissions,
source availability, notices and licenses, SDK/registry compatibility,
signature and artifact identity. Test-key signature verification precedes
protected production signing. Official registry requires verified
publisher fingerprint/public key, release asset URLs, package/signature
metadata and maintainer review; do not claim store availability from
a local install. No production signing, release tag, draft or public
publication without separate approval under release.md. Do not introduce
a parallel general release workflow before the shared R milestone.

Stage D exit: verified test artifact, green required CI, actual
functional/lifecycle acceptance, measured resource baseline, documented
nonblocking compatibility gaps, no unresolved blocking safety defects,
and separately verified formal candidate. Public publication is not
implied.

### D2 installed host activation defect

Actual Windows/Pulse acceptance: official install and native enable passed;
isolated host launched and listed the enabled package. Clicking Open logged
companion-entry, companion-activate-failed=1, companion-deactivate and
companion-destroy. The host unloaded the failed instance. Activation and
settings rendering remain FAIL until retested. Upstream pinned ui_tree.cpp
requires a nonempty accessible text label on every TextInput; initial
library search had only a placeholder, and the former fake ABI tests
explicitly expected no text. The fix routes all Companion text inputs
through one labeled constructor, checks recursive trees in Zig and C,
and logs raw settings-create/query status, subscription index on failure
and error name. This addresses a concrete upstream contract violation;
actual 1.0.61 activation still requires a successful rerun with a new package.

### D2 search field rendering follow-up

The user confirmed actual Pulse activation and displayed the initial library
page after the labeled-input fix. Search height was excessive and six
missing-glyph boxes appeared at the left. Pinned upstream
[src/ui/extension_tree_layout.cpp](https://github.com/jimmgreen/pulse/blob/b32436831a066e18448b2810bef4bf989024fc68/src/ui/extension_tree_layout.cpp)
allocates surplus vertical space by child flex; the native
[control painter](https://github.com/jimmgreen/pulse/blob/b32436831a066e18448b2810bef4bf989024fc68/src/ui/extension_tree_controls.cpp)
passes glyph strings to the text field as literal glyphs. Remove flex and
the unverified literal "search" glyph from all three search fields. Keep
text labels, placeholders, state keys and existing search/clear behavior.
Retest the three pages at actual host DPI/width; appearance remains
unverified after this correction. No custom renderer or new dependency.
The previous full CI (45724204710) failed compiling the added Zig label
assertion; Windows desktop and IPC passed. Correct the optional-slice
assertion, add layout checks, and force full scope on an explicit
experimental-branch test-package push so it can actually produce an artifact.

### D2 market and runtime task feedback

Real-host screenshot: single built-in child confirmed first frame, one
owned/ready, 32500 KiB working set, 16580 KiB private memory, 220 handles
(one sample, not stress acceptance). Search field now displays naturally.
Market request received 16384/62471 bytes; search completion not verified.
Market scans a validated index and all search shards sequentially. Display
validated shard count and current request separately; cap whole search at
180 seconds cooperative cancellation plus bounded blocking WinHTTP call,
retain verified cache, never publish a partial result. Distinguish request
timeout from explicit cancel and allow validated stale-cache fallback.
Report market phase and runtime starting/running/stopping via public
PulseTaskContext.report on the worker; persistent runtime task cannot be
completed until children drain. Host owns its popup; V1 has no public
programmatic dismiss/background API. User can choose Background continue;
never close arbitrary host windows or fake terminal success. Actual market
completion and new status rendering require retest.

### D2 default market browsing and scan diagnosis

The user confirmed three ready instances and corrected search-field layout.
A search screenshot showed 1/6 validated shards, with one HTTP response
fully received; the exact stalled operation was not established. Display
cache read, network, cache validation/write, parsing and finalization
separately, and preserve the existing search deadline. On explicit first
navigation into Market, automatically request the empty-query curated first
page (existing validated cache preferred); no network on plugin activation
on other pages, no repeated automatic retries, no automatic asset download
or installation. Search is optional; clearing restores default browsing,
non-exact filters apply immediately. Existing runtime/private-owner mutual
exclusion remains; show the waiting reason rather than claim concurrent
market access. Market results and automatic browsing require real-host
retest. CI 45725975587 desktop and IPC passed, but both general jobs failed
on nullable C child-node pointer conversion in a Zig assertion; traverse
node records by value after validating the child pointer. Host task popup
now receives runtime status but its own Preparing caption remains. Public
pinned V1 does not offer a background/dismiss API; use Background continue.
Installed 1.0.61 task-tail contract must be examined before any further
popup changes; do not invent ABI fields.

### D2 market reentry and task popup diagnostics

User reported Market cannot be reopened after leaving the page. The pinned
upstream Button allowlist does not include selected; populated search rows
previously set it even when false. Remove it, retain the selected caption
and preserve the snapshot if host layout update fails. Explicit navigation
reconciles pending tasks; log navigation, update errors and result count.
The persistent runtime worker reports an indeterminate progress item;
Preparing is a host caption, not proof that startup is incomplete. Log
phase, readiness, report ID, percent and raw report status on transitions;
no false completion or undocumented popup control. Market stage and shard
counts are opt-in via ABI_PROBE_LOG, without query text or credentials.
Fix CI 45732356968: ScanProgress declaration between fields. Actual host
reentry, report behavior and regression are not yet verified.

### D2 task steps from installed SDK

User log confirmed 6/6 market shards, 322 curated results, terminal state
2, navigation back to market without recorded update errors, runtime
phase 2 with one ready child, and task report status 0 with indeterminate
percent. The supplied tasks.h defines optional descriptor steps (<=3)
and progress step (1-based). Add size-tagged append-only structs using
verified x64 layout, keep pinned generated V1 bindings and interface
version, and report monotonic runtime stages and market scan stages.
The 1.0.60 pinned adapter accepts prefix-or-larger sizes; older host ignores
the new fields. No automatic popup dismissal is declared in the header;
actual caption rendering and compatibility require CI/host retest. Market
while a runtime session owns private resources remains deferred; do not
remove owner exclusion without auditing the shared storage leases.

### D2 market install failure reporting

User log confirms complete 6/6 catalog scan and 322 results, runtime
cancellation collected and a later detail task completed, followed by a
failed installation (terminal 4). Prior log lacks an error name. Do not
attribute this to WIC, network, archive format or private-store failure
without evidence. Keep a single install's archive download, ZIP extraction
and package import stages distinct, report bounded Zig error names to the
host and opt-in lifecycle log, and retain existing transaction/cleanup
rules. WIC is a light activation-test backend; use verified libwebp for
market format acceptance. Actual cause and successful installation remain
unverified.

### D2 helper rejection diagnosis

The libwebp smoke-08 log confirms all six market shards, 322 results,
successful detail read, then stage 8 PackageRejected. Download and ZIP
extraction were reached successfully; the digest-pinned helper returned
unsuccessfully during package admission or staging. Its existing bounded
stderr was previously discarded. Map only known fixed helper diagnostics
to typed errors (path, metadata, atlas, outfit/activity inventory,
fingerprint, stage copy/verification/publication). Preserve transaction
and recovery semantics; do not copy raw stderr or relax validation. If the
helper does not exit normally, distinguish that case. Exact asset ID and
specific rejection still require confirmation; do not claim an install fix.

### D2 persistent popup removal

The smoke-09 screenshot confirmed the host displays the new step bar and
step 2 (background running) but still shows Preparing and a persistent
progress window. The installed tasks.h has no automatic background or
popup dismissal API. Separate long-lived sessions from finite host tasks:
Companion owns one cancellable joinable worker, with UI updates through
the existing dispatcher timer. Keep the actual host runtime-check ID
separate; resource gates include both the check and the worker. Session
stop only signals an atomic flag, the worker drains its process group,
and deactivation joins before any UI callback teardown or possible DLL
unload. No fake completed host task and no private-window manipulation.
The bundled C fixture now rejects any companion.session host task, verifies
real first-frame, second instance, stop-one, stop-all and deactivation,
then unloads the DLL. Market and runtime private-store mutual exclusion
is unchanged. Actual popup disappearance and shutdown latency need retest.

### D2 actual market package compatibility

User supplied the official Witch Hat base ZIP (SHA-256
cd9f7acfae8cb0b54c9c5d2e4d7b78359235e8cf4b4b5745340b6ccf0b20ace6).
Two root members: pet.json (249 bytes) and spritesheet.webp (2392182
bytes). Metadata has normal Classic V2 fields plus category=western and
subcategory=halloween. The current allowlist rejected both classification
keys as UnsupportedFormat, collapsed by the helper to metadata-parse.
The pinned upstream metadata.ts projects known fields and ignores these
classification values. Admit these two inert keys without changing any
path, inventory, format, resource, fingerprint or cleanup checks. Keep
other unsupported keys rejected. The supplied static VP8L has matching
RIFF length, zero padding and 1536x2288 RGBA dimensions; decoded locally
with Pillow, not the native runtime. Add pure parser regression and native
helper admission fixture with synthetic V2 header (no third-party art
committed). User also confirmed persistent session popup removed and
builtin launch works; full teardown and actual market install/launch
remain to be tested. The preceding Windows/Ubuntu/IPC/desktop gate passed.

### D2 local ZIP and transaction failure separation

Smoke-11: metadata no longer rejected; stage 8 MarketCleanupFailed.
User saw inventory.pci updated, an existing market-work directory, and
no pending/final asset directory. Folder import also failed. Exact
transaction cause unconfirmed: persist the original coordinator fault,
error and reserved ID separately from temporary stage/transfer cleanup.
Keep private transaction failures distinct from successful scratch deletion;
stop batch on an ambiguous transaction. Never delete pending/final assets.
Local ZIP import now accepts a typed absolute path or selected ZIP context,
uses the existing strict bounded ZIP extraction in local-import-work,
then invokes the same approved helper and inventory transaction. At this historical checkpoint the folder
picker was retained and ZIP path entry worked without a file picker.
The current implementation adds a dedicated file picker and conversion
formats; see Local formats and import above.
Source ZIP is borrowed read-only. Existing residual scratch is not adopted
or recursively deleted. Real Windows install and local ZIP require retest.

### Local material library interaction refresh

The library presents a bounded 16-row native DataTable with stable inventory IDs,
name, favorite, tags, recorded verification and default scale. Single-row state
events select the asset; the explicit Open selected material action and double
click remain available. If a host rejects the table model, a bounded clickable
list is used instead. No row click launches or modifies an asset. Actions require
the selected ID to still match the current visible snapshot and host state.
Page changes and refreshed snapshots invalidate old selections. Editor fields
are synchronized before enabling actions; selection state failures fail closed.
Scale uses an exact 50–200 numeric field. Topmost and reduced motion use native
checkboxes. The selected asset toolbar includes **移除素材…**. It scans recovery
state in the background and offers confirmation only for the same selected
asset. Confirming moves the managed copy to quarantine and leaves the original
import source intact. Recovery of interrupted removals and permanent cleanup of
verified quarantine copies are under advanced management.
No image resource is synthesized or loaded from unverified files. Actual host
table rendering, keyboard/selection event behavior, DPI and visual acceptance
must be verified on Pulse; this change does not claim thumbnail support or
real-host acceptance.

### C3 native desktop-pet layout

The library distinguishes an empty collection from a filter with no matches.
The running view separates instance identity and status from resource metrics.
All four pages centre their content within the host viewport and reflow at
narrow widths. The library places Import on the right of the filter row on
wide pages. Market filters use the right edge of the toolbar, with a
separate row below the actions at narrow widths. The market reflows from one
to four columns, with the pet name and source ID centred in each card.
Running management keeps the instance field and Stop on one row when they
fit, with the match count and visibility controls centred. Navigation and
result buttons retain their IDs during selection changes so the native
renderer can preserve focus. Downloads and runtime limits appear
side by side on wide settings pages and stack on narrower ones. Number
fields keep visible labels when filled, and the eight startup plan entries
use two columns where there is room. Commands, persisted keys
and the single-field policy editor for older hosts remain compatible.
Verify light and dark themes, narrow widths, keyboard navigation and long
Chinese text in the final isolated installed-host round.

The embedded Pulse 1.0.62 SDK and the local authoring schema agree on the
IMAGE node. The offline fixture maps the source to glyph, fit to kind and
alternative text to text, as in the SDK's ModelNode::Image builder. This
fixture does not retrieve a market asset's thumbnail. The headless test
checks the submitted model and the text fallback. Visible pixels and
source support still require the installed-host image diagnostic.

### Future dialogue integration

Reserve a Companion-owned boundary for a desktop-pet dialogue bubble.
Built-in lines are the initial values for each trigger. Users may edit and
save their own lines or restore the defaults. A future assistant adapter
takes only the selected line and the user's instruction after an explicit
request. It returns a plain-text draft associated with that request and the
original revision. The editor previews the draft and applies it only on
user confirmation. Closing the editor or changing the active revision makes
outstanding results stale. Offline and provider failures leave saved text
editable and intact.

The installed Pulse 1.0.62 native catalog exposes no public assistant
conversation interface. A future implementation can attach a public Pulse
adapter when available, or use a separately configured provider. Keep
assistant replies as text and do not interpret them as actions or settings.

### Automatic source identity follow-up

Picker, context selection and typed paths share the same optional-ID contract.
A renamed native ZIP keeps its pet.json ID, V2 metadata and fingerprints;
wrong explicit ID is a clear error, not a rewrite. The native metadata probe
is read-only and bounded to 128 KiB and does not replace full helper admission.
A failed partially extracted native ZIP is not reinterpreted as a converted
format. Verify renamed ZIP/folder, ID left blank, explicit match/mismatch,
Unicode paths and cleanup after failed decode on the installed host.

### Native v1.0.62 picker adoption and format decoder hardening

Companion now uses the pinned `v1.0.62` `PulsePickersV1.open_files` (with
`*.zip;*.gif;*.png` filter), `PulseDialogsV2`, and `PULSE_UI_MODEL_IMAGE`
directly via `pulse_raw` wrappers, keeping the isolated helper picker as the
graceful fallback when an older host omits `open_files`. V2 import dialogs
expose both folder (`browse`) and file (`browse-file`) commands. Format
conversion fixes standard Shimeji-ee `shime1.png`–`shime46.png` matching,
single-file/large-entry ZIP conversion fallback within `max_source_bytes`,
AppleDouble/`__MACOSX` filtering, strict GIF LZW decoding (rejecting truncated
or premature-EOI streams as `CorruptPayload`) with heap-allocated tables, and
16-bit / Adam7 interlaced PNG decoding. Real-host UI acceptance on Pulse 1.0.62
remains pending.

### Built-in daily-use artwork — Dango Cat / 团子猫

The default builtin runtime (including the existing builtin startup plan ID)
now draws an original cream-colored pixel cat with sage scarf and bell. It
uses the existing Classic V2 cell layout and native surface: idle/blink,
walk/run, wave, hop, disappointed, waiting/rest and review poses, plus
16 cursor-gaze cells and a neutral reduced-motion pose. Existing drag,
scale, show/hide and menu actions are unchanged. No external artwork,
network request, extra decoder or script engine is introduced. The source
art is [pet_builtin_art.h](../shared/companion/pet_builtin_art.h), created
for this project with AI assistance and distributed under AGPL-3.0-only.
The name describes the built-in artwork, not a new inventory ID. The old
geometric art is retained only for explicitly selected historical stress
fixtures. Actual desktop appearance, animation and resource usage need
installed-host acceptance; the existing hidden smoke checks the new atlas.

### 2026-11-28 candidate smoke feedback

Owner reports no Companion problems in the performed real-host smoke checks for [run 46159476532](https://github.com/strangelion/pulse-extras/actions/runs/46159476532), source `857f9315af6552e3976c66d3445d39fee4dc5064`. Individual cases, exact installed archive hash and host version not supplied; do not promote the complete D matrix to HOST PASS. Preserve this limited positive evidence and retest only affected paths. CI boundary/format tests need not be repeated manually; high-count (including 1024) and extended soak are OPTIONAL benchmarks, not mandatory for ordinary releases.

### Verified local asset thumbnail

Selecting a paired local asset now requests the existing serialized verified detail task when the side-preview interface is available and the runtime lease is idle. The digest-pinned pulse-pet helper checks both package fingerprints, then decodes the base atlas with the same bounded decoder and emits an indexed 48×52 PNG of the first idle tile (transparent background, 64 RGB colors). The data URI is below the pinned 4096-byte UI string limit. No original image or file path is passed to the UI, no visible pet is launched, and no persistent thumbnail cache is created. The decoder output is released immediately; one bounded thumbnail belongs to the selected detail. A decode failure, changed selection, active runtime lease or rejected host image retains text-only detail or defers preview until explicit retry. SDK image drawing on an installed host still needs real acceptance; this is a static thumbnail, not animated or market artwork.

### Pulse 1.0.62 thumbnail compatibility

The verified helper still emits its bounded PNG data URI, but the native host IMAGE renderer accepts only icon, resource and local file sources. The Companion detail worker now decodes the verified bytes into the private owner-leased `previews-v1` cache and supplies a content-addressed `file:` path only after the writer closes. The opt-in market fixture uses the same background preparation. No remote URL, asset-controlled filename or filesystem access from the UI draw callback is introduced. The cache admits at most 64 recognized PNG files (3 KiB each), validates reuse against exact bytes and evicts one recognized file at capacity; unexpected entries fail closed. A cache preparation failure retains text detail. On the installed Pulse 1.0.62 host verify the `halloween-witch-hat` thumbnail, market fixture, selection changes and restart; this is not yet installed-host evidence.

### Companion Vulkan-first backend policy

The default preference for the planned native GPU sprite backend is Vulkan, followed by a compatible Direct3D/DirectComposition backend if implemented and ready, then the existing CPU layered-window renderer. No user opt-in should be required for a Vulkan-capable production build. Missing loader/device, failed interop/presentation, or incompatible input behavior must retain CPU fallback; normal asynchronous backpressure is not a failure. A hard failure is latched for the renderer generation, preventing per-frame retry storms. Readiness means successful presentation with equivalent transparent hit testing, not loader discovery. The shared `PulseSpriteBackendPolicy` implements the selection and failure latch; the current Companion runtime still uses the CPU layered HWND until the real GPU adapter and build/package integration are complete. Do not claim Vulkan activation or physical acceptance based on policy tests or a hidden-window fixture.

### Experimental Vulkan-first helper

`zig build pet -Dpet-vulkan=true` uses prepared pinned Vulkan headers and the validated Batch2D SPIR-V embedded at `zig-out/vulkan/generated/pulse_batch_spv.h` (see Vulkan CI). A visible helper built this way attempts Vulkan without an environment opt-in. The first-frame readiness acknowledgment waits for actual presentation or CPU fallback. Missing/incompatible GPU, failed interop, excessive hit-region complexity or a 500 ms pending-frame timeout restores the same layered HWND. `PULSE_PET_CPU=1` disables attempts for diagnostics; hidden smoke and hidden stress remain CPU. No GPU output is mapped. The initial implementation keeps a CPU sampled DIB for alpha hit regions and fallback, queues at most one replacement cell, and uses one device per visible helper. Resize/outfit replacement and explicit click-through revert to CPU until the helper restarts. This experimental path is not yet the ordinary packaged helper; shared device/cache, GPU recreation, native input and physical visual acceptance remain open. No resource savings or 100-visible-pet acceptance claimed.

### Vulkan session recreation

Resize/outfit replacement now validates and commits the replacement CPU DIB, then stages one owned sprite cell for GPU recreation after the previous session retires. The retirement/recreation admission window is bounded to 500 ms; failure retains CPU. A single-entry exact-byte cache skips identical cell uploads. Hidden helpers retire already queued work without sampling additional frames. Visible style-transition appearance, click-through reentry, cross-process sharing and physical performance remain unverified. No benchmark claim is made.

### Vulkan-first packaging

Test candidates and signed release builds now stage pinned Vulkan headers and validated SPIR-V from the same workflow run, then build `pulse-pet.exe` with `-Dpet-vulkan=true`. Missing inputs fail packaging rather than silently shipping CPU-only. CPU-only local development builds remain available. The shader job runs only for Companion selections in packaging workflows. The existing stable release acceptance gate remains unchanged. Hardware and packaged-host verification are still required; no release was published by this change.

### GPU active-path CPU cost

The Vulkan adapter now samples only CPU alpha for window hit regions while GPU rendering is active. Full RGB interpolation is deferred until the CPU fallback is actually needed; the last requested RGBA cell is owned by the adapter, including if region creation fails. The existing DIB is reused and no new per-frame pixel buffer is introduced. Native fixture verifies exact alpha parity with full sampling, unchanged RGB/guard bytes, and invalid input rejection. This is a per-instance optimization, not a shared cross-process Vulkan device. Independent processes still require a broker with a separately reviewed bounded IPC and presentation ownership contract before GPU batching is enabled across processes.

### Shared-render broker transport primitive

The common Vulkan/DXGI bridge now supports anonymous exported output textures (`pulse_vk_dx_create_export`, `pulse_vk_dx_duplicate_output`) and a D3D-only receiver (`PulseDxPeerOutput`). A supervisor must supply an independently authenticated process handle with duplication rights; the bridge never accepts a PID or a named shared resource from an IPC request. The consumer verifies adapter LUID, size, format and keyed mutex. It acquires key 1, copies/presents on its own D3D context and flushes before releasing key 0; the producer reclaims without blocking and refuses to overwrite an offered frame. The hardware fixture uses two distinct D3D devices and verifies pixel parity, rejected mismatches, busy teardown and repeated handoff. It does not yet spawn a broker/client process pair. Production broker routing, private IPC, shared atlas residency, process-exit handling and actual 100-pet batching remain open; existing Companion rendering remains Vulkan-first per helper with CPU fallback.

### Multi-process GPU scene export

`PulseVkScene` now has an exported-output mode, using one device owner and independent D3D-only consumers without producer HWNDs. Each output admits only one peer, pins the peer process synchronization handle, and does not reuse an offered texture until keyed-mutex reclamation. Confirmed peer exit permits discarding an unconsumed offer; a live stalled consumer does not. The Windows hardware fixture starts two separate child processes with anonymous read-only bootstrap mappings and kill-on-close jobs, duplicates textures directly into them, submits independent sprites on one Vulkan device and checks pixel parity and clean retirement. This is a real process fixture when compatible hardware is present, not the production render service: the Companion supervisor IPC integration, shared atlas deduplication and batched dispatch still need implementation and physical validation. Hardware skips do not count as acceptance.

### Managed render service V1

Vulkan-enabled candidate and release builds compile the helper and supervisor bridge with broker support. For a digest-approved visible group launch with spare process budget, the supervisor starts the pinned helper image in `--render-broker` mode in its own kill-on-close job. Four private registration slots, one anonymous mailbox per pet and one wake event admit only the newly launched process. The service owns one Vulkan device and schedules each ready mailbox in rotating order. Each child owns its D3D presenter; no output pixel readback. Admission overflow uses the independent Vulkan path. Initial broker failure selects local Vulkan if known before opening; failures during a shared session fall back to CPU. Resize may use independent Vulkan when the original mailbox is cancelled. A cancelled consumer with ambiguous GPU ownership retains its bounded slot until peer exit; the service process is isolated from Pulse. This is a four-client V1, not shared atlas residency, one batched dispatch, or 100-pet acceptance. GPU hardware, actual packaged host lifecycle and failure-injection acceptance remain required.

The service exits normally when the last managed pet is reaped or its group closes, with a bounded worker-side wait and isolated job termination as the last resort. The Windows CI fixture now exercises the actual host registration and broker code across processes; it verifies two independent frame colors on compatible hardware and explicitly reports unsupported GPU/admission as a skip. This remains distinct from an installed-host acceptance run.

### Shared GPU batch and atlas V2

The broker uses one compute-only scene plus seven independently budgeted exported output textures (one scene + seven outputs fits the existing eight-client device limit). Up to four ready sprites are packed into a compact dispatch extent; individual output crops are transferred on the same queue into private textures. The output buffer is not reused until every GPU copy fence retires; remote consumer acknowledgement is independent and never pins the batch atlas/output. An eight-cell bounded exact-byte LRU cache is shared across all pets and pins entries referenced by the current dispatch. Capacity is not a 100-pet performance claim: overflow retains independent Vulkan. The existing 64 MiB group budget and 128 MiB process limit remain unchanged. Shutdown telemetry records actual dispatch/sprite/cache counts; physical GPU performance and packaged-host verification remain required.

### Native group ABI compatibility

Broker ownership is private to the native supervisor's existing single-active-group worker; it must not extend the caller-allocated `pet_supervisor_group` v2 ABI layout. The existing Zig adapter's exact storage-size check remains mandatory in both CPU-only and broker-enabled builds. Closing or reaping the last child closes the private broker and resets its admission latch. The native group integration fixture must still open two approved hidden helpers under its original two-child budget.

### Live rendering diagnostics

Global settings show counts by confirmed presentation backend, CPU fallback/compatibility reason counts, per-service dispatch/sprite/cache/upload totals and the sum of sampled presentation rates. Running management shows each instance's last confirmed backend, current presentation rate and frame count, keyed by native instance ID (not PID). A private diagnostic mapping is distinct from the read-only reaction channel. The optional `pulse_companion_render_summary_v1` query checks both ABI sizes and row capacity; the group v2 table and storage layout are unchanged. The worker samples once per second and publishes bounded copies; UI polling never invokes the driver or queries foreign processes. Old runtimes without the optional query, failed mappings and unpresented instances display unknown. Rates are successful presentation events, not display scanout, and may be zero for static/hidden pets. Diagnostics do not change the configured backend or persist per-frame logs.

### Physical GPU failure triage

A ready broker does not prove any client successfully imported a shared texture. Running management includes the last failed stage and original hexadecimal error code where the API exposes one. A shared session that fails while queueing or polling now gets one bounded independent Vulkan retry from its retained cell before latching CPU; startup negotiation allows up to three seconds, while established sessions retain the existing 500 ms timeout. The separate optional diagnostic v2 query extends only the diagnostic row; v1 and native group v2 ABI layouts remain supported. Broker fixtures may skip only when GPU availability is explicitly failed, not when a ready broker cannot export or authorize a texture. Physical GPU validation remains required.

### Backend HWND creation-time style regression

Physical Windows validation reported `window style / 0x00000057` before the first Vulkan dispatch. Do not toggle `WS_EX_NOREDIRECTIONBITMAP` with `SetWindowLongPtrW`. The UI owner now creates a correctly styled replacement HWND (`WS_EX_NOREDIRECTIONBITMAP` for DirectComposition, `WS_EX_LAYERED` for CPU), only destroys the old window after the replacement exists, and preserves bounds, visibility and topmost/nonactivating policy. The existing native window budget allows two HWNDs solely during the transaction, then returns to one. CPU fallback repaints the new layered HWND. The driver-independent native surface fixture verifies both creation directions, denied reservation rollback, bounds and styles, same-mode no-op, CPU presentation and resource drain. This addresses the reported pre-dispatch failure; physical GPU presentation still requires acceptance.

### Online revalidation and bounded capacity

An explicit online refresh bypasses the root TTL; network failures may still show stale browseable metadata. An explicit online install (including queued install) fetches a live root and the selected detail page, requires the same selected revision and row identity, and never starts the archive using stale URLs. Explicit offline mode remains read-only. A changed revision requires the user to refresh and reselect; network failure is reported rather than permitting offline installation. Market operations still require release of the runtime session's private-root lease. The UI distinguishes abnormal exits from rejected launch requests and shows limits with and without the additional 128 MiB broker reservation. Each broker can register up to 63 outputs (one compute scene plus 63 output sessions), under its unchanged logical 64 MiB GPU budget and 128 MiB process commit ceiling. The approved adaptive supervisor now uses up to two independent brokers: it first reuses any existing free slot, then opens the second only if the first is GPU-ready and full and an additional 128 MiB reservation plus system headroom fits. Failed mailbox allocation or a failed GPU does not trigger overflow creation. Combined registration capacity is 126, not measured hardware throughput. Each broker owns its own device, GPU cache and job; neither shares writable child memory with the other. Aggregate diagnostics report ready/live counts and summed counters; memory/GPU fields are exposed only when all live brokers supplied that measurement. The primary remains warm. The overflow service is eligible for retirement only after every registration (including paused or pending clients) is free for 15 seconds. A new registration resets the idle timer. The adaptive admission sampler drives nonblocking shutdown and refuses further offers once closing; after five seconds it requests job termination if necessary. Its 128 MiB reservation remains charged until kernel-confirmed exit. Only a clean idle retirement permits recreation; an abnormal exit or forced retirement prevents retries for that session. Existing clients never migrate; both services are closed at group teardown. Diagnostic counters describe the currently owned live services and may decrease when an idle service retires. The extra service costs additional driver/compute memory, and 100 visible instances remain unvalidated. The Windows wait set uses at most 64 objects including the wake event. Private registration control version 2 rejects mismatched layouts; external diagnostics and manager ABI remain unchanged. Cancelled live slots with pending retirement retry on a bounded deadline rather than relying on another client wake. The capacity test exercises all 64 Windows wait handles independently of GPU availability; 63 real visible outputs are not yet validated. Existing four-sprite compact dispatch and independent Vulkan/CPU fallbacks are retained; high-client physical hardware validation is required.

### Shared presentation and input recovery

Managed visible pets prefer a broker-owned premultiplied composition swap chain, using an anonymous composition surface handle duplicated with access 0 into the authenticated pet process. A rendering-device-free DirectComposition device wraps it on the existing HWND owner thread. No foreign window operations or cross-process COM pointers. The broker charges the third image (bridge plus two swap buffers) under the same GPU budget and retries nonblocking presents per slot. On unsupported chain creation it retains the existing shared D3D receiver; failed client binding retains the existing local Vulkan/CPU fallback. Running diagnostics distinguish concentrated presentation from independent per-pet D3D presentation. Device creation and transparency require physical verification, and reduced private bytes must be measured rather than assumed.

Managed pets can enable complete mouse pass-through in their right-click menu. Running management offers explicit per-instance and all-instance enable/restore commands, using the existing instance-ID field; global settings provides all-instance recovery for the active session. Commands 13/14 use the bounded acknowledged window-policy channel. The UI reports actual window policy through diagnostic status bits. Full pass-through uses a layered CPU window for reliable cross-process click-through; disabling it restores input immediately and permits a GPU retry on the next frame. The cancelled broker mailbox is not reused; a restarted instance can regain centralized rendering. Unmanaged standalone pets cannot lock themselves out via the context menu. This is a live session control, not a persisted startup default.

### Reusable centralized presentation and measurements

A bound lightweight composition client can recycle its authenticated mailbox instead of cancelling the registration on a soft backend transition. It detaches its own composition target, requests recycle, and the broker drains the batch fences and releases that slot's output images/chain before publishing PAUSED. No output allocation is held during the pause; the existing registration still counts against the 63-client admission bound. Only after this acknowledgement may the child publish validated dimensions and request a new generation. Resize and input recovery can therefore return to centralized presentation without a new process or independent Vulkan device. Hard failures and legacy D3D texture receivers keep the existing cancel/fallback behavior. Hidden pending rebuilds defer creation until visible. An independent-Vulkan-only frame cache is now allocated lazily. The scheduler collects partial batches once for up to a requested 2 ms OS wait when more than one client can submit; OS scheduling latency is not a strict 2 ms bound. Global/running diagnostics add broker private bytes, working set, total child+broker private bytes, logical GPU reservations and active/paused/light slot counts via a separate optional size-checked metrics query; these are not measured VRAM or whole-Pulse memory. The Windows broker fixture exercises pause/resize/rejoin on compatible hardware, plus driver-independent transition validation. Hardware acceptance and actual memory/latency improvements remain to be measured.

### Composition handle access and compatibility retry

Physical testing reported `0x80070005` before the first broker dispatch. The composition handle duplication now requests read/execute access rather than a zero-access reference (no write access, no additional process access, and no change to the private registration mechanism). An unsupported duplicate request falls back to the existing texture export. Lightweight device creation, HWND target attachment and surface binding have separate diagnostic stages. If client composition binding fails, the client detaches/releases its partially constructed objects and requests one texture-only generation in the same registered broker slot; queued frame bytes survive this negotiation. The broker drains the prior output and acknowledges PAUSED before re-admission with texture transport. Only a subsequent texture failure follows the existing independent Vulkan/CPU path. Actual access behavior must be revalidated on physical Windows hardware; the zero-access reference is a plausible cause, not proof of which composition call failed.

### Adaptive launch admission

Managed non-crash-capture sessions negotiate an optional native adaptive policy before the first child. The v2 group layout, per-process/job hard limit of 128 MiB and native count/storage gates remain unchanged. New, stopping, unready and unmeasurable children retain their full 128 MiB admission charge. A confirmed-ready live job is charged its kernel-reported peak commit plus a proportional 25% margin (bounded to 8–16 MiB), with the resulting charge clamped to 24–128 MiB. The broker is charged its entire 128 MiB. The ordinary floor and margin reduce overcharging of lightweight ready jobs without changing startup reservations or per-job hard limits. Only a supervisor-issued builtin shared-atlas section, child-confirmed mapping, centralized lightweight presentation and a measurable ready kernel job qualify for a 16 MiB floor; peak plus the same margin still wins whenever higher. The diagnostics bit alone is never sufficient, and CPU, independent rendering, unknown or imported assets retain the ordinary 24 MiB floor. The running panel reports configured instance usage and the specific UI admission gate (count, budget, plan, pending start/stop, or phase), distinct from a later native launch refusal. The broker advances its round-robin cursor only after successful batch submission, past the last selected slot, rather than on each wake/poll. This does not change the source animation rate or establish a measured throughput gain. The optimistic Zig allocation/planning bound now uses 16 MiB; actual native admission still charges the shared section once and can reject earlier. No hard limit or system headroom is relaxed. This is an admission improvement, not a reduction in actual private memory. For example, a 20 MiB peak charges 28 MiB and a 64 MiB peak still charges 80 MiB. This calibration is provisional until high-count real-host testing covers animation, imports, and lifecycle churn. Each new launch must fit its full 128 MiB startup allowance and leave the existing 512 MiB system physical/commit headroom. This is a launch policy, not an aggregate hard memory cap: already admitted processes can grow within their own hard limits; future admissions then stop. Legacy runtimes and crash capture retain conservative charging; crash capture is not combined with adaptive admission. The Zig manager's ledger is a bounded identity reservation only after native negotiation; native admission remains authoritative. The UI displays a theoretical planning ceiling and actual sampled admission charge, not guaranteed pet count or measured memory usage. Startup plans wait for readiness between adaptive launches. Physical high-count stress testing remains necessary.

Runtime diagnostics sample process memory, CPU time and handle counts at most once per second per successfully sampled instance, on the existing bounded round-robin worker. The first sample and failed-sample retry remain immediate on the next visit. Exit/reap and readiness checks retain their existing tick cadence; native job-peak admission checks still run independently before every launch. At higher instance counts the bounded sweep can make diagnostic samples older than one second; these are measurements, not authorization. Visibility/input policy uses a bounded per-snapshot index of running IDs, rebuilt on each worker tick in existing heap-owned scratch storage. This avoids scanning the entire instance list for every source while preserving first-frame and acknowledgement checks. No native ABI layout changes.

### Opt-in native-managed performance matrix

Run `tests/companion/pet_managed_stress.py` on an interactive 64-bit Windows desktop, using the same independently verified Vulkan-enabled ReleaseSafe runtime DLL and helper EXE. Supply both expected SHA-256 digests from the candidate build evidence (not an arbitrary downloaded binary). Test 42, 64, 100 and 128 sequentially, choosing a safe admission budget and a fresh output directory each time. Example (PowerShell; substitute trusted artifact digests):

```powershell
python tests/companion/pet_managed_stress.py --dll zig-out/bin/pulse_companion_runtime.dll --exe zig-out/bin/pulse-pet.exe --dll-sha256 $runtimeSha --exe-sha256 $helperSha --count 42 --seconds 30 --budget-mib 4096 --output reports/managed-42
```

The harness opens the actual adaptive native manager, launches approved children, pumps shared cursor coordinates, records readiness, sampled resource totals, broker counters and P50/P95/P99, and requests bounded cooperative stop followed by forced cleanup only when necessary. Physically move the pointer during each run; no synthetic input is injected. A lack of gaze samples, non-shared rendering or any unconfirmed/forced exit is not a pass. A refused admission is a measured limit, not permission to bypass memory guards. This is **native-manager testing outside Pulse**, not Pulse installation/SDK acceptance or a direct measurement of DWM scanout or pointer latency. Windows may overlap the windows; the interactive visible/non-occluded layout and actual Pulse-managed stress still require separate manual acceptance. Keep this opt-in workload out of routine correctness CI.
