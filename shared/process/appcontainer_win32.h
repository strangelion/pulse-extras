#ifndef PULSE_APPCONTAINER_WIN32_H
#define PULSE_APPCONTAINER_WIN32_H
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

/* Worker-only API. Caller supplies an independently approved executable digest.
 * No unrestricted fallback; output is unusable unless OK and cleanup confirmed.
 * The OS sandbox is not a boundary against the owning Windows account/admin. */
enum PulseSandboxResult {
    PULSE_SANDBOX_OK=0, PULSE_SANDBOX_ARGUMENT=1, PULSE_SANDBOX_DIGEST=2,
    PULSE_SANDBOX_ISOLATION=3, PULSE_SANDBOX_TIMEOUT=4, PULSE_SANDBOX_CANCELLED=5,
    PULSE_SANDBOX_WORKER=6, PULSE_SANDBOX_OUTPUT=7, PULSE_SANDBOX_CLEANUP=8
};
/* Static stage name and numeric codes only; no paths or script contents. */
typedef struct PulseSandboxDiagnostic {
    const char *stage;
    DWORD win32_error;
    DWORD native_status;
} PulseSandboxDiagnostic;
typedef int (*PulseSandboxCancelled)(void *);
/* Nonblocking callback: 0 awaiting owner, 1 reply ready, -1 reject.
 * The same immutable request is polled until ready or cancellation/deadline.
 * Reply contains five unsigned 32-bit words, encoded little endian. */
typedef int (*PulseSandboxRpc)(void *,const unsigned char *,size_t,uint32_t reply[5]);
BOOL pulse_sandbox_hash_file(const WCHAR *path,unsigned char digest[32]);
int pulse_sandbox_run(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancelled,void *user);
int pulse_sandbox_run_rpc(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancelled,PulseSandboxRpc rpc,void *user);
/* Same isolation policy, with optional per-call diagnostic output. */
int pulse_sandbox_run_rpc_diagnostic(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancelled,PulseSandboxRpc rpc,void *user,
    PulseSandboxDiagnostic *diagnostic);
#endif
