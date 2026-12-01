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

typedef int (*ShelfWeatherCancel)(void *);

static int weather_stopped(ShelfWeatherCancel cancel, void *user, ULONGLONG end) {
    return (cancel && cancel(user)) || GetTickCount64() >= end;
}

static int weather_timeouts(HINTERNET handle, ShelfWeatherCancel cancel, void *user, ULONGLONG end) {
    if (weather_stopped(cancel, user, end)) return 0;
    ULONGLONG now = GetTickCount64();
    if (now >= end) return 0;
    int budget = (int)((end - now) < 1500u ? (end - now) : 1500u);
    return budget > 0 && WinHttpSetTimeouts(handle, budget, budget, budget, budget);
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

    ULONGLONG deadline = GetTickCount64() + 6000u;
    HINTERNET session = NULL, connect = NULL, request = NULL;
    int ok = 0;
    if (weather_stopped(cancel, user, deadline)) goto done;
    session = WinHttpOpen(L"PulseExtras-SmartShelf/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session || !weather_timeouts(session, cancel, user, deadline) || weather_stopped(cancel, user, deadline)) goto done;
    connect = WinHttpConnect(session, L"api.open-meteo.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect || weather_stopped(cancel, user, deadline)) goto done;
    request = WinHttpOpenRequest(connect, L"GET", wpath, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) goto done;

    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD autologon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD headers = 32768u;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_AUTOLOGON_POLICY, &autologon, sizeof(autologon)) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE, &headers, sizeof(headers)) ||
        weather_stopped(cancel, user, deadline)) goto done;

    if (!weather_timeouts(request, cancel, user, deadline) ||
        !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !weather_timeouts(request, cancel, user, deadline) ||
        !WinHttpReceiveResponse(request, NULL) ||
        weather_stopped(cancel, user, deadline)) goto done;

    DWORD code = 0, code_size = sizeof(code);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &code_size, WINHTTP_NO_HEADER_INDEX) ||
        code < 200 || code >= 300) goto done;

    size_t pos = 0;
    for (;;) {
        if (!weather_timeouts(request, cancel, user, deadline)) goto done;
        DWORD got = 0;
        unsigned char excess = 0;
        void *target = pos == cap ? (void *)&excess : (void *)(out + pos);
        DWORD want = pos == cap ? 1u : (DWORD)(cap - pos);
        if (!WinHttpReadData(request, target, want, &got) || got > want) goto done;
        if (!got) {
            *out_len = pos;
            ok = pos > 0;
            break;
        }
        if (pos == cap) goto done;
        pos += got;
    }

done:
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    if (!ok || weather_stopped(cancel, user, deadline)) {
        *out_len = 0;
        return 0;
    }
    return 1;
}
