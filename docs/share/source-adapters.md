# Share source adapters

## Scope and invariants

Source admission is read-only and explicitly user-selected. It does not change destination publication, private DACLs, peer pairing or transfer authorization. No remote peer supplies a local path, credentials or a mount command. Ordinary mounted drives and UNC use the existing Windows user session. Unknown volume types, unstable identity, reparse points, ambiguous names and unsupported file types fail closed. Existing manifest bounds, block hashing, cancellation and verified commits apply to every source.

## Adapter contract (planned)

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
| Direct SFTP, HTTPS/WebDAV, FTPS | Planned opt-in adapters; authenticate server and validate certificates/host keys, bounded retries, no secret in logs or CLI arguments |
| Direct FTP | Not enabled; plaintext protocol compatibility only after explicit informed opt-in and separate policy |
| MTP / cloud placeholder | Planned provider-specific materialization; do not follow arbitrary reparse points |

## Acceptance

Test ordinary and extended paths, Unicode, long paths, multiple sources, removable media unplug/reinsert and same-drive-letter replacement, SMB share disconnect/reconnect and file mutation, read-only optical source, RAM disk, mounted virtual provider without stable file identity, UNC namespace rejection, quota exhaustion and cancellation. No silent omission, automatic credential forwarding, unbounded retries or claims of successful publication without peer acknowledgement. Network filesystem calls may block in the OS; the existing supervised worker cancellation is not a guarantee that every underlying I/O call immediately returns. Keep unsupported providers explicit until a real-host test confirms compatibility.
