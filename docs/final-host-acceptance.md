# Final consolidated installed acceptance / 最终集中实机验收

Owner decision 2026-11-26: proceed with development after code/CI gates;
do not request separate local installation for each small milestone. This
register is the entry point for the final installed round; the detailed
feature runbooks remain authoritative. No row is HOST PASS without exact
artifact and observed result.

## Before testing

- Build final affected versions with pinned Zig and SDK; run full regression
  on exact code SHA. Generate and verify official packages. Record SHA-256,
  manifest, host build, SDK/API evidence, Windows build and hardware.
- Trigger the [Extension release workflow](release.md#3a-one-manually-dispatched-workflow)
  for the final preview. Download the released package, check its digest,
  and install it manually for the combined acceptance round.
- Use isolated profile/store. Never disable security software, modify the
  daily profile, or reuse test data across incompatible versions without
  backup. Do not publish or sign stable without separate permission.
- Record PASS/FAIL/NOT RUN/UNSUPPORTED by case, including reproducible steps
  and redacted evidence. Owner-accepted implementation is not a measured pass.

## Combined matrix

| Group | Required cases | Current status |
| --- | --- | --- |
| VCS P2A | All onboarding, settings, Git/JJ/SVN, denial/cancellation, native menu/locale/DPI | Code CI pass 4d53927; HOST DEFERRED |
| VCS P2B | Saved projects migration, search/favorites/relink, routing, provider switching, durable grants and individual/all revoke, stale cache, restart and concurrent instances | 147449b full code CI passed; DEV COMPLETE / HOST DEFERRED |
| VCS P3A–P3C | File/history/diff across Git, Jujutsu, SVN and Mercurial, forge/client integrations, offline behavior and local consent scope | Consolidated full CI passed at [99f3c8b](https://github.com/strangelion/pulse-extras/actions/runs/45945212493), DEV COMPLETE / HOST DEFERRED. Live external handoff and HTTP remain unverified. |
| Companion ordinary functionality | Import/download, library, market, runtime, profiles, menu, recovery and lifecycle | Owner-accepted development complete; final host smoke deferred |
| Companion performance | Representative 3–5 visible pets, normal interaction and cleanup; larger count ramps and detailed resource benchmarks optional | NOT RUN (representative); OPTIONAL (extreme) |
| Companion long-running | Normal use, hide/show and unload; longer dedicated soak and detailed benchmarks optional | NOT RUN (representative); OPTIONAL (extended) |
| Companion images | Verify 1.0.61 public/local SDK exact layout, supported image type, loading, thumbnails/fallback, DPI, memory and rejection | DEFERRED SDK review |
| Both packages | Install/enable/disable/restart, upgrade/rollback/uninstall, coexistence, cancel/close/exit; no orphan tasks/processes or private data corruption | HOST DEFERRED |

Do not force 1024 real pets when CPU, GPU, memory, handles, responsiveness or
cleanup thresholds fail. Record last safe count and failure reason instead of
fabricating a pass. See [Companion matrix](companion-manager.md#d2-real-host-functional-acceptance-matrix),
[VCS matrix](vcs-acceptance-runbook.md#stage-specific-installed-acceptance-register-mandatory-current-status)
and [release](release.md).

P3B bb362dd / 45930749443 failed VCS settings compilation on both OSes;
Companion desktop lane was blocked by the same production build error.
Consolidated compile repair, local summary dashboard and Windows ABI fixture
require exact full CI. Live client/HTTP and installed UI: NOT RUN.

P3B supported-scope full CI passed 2d08926 / 45932279549; installed/live client/API HOST DEFERRED. P3C Mercurial candidate includes required pinned real fixtures and provider-scoped grants; exact full CI and installed acceptance pending. Unsupported formats, subrepositories, authenticated API and other providers remain explicit limitations.

P3C d06abe8 / 45934907652: Windows Hg missing python312.dll, shared Zig
environment test API compile error. Private CI runtime and test repair
pending exact full CI; installed user runtime/host acceptance NOT RUN.

Consolidated four-provider read-only CI passed at
[99f3c8b / 45945212493](https://github.com/strangelion/pulse-extras/actions/runs/45945212493).
Final installed VCS and Companion D cases remain HOST DEFERRED. The updated
preview release is pending.

## 2026-11-28 candidate owner report

[Release workflow 46159476532](https://github.com/strangelion/pulse-extras/actions/runs/46159476532), source `857f9315af6552e3976c66d3445d39fee4dc5064`: CI, package and candidate signing workflow succeeded. Owner reports VCS settings cannot open (HOST FAIL for this case); Companion and Share have no reported problems in the performed smoke checks (owner-reported smoke OK, exact individual cases and installed package/host hashes not supplied). Do not infer full HOST PASS or physical two-device acceptance. Retest VCS settings after the correction; other already exercised unaffected paths need not be repeated solely for the artifact-action migration. Mandatory real-host acceptance focuses on representative integration/user workflows; automated boundary cases remain CI scope. Large-count visible/hidden ramps and dedicated long-duration performance benchmarks are OPTIONAL, not routine release blockers or proof of capacity. Record exact case evidence and any remaining NOT RUN items before stable publication.

### Reuse of accepted evidence

Stable promotion can use an exact signed numeric or prerelease candidate from the release workflow. Only Markdown documentation differences under docs/ between its ancestor commit and the promotion checkout are automatically admitted. Keep the original tested SHA and package/signature hashes; prior unaffected individual host case evidence remains reusable, but code/SDK/dependency/workflow changes require a fresh candidate and affected-case retest. No full redundant manual matrix for unchanged functions; do not attest to unperformed cases.

### 2026-11-29 targeted owner retest

Run `46164665185` / `cbbbfa4d4c2afbe10186af106ab9c7aad8822888` passed CI/signing; owner reports VCS settings still cannot open and Share host context-menu tab cannot open. VCS empty project state used `detail`, which the pinned host rejects for `emptyState` (use `message`). Share host configuration tab is distinct from the desktop app and its actual file-menu command; status remains unresolved pending installed-host evidence. Screenshot showed unsigned local installation; exact installed package hashes and signature state not independently verified. Do not promote this run as fully accepted.

Share follow-up: owner screenshot shows the host menu configuration under Common Settings and an intentionally hidden empty-tray command. Add a distinct native Share settings page so the host can expose both tabs, with a standalone launch button and tray state/diagnostics. Keep dynamic hiding. Targeted real-host verification remains pending.

### 2026-11-29 second targeted owner retest

CI #435 and release run 46212199109 passed at c9f3fb1. Owner reports Share context-menu configuration opens (targeted owner PASS) and Send Tray appears with staged items (targeted owner PASS), but its desktop send selection is empty (HOST FAIL). VCS menu/settings still fail to open (HOST FAIL). Exact installed hashes not supplied. The VCS main panel also used button role instead of kind, which can prevent activation; Share handoff rejected extended local drive paths and silently fell back to empty selections. Corrections require CI and targeted host retest; do not infer the precise Share failing path without host evidence.

### 2026-11-29 consolidated UI recovery and CI repair

CI #436 failed in Share production adapter compilation due to a catch-expression slice type inference error. The consolidated correction keeps a valid VCS settings page if main-panel startup fails and ownership has fully drained; an explicit menu retry may recover the panel. Retained resources still block activation. The Windows C ABI loader now invokes the actual pinned upstream UI converter/parser, in addition to its existing lifecycle mock. Opt-in ABI_PROBE_LOG records structural UI diagnostics before cleanup. The real installed host and full preview/review state coverage still require separate evidence. Share and VCS remain HOST FAIL for handoff and menu opening until retested; no Companion retest required for these changes.

### 2026-11-29 VCS 1.0.62 focused reproduction

The focused VCS run uses the installed 1.0.62 AppRuntime binary and a
fresh store and profile. The reproduction and case-by-case acceptance
expectations live in the
[VCS runbook](vcs-acceptance-runbook.md#pulse-1062-vcs-startup-project-links-and-sidebar).
CI #438 remains the prior code baseline. This pass does not extend
Companion or Share acceptance.

### Smart Shelf first signed preview

HOST DEFERRED. Apply the [Smart Shelf acceptance matrix](../extensions/smart-shelf/ACCEPTANCE.md) and the Share/VCS peer coexistence cases to the exact installed candidate. Confirm actual Pulse version, candidate SHA-256, worker digest and explicit action approval, consent recovery, Lua isolation, native UI, VFS and uninstall. Do not infer installed acceptance from official archive verification or signature checks.

### Smart Shelf rendering and native-window retest

Windows build 26300, Intel Iris Xe (32.0.101.7092), one active physical
display at 144 DPI, installed Pulse 1.0.62 build
`20261128T024817Z-622E8FF2`. Tested in an isolated extension store with
the unsigned development archive
`68847fdc758f06f440098124bfe7e6f267d693c6d06689f1f9110c164640b3fd`.
The installed process loaded the DLL with SHA-256
`193247e9528a4fe3f9454bf3c28c03afc4a407ac7cb275a47d43d3d3a3ef234d`.

| Case | Result |
| --- | --- |
| GPU lens and interop on Intel Iris Xe | Hardware fixture PASS. Same-adapter BGRA8 copy, keyed mutex transfer, distortion, shared session budget, advancing capture generation, expired or displaced frame rejection, and close with pending work. Hidden DirectComposition present succeeded. |
| Native Acrylic, Mica and Mica Alt corners | HOST PASS. The compositor used the requested native window types. All four corners for each material followed a controlled red/blue background. The popup Acrylic foreground stayed flat in this candidate. The follow-up below retests Desktop Acrylic with an overlapped frame. |
| Liquid Glass consent and fallback | HOST PASS for explicit consent, safe fallback, and revocation. In this initial candidate, live refraction was blocked by the whole-frame rejection for `ProtectedContentMaskedOut` (`0x80070510`). See the DXGI follow-up for the result with sanitized fresh frames. A metadata-only DXGI probe opened the same display successfully and reported protected frames. |
| Native island and settings | Targeted Win32 cases passed. The earlier installed manager build opened one movable window from the directory menu and reopened it in the same directory after close. The final installed renderer did not rerun unrelated UI cases. Physical drag, side-button hardware, multi-monitor, multi-DPI, device-loss, and installed performance and resource budgets remain open. |

The system corner test covers the 150% display used in this run. The GPU
fixture does not establish live Vulkan refraction in Pulse. Signed package
lifecycle and the remaining mandatory installed checks are required before
merging this branch.

#### Desktop Acrylic frame follow-up

On the same Pulse 1.0.62 and Windows build 26300 setup, an active bare
`WS_POPUP` stayed at RGB `#545454` over both matte colors in the Win32
probe. The Acrylic island now uses an overlapped window with a full
client area. Windows still owns its four outer corners. In the installed
native-window test all four corners tracked the red/blue matte and both
interior points changed. A split dark/light matte produced six
intermediate samples across the edge, confirming visible background blur
while the Acrylic island was active.

This test loaded DLL SHA-256
`421df62332fc7b5a5c0c1b806d99436fd091edb43b289c77f75496433affa9e1`
from unsigned development archive
`edd0983489068811525202743f64da05aead912b40eb1ed2401cb0004ae5f794`.
The targeted Win32 fixture checks the overlapped style, full client area,
and native corner ownership. The inactive island showed the system's solid
fallback in the controlled comparison.

#### DXGI masked-frame follow-up

The previously rejected DXGI frame already had its protected pixels blacked
out. The controlled DXGI fixture kept an unrelated protected tile black
and returned the background pixels underneath an excluded window. The
renderer can now use the sanitized crop from a fresh desktop present in
D3D11. It discards earlier cached and in-flight results whenever DXGI reports
a mask. A pointer-only event cannot admit a masked frame.

Pulse 1.0.62 loaded DLL SHA-256
`a5af04dc68b7b5599cd34959f711189f453a9910b2db8b3f136aa5f7cd4093b4`
from unsigned development archive
`2973a700f51dfc9f853fbc907fcfb2ec0a6240b11e453ff78301125f822e3e23`.
The moving test backdrop produced D3D11 lens presentations (code 5), with
`LiquidMasked.v1=1`, no render error, and display affinity `0x11`.
When no fresh frame was available, the island showed Solid
(`DXGI_ERROR_WAIT_TIMEOUT`). Revocation cleared the consent and mask and
returned to Solid. Monitor capture via `CreateForMonitor` was denied on this
machine. The installed fix uses DXGI and does not require a system picker.

The masked live path intentionally uses D3D11. This run does not establish
installed Vulkan presentation on an unmasked desktop, physical multi-monitor
coverage, or installed performance and resource budgets.

#### D3D11 drag motion and installed Vulkan retest

On the same isolated Pulse 1.0.62 and Intel Iris Xe host, the physical
Vulkan fixture passed compute and same-adapter BGRA8 interop, including
advancing frame generations and a hidden DirectComposition commit.
Installed Vulkan remains blocked on this desktop. Sampling with a full
controlled matte produced only D3D11 lens output while consent was active.
The separate DXGI metadata probe saw zero masked frames before and after
consent, and 66 masked frames during the capture interval.

The installed motion candidate uses client hit testing for the island,
keeps the initial fade across missed samples, and accelerates adaptive
capture on moving crop misses. An attempted update without a fresh desktop
frame keeps the image invalid. The native test exercises capture and move
after a successful client hit.

In a 72-step native input replay at 144 DPI, the liquid island reached all
72 requested positions within the 28 ms deadline. The position P95 was
15.2 ms. The prepared D3D11 crop matched 44 positions within the deadline,
with a P95 of 19.5 ms among those matched samples. This records matching
crop and presenter state, with monitor scanout timing outside the sample.
The solid control reached all 72 positions with a P95 of 17.2 ms. The
liquid lens used a single fade epoch throughout the replay.

The installed unsigned development archive had SHA-256
`7ce5eefdb8b13fb98d9c7f80b3134affec964daa3a9ca98add7a1cf6a2751f14`
and the loaded extension DLL had SHA-256
`6f30c4cadd3ce3803b159218a055550a4314a416c24eb9b80aedc94d112e130e`.
