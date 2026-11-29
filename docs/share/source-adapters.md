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
| Direct HTTPS/WebDAV GET | Implemented anonymous or session-only Basic authenticated single-file GET via verified TLS and bounded private snapshot; directory enumeration pending |
| Direct SFTP, FTPS | Planned opt-in adapters; authenticate server and validate certificates/host keys, bounded retries, no secret in logs or CLI arguments |
| Direct FTP | Not enabled; plaintext protocol compatibility only after explicit informed opt-in and separate policy |
| MTP / cloud placeholder | Planned provider-specific materialization; do not follow arbitrary reparse points |

## Acceptance

Test ordinary and extended paths, Unicode, long paths, multiple sources, removable media unplug/reinsert and same-drive-letter replacement, SMB share disconnect/reconnect and file mutation, read-only optical source, RAM disk, mounted virtual provider without stable file identity, UNC namespace rejection, quota exhaustion and cancellation. No silent omission, automatic credential forwarding, unbounded retries or claims of successful publication without peer acknowledgement. Network filesystem calls may block in the OS; the existing supervised worker cancellation is not a guarantee that every underlying I/O call immediately returns. Keep unsupported providers explicit until a real-host test confirms compatibility.

## HTTPS/WebDAV first adapter

The desktop Send > More sending methods > Remote file source entry uses the current paired device, private spool and configured batch transport. The worker supports a single anonymous HTTPS file GET, including a WebDAV server exposing a directly readable file URL. It never issues PROPFIND, PUT or DELETE, follows redirects, accepts URL credentials/query/fragment, disables TLS verification, or sends a peer-supplied URL. The address is entered explicitly and passed in a local process argument; never enter passwords, tokens or signed URLs (even in path segments). No URL or remote response is recorded in worker errors. A known uncompressed length up to 4 GiB is required. A fixed 64 MiB free-space reserve and private spool audit precede allocation. An exclusive Windows delete-on-close handle holds the complete verified snapshot, also released on worker termination; no persistent download queue or retry is created. HTTPS download has bounded connect, header and overall timeouts, cancellation, and no implicit proxy. The receiver must select batch mode and matching TCP/QUIC. This is not an authenticated WebDAV client or remote directory browser.

## Session-only HTTPS Basic authentication

The remote file form now accepts an optional username/password pair (128 UTF-8 bytes each). The password control is masked; both inputs are cleared when starting the task. No credentials are passed in process arguments, URLs, environment, preferences, diagnostics, or wire manifests. Only the managed child can request a single hex-encoded private stdin frame after local confirmation; the worker validates both halves, sets the HTTPS Authorization header, never follows redirects and clears owned credential buffers when done. This is a limited Basic-auth implementation, not OAuth, token URLs, NTLM, integrated Windows authentication or a remote directory listing client. Go/OS internal copies cannot be guaranteed securely erased. SFTP and FTPS still require independent protocol implementation, exact dependency checksums and tests; no insecure fallback.

The common [secret protection](../secret-protection.md) primitives are available for future remembered connection credentials. This does not yet enable storage or auto-use of remote passwords; current remote authentication remains session-only. A product-owned credential store must enforce explicit save/delete and canonical endpoint/account binding before calling the shared primitives.
