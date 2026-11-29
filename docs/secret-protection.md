# Common secret protection

## Contract

Use `shared/security/secret_protection.zig` (build import `secret_protection`) for native Zig extensions. Go workers within the existing Share module use `pulse-extras/share-lan/secretprotect`. These are language-native bindings to Windows DPAPI, not competing encryption algorithms. A later independent Go module can reuse the Go source or move it into a common locked module after reviewing build and release reproducibility.

- Zig: `seal(allocator, plaintext, purpose, limit)`, `open(allocator, sealed, purpose, limit)`, `release(allocator, bytes)`.
- Go: `Seal(plaintext, purpose, limit)`, `Open(sealed, purpose, limit)`; caller clears owned plaintext buffers.
- A nonempty stable UTF-8 purpose (up to 256 bytes) is required for new records. Use exact purpose bytes as DPAPI optional entropy. It is public domain separation, not a secret key or random password salt.
- Current-user scope, no interactive OS prompt, no machine-scope flag. Bounded input/output (global ceiling 1 MiB, caller-specified lower output cap); reject failure, malformed input and unsupported platforms. No plaintext fallback. No automatic migration or regeneration.
- Clear the OS output before LocalFree where within the bound; caller must release owned plaintext. This cannot guarantee erasure of every temporary or prevent same-user malware, administrators, crash dumps or stolen active sessions.

## Consumers and compatibility

VCS uses the existing exact purpose strings and existing HKCU schemas. Share pairing identity keeps its unscoped legacy DPAPI blob for compatibility; only the existing identity wrappers call LegacyUnscoped. Do not use it for new credentials. No existing pairing or approval migration is needed. The two language bindings deliberately use their existing native toolchains; no shared process, extra DLL or new third-party dependency is required.

## Product credential storage

Product code owns a private, bounded store and explicit remember-password consent. Scope by product, protocol, canonical hostname, port and account (including tenant/path where required); encode unambiguously, validate the protected record matches the lookup identity, and bind it to the DPAPI purpose with a stable domain-separated identifier. Never log secrets or include them in command lines, URLs, wire manifests, exports or telemetry. Use explicit save/replace/delete operations, safe publication, strict permissions, and no implicit credential sharing between plugins. Never derive authorization from successful decryption. Share remote HTTPS Basic now consumes this contract through explicit save/use/delete actions. Other products do not inherit access. No automatic saving.

macOS Keychain and Linux Secret Service are future platform adapters. Return unavailable until implemented. Argon2id with random per-record salt belongs to password verification or separately designed master-password encrypted exports, not reversible local DPAPI storage.

## Verification

Unit tests use synthetic bytes only, check wrong purpose, tamper, limits, unsupported platform and legacy round trip. Existing consumer tests verify VCS grant and Share identity formats. The module does not access the registry or real user credentials itself. Real installed-host validation remains separate from CI.

Share also scopes SFTP and explicit FTPS credentials separately from HTTPS. An SFTP credential additionally binds the independently verified SSH host key. New ML-DSA identity seeds use the distinct pulse-share/identity/mldsa65/v2 purpose and PSI2 format; legacy identity blobs are never rewritten. The shared primitives remain independent of Share trust and authorization.
