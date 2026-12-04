/* Opt-in read-only weather HTTPS fetch to fixed allowlisted api.open-meteo.com.
 * Worker-thread only; never called on the host UI thread. No redirects, cookies,
 * authentication, or caller-supplied hosts. Coordinates come only from the
 * compile-time preset table in weather_job.zig. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <stdint.h>
#include <stddef.h>

#include <stdio.h>

typedef int (*ShelfWeatherCancel)(void *);

static int weather_stopped(ShelfWeatherCancel cancel, void *user, ULONGLONG end) {
    return (cancel && cancel(user)) || GetTickCount64() >= end;
}

static SRWLOCK weather_abort_lock = SRWLOCK_INIT;
static HINTERNET weather_active_req = NULL;

void shelf_weather_abort(void) {
    AcquireSRWLockExclusive(&weather_abort_lock);
    HINTERNET req = weather_active_req;
    weather_active_req = NULL;
    ReleaseSRWLockExclusive(&weather_abort_lock);
    if (req) WinHttpCloseHandle(req);
}

static int weather_timeouts(HINTERNET handle, ShelfWeatherCancel cancel, void *user, ULONGLONG end) {
    if (weather_stopped(cancel, user, end)) return 0;
    ULONGLONG now = GetTickCount64();
    if (now >= end) return 0;
    int budget = (int)((end - now) < 2500u ? (end - now) : 2500u);
    return budget > 0 && WinHttpSetTimeouts(handle, budget, budget, budget, budget);
}

static int weather_try_once(unsigned mode_id, DWORD access_type, LPCWSTR proxy_name, LPCWSTR proxy_bypass, const WCHAR *wpath, unsigned char *out, size_t cap, size_t *out_len, ShelfWeatherCancel cancel, void *user, ULONGLONG deadline) {
    HINTERNET session = NULL, connect = NULL, request = NULL;
    int ok = 0;
    unsigned step = 0;
    DWORD err = 0;
    DWORD code = 0;
    if (weather_stopped(cancel, user, deadline)) goto done;
    step = 1;
    session = WinHttpOpen(L"PulseExtras-SmartShelf/1", access_type, proxy_name, proxy_bypass, 0);
    if (!session) { err = GetLastError(); goto done; }
    if (!weather_timeouts(session, cancel, user, deadline) || weather_stopped(cancel, user, deadline)) { err = GetLastError(); goto done; }
    step = 2;
    connect = WinHttpConnect(session, L"api.open-meteo.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect || weather_stopped(cancel, user, deadline)) { err = GetLastError(); goto done; }
    step = 3;
    request = WinHttpOpenRequest(connect, L"GET", wpath, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) { err = GetLastError(); goto done; }

    AcquireSRWLockExclusive(&weather_abort_lock);
    if (weather_stopped(cancel, user, deadline)) {
        ReleaseSRWLockExclusive(&weather_abort_lock);
        goto done;
    }
    weather_active_req = request;
    ReleaseSRWLockExclusive(&weather_abort_lock);

    step = 4;
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD autologon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD headers = 32768u;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_AUTOLOGON_POLICY, &autologon, sizeof(autologon)) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)) ||
        weather_stopped(cancel, user, deadline)) { err = GetLastError(); goto done; }
    (void)WinHttpSetOption(request, WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE, &headers, sizeof(headers));

    step = 5;
    if (!weather_timeouts(request, cancel, user, deadline) ||
        !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        err = GetLastError();
        goto done;
    }
    step = 6;
    if (!weather_timeouts(request, cancel, user, deadline) ||
        !WinHttpReceiveResponse(request, NULL) ||
        weather_stopped(cancel, user, deadline)) {
        err = GetLastError();
        goto done;
    }

    step = 7;
    DWORD code_size = sizeof(code);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &code_size, WINHTTP_NO_HEADER_INDEX) ||
        code < 200 || code >= 300) {
        err = GetLastError();
        goto done;
    }

    step = 8;
    size_t pos = 0;
    for (;;) {
        if (!weather_timeouts(request, cancel, user, deadline)) { err = GetLastError(); goto done; }
        DWORD got = 0;
        unsigned char excess = 0;
        void *target = pos == cap ? (void *)&excess : (void *)(out + pos);
        DWORD want = pos == cap ? 1u : (DWORD)(cap - pos);
        if (!WinHttpReadData(request, target, want, &got) || got > want) { err = GetLastError(); goto done; }
        if (!got) {
            *out_len = pos;
            ok = pos > 0;
            break;
        }
        if (pos == cap) goto done;
        pos += got;
    }

done:
    if (!ok) {
        char dbg[96];
        snprintf(dbg, sizeof(dbg), "pulse-shelf: weather fail mode=%u step=%u err=%lu http=%lu\n",
            mode_id, step, (unsigned long)err, (unsigned long)code);
        OutputDebugStringA(dbg);
    }
    if (request) {
        AcquireSRWLockExclusive(&weather_abort_lock);
        if (weather_active_req == request) weather_active_req = NULL;
        else request = NULL; /* already closed by shelf_weather_abort() */
        ReleaseSRWLockExclusive(&weather_abort_lock);
        if (request) WinHttpCloseHandle(request);
    }
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    return ok && !weather_stopped(cancel, user, deadline);
}

int shelf_weather_fetch(const unsigned char *path, size_t path_len, unsigned char *out, size_t cap, size_t *out_len, ShelfWeatherCancel cancel, void *user) {
    if (!out_len) return 0;
    *out_len = 0;
    if (!path || !path_len || path_len > 256u || !out || !cap || cap > 8192u) return 0;
    if (path[0] != '/') return 0;
    WCHAR wpath[257];
    for (size_t i = 0; i < path_len; i++) {
        unsigned char c = path[i];
        if (c < 0x21u || c > 0x7Eu) return 0;
        wpath[i] = (WCHAR)c;
    }
    wpath[path_len] = 0;

    ULONGLONG deadline = GetTickCount64() + 9000u;

    /* Try explicit user system proxy (e.g. Clash/v2rayN/manual Windows proxy) first to avoid WPAD delay. */
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ie = {0};
    if (WinHttpGetIEProxyConfigForCurrentUser(&ie)) {
        int tried = 0;
        if (ie.lpszProxy && ie.lpszProxy[0]) {
            *out_len = 0;
            tried = weather_try_once(0u, WINHTTP_ACCESS_TYPE_NAMED_PROXY, ie.lpszProxy,
                (ie.lpszProxyBypass && ie.lpszProxyBypass[0]) ? ie.lpszProxyBypass : WINHTTP_NO_PROXY_BYPASS,
                wpath, out, cap, out_len, cancel, user, deadline);
        }
        if (ie.lpszAutoConfigUrl) GlobalFree(ie.lpszAutoConfigUrl);
        if (ie.lpszProxy) GlobalFree(ie.lpszProxy);
        if (ie.lpszProxyBypass) GlobalFree(ie.lpszProxyBypass);
        if (tried) return 1;
        if (weather_stopped(cancel, user, deadline)) { *out_len = 0; return 0; }
    }

    static const DWORD modes[3] = {
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY
    };
    for (unsigned i = 0; i < 3; i++) {
        *out_len = 0;
        if (weather_try_once(i + 1u, modes[i], WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, wpath, out, cap, out_len, cancel, user, deadline)) return 1;
        if (weather_stopped(cancel, user, deadline)) break;
    }
    *out_len = 0;
    return 0;
}
