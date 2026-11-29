# Pulse Share — remaining development roadmap

Status recorded after connection candidate `e0f8eca` (2026-11-28).
This is the authoritative remaining plan. Preserve the existing P0–P5 history
in README.md; do not turn each bullet below into a separate delivery stage.
Prefer one coherent commit per stage, with separate corrective commits only
when CI, SDK contracts or real-host acceptance require them. All items marked
planned must be implemented or explicitly deferred with a documented reason.

## 1. Connection and device management

Connection candidate e0f8eca passed full CI (run 46030134070). Actual Pulse
host/two-computer acceptance is still outstanding.

- Native Zig UI, device inventory, explicit discovery and address selection.
- Eight-digit dynamic code, 60-second rotation, 180-second window, at most
  five attempts, CPace confirmation bound to TLS and both certificate
  identities; explicit bilateral consent, exclusive peer record creation,
  manual full-fingerprint fallback and revocation.
- Private code display/input, no codes in logs, argv, history or settings;
  pinned and bounded helper processes and locked dependencies with notices.
- LAN IPv4/IPv6, explicit numeric routed endpoints for Tailscale, ZeroTier,
  WireGuard, TCP passthrough (FRP/Nginx stream) and manual router port
  forwarding. Require a saved peer pin and explicit expected incoming TCP
  source for routed transfer. Dynamic pairing remains limited to admitted
  private/overlay addresses; public enrollment uses independently verified
  fingerprints. No automatic port mapping or firewall modifications.
- TLS 1.3 with X25519MLKEM768; verify negotiated group. ECDSA and CPace remain
  classical authentication; do not claim a fully post-quantum system.
- Existing shared CI: verify prior regressions, actual host dialogs, secrets
  not retained in ordinary state, cancellation, peer stores and real overlay
  or TCP passthrough before calling this stage accepted.

## 2. Complete file and content sharing (in development)

All sources feed the same authorized content/transfer service. Do not create
separate network protocols or bypass the integrity and resource admission
policy for clipboard, shelf or remote browsing.

### Unified sources and clipboard

- Independent user-controlled switches: clipboard sharing master, text,
  images, file/folder references, send, receive, automatic synchronization,
  Tray Shelf, remote directory access, and future Web access. All these
  optional switches default off; ordinary explicitly approved file sharing
  remains available. Expose switches in native settings when the relevant
  adapters are implemented. A master disable overrides subordinate choices.
  Turning off a feature stops new work and must cancel/drain automatic
  activity, without deleting previously committed files. Explicitly approved
  in-progress transfers must have a visible cancel action and defined drain
  behavior. Recheck current grants/flags before every new action.
- Separate per-peer auto-sync permission for each direction and content type.
  Clipboard file/folder references always require manual approval; do not
  automatically send a filesystem tree simply because clipboard changes.
  Feature switches alone never grant peer or filesystem authorization.


- Ordinary selected files and folders, clipboard content, clipboard files
  and folders, Pulse Tray Shelf entries through the existing optional SDK
  adapter, and authorized remote directory entries.
- Native Windows clipboard integration: Unicode plain text, lossless image
  data, and ordinary file paths (CF_HDROP). Text/image payloads use bounded
  typed byte records and the same authenticated transport and content digest
  checks; clipboard files/folders use the regular file manifest and queue.
- Explicit send and explicit receive-to-clipboard action by default. Optional
  per-trusted-device automatic clipboard synchronization is disabled by
  default and must be separately opt-in, with separate content type permissions,
  pause/disable, bounded payloads, deduplication and loop suppression. Do not
  silently overwrite a newer local clipboard value; do not persist clipboard
  content in history, logs, preferences or diagnostic dumps. Never automatically
  open received links, execute content or interpret clipboard data as commands.
- Snapshot only after an explicit action (or separately granted automatic
  sync). Copy borrowed data before returning; validate Unicode, type, size,
  image dimensions and decoding budget. Handle unavailable/busy clipboard
  without blocking the host UI. Never clear, move or delete originals based on
  CFSTR_PREFERREDDROPEFFECT or a remote receipt: treat cut as copy for Share.
- Virtual shell items without regular filesystem paths (archives, Outlook,
  phone items, delayed rendering) are not ordinary CF_HDROP files. Report
  unsupported items; materialization requires an explicit safe host-supported
  operation, bounded local storage and normal validation. No silent omission.

### Pulse Tray Shelf versus staging API (Pulse 1.0.62)

Share already negotiates `pulse.tray` V1 and `pulse.commands` V2 in
`extensions/share/main.zig`: subscribe, count usable items, dynamically
show/hide the command and explicitly read paths for desktop handoff.
Missing/in-flight entries are excluded. Installed handoff still needs a
retest (see acceptance.md); do not infer HOST PASS.

The SDK supports snapshot, collect, remove_item, clear, release_to_directory,
subscribe and unsubscribe on the UI thread. The active shared tray is exposed,
not a general API for all named shelves, rich content or native shelf widgets.
Receive-to-tray is a future opt-in delivery mode: publish and verify durable
local files before collecting with copy intent, and do not infer ownership or
delete files when entries are removed. Reuse the existing adapter and extract
shared code for actual consumers. See [Smart Shelf](../smart-shelf.md).

`pulse.staging` V1 is a separate host-owned temporary publication directory
with commit, status, cancellation and release. Use only after equivalent
integrity/no-overwrite/lifetime guarantees; join writers before commit/release,
track terminal outcome, and never equate commit acceptance with insertion into
the visible tray. Do not scan private Pulse state.

Contracts: [tray.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/tray.h),
[staging.h](https://github.com/jimmgreen/pulse/blob/edaa34117f76188801e9a90c741924fea31804e3/sdk/native/include/pulse/staging.h).

### Transfer, integrity and recovery

- Bounded multi-file/folder manifests with canonical relative names, sizes,
  content hashes, file identities, entry/byte limits, collision and path
  validation. Reject traversal, unsupported reparse entries and ambiguous
  Windows aliases. Preserve empty files and directories. Never trust a
  remote absolute pathname.
- SHA-256 per block and whole file, independent receiver verification before
  publication, exact length and offset checks, authenticated manifest
  binding, source identity and change detection. Existing native P1
  no-overwrite and independent verification remain required (or an equivalent
  reviewed replacement); no clipboard/shelf bypass. TLS provides channel
  integrity but does not replace end-to-end file verification.
- Resume only verified blocks matched to the same manifest, peer identity,
  source version and locally owned transaction. Persist bounded restart
  journal/bitmap, retransmit missing or corrupt blocks, recheck entire digest
  before commit. An uncertain commit needs reconciliation, not blind retry
  or deletion. Cancellation is not rollback.
- Persistent bounded queue and per-file receipts, progress, pause/cancel,
  restart recovery, retry budgets, history metadata and retention. Do not
  retain file contents, clipboard secrets or unbounded path logs. Distinguish
  local commit, peer acknowledgement and uncertain outcomes.

### Adaptive parallel transfer: global ceiling 32

- Configurable concurrency 1–32 with automatic mode as recommended default.
  This is a hard global active data-channel budget per device across all
  simultaneous incoming/outgoing transfers and sources, not 32 per file,
  per task or per peer. Coordinate scheduler, buffer and socket limits across
  all workers/processes; negotiated peer limit may be lower.
- Use bounded Go goroutine workers, not 32 fixed OS threads or 32 helper
  processes. Parallel files and large-file range/block transfer may share
  the same budget. Authenticate every data channel and bind it to the same
  approved peer, transaction, manifest and assigned block/range. No unpaired
  data-channel endpoint; reject duplicate, invalid and stale assignments.
- Keep verification block size independent from streaming I/O buffers.
  The existing 256 KiB streaming buffer is a starting point; choose larger
  logical blocks based on measurements. A fixed 32 x 8 MiB double-buffer
  approach would consume 512 MiB per endpoint before runtime overhead and
  is not acceptable under the current job budget. Use pooled bounded
  buffers/backpressure, bounded disk queues and explicit per-device memory,
  socket, file-handle, process and disk quota budgets. No unbounded preloading.
- Start conservatively, adjust by throughput, latency/retry rate, storage
  pressure, CPU/memory and peer capacity. Prefer low concurrency for HDDs
  and small files. More channels must be justified by real measurements;
  fall back to one on unsupported peers or resource pressure, without
  relaxing authentication or integrity. Do not claim 32x throughput.
- Validate at 1/2/4/8/16/32 channels, including mixed concurrent jobs,
  cancellation/drain, corrupt block retry, interruption/resume, memory
  ceilings, disk-full and no-overwrite behavior. Measure aggregate speed,
  CPU, peak/idle memory, handles, socket counts, disk I/O and repeated-run
  resource retention. Include HDD/SSD, Wi-Fi/LAN and overlay/proxy scenarios
  where actual equipment is available; report untested combinations.

### Remote directories and UI

- Opt-in per-peer grants for explicitly selected directory roots, default
  read-only, explicit upload authorization, quotas, revoke, paginated
  browsing and safe relative path resolution. No arbitrary remote paths,
  automatic drive exposure or executable launch.
- Native Pulse UI with source selection, device choice, clipboard controls,
  transfer queue/history, adaptive concurrency settings and observable
  partial/failed outcomes. Keep existing settings migration; no WebView.
- No OS-level mounting, virtual disk/VFS driver, SMB/WebDAV server, self-built
  VPN/relay/NAT traversal server, UPnP or automatic router mapping. Reuse
  external networking tools; keep directory access inside Pulse Share.

### Future independent clients and local self-hosted Web access

Architectural constraint for stage 2; independent desktop and Web clients
are follow-up options, not extra mandatory delivery stages.

- Extract reusable Share Core from Pulse-specific UI and process supervision.
  Keep Pulse SDK, Tray Shelf and OS clipboard/filesystem adapters outside
  the portable core. Use versioned bounded client interfaces and a single
  authoritative owner of device identities, grants, queues, transactions,
  resource budgets and the global 32-data-channel ceiling. Multiple frontends
  must not independently mutate the same store or start competing engines.
  Preserve current supervised plugin shutdown until a separately owned
  service lifecycle and authenticated local IPC are implemented and accepted.
- A future standalone native desktop client need not install Pulse or embed
  a browser. A future Web frontend is a locally hosted, optional service
  serving bundled static assets and a separate versioned HTTP(S) API. The
  browser must not directly speak the existing custom TLS/TCP wire protocol.
  Browser capabilities and permissions are distinct from native peer identity.
- No required cloud account, hosted Web service, external CDN, public relay,
  proprietary tunnel, telemetry, or internet dependency for local use.
  Users independently choose whether and how to reach their local service:
  LAN, private overlay, existing reverse proxy/tunnel, or manual router
  mapping. Do not provision, discover or modify those services or routes.
  No automatic external listener, firewall changes or UPnP.
- Web service is disabled by default; explicit start/stop, concrete loopback
  bind by default, operator-selected non-loopback binding only by explicit
  opt-in. Remote access is not implicitly trusted because it traverses a VPN,
  proxy or local address. Require HTTPS for non-loopback browser access,
  with operator-managed certificates or a deliberately configured trusted
  TLS-terminating proxy over a protected backend link. Reject insecure
  remote mode; local HTTP, if supported, is restricted to loopback with
  authenticated sessions. Do not claim end-to-end TLS through a terminating
  proxy; TCP passthrough and HTTPS termination are different deployments.
- Use separately designed browser enrollment/session authentication and
  authorization, short-lived revocable credentials, secure cookie/session
  policy, CSRF and Origin/Host validation (including DNS rebinding defenses),
  explicit allowed origins, no wildcard CORS, no trust from forwarded headers
  except explicitly configured trusted proxies. Never expose pairing secrets
  or session tokens in URLs, logs or history. Limit authentication attempts,
  sessions, request sizes, concurrency, timeouts, and disk quotas.
- Per-browser/session grants are least privilege; browsing is read-only by
  default and uploads require explicit authorization. Every request is
  authorized against a granted root or approved transaction, not a caller's
  arbitrary local path. Reuse manifests, SHA-256 block/whole-file checks,
  no-overwrite publication, cancellation, recovery and global resource
  scheduling. For browser uploads the authenticated session binds a manifest
  and content digest; do not imply that browsers have native TLS pin/PAKE
  capabilities or that a user-supplied hash alone authenticates a file.
  Browser download verification must be documented according to its actual
  capabilities. Do not expose native clipboard, shelf, device private keys,
  arbitrary filesystem access or command execution as a generic Web API.
- Local owner can see listener status/bind, authorized sessions, grants and
  active transfers, revoke access, stop accepting requests, cancel/drain
  tasks and shut down the Web service independently. Distinguish disabling
  new requests from cancelling active transfers and already committed files.
  No automatic execution, clipboard sync or file overwrite on Web access.
- Future acceptance must cover unauthorized requests, invalid Origin/Host,
  untrusted proxy headers, expired/revoked sessions, interrupted uploads,
  corruption, quotas, parallel clients, listener shutdown and no service
  listening by default. External connectivity is the user's responsibility;
  document supported configurations and limitations, not universal reachability.
  The current source candidate includes a standalone desktop and loopback Web server;
  external HTTPS/proxy deployment remains deferred.


## 3. Acceptance and release (planned)

- Physical two-PC tests on the supported Pulse host, local and routed
  transport, first pairing, revocation, clipboard and shelf (if the supported
  API is available), transfer integrity, grants and recovery.
- Stress/throughput and resource measurements, audit dependencies and
  identity/permission boundaries, fix host lifecycle and crash/cleanup
  defects, finish UI/localization and user/developer documentation.
- Pin reproducible artifacts and notices, verify all bundled members, use
  signed preview and existing release gates, promote the exact accepted
  candidate. No release secret in branch CI. No unsupported features
  advertised as implemented.

## CI and delivery rules

Reuse the existing Share-only scope for ordinary feature-branch changes;
keep relevant Zig/Go/Rust/native integration, new content/queue tests and
resource stress regression. Do not repeatedly run unrelated Companion/VCS
integration. Shared SDK/build/workflow changes, Share merge candidates,
main Share pushes and manual full checks retain full regression. A green CI
does not prove actual host, two-machine, security or performance acceptance.
Record PASS / FAIL / NOT RUN in [acceptance.md](acceptance.md).

### Stage 2 core candidate status

The host-independent Go sharecore package introduces canonical bounded batch
manifests, streaming block and whole-file SHA-256, one-engine adjustable
channel budget, a sample-driven adaptive policy, explicit durable block
receipts/revalidation, and a versioned lane protocol exercised over pinned
TLS in tests. It also defines deny-by-default optional content feature
admission. These are candidate implementation pieces, not yet a complete
native batch transfer. No public batch listener, directory publication,
clipboard capture, persisted UI switches, automatic synchronization, remote
browsing, standalone service or Web endpoint is enabled by this revision.
The adapter must enforce a single device-wide engine, actual authenticated
control-plane consent, connection admission, source handle/identity checks,
private spool ownership/quota, safe no-overwrite publisher and cleanup.
Do not bypass the existing single-file supervisor or advertise batch support
until those boundaries are integrated. CI and real-host acceptance remain
required; current tests do not establish throughput or crash durability.

### Bounded transfer scheduler candidate

The core now exposes a reliable ordered LaneStream contract independent of
TCP socket addresses, and a bounded missing-block scheduler. Each lane obtains
the existing shared engine budget before connecting; disjoint assignments use
only unverified blocks, retry known connectivity interruptions for at most five
rounds, and recheck durable receipts between rounds. Permanent failures stop
and drain the round. The adapter must reauthorize and authenticate each newly
opened stream; no automatic protocol downgrade or publication is allowed.
A successful scheduler result means locally verified blocks only, not a peer
acknowledgement or destination commit. QUIC remains a future optional backend;
no QUIC implementation, native batch listener or real-device acceptance is
claimed here. Native queue, single-owner service, control-plane approval and
safe directory publisher are still integration gates.

## Connection stage exit record

Existing native dynamic pairing, device list and explicit routed settings are
retained. The new TCP batch adapter connects the missing-block scheduler to
mutually pinned TLS 1.3 / X25519MLKEM768 streams with explicit numeric binding,
source admission and fresh local authorization before and after each handshake.
A transparent loopback TCP forward exercises interrupted authenticated lanes
and reconnect; an IPv6 loopback test and source/grant rejection cover the
adapter. These are regression candidates, not a public batch listener or a
Pulse host feature. A batch owner still must supply actual current grant/store
checks and bound inbound admission; this is part of stage 2 control-plane
integration. Existing single-file native commands keep their explicit
single-session semantics and never retry uncertain publication.

### QUIC feasibility and final network acceptance

The isolated QUIC probe at 27ef92b passed on Windows and Linux (Go 1.27.4,
quic-go v0.66.0): [CI run 46034841201](https://github.com/strangelion/pulse-extras/actions/runs/46034841201).
Actual UDP loopback negotiated TLS 1.3, X25519MLKEM768 and pulse-share-batch/2.
Verified-block resume after stream reset on a fresh connection, whole-file
SHA-256, and rejection of incompatible peer pins, classical-only exchange
and wrong ALPN passed. This is feasibility evidence, not production support.
Keep the standard-library production module unchanged; remove the isolated
probe and temporary CI workflow from the experimental branch. Preserve the
historical commit, run links and resolved dependency evidence for review.

Connection implementation baseline 72a207a passed
[CI run 46034445254](https://github.com/strangelion/pulse-extras/actions/runs/46034445254).
Proceed to stage 2 without blocking on physical or third-party network
acceptance. Actual native batch queue integration remains in stage 2.
TCP remains the only production data transport. Optional QUIC integration
requires reviewed, locked offline dependencies, resource accounting,
stream cancellation/lifecycle and explicit endpoint/migration policy; do
not silently downgrade authentication or advertise unimplemented support.

Move the dedicated network compatibility and adverse-network acceptance to
stage 3. Use isolated Linux CI network namespaces, virtual links, NAT,
routing and netem where available; exercise actual temporary WireGuard,
Tailscale/Headscale, ZeroTier, FRP and Nginx Stream instances where feasible,
with pinned versions and no personal accounts or production credentials.
Test both address families, TCP and optional QUIC if integrated, loss,
delay, MTU, UDP blocking, interruption and recovery using representative
scenarios rather than a Cartesian matrix. Run the heavy suite manually or
at release acceptance, not on every unrelated feature push. Record PASS,
FAIL, SKIP, ENVIRONMENT_ERROR or NOT_RUN with evidence and reasons.
Linux CI does not certify Windows virtual adapter drivers, actual external
routing or physical Pulse behavior. Manual acceptance focuses on the native
host, ordinary two-device LAN and Windows lifecycle/filesystem behavior;
do not require the user to install every overlay or proxy application.
No stable publication until the agreed final acceptance gates pass.

## Stage 2 candidate update: explicit QUIC and content foundations

The production LAN module now pins quic-go v0.66.0 and the exact module
checksums collected by the successful probe. CI downloads/verifies the
locked modules, then tests/builds offline in readonly mode and stages a
separate Go dependency license inventory. QUIC is an explicit single-file
native send/receive choice (including routed numeric endpoints), using the
existing native commit and per-offer approval. No 0-RTT, automatic discovery,
protocol fallback or migration within a session. The source tuple is pinned
at packet admission; QUIC uses a distinct ALPN and bounded receive windows.
The previous QUIC-only experiment remains retired. Matching CI and final
network/host acceptance are required; no native batch-over-QUIC support yet.

The portable core adds bounded explicit DFS source scanning, parent-first
manifests and source identity checks, and local destination capability policy.
Clipboard receive destinations are ask, system clipboard, local folder or
host Tray Shelf when a real shelf-write API exists. For clipboard file
references, validate and publish actual files first; never place remote paths
or short-lived spool paths into the clipboard. A host staging commit is not
Tray Shelf insertion. Users may manually import received clipboard files into
Pulse's own shelf where available. No implicit clipboard overwrite, sync or
shelf insertion. Text/image shelf insertion would need explicit file conversion
and an appropriate supported host interface. The current capability policy
is not a clipboard implementation.

Stage 2 remains incomplete: native batch control plane and multi-file
publisher, persisted queue/recovery and global engine ownership, adaptive
parallel lanes over TCP/QUIC, clipboard adapters/settings, remote directory
grants/browsing and full UI remain outstanding. This historical checkpoint predates the 1.0.62 tray SDK review. Grouping remains unchanged; no separate acceptance phase.


## Stage 2 integrated candidate (batch, clipboard and read-only directory sessions)

- Explicit native batch commands use approved canonical manifests, negotiated
  1–32 lane ceilings (0 selects measured adaptive admission), authenticated
  TCP data connections or multiplexed QUIC streams, verified block receipts,
  full-file revalidation, and the existing native no-overwrite file publisher.
  Directory trees are assembled in a fresh private same-volume directory and
  moved without replacement only after all entries pass. Interrupted publication
  is uncertain, not automatically retried. Explicit local resume checks peer,
  manifest and receipts. Full connection loss requires restarting both ends;
  the scheduler retries interrupted lanes within the live control session.
- UI exposes selected multi-root batches (up to 64 roots and a bounded 2048-byte
  packed selection), transport, channels, resume path and manual clipboard
  type/delivery. Existing single-file wire protocol is unchanged. Managed
  send/receive uses a same-user global mutex; unmanaged developer CLI is not
  covered by this lock. One active host task remains the panel rule.
  Published payloads are removed while receipts remain for read-only recovery
  history; no automatic destructive cleanup. Settings v3 migrates v1/v2 and
  stores non-secret transport, channel and clipboard preferences, not a grant
  or a resume path.
- Clipboard text, uncompressed 24/32-bit CF_DIB image (normalized to BMP) and
  CF_HDROP file/folder references are explicit manual actions. Receiver must
  enable clipboard reception separately, approve the offer and choose folder
  or clipboard, optionally restrict reception to one type. Clipboard delivery
  checks local sequence before replacement; a changed or busy clipboard fails
  closed. File references refer only to actual published local files. Text/image
  payload is not printed. Clipboard replacement uses Windows EmptyClipboard
  and SetClipboardData and cannot promise rollback if the latter fails.
  Other image formats, continuous automatic sync, persistent per-peer automatic
  grants and host Tray Shelf insertion are not enabled.
- Explicit read-only directory offer to a saved peer exposes only the selected
  manifest. The receiving user may list a 20-entry page or choose an exact
  offered entry/subtree (or entire manifest) for verified download. No arbitrary
  server path, automatic root exposure or remote mutation. An upload remains a
  separate manually approved ordinary batch to an operator-selected destination.
  Long-lived multi-root directory service and persistent remote grants are not
  implemented. Native tests and physical acceptance still required.

This candidate is not complete stage-2 acceptance: durable receipts are not a
multi-job persistent queue; background clipboard synchronization and persistent
remote-directory grant/service management remain open. This historical checkpoint predates the 1.0.62 tray integration; see the updated SDK section above.


## Stage 2 remaining functional candidates

Supersedes earlier notes on the missing queue, automatic clipboard and
long-lived directory service: the managed native panel now exposes a durable
outgoing batch queue (bounded, serial, explicit run, uncertain state never
automatically replayed), opt-in one-way clipboard change synchronization
(text/image only), and a repeatable read-only directory listener (one root,
saved peer and fixed port, no remote mutation). These active services stop
with the owning task; no auto-start, concurrent service multiplexing or
persistent unattended grant. The original 32-channel ownership rule remains.

The historical portable shelf adapter remains unavailable; the native 1.0.62 read/subscribe path now exists. Explicit insertion and verified ownership/lifetime behavior are follow-up work.

Implementation and relevant CI must be verified before closing stage 2.
Final-stage physical, stress, overlay and security acceptance remains pending.


## Stage 3 acceptance candidate

One dedicated isolated network suite covers routed IPv4/IPv6, NAT,
adverse network, interruption/resume, blocked UDP, real WireGuard,
Nginx Stream, FRP and EasyTier private direct-tunnel tests, plus
1–32-channel end-to-end timing and resource metrics. Separate the
vendor-specific unprovisioned Tailscale/Headscale, ZeroTier and EasyTier
relay/no-TUN cases as NOT_RUN; do not equate generic routing to tested
vendor support. Review grant checks at data-block boundaries and bound
aggregate selection metadata before retaining additional roots.
The physical host checklist and synthetic tree verification remain the
final user-facing acceptance entry. New shelf write/sync remains deferred; existing read/handoff is in H16. No release
or stage completion claim before the matching required results.

## First-batch security foundation

Share adds explicit scoped DPAPI HTTPS Basic save/use/delete. The shared `shared/security/go` module provides bounded ML-DSA-65 sign/verify and key seed import/export using pinned Go 1.27.4 standard library only; it does not authorize peers. Existing ECDSA identity format and CPace protocol stay unchanged until a separately versioned and downgrade-resistant migration (re-pair or explicit independently verified trust transition) is implemented and tested. Read-only WebDAV directory selection and SFTP/FTPS protocol adapters remain open; do not imply support from credential storage alone.

WebDAV directory candidate: bounded explicit Depth: 1 read-only enumeration with session/saved Basic authentication and safe direct-child validation; no recursive download or automatic traversal. SFTP/FTPS, full native picker, and ML-DSA trust migration remain open. Regression includes malformed/oversized/deep XML and origin/path rejection; native and real server acceptance are separate.

First-batch implementation candidate: shared ML-DSA-65 TLS identity now used by new stores, with explicit separate-store re-pairing for migration and no classical fallback in PQ mode. Legacy stores are unchanged. SFTP and explicit FTPS single-file source adapters share verified snapshots and DPAPI scope; WebDAV adds bounded folder snapshots and native page selection. CI, external real-server interoperability and physical host acceptance must be recorded before calling the batch accepted. Full SFTP/FTPS directory browsing and public-write destinations are not claimed.

## Second-batch candidate: service admission and duplex control

Implement explicit PSC5 duplex text/image sessions over the existing pinned TCP/QUIC control link; retain PSC4 one-way wire mode without fallback. Alternate send/receive rounds, one bounded payload at a time, compare sequence before write, suppress received sequence/digest echoes, stop on conflicting local edit. Both local operators approve. Reuse existing managed worker and device pin checks. Directory listener admits up to eight disjoint ordinary fixed-local directory roots, distinct case-insensitive top-level names, aggregate manifest limits and root identity revalidation. A shared long-lived grant watcher cancels idle listeners/sync on peer or root revocation; active frame/block checks remain mandatory. Current service owner is still exclusive per Windows user. This candidate does not claim persistent scoped grants, concurrent service multiplexing, authenticated local IPC or Web HTTP API. Those require a device-wide owner with shared fixed lane admission, per-transaction ceilings, a bounded service registry, independent cancellation and authorization at each operation; do not enable multiple workers or weaken the existing mutex as a shortcut. Native standalone and Pulse launch share current desktop implementation. Web and independent background operation are pending. This checkpoint predates the native tray adapter review; see the updated SDK section. Matching CI and physical acceptance remain required.

## Second-batch owner and browser workspace candidate

Implemented DPAPI purpose-bound service grants with explicit names, expiration, exact saved device and local identity pins, stable Windows volume/file directory identity and immutable scope. Start independently, revoke via record removal or expiry, and recheck live grants during idle and active operations. Standalone foreground owner holds the existing managed per-user mutex and admits up to four named services with fixed aggregate reservation of 32 lanes. Directory, clipboard, and local web services share admission; no parallel unmanaged worker shortcut. Authenticated numeric loopback IPC exposes status/start/stop only for saved grants. Web uses a separate listener/token and a small embedded responsive client, bounded catalog, verified read/write snapshots, explicit private inbox and no overwrite. No third-party front-end assets. Native GUI IPC status/start/stop and scoped browser management of pre-approved LAN outbox jobs have been added in the follow-up; native direct mode remains mutually exclusive with the owner. The web login uses a two-minute, five-attempt, one-time eight-digit code exchanged for a 256-bit in-memory bearer. Queue grants bind immutable records and peer pins, reserve lanes from the same owner and stop/drain when the web service ends. Foreground owner launch and grant authoring remain CLI operations; browser cannot create arbitrary LAN jobs. Remote proxy/TLS deployment and physical browser/native/device interoperability are pending. Do not label second-batch acceptance complete until matching CI and physical evidence pass.

## Final-stage entry baseline

The second-batch regression #464 passed at `d016e79ab1673920fd68eb1b54d701c8b935ec51` (all six jobs). Feature freeze: prioritize release-blocking security and reliability defects, not unrelated features. Refresh the isolated network acceptance on the current candidate and extend the race run to cover duplex clipboard, grant lifecycle, service reservation/drain, one-time web enrollment, queue scope, WebDAV trees and SFTP/FTPS fixtures. The Linux race run cannot replace Windows DPAPI, ACL, clipboard and native UI verification. The physical checklist now includes H17–H23 for the new features. Remaining work: native memory safety and dependency review, service/IPC/browser authorization and file publication audit, network/overlay and resource measurements, matching package digest and real-device evidence. New tray write/sync and remote proxy/TLS are explicitly outside the current release candidate scope; existing tray read/handoff must be retested; external implementations are not assumed tested. Final release readiness remains pending evidence.

Final-stage network #6: race audit passed, but netem QUIC failed with sender-read progress at 8388731 bytes and receiver durable progress at only 123 bytes. The receiver exhausted its 150-second session. Correct the lane's fixed 30-second whole-block deadline to per-I/O rolling idle deadlines capped by a two-minute block deadline and the original session context. Keep the 4 MiB digest/receipt boundary and five-round retry budget unchanged. The new deterministic deadline tests and repeated real netem runs are required to establish the fix; do not infer success from sender-read progress alone.
