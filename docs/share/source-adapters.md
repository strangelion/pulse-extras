# Share source adapters

## Scope and invariants

Source admission is read-only and explicitly user-selected. It does not change destination publication, private DACLs, peer pairing or transfer authorization. No remote peer supplies a local path, credentials or a mount command. Ordinary mounted drives and UNC use the existing Windows user session. Unknown volume types, unstable identity, reparse points, ambiguous names and unsupported file types fail closed. Existing manifest bounds, block hashing, cancellation and verified commits apply to every source.

## Adapter contract

- Enumerate bounded entries with stable provider-scoped identity, length, version and capabilities; do not serialize credentials or source addresses into wire manifests.
- Open a read-only stream or random-access reader; enforce limits, cancellation and deadlines, report the actual error, verify version/identity before reopening and hash the bytes used for transfer.
- For providers without stable random access, materialize into a private fixed-local spool only after explicit consent, size/quota/free-space checks and cancellation support. Seal and verify the complete snapshot; remove incomplete staging on cancellation; never silently substitute stale data.
- Use the same manifest and TCP/QUIC engine for all sources. Do not enable remote browsing or writing as a consequence of source admission. Receiving to external destinations requires a separate transactional publication design.

## Compatibility plan

| Source | Current / next |
| --- | --- |
| Fixed, removable, optical, RAM and mounted virtual drives | Explicit source admission; real-device tests pending |
| SMB mapped drive / UNC | Explicit source admission through Windows; no independent SMB login; real-server tests pending |
| Mounted WebDAV / SFTP / FTP | Conditional on ordinary readable files and stable IDs; no guarantee |
| Pulse VFS | Investigate consumer-side materialization API; provider registration/extract callbacks alone are not a consumer API |
| Direct HTTPS/WebDAV GET | Implemented anonymous or explicit session/saved Basic authenticated single-file GET via verified TLS and bounded private snapshot; bounded read-only directory enumeration and folder snapshots |
| Direct SFTP, FTPS | Explicit authenticated single-file snapshots; SFTP host key pin required, FTPS explicit TLS and protected same-host data channel; real-server acceptance pending |
| Direct FTP | Not enabled; plaintext protocol compatibility only after explicit informed opt-in and separate policy |
| MTP / cloud placeholder | Planned provider-specific materialization; do not follow arbitrary reparse points |

## Acceptance

Test ordinary and extended paths, Unicode, long paths, multiple sources, removable media unplug/reinsert and same-drive-letter replacement, SMB share disconnect/reconnect and file mutation, read-only optical source, RAM disk, mounted virtual provider without stable file identity, UNC namespace rejection, quota exhaustion and cancellation. No silent omission, automatic credential forwarding, unbounded retries or claims of successful publication without peer acknowledgement. Network filesystem calls may block in the OS; the existing supervised worker cancellation is not a guarantee that every underlying I/O call immediately returns. Keep unsupported providers explicit until a real-host test confirms compatibility.

## HTTPS/WebDAV first adapter

The desktop Send > More sending methods > Remote file source entry uses the current paired device, private spool and configured batch transport. The worker supports a single anonymous HTTPS file GET, including a WebDAV server exposing a directly readable file URL. The file GET path never issues PROPFIND, PUT or DELETE, follows redirects, accepts URL credentials/query/fragment, disables TLS verification, or sends a peer-supplied URL. The address is entered explicitly and passed in a local process argument; never enter passwords, tokens or signed URLs (even in path segments). No URL or remote response is recorded in worker errors. A known uncompressed length up to 4 GiB is required. A fixed 64 MiB free-space reserve and private spool audit precede allocation. An exclusive Windows delete-on-close handle holds the complete verified snapshot, also released on worker termination; no persistent download queue or retry is created. HTTPS download has bounded connect, header and overall timeouts, cancellation, and no implicit proxy. The receiver must select batch mode and matching TCP/QUIC. The separate explicit directory-list action is described below.

## HTTPS Basic authentication and explicit saved credentials

The remote file form accepts an optional username/password pair (128 UTF-8 bytes each). The password control is masked; both inputs are cleared when starting the task. No credentials are passed in process arguments, URLs, environment, preferences, diagnostics, or wire manifests. Only the managed child can request a single hex-encoded private stdin frame after local confirmation; the worker validates both halves, sets the HTTPS Authorization header, never follows redirects and clears owned credential buffers when done. This is a limited Basic-auth implementation, not OAuth, token URLs, NTLM, integrated Windows authentication or a remote directory listing client. Go/OS internal copies cannot be guaranteed securely erased. SFTP and explicit FTPS reuse the same managed input and scoped credential store; no insecure fallback.

Remote Basic credentials can now be explicitly saved/replaced after a successful verified HTTPS snapshot, selected for a later fetch, or deleted locally with separate confirmation. The default send remains session-only. Scope is HTTPS canonical ASCII hostname or IP, numeric port, exact decoded parent directory and exact UTF-8 account; the DPAPI purpose and protected record bind the scope. No credential is passed in command arguments or preferences. Only the protected Share device-store directory holds bounded encrypted records; no automatic lookup, fallback, credential list in logs, or cross-product reuse. Delete needs no peer or network. Replace uses a same-directory sealed temporary file and rename, not a promise of power-fail durability. SFTP and explicit FTPS are now separate protocol scopes. SFTP also binds the exact verified host key pin.

## Read-only WebDAV directory discovery

The native Send panel offers explicit session/anonymous or saved-credential listing of a locally entered HTTPS collection URL ending in slash. It sends a single Depth: 1 PROPFIND requesting DAV:resourcetype, never follows redirects, never writes or deletes remote content, and does not require a paired device or a spool. Saved credentials use the exact collection scope matching existing file GET credentials. XML is capped at 256 KiB, 16 levels, 32768 tokens, 128 children, and validated before decoding into typed records; DTD and custom processing instructions are rejected. Every returned href must be a same-origin absolute URI or absolute path identifying the requested collection or a single direct, valid child; malformed, duplicate, off-origin or deeper entries reject the complete result. Unsupported encodings are rejected. Up to ten escaped relative child names fit a 2600-byte page budget, with a next offset; the listing deadline is 45 seconds; filenames cannot become worker commands or prompts. The user selects a current-page child by index, then explicitly invokes file GET or another listing. The separate WebDAV folder send action below handles recursive snapshots. No directory metadata or credentials in persistent logs. Real server and native-host acceptance pending.

Parser fuzz target: from `shared/share/lan`, `go test -run '^$' -fuzz '^FuzzWebDAVResponse$' -fuzztime=30s -parallel=2`. Normal Go regression runs its seed corpus; extended mutation fuzzing is separate. These limits reduce resource exhaustion and malformed-input risk, not a proof of absence of native memory corruption. The existing managed helper process/job memory limits, verified image digests, and ReleaseSafe/stack gates remain unchanged.

## First-batch integrated candidate

- SFTP single-file GET uses pinned github.com/pkg/sftp v1.13.13 and golang.org/x/crypto/ssh, with password-only authentication and mandatory independently verified 64-hex SHA-256 SSH public-key fingerprint. No TOFU, shell execution, agent forwarding, symlink file admission or automatic fallback. Before/after size and time checks on opened file plus content hashes; not an atomic remote filesystem snapshot. Host key changes require an explicit new pin and credential scope.
- FTPS single-file GET uses pinned github.com/jlaffaye/ftp v0.2.4. ftps:// means explicit AUTH TLS on default port 21, not plaintext FTP or implicit port 990. Verified TLS 1.2+ with system roots, PBSZ 0 and PROT P required; passive data connections use the control connection's numeric peer, a verified TLS data channel and no server-supplied alternate host. Control stream budget 1 MiB, bounded dial/overall deadlines and verified completion before publishing. No writes, login fallback or debug output.
- Both use the same bounded private snapshot and manifest/receipt path as HTTPS, max 4 GiB per file. Scope credentials by protocol, canonical endpoint, exact directory/account and SSH host key when applicable. Existing HTTPS scope hashes and ciphertext remain compatible. Go module dependencies and notices are checked in offline CI after checksum-verified download.
- Explicit WebDAV folder sends use Depth:1 listing per visited collection, locally constructed direct-child URLs, max depth 8, max 128 aggregate entries, max 4 GiB aggregate file data, 30-minute task timeout, and bounded private delete-on-close handles; no partial manifest is offered. Parent-first verified manifest including empty directories. Saved root credentials may be used for descendants only after separate subtree consent. This is a verified sequence of snapshots, not a server-atomic snapshot. No remote modification.
- Native UI adds current-page child selection and explicit folder-send operations; no peer-provided URLs or automatic fetch from results. Real external server interoperability, UI acceptance, and dependency/security scan evidence remain required.

The first-batch regression includes synthetic loopback SSH/SFTP and explicit TLS FTP fixtures, authenticated read-only snapshots, wrong SSH pin and FTPS protected-data refusal, plus a bounded Linux WebDAV fuzz smoke. These are candidate tests, not recorded pass results until the matching CI completes.
