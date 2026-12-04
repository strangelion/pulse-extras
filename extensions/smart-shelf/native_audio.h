/* Bounded Win32 Core Audio volume/mute helper for Smart Shelf Island.
 * Uses only system-header-verified COM interfaces (IMMDeviceEnumerator +
 * IAudioEndpointVolume) with local GUIDs; degrades cleanly when no audio
 * endpoint or COM apartment is available. Owner-thread only, zero retention. */
#ifndef PULSE_SHELF_NATIVE_AUDIO_H
#define PULSE_SHELF_NATIVE_AUDIO_H
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <stdint.h>

static inline IAudioEndpointVolume *shelf_audio_open_endpoint(void) {
    static const GUID clsid_enum = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
    static const GUID iid_enum = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
    static const GUID iid_vol = {0x5cdf2c82, 0x841e, 0x4546, {0x97, 0x22, 0x0c, 0xf7, 0x40, 0x78, 0x22, 0x9a}};
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    IAudioEndpointVolume *volume = NULL;
    if (FAILED(CoCreateInstance(&clsid_enum, NULL, CLSCTX_ALL, &iid_enum, (void **)&enumerator)) || !enumerator)
        return NULL;
    if (SUCCEEDED(enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device)) && device) {
        if (FAILED(device->lpVtbl->Activate(device, &iid_vol, CLSCTX_ALL, NULL, (void **)&volume)))
            volume = NULL;
        device->lpVtbl->Release(device);
    }
    enumerator->lpVtbl->Release(enumerator);
    return volume;
}

static inline int shelf_audio_query(uint32_t *out_percent, uint32_t *out_muted) {
    IAudioEndpointVolume *vol = shelf_audio_open_endpoint();
    if (!vol) return 0;
    float scalar = 0.0f;
    BOOL muted = FALSE;
    int ok = SUCCEEDED(vol->lpVtbl->GetMasterVolumeLevelScalar(vol, &scalar)) &&
             SUCCEEDED(vol->lpVtbl->GetMute(vol, &muted));
    vol->lpVtbl->Release(vol);
    if (!ok) return 0;
    if (scalar < 0.0f) scalar = 0.0f;
    if (scalar > 1.0f) scalar = 1.0f;
    if (out_percent) *out_percent = (uint32_t)(scalar * 100.0f + 0.5f);
    if (out_muted) *out_muted = muted ? 1u : 0u;
    return 1;
}

static inline int shelf_audio_step(int delta_percent, uint32_t *out_percent, uint32_t *out_muted) {
    IAudioEndpointVolume *vol = shelf_audio_open_endpoint();
    if (!vol) return 0;
    float scalar = 0.0f;
    BOOL muted = FALSE;
    int ok = SUCCEEDED(vol->lpVtbl->GetMasterVolumeLevelScalar(vol, &scalar)) &&
             SUCCEEDED(vol->lpVtbl->GetMute(vol, &muted));
    if (ok) {
        float next = scalar + (float)delta_percent / 100.0f;
        if (next < 0.0f) next = 0.0f;
        if (next > 1.0f) next = 1.0f;
        if (delta_percent > 0 && muted) {
            (void)vol->lpVtbl->SetMute(vol, FALSE, NULL);
            muted = FALSE;
        }
        if (SUCCEEDED(vol->lpVtbl->SetMasterVolumeLevelScalar(vol, next, NULL))) {
            scalar = next;
        } else ok = 0;
    }
    vol->lpVtbl->Release(vol);
    if (!ok) return 0;
    if (out_percent) *out_percent = (uint32_t)(scalar * 100.0f + 0.5f);
    if (out_muted) *out_muted = muted ? 1u : 0u;
    return 1;
}

static inline int shelf_audio_toggle_mute(uint32_t *out_percent, uint32_t *out_muted) {
    IAudioEndpointVolume *vol = shelf_audio_open_endpoint();
    if (!vol) return 0;
    float scalar = 0.0f;
    BOOL muted = FALSE;
    int ok = SUCCEEDED(vol->lpVtbl->GetMasterVolumeLevelScalar(vol, &scalar)) &&
             SUCCEEDED(vol->lpVtbl->GetMute(vol, &muted));
    if (ok) {
        BOOL next = !muted;
        if (SUCCEEDED(vol->lpVtbl->SetMute(vol, next, NULL))) muted = next;
        else ok = 0;
    }
    vol->lpVtbl->Release(vol);
    if (!ok) return 0;
    if (scalar < 0.0f) scalar = 0.0f;
    if (scalar > 1.0f) scalar = 1.0f;
    if (out_percent) *out_percent = (uint32_t)(scalar * 100.0f + 0.5f);
    if (out_muted) *out_muted = muted ? 1u : 0u;
    return 1;
}

/* Minimal IAudioMeterInformation COM vtable (IID c02216f6-8c67-4b5b-9d00-d008e73e0064). */
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *GetPeakValue)(void *, float *);
} ShelfAudioMeterVtbl;
typedef struct { const ShelfAudioMeterVtbl *lpVtbl; } ShelfAudioMeter;

static inline int shelf_audio_peak(float *out_peak) {
    if (!out_peak) return 0;
    *out_peak = 0.0f;
    static const GUID clsid_enum = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
    static const GUID iid_enum = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
    static const GUID iid_meter = {0xc02216f6, 0x8c67, 0x4b5b, {0x9d, 0x00, 0xd0, 0x08, 0xe7, 0x3e, 0x00, 0x64}};
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    ShelfAudioMeter *meter = NULL;
    int ok = 0;
    if (FAILED(CoCreateInstance(&clsid_enum, NULL, CLSCTX_ALL, &iid_enum, (void **)&enumerator)) || !enumerator)
        return 0;
    if (SUCCEEDED(enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device)) && device) {
        if (SUCCEEDED(device->lpVtbl->Activate(device, &iid_meter, CLSCTX_ALL, NULL, (void **)&meter)) && meter) {
            float peak = 0.0f;
            if (SUCCEEDED(meter->lpVtbl->GetPeakValue(meter, &peak))) {
                if (peak < 0.0f) peak = 0.0f;
                if (peak > 1.0f) peak = 1.0f;
                *out_peak = peak;
                ok = 1;
            }
            meter->lpVtbl->Release(meter);
        }
        device->lpVtbl->Release(device);
    }
    enumerator->lpVtbl->Release(enumerator);
    return ok;
}

typedef struct {
    IAudioEndpointVolume *vol;
    ShelfAudioMeter *meter;
    uint64_t vol_retry_ms;
    uint64_t meter_retry_ms;
    uint64_t last_poll_ms;
} ShelfAudioCache;

static inline void shelf_audio_cache_release(ShelfAudioCache *c) {
    if (!c) return;
    if (c->meter) { c->meter->lpVtbl->Release(c->meter); c->meter = NULL; }
    if (c->vol) { c->vol->lpVtbl->Release(c->vol); c->vol = NULL; }
    c->vol_retry_ms = 0;
    c->meter_retry_ms = 0;
}

static inline int shelf_audio_cache_query(ShelfAudioCache *c, uint64_t now_ms, uint32_t *out_percent, uint32_t *out_muted) {
    if (!c) return shelf_audio_query(out_percent, out_muted);
    if (!c->vol) {
        if (now_ms < c->vol_retry_ms) return 0;
        c->vol = shelf_audio_open_endpoint();
        if (!c->vol) { c->vol_retry_ms = now_ms + 3000u; return 0; }
    }
    float scalar = 0.0f;
    BOOL muted = FALSE;
    if (FAILED(c->vol->lpVtbl->GetMasterVolumeLevelScalar(c->vol, &scalar)) ||
        FAILED(c->vol->lpVtbl->GetMute(c->vol, &muted))) {
        c->vol->lpVtbl->Release(c->vol);
        c->vol = NULL;
        c->vol_retry_ms = now_ms + 3000u;
        return 0;
    }
    if (scalar < 0.0f) scalar = 0.0f;
    if (scalar > 1.0f) scalar = 1.0f;
    if (out_percent) *out_percent = (uint32_t)(scalar * 100.0f + 0.5f);
    if (out_muted) *out_muted = muted ? 1u : 0u;
    return 1;
}

static inline int shelf_audio_cache_peak(ShelfAudioCache *c, uint64_t now_ms, float *out_peak) {
    if (!out_peak) return 0;
    *out_peak = 0.0f;
    if (!c) return shelf_audio_peak(out_peak);
    if (!c->meter) {
        if (now_ms < c->meter_retry_ms) return 0;
        static const GUID clsid_enum = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
        static const GUID iid_enum = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
        static const GUID iid_meter = {0xc02216f6, 0x8c67, 0x4b5b, {0x9d, 0x00, 0xd0, 0x08, 0xe7, 0x3e, 0x00, 0x64}};
        IMMDeviceEnumerator *enumerator = NULL;
        IMMDevice *device = NULL;
        if (SUCCEEDED(CoCreateInstance(&clsid_enum, NULL, CLSCTX_ALL, &iid_enum, (void **)&enumerator)) && enumerator) {
            if (SUCCEEDED(enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device)) && device) {
                if (FAILED(device->lpVtbl->Activate(device, &iid_meter, CLSCTX_ALL, NULL, (void **)&c->meter)))
                    c->meter = NULL;
                device->lpVtbl->Release(device);
            }
            enumerator->lpVtbl->Release(enumerator);
        }
        if (!c->meter) { c->meter_retry_ms = now_ms + 3000u; return 0; }
    }
    float peak = 0.0f;
    if (FAILED(c->meter->lpVtbl->GetPeakValue(c->meter, &peak))) {
        c->meter->lpVtbl->Release(c->meter);
        c->meter = NULL;
        c->meter_retry_ms = now_ms + 3000u;
        return 0;
    }
    if (peak < 0.0f) peak = 0.0f;
    if (peak > 1.0f) peak = 1.0f;
    *out_peak = peak;
    return 1;
}
#endif
