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
typedef int (*PulseSandboxCancelled)(void *);
BOOL pulse_sandbox_hash_file(const WCHAR *path,unsigned char digest[32]);
int pulse_sandbox_run(const WCHAR *source,const unsigned char digest[32],
    const unsigned char *input,size_t input_len,unsigned char *output,size_t capacity,
    size_t *output_len,DWORD timeout_ms,PulseSandboxCancelled cancelled,void *user);
#endif
