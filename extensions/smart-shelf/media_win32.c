/* Windows GSMTC (Global System Media Transport Controls) live media snapshot,
 * album art WIC decoder, and transport control helper for Smart Shelf.
 *
 * Worker-thread only (invoked from host-managed async_host.Task); never runs
 * on the Pulse owner UI thread. Dynamically loads combase.dll and uses COM/WIC
 * so older Windows builds or non-WinRT environments degrade cleanly with zero
 * extra import libraries.
 *
 * WinRT interface IIDs and vtable layouts verified against Microsoft's official
 * WinMD-generated windows-rs bindings (Windows.Media.Control,
 * Windows.Storage.Streams, Windows.Foundation). */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unknwn.h>
#include <inspectable.h>
#include <asyncinfo.h>
#include <roapi.h>
#include <winstring.h>
#include <wincodec.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define SHELF_MEDIA_ART_SIZE 48u
#define SHELF_MEDIA_ART_BYTES (SHELF_MEDIA_ART_SIZE * SHELF_MEDIA_ART_SIZE * 4u)
#define SHELF_MEDIA_MAX_THUMB_BYTES (2u * 1024u * 1024u)

typedef int (*ShelfMediaCancel)(void *);

typedef struct {
    uint32_t valid;
    uint32_t playing;
    uint32_t status;
    uint32_t art_valid;
    uint32_t art_w;
    uint32_t art_h;
    uint32_t art_unchanged;
    uint32_t reserved;
    uint64_t art_hash;
    uint64_t pos_ms;
    uint64_t dur_ms;
    WCHAR title[64];
    WCHAR artist[64];
    uint8_t art_bgra[SHELF_MEDIA_ART_BYTES];
} ShelfMediaSnapshot;

/* Dynamically resolved combase.dll WinRT entrypoints. */
typedef HRESULT (WINAPI *FnRoInitialize)(RO_INIT_TYPE);
typedef void (WINAPI *FnRoUninitialize)(void);
typedef HRESULT (WINAPI *FnRoGetActivationFactory)(HSTRING, REFIID, void **);
typedef HRESULT (WINAPI *FnWindowsCreateStringReference)(PCWSTR, UINT32, HSTRING_HEADER *, HSTRING *);
typedef PCWSTR (WINAPI *FnWindowsGetStringRawBuffer)(HSTRING, UINT32 *);
typedef HRESULT (WINAPI *FnWindowsDeleteString)(HSTRING);

typedef struct {
    HMODULE combase;
    FnRoInitialize ro_init;
    FnRoUninitialize ro_uninit;
    FnRoGetActivationFactory ro_factory;
    FnWindowsCreateStringReference str_ref;
    FnWindowsGetStringRawBuffer str_buf;
    FnWindowsDeleteString str_del;
} WinRtApi;

static int winrt_load(WinRtApi *api) {
    memset(api, 0, sizeof(*api));
    api->combase = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!api->combase) return 0;
    api->ro_init = (FnRoInitialize)(void *)GetProcAddress(api->combase, "RoInitialize");
    api->ro_uninit = (FnRoUninitialize)(void *)GetProcAddress(api->combase, "RoUninitialize");
    api->ro_factory = (FnRoGetActivationFactory)(void *)GetProcAddress(api->combase, "RoGetActivationFactory");
    api->str_ref = (FnWindowsCreateStringReference)(void *)GetProcAddress(api->combase, "WindowsCreateStringReference");
    api->str_buf = (FnWindowsGetStringRawBuffer)(void *)GetProcAddress(api->combase, "WindowsGetStringRawBuffer");
    api->str_del = (FnWindowsDeleteString)(void *)GetProcAddress(api->combase, "WindowsDeleteString");
    if (!api->ro_init || !api->ro_uninit || !api->ro_factory || !api->str_ref || !api->str_buf || !api->str_del) {
        FreeLibrary(api->combase);
        memset(api, 0, sizeof(*api));
        return 0;
    }
    return 1;
}

static void winrt_unload(WinRtApi *api) {
    if (api->combase) FreeLibrary(api->combase);
    memset(api, 0, sizeof(*api));
}

/* ---- Minimal verified C vtables for WinRT IAsyncOperation / GSMTC / Streams ---- */

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *, TrustLevel *);
} RtInspectableVtbl;

typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *SetCompleted)(void *, void *);
    HRESULT (STDMETHODCALLTYPE *Completed)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *GetResults)(void *, void **);
} RtAsyncOpPtrVtbl;

typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *SetCompleted)(void *, void *);
    HRESULT (STDMETHODCALLTYPE *Completed)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *GetResults)(void *, unsigned char *);
} RtAsyncOpBoolVtbl;

typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *SetProgress)(void *, void *);
    HRESULT (STDMETHODCALLTYPE *Progress)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *SetCompleted)(void *, void *);
    HRESULT (STDMETHODCALLTYPE *Completed)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *GetResults)(void *, void **);
} RtAsyncOpProgPtrVtbl;

/* IGlobalSystemMediaTransportControlsSessionManagerStatics: 2050c4ee-11a0-57de-aed7-c97c70338245 */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *RequestAsync)(void *, void **);
} RtGsmtcManagerStaticsVtbl;

/* IGlobalSystemMediaTransportControlsSessionManager: cace8eac-e86e-504a-ab31-5ff8ff1bce49 */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *GetCurrentSession)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *GetSessions)(void *, void **);
} RtGsmtcManagerVtbl;

/* IGlobalSystemMediaTransportControlsSession: 7148c835-9b14-5ae2-ab85-dc9b1c14e1a8 */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *SourceAppUserModelId)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *TryGetMediaPropertiesAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *GetTimelineProperties)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *GetPlaybackInfo)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryPlayAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryPauseAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryStopAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryRecordAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryFastForwardAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryRewindAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TrySkipNextAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TrySkipPreviousAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryChangeChannelUpAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryChangeChannelDownAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryTogglePlayPauseAsync)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *TryChangeAutoRepeatModeAsync)(void *, int32_t, void **);
    HRESULT (STDMETHODCALLTYPE *TryChangePlaybackRateAsync)(void *, double, void **);
    HRESULT (STDMETHODCALLTYPE *TryChangeShuffleActiveAsync)(void *, unsigned char, void **);
    HRESULT (STDMETHODCALLTYPE *TryChangePlaybackPositionAsync)(void *, int64_t, void **);
} RtGsmtcSessionVtbl;

/* IGlobalSystemMediaTransportControlsSessionPlaybackInfo: 94b4b6cf-e8ba-51ad-87a7-c10ade106127 */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *Controls)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *PlaybackStatus)(void *, int32_t *);
} RtGsmtcPlaybackInfoVtbl;

/* IGlobalSystemMediaTransportControlsSessionTimelineProperties: ede34136-6f25-588d-8ecf-ea5b6735aaa5 */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *StartTime)(void *, int64_t *);
    HRESULT (STDMETHODCALLTYPE *EndTime)(void *, int64_t *);
    HRESULT (STDMETHODCALLTYPE *MinSeekTime)(void *, int64_t *);
    HRESULT (STDMETHODCALLTYPE *MaxSeekTime)(void *, int64_t *);
    HRESULT (STDMETHODCALLTYPE *Position)(void *, int64_t *);
    HRESULT (STDMETHODCALLTYPE *LastUpdatedTime)(void *, int64_t *);
} RtGsmtcTimelineVtbl;

/* IGlobalSystemMediaTransportControlsSessionMediaProperties: 68856cf6-adb4-54b2-ac16-05837907acb6 */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *Title)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *Subtitle)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *AlbumArtist)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *Artist)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *AlbumTitle)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *TrackNumber)(void *, int32_t *);
    HRESULT (STDMETHODCALLTYPE *Genres)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *AlbumTrackCount)(void *, int32_t *);
    HRESULT (STDMETHODCALLTYPE *PlaybackType)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *Thumbnail)(void *, void **);
} RtGsmtcMediaPropsVtbl;

/* IRandomAccessStreamReference: 33ee3134-1dd6-4e3a-8067-d1c162e8642b */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *OpenReadAsync)(void *, void **);
} RtStreamRefVtbl;

/* IRandomAccessStream: 905a0fe1-bc53-11df-8c49-001e4fc686da */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *Size)(void *, uint64_t *);
} RtRandomStreamVtbl;

/* IInputStream: 905a0fe2-bc53-11df-8c49-001e4fc686da */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *ReadAsync)(void *, void *, uint32_t, uint32_t, void **);
} RtInputStreamVtbl;

/* IBuffer: 905a0fe0-bc53-11df-8c49-001e4fc686da */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *Capacity)(void *, uint32_t *);
    HRESULT (STDMETHODCALLTYPE *Length)(void *, uint32_t *);
    HRESULT (STDMETHODCALLTYPE *SetLength)(void *, uint32_t);
} RtBufferVtbl;

/* IBufferFactory: 71af914d-c10f-484b-bc50-14bc623b3a27 */
typedef struct {
    RtInspectableVtbl base;
    HRESULT (STDMETHODCALLTYPE *Create)(void *, uint32_t, void **);
} RtBufferFactoryVtbl;

/* IBufferByteAccess: 905a0fef-bc53-11df-8c49-001e4fc686da (inherits IUnknown) */
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *Buffer)(void *, uint8_t **);
} RtBufferByteAccessVtbl;

typedef struct { const void *lpVtbl; } RtObj;

static void rt_release(void *p) {
    if (p) {
        const RtInspectableVtbl *v = (const RtInspectableVtbl *)((RtObj *)p)->lpVtbl;
        v->Release(p);
    }
}

static const GUID k_iid_async_info = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID k_iid_mgr_statics = {0x2050c4ee, 0x11a0, 0x57de, {0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45}};
static const GUID k_iid_random_stream = {0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID k_iid_input_stream = {0x905a0fe2, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID k_iid_buffer_factory = {0x71af914d, 0xc10f, 0x484b, {0xbc, 0x50, 0x14, 0xbc, 0x62, 0x3b, 0x3a, 0x27}};
static const GUID k_iid_buffer_bytes = {0x905a0fef, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};

static int rt_wait_async(void *async_obj, ShelfMediaCancel cancel, void *user, ULONGLONG deadline) {
    if (!async_obj) return 0;
    const RtInspectableVtbl *vt = (const RtInspectableVtbl *)((RtObj *)async_obj)->lpVtbl;
    IAsyncInfo *info = NULL;
    if (FAILED(vt->QueryInterface(async_obj, &k_iid_async_info, (void **)&info)) || !info) return 0;
    int ok = 0;
    for (;;) {
        AsyncStatus status = Started;
        if (FAILED(info->lpVtbl->get_Status(info, &status))) break;
        if (status == Completed) {
            ok = 1;
            break;
        }
        if (status != Started) break;
        if ((cancel && cancel(user)) || GetTickCount64() >= deadline) {
            (void)info->lpVtbl->Cancel(info);
            break;
        }
        Sleep(8);
    }
    info->lpVtbl->Release(info);
    return ok;
}

static void rt_copy_hstring(const WinRtApi *api, HSTRING hs, WCHAR *dest, size_t cap) {
    if (!dest || !cap) return;
    dest[0] = 0;
    if (!hs) return;
    UINT32 len = 0;
    PCWSTR raw = api->str_buf(hs, &len);
    if (!raw || !len) return;
    size_t copy = len < (UINT32)(cap - 1) ? (size_t)len : cap - 1;
    memcpy(dest, raw, copy * sizeof(WCHAR));
    dest[copy] = 0;
}

static uint64_t fnv1a_wstr(uint64_t h, const WCHAR *s) {
    if (!s) return h;
    for (; *s; ++s) {
        h ^= (uint64_t)(uint16_t)(*s);
        h *= 1099511628211ull;
    }
    h ^= 0x1full;
    h *= 1099511628211ull;
    return h;
}

static void *gsmtc_get_current_session(const WinRtApi *api, ShelfMediaCancel cancel, void *user, ULONGLONG deadline, int *api_ok) {
    *api_ok = 0;
    static const WCHAR class_name[] = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    HSTRING_HEADER header;
    HSTRING hclass = NULL;
    if (FAILED(api->str_ref(class_name, (UINT32)(sizeof(class_name) / sizeof(WCHAR) - 1), &header, &hclass))) return NULL;
    void *statics = NULL;
    if (FAILED(api->ro_factory(hclass, &k_iid_mgr_statics, &statics)) || !statics) return NULL;
    void *req_op = NULL;
    const RtGsmtcManagerStaticsVtbl *svt = (const RtGsmtcManagerStaticsVtbl *)((RtObj *)statics)->lpVtbl;
    HRESULT hr = svt->RequestAsync(statics, &req_op);
    rt_release(statics);
    if (FAILED(hr) || !req_op) return NULL;
    void *mgr = NULL;
    if (rt_wait_async(req_op, cancel, user, deadline)) {
        const RtAsyncOpPtrVtbl *avt = (const RtAsyncOpPtrVtbl *)((RtObj *)req_op)->lpVtbl;
        if (SUCCEEDED(avt->GetResults(req_op, &mgr)) && mgr) {
            *api_ok = 1;
        }
    }
    rt_release(req_op);
    if (!mgr) return NULL;
    void *session = NULL;
    const RtGsmtcManagerVtbl *mvt = (const RtGsmtcManagerVtbl *)((RtObj *)mgr)->lpVtbl;
    (void)mvt->GetCurrentSession(mgr, &session);
    rt_release(mgr);
    return session;
}

static int decode_wic_pbgra(const uint8_t *bytes, uint32_t len, uint8_t *out_bgra) {
    if (!bytes || !len || len > SHELF_MEDIA_MAX_THUMB_BYTES || !out_bgra) return 0;
    static const GUID clsid_wic = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
    static const GUID iid_wic = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
    static const GUID fmt_pbgra = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10}};

    IWICImagingFactory *wic = NULL;
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *conv = NULL;
    int ok = 0;

    if (FAILED(CoCreateInstance(&clsid_wic, NULL, CLSCTX_INPROC_SERVER, &iid_wic, (void **)&wic)) || !wic) goto done;
    if (FAILED(wic->lpVtbl->CreateStream(wic, &stream)) || !stream) goto done;
    if (FAILED(stream->lpVtbl->InitializeFromMemory(stream, (BYTE *)(uintptr_t)bytes, (DWORD)len))) goto done;
    if (FAILED(wic->lpVtbl->CreateDecoderFromStream(wic, (IStream *)stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) goto done;
    if (FAILED(decoder->lpVtbl->GetFrame(decoder, 0, &frame)) || !frame) goto done;
    if (FAILED(wic->lpVtbl->CreateBitmapScaler(wic, &scaler)) || !scaler) goto done;
    if (FAILED(scaler->lpVtbl->Initialize(scaler, (IWICBitmapSource *)frame, SHELF_MEDIA_ART_SIZE, SHELF_MEDIA_ART_SIZE, WICBitmapInterpolationModeFant))) goto done;
    if (FAILED(wic->lpVtbl->CreateFormatConverter(wic, &conv)) || !conv) goto done;
    if (FAILED(conv->lpVtbl->Initialize(conv, (IWICBitmapSource *)scaler, &fmt_pbgra, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) goto done;
    if (SUCCEEDED(conv->lpVtbl->CopyPixels(conv, NULL, SHELF_MEDIA_ART_SIZE * 4u, SHELF_MEDIA_ART_BYTES, out_bgra))) {
        ok = 1;
    }

done:
    if (conv) conv->lpVtbl->Release(conv);
    if (scaler) scaler->lpVtbl->Release(scaler);
    if (frame) frame->lpVtbl->Release(frame);
    if (decoder) decoder->lpVtbl->Release(decoder);
    if (stream) stream->lpVtbl->Release(stream);
    if (wic) wic->lpVtbl->Release(wic);
    return ok;
}

static int decode_thumbnail_ref(const WinRtApi *api, void *thumb_ref, uint8_t *out_bgra, ShelfMediaCancel cancel, void *user, ULONGLONG deadline) {
    if (!thumb_ref || !out_bgra) return 0;
    void *open_op = NULL;
    void *stream_obj = NULL;
    void *rstream = NULL;
    void *istream = NULL;
    void *buf_factory = NULL;
    void *buf_obj = NULL;
    void *read_op = NULL;
    void *res_buf = NULL;
    void *byte_access = NULL;
    int ok = 0;

    const RtStreamRefVtbl *ref_vt = (const RtStreamRefVtbl *)((RtObj *)thumb_ref)->lpVtbl;
    if (FAILED(ref_vt->OpenReadAsync(thumb_ref, &open_op)) || !open_op) goto done;
    if (!rt_wait_async(open_op, cancel, user, deadline)) goto done;
    const RtAsyncOpPtrVtbl *open_avt = (const RtAsyncOpPtrVtbl *)((RtObj *)open_op)->lpVtbl;
    if (FAILED(open_avt->GetResults(open_op, &stream_obj)) || !stream_obj) goto done;

    const RtInspectableVtbl *svt = (const RtInspectableVtbl *)((RtObj *)stream_obj)->lpVtbl;
    if (FAILED(svt->QueryInterface(stream_obj, &k_iid_random_stream, &rstream)) || !rstream) goto done;
    uint64_t size = 0;
    const RtRandomStreamVtbl *rvt = (const RtRandomStreamVtbl *)((RtObj *)rstream)->lpVtbl;
    if (FAILED(rvt->Size(rstream, &size)) || size == 0 || size > SHELF_MEDIA_MAX_THUMB_BYTES) goto done;

    if (FAILED(svt->QueryInterface(stream_obj, &k_iid_input_stream, &istream)) || !istream) goto done;

    static const WCHAR buf_class[] = L"Windows.Storage.Streams.Buffer";
    HSTRING_HEADER header;
    HSTRING hbuf = NULL;
    if (FAILED(api->str_ref(buf_class, (UINT32)(sizeof(buf_class) / sizeof(WCHAR) - 1), &header, &hbuf))) goto done;
    if (FAILED(api->ro_factory(hbuf, &k_iid_buffer_factory, &buf_factory)) || !buf_factory) goto done;
    const RtBufferFactoryVtbl *fvt = (const RtBufferFactoryVtbl *)((RtObj *)buf_factory)->lpVtbl;
    if (FAILED(fvt->Create(buf_factory, (uint32_t)size, &buf_obj)) || !buf_obj) goto done;

    const RtInputStreamVtbl *ivt = (const RtInputStreamVtbl *)((RtObj *)istream)->lpVtbl;
    if (FAILED(ivt->ReadAsync(istream, buf_obj, (uint32_t)size, 0u, &read_op)) || !read_op) goto done;
    if (!rt_wait_async(read_op, cancel, user, deadline)) goto done;
    const RtAsyncOpProgPtrVtbl *ravt = (const RtAsyncOpProgPtrVtbl *)((RtObj *)read_op)->lpVtbl;
    if (FAILED(ravt->GetResults(read_op, &res_buf)) || !res_buf) goto done;

    uint32_t read_len = 0;
    const RtBufferVtbl *bvt = (const RtBufferVtbl *)((RtObj *)res_buf)->lpVtbl;
    if (FAILED(bvt->Length(res_buf, &read_len)) || read_len == 0 || read_len > SHELF_MEDIA_MAX_THUMB_BYTES) goto done;
    if (FAILED(bvt->base.QueryInterface(res_buf, &k_iid_buffer_bytes, &byte_access)) || !byte_access) goto done;
    uint8_t *raw_bytes = NULL;
    const RtBufferByteAccessVtbl *bavt = (const RtBufferByteAccessVtbl *)((RtObj *)byte_access)->lpVtbl;
    if (SUCCEEDED(bavt->Buffer(byte_access, &raw_bytes)) && raw_bytes) {
        ok = decode_wic_pbgra(raw_bytes, read_len, out_bgra);
    }

done:
    rt_release(byte_access);
    rt_release(res_buf);
    rt_release(read_op);
    rt_release(buf_obj);
    rt_release(buf_factory);
    rt_release(istream);
    rt_release(rstream);
    rt_release(stream_obj);
    rt_release(open_op);
    return ok;
}

int shelf_media_query(uint64_t prev_art_hash, uint32_t want_art, ShelfMediaSnapshot *out, ShelfMediaCancel cancel, void *user) {
    if (!out) return 0;
    out->valid = 0;
    out->playing = 0;
    out->status = 0;
    out->art_valid = 0;
    out->art_w = 0;
    out->art_h = 0;
    out->art_unchanged = 0;
    out->art_hash = 0;
    out->pos_ms = 0;
    out->dur_ms = 0;
    out->title[0] = 0;
    out->artist[0] = 0;

    WinRtApi api;
    if (!winrt_load(&api)) return 0;
    HRESULT ro_hr = api.ro_init(RO_INIT_MULTITHREADED);
    int ro_owned = SUCCEEDED(ro_hr);
    if (!ro_owned && ro_hr != RPC_E_CHANGED_MODE) {
        winrt_unload(&api);
        return 0;
    }

    ULONGLONG deadline = GetTickCount64() + 750u;
    int api_ok = 0;
    void *session = gsmtc_get_current_session(&api, cancel, user, deadline, &api_ok);
    if (!session) {
        if (ro_owned) api.ro_uninit();
        winrt_unload(&api);
        return api_ok;
    }

    const RtGsmtcSessionVtbl *svt = (const RtGsmtcSessionVtbl *)((RtObj *)session)->lpVtbl;
    out->valid = 1;

    /* 1. Playback status */
    void *pinfo = NULL;
    if (SUCCEEDED(svt->GetPlaybackInfo(session, &pinfo)) && pinfo) {
        int32_t st = 0;
        const RtGsmtcPlaybackInfoVtbl *pvt = (const RtGsmtcPlaybackInfoVtbl *)((RtObj *)pinfo)->lpVtbl;
        if (SUCCEEDED(pvt->PlaybackStatus(pinfo, &st)) && st >= 0 && st <= 5) {
            out->status = (uint32_t)st;
            out->playing = (st == 4) ? 1u : 0u;
        }
        rt_release(pinfo);
    }

    /* 2. Timeline position & duration (100ns ticks -> ms) */
    void *timeline = NULL;
    if (SUCCEEDED(svt->GetTimelineProperties(session, &timeline)) && timeline) {
        int64_t t_start = 0, t_end = 0, t_pos = 0;
        const RtGsmtcTimelineVtbl *tvt = (const RtGsmtcTimelineVtbl *)((RtObj *)timeline)->lpVtbl;
        if (SUCCEEDED(tvt->StartTime(timeline, &t_start)) &&
            SUCCEEDED(tvt->EndTime(timeline, &t_end)) &&
            SUCCEEDED(tvt->Position(timeline, &t_pos))) {
            int64_t dur_ticks = t_end > t_start ? (t_end - t_start) : 0;
            int64_t pos_ticks = t_pos > t_start ? (t_pos - t_start) : 0;
            if (dur_ticks > 0 && pos_ticks > dur_ticks) pos_ticks = dur_ticks;
            out->dur_ms = (uint64_t)(dur_ticks / 10000);
            out->pos_ms = (uint64_t)(pos_ticks / 10000);
        }
        rt_release(timeline);
    }

    /* 3. Media metadata & optional album art */
    void *props_op = NULL;
    if (SUCCEEDED(svt->TryGetMediaPropertiesAsync(session, &props_op)) && props_op) {
        if (rt_wait_async(props_op, cancel, user, deadline)) {
            void *props = NULL;
            const RtAsyncOpPtrVtbl *avt = (const RtAsyncOpPtrVtbl *)((RtObj *)props_op)->lpVtbl;
            if (SUCCEEDED(avt->GetResults(props_op, &props)) && props) {
                const RtGsmtcMediaPropsVtbl *mvt = (const RtGsmtcMediaPropsVtbl *)((RtObj *)props)->lpVtbl;
                HSTRING h_title = NULL, h_artist = NULL, h_album = NULL;
                if (SUCCEEDED(mvt->Title(props, &h_title))) {
                    rt_copy_hstring(&api, h_title, out->title, 64);
                    if (h_title) api.str_del(h_title);
                }
                if (SUCCEEDED(mvt->Artist(props, &h_artist))) {
                    rt_copy_hstring(&api, h_artist, out->artist, 64);
                    if (h_artist) api.str_del(h_artist);
                }
                WCHAR album[64];
                album[0] = 0;
                if (SUCCEEDED(mvt->AlbumTitle(props, &h_album))) {
                    rt_copy_hstring(&api, h_album, album, 64);
                    if (h_album) api.str_del(h_album);
                }
                uint64_t hash = 14695981039346656037ull;
                hash = fnv1a_wstr(hash, out->title);
                hash = fnv1a_wstr(hash, out->artist);
                hash = fnv1a_wstr(hash, album);
                out->art_hash = hash;
                if (want_art) {
                    if (prev_art_hash != 0 && hash == prev_art_hash) {
                        out->art_unchanged = 1;
                    } else {
                        void *thumb = NULL;
                        if (SUCCEEDED(mvt->Thumbnail(props, &thumb)) && thumb) {
                            if (decode_thumbnail_ref(&api, thumb, out->art_bgra, cancel, user, deadline)) {
                                out->art_valid = 1;
                                out->art_w = SHELF_MEDIA_ART_SIZE;
                                out->art_h = SHELF_MEDIA_ART_SIZE;
                            }
                            rt_release(thumb);
                        }
                    }
                }
                rt_release(props);
            }
        }
        rt_release(props_op);
    }

    rt_release(session);
    if (ro_owned) api.ro_uninit();
    winrt_unload(&api);
    return 1;
}

/* cmd: 1 = toggle play/pause, 2 = next, 3 = previous, 4 = seek to arg_ms */
int shelf_media_command(uint32_t cmd, uint64_t arg_ms, ShelfMediaCancel cancel, void *user) {
    if (cmd < 1u || cmd > 4u) return 0;
    WinRtApi api;
    if (!winrt_load(&api)) return 0;
    HRESULT ro_hr = api.ro_init(RO_INIT_MULTITHREADED);
    int ro_owned = SUCCEEDED(ro_hr);
    if (!ro_owned && ro_hr != RPC_E_CHANGED_MODE) {
        winrt_unload(&api);
        return 0;
    }

    ULONGLONG deadline = GetTickCount64() + 600u;
    int api_ok = 0;
    void *session = gsmtc_get_current_session(&api, cancel, user, deadline, &api_ok);
    int ok = 0;
    if (session) {
        const RtGsmtcSessionVtbl *svt = (const RtGsmtcSessionVtbl *)((RtObj *)session)->lpVtbl;
        void *op = NULL;
        HRESULT hr = E_FAIL;
        if (cmd == 1u) {
            hr = svt->TryTogglePlayPauseAsync(session, &op);
        } else if (cmd == 2u) {
            hr = svt->TrySkipNextAsync(session, &op);
        } else if (cmd == 3u) {
            hr = svt->TrySkipPreviousAsync(session, &op);
        } else if (cmd == 4u) {
            int64_t t_start = 0;
            void *timeline = NULL;
            if (SUCCEEDED(svt->GetTimelineProperties(session, &timeline)) && timeline) {
                const RtGsmtcTimelineVtbl *tvt = (const RtGsmtcTimelineVtbl *)((RtObj *)timeline)->lpVtbl;
                (void)tvt->StartTime(timeline, &t_start);
                rt_release(timeline);
            }
            int64_t target = t_start + (int64_t)arg_ms * 10000;
            hr = svt->TryChangePlaybackPositionAsync(session, target, &op);
        }
        if (SUCCEEDED(hr) && op) {
            if (rt_wait_async(op, cancel, user, deadline)) {
                unsigned char res = 0;
                const RtAsyncOpBoolVtbl *avt = (const RtAsyncOpBoolVtbl *)((RtObj *)op)->lpVtbl;
                if (SUCCEEDED(avt->GetResults(op, &res))) ok = (res != 0);
            }
            rt_release(op);
        }
        rt_release(session);
    }

    if (ro_owned) api.ro_uninit();
    winrt_unload(&api);
    return ok;
}
