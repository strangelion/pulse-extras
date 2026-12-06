/* Official Windows 10/11 Windows.UI.Composition HostBackdropBrush +
 * RoundedRectangleGeometry GeometricClip attached to isTopmost=FALSE on a
 * WS_EX_NOREDIRECTIONBITMAP HWND. Provides zero-latency, zero-flicker, ~0% CPU
 * DWM-composited desktop blur behind custom rounded pills without screen
 * capture. Gracefully returns 0 on older OSes or headless test desktops. */
#ifndef PULSE_RENDER_HOST_BACKDROP_WIN32_H
#define PULSE_RENDER_HOST_BACKDROP_WIN32_H
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>

#define PULSE_HOST_BACKDROP_PROP L"PulseExtras.Render.HostBackdrop.v1"

typedef struct { float x, y; } PulseFloat2;
_Static_assert(sizeof(PulseFloat2) == 8, "WinRT Vector2 ABI");

typedef struct { void *reserved[3]; } PulseHStringHeader;
_Static_assert(sizeof(PulseHStringHeader) == 24, "HSTRING_HEADER x64 ABI");

typedef struct { DWORD dwSize; int threadType; int apartmentType; } PulseDispatcherQueueOptions;
_Static_assert(sizeof(PulseDispatcherQueueOptions) == 12, "DispatcherQueueOptions ABI");

typedef HRESULT (WINAPI *PulseWinCreateStringRef)(LPCWSTR, UINT32, PulseHStringHeader *, void **);
typedef HRESULT (WINAPI *PulseRoActivateInstance)(void *, void **);
typedef HRESULT (WINAPI *PulseCreateDispatcherQueue)(PulseDispatcherQueueOptions, void **);

typedef struct PulseWinUnk PulseWinUnk;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseWinUnk *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseWinUnk *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseWinUnk *);
} PulseWinUnkVtbl;
struct PulseWinUnk { const PulseWinUnkVtbl *lpVtbl; };

typedef struct PulseCompDesktopInterop PulseCompDesktopInterop;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseCompDesktopInterop *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseCompDesktopInterop *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseCompDesktopInterop *);
    HRESULT (STDMETHODCALLTYPE *CreateDesktopWindowTarget)(PulseCompDesktopInterop *, HWND, BOOL, void **);
} PulseCompDesktopInteropVtbl;
struct PulseCompDesktopInterop { const PulseCompDesktopInteropVtbl *lpVtbl; };
_Static_assert(offsetof(PulseCompDesktopInteropVtbl, CreateDesktopWindowTarget) == 3 * sizeof(void *), "ICompositorDesktopInterop ABI");

typedef struct PulseWinCompositor PulseWinCompositor;
typedef struct {
    void *inspectable[6];
    void *reserved[16];
    HRESULT (STDMETHODCALLTYPE *CreateSpriteVisual)(PulseWinCompositor *, void **);
} PulseWinCompositorVtbl;
struct PulseWinCompositor { const PulseWinCompositorVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinCompositorVtbl, CreateSpriteVisual) == 22 * sizeof(void *), "ICompositor ABI");

typedef struct PulseWinCompositor3 PulseWinCompositor3;
typedef struct {
    void *inspectable[6];
    HRESULT (STDMETHODCALLTYPE *CreateHostBackdropBrush)(PulseWinCompositor3 *, void **);
} PulseWinCompositor3Vtbl;
struct PulseWinCompositor3 { const PulseWinCompositor3Vtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinCompositor3Vtbl, CreateHostBackdropBrush) == 6 * sizeof(void *), "ICompositor3 ABI");

typedef struct PulseWinCompositor5 PulseWinCompositor5;
typedef struct {
    void *inspectable[6];
    void *reserved[14];
    HRESULT (STDMETHODCALLTYPE *CreateRoundedRectangleGeometry)(PulseWinCompositor5 *, void **);
} PulseWinCompositor5Vtbl;
struct PulseWinCompositor5 { const PulseWinCompositor5Vtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinCompositor5Vtbl, CreateRoundedRectangleGeometry) == 20 * sizeof(void *), "ICompositor5 ABI");

typedef struct PulseWinCompositor6 PulseWinCompositor6;
typedef struct {
    void *inspectable[6];
    void *reserved[1];
    HRESULT (STDMETHODCALLTYPE *CreateGeometricClipWithGeometry)(PulseWinCompositor6 *, void *, void **);
} PulseWinCompositor6Vtbl;
struct PulseWinCompositor6 { const PulseWinCompositor6Vtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinCompositor6Vtbl, CreateGeometricClipWithGeometry) == 7 * sizeof(void *), "ICompositor6 ABI");

typedef struct PulseWinCompTarget PulseWinCompTarget;
typedef struct {
    void *inspectable[6];
    void *reserved[1];
    HRESULT (STDMETHODCALLTYPE *SetRoot)(PulseWinCompTarget *, void *);
} PulseWinCompTargetVtbl;
struct PulseWinCompTarget { const PulseWinCompTargetVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinCompTargetVtbl, SetRoot) == 7 * sizeof(void *), "ICompositionTarget ABI");

typedef struct PulseWinSpriteVisual PulseWinSpriteVisual;
typedef struct {
    void *inspectable[6];
    void *reserved[1];
    HRESULT (STDMETHODCALLTYPE *SetBrush)(PulseWinSpriteVisual *, void *);
} PulseWinSpriteVisualVtbl;
struct PulseWinSpriteVisual { const PulseWinSpriteVisualVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinSpriteVisualVtbl, SetBrush) == 7 * sizeof(void *), "ISpriteVisual ABI");

typedef struct PulseWinVisual PulseWinVisual;
typedef struct {
    void *inspectable[6];
    void *reserved1[9];
    HRESULT (STDMETHODCALLTYPE *SetClip)(PulseWinVisual *, void *);
    void *reserved2[20];
    HRESULT (STDMETHODCALLTYPE *SetSize)(PulseWinVisual *, PulseFloat2);
} PulseWinVisualVtbl;
struct PulseWinVisual { const PulseWinVisualVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinVisualVtbl, SetClip) == 15 * sizeof(void *), "IVisual SetClip ABI");
_Static_assert(offsetof(PulseWinVisualVtbl, SetSize) == 36 * sizeof(void *), "IVisual SetSize ABI");

typedef struct PulseWinRoundedRectGeom PulseWinRoundedRectGeom;
typedef struct {
    void *inspectable[6];
    void *reserved1[1];
    HRESULT (STDMETHODCALLTYPE *SetCornerRadius)(PulseWinRoundedRectGeom *, PulseFloat2);
    void *reserved2[1];
    HRESULT (STDMETHODCALLTYPE *SetOffset)(PulseWinRoundedRectGeom *, PulseFloat2);
    void *reserved3[1];
    HRESULT (STDMETHODCALLTYPE *SetSize)(PulseWinRoundedRectGeom *, PulseFloat2);
} PulseWinRoundedRectGeomVtbl;
struct PulseWinRoundedRectGeom { const PulseWinRoundedRectGeomVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinRoundedRectGeomVtbl, SetCornerRadius) == 7 * sizeof(void *), "IRoundedRect SetCornerRadius ABI");
_Static_assert(offsetof(PulseWinRoundedRectGeomVtbl, SetOffset) == 9 * sizeof(void *), "IRoundedRect SetOffset ABI");
_Static_assert(offsetof(PulseWinRoundedRectGeomVtbl, SetSize) == 11 * sizeof(void *), "IRoundedRect SetSize ABI");

typedef struct {
    HMODULE combase, coremsg;
    PulseWinUnk *dq_controller;
    PulseWinUnk *raw_compositor;
    PulseWinCompositor *compositor;
    PulseWinCompositor3 *compositor3;
    PulseWinCompositor5 *compositor5;
    PulseWinCompositor6 *compositor6;
    PulseCompDesktopInterop *interop;
    PulseWinUnk *desktop_target;
    PulseWinCompTarget *target;
    PulseWinSpriteVisual *sprite;
    PulseWinVisual *visual;
    PulseWinUnk *backdrop_brush;
    PulseWinUnk *brush;
    PulseWinRoundedRectGeom *round_geom;
    PulseWinUnk *geom_base;
    PulseWinUnk *geom_clip;
    PulseWinUnk *clip_base;
    int last_w, last_h;
    float last_r;
} PulseHostBackdrop;

static inline void pulse_hb_release(void **ptr) {
    if (*ptr) {
        PulseWinUnk *u = (PulseWinUnk *)(*ptr);
        u->lpVtbl->Release(u);
        *ptr = NULL;
    }
}

static inline void pulse_host_backdrop_free(PulseHostBackdrop *b) {
    if (!b) return;
    if (b->target) (void)b->target->lpVtbl->SetRoot(b->target, NULL);
    pulse_hb_release((void **)&b->clip_base);
    pulse_hb_release((void **)&b->geom_clip);
    pulse_hb_release((void **)&b->geom_base);
    pulse_hb_release((void **)&b->round_geom);
    pulse_hb_release((void **)&b->brush);
    pulse_hb_release((void **)&b->backdrop_brush);
    pulse_hb_release((void **)&b->visual);
    pulse_hb_release((void **)&b->sprite);
    pulse_hb_release((void **)&b->target);
    pulse_hb_release((void **)&b->desktop_target);
    pulse_hb_release((void **)&b->interop);
    pulse_hb_release((void **)&b->compositor6);
    pulse_hb_release((void **)&b->compositor5);
    pulse_hb_release((void **)&b->compositor3);
    pulse_hb_release((void **)&b->compositor);
    pulse_hb_release((void **)&b->raw_compositor);
    pulse_hb_release((void **)&b->dq_controller);
    if (b->coremsg) FreeLibrary(b->coremsg);
    if (b->combase) FreeLibrary(b->combase);
    HeapFree(GetProcessHeap(), 0, b);
}

static inline int pulse_host_backdrop_active(HWND w) {
    return w && GetPropW(w, PULSE_HOST_BACKDROP_PROP) != NULL;
}

static inline void pulse_host_backdrop_detach(HWND w) {
    if (!w) return;
    PulseHostBackdrop *b = (PulseHostBackdrop *)RemovePropW(w, PULSE_HOST_BACKDROP_PROP);
    if (b) pulse_host_backdrop_free(b);
}

static inline void pulse_host_backdrop_update(HWND w, int width, int height, float radius) {
    if (!w || width <= 0 || height <= 0) return;
    PulseHostBackdrop *b = (PulseHostBackdrop *)GetPropW(w, PULSE_HOST_BACKDROP_PROP);
    if (!b || !b->visual || !b->round_geom) return;
    float max_r = (float)(width < height ? width : height) * 0.5f;
    float r = radius < 0.0f ? 0.0f : (radius > max_r ? max_r : radius);
    if (b->last_w == width && b->last_h == height && fabsf(b->last_r - r) < 0.05f) return;
    PulseFloat2 sz = { (float)width, (float)height };
    PulseFloat2 off = { 0.0f, 0.0f };
    PulseFloat2 rad = { r, r };
    (void)b->visual->lpVtbl->SetSize(b->visual, sz);
    (void)b->round_geom->lpVtbl->SetOffset(b->round_geom, off);
    (void)b->round_geom->lpVtbl->SetSize(b->round_geom, sz);
    (void)b->round_geom->lpVtbl->SetCornerRadius(b->round_geom, rad);
    b->last_w = width;
    b->last_h = height;
    b->last_r = r;
}

static inline int pulse_host_backdrop_attach(HWND w) {
    if (!w || !IsWindow(w) || GetWindowThreadProcessId(w, NULL) != GetCurrentThreadId()) return 0;
    if (GetPropW(w, PULSE_HOST_BACKDROP_PROP)) return 1;
    LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (!(ex & WS_EX_NOREDIRECTIONBITMAP) || (ex & WS_EX_LAYERED)) return 0;
    HIGHCONTRASTW hc = { .cbSize = sizeof(hc) };
    if (GetSystemMetrics(SM_REMOTESESSION) ||
        (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON))) {
        return 0;
    }

    static const GUID iid_compositor = { 0xb403ca50, 0x7f8c, 0x4e83, { 0x98, 0x5f, 0xcc, 0x45, 0x06, 0x00, 0x36, 0xd8 } };
    static const GUID iid_compositor3 = { 0xc9dd8ef0, 0x6eb1, 0x4e3c, { 0xa6, 0x58, 0x67, 0x5d, 0x9c, 0x64, 0xd4, 0xab } };
    static const GUID iid_compositor5 = { 0x48ea31ad, 0x7fcd, 0x4076, { 0xa7, 0x9c, 0x90, 0xcc, 0x4b, 0x85, 0x2c, 0x9b } };
    static const GUID iid_compositor6 = { 0x7a38b2bd, 0xcec8, 0x4eeb, { 0x83, 0x0f, 0xd8, 0xd0, 0x7a, 0xed, 0xeb, 0xc3 } };
    static const GUID iid_desktop_interop = { 0x29e691fa, 0x4567, 0x4dca, { 0xb3, 0x19, 0xd0, 0xf2, 0x07, 0xeb, 0x68, 0x07 } };
    static const GUID iid_comp_target = { 0xa1bea8ba, 0xd726, 0x4663, { 0x81, 0x29, 0x6b, 0x5e, 0x79, 0x27, 0xff, 0xa6 } };
    static const GUID iid_visual = { 0x117e202d, 0xa859, 0x4c89, { 0x87, 0x3b, 0xc2, 0xaa, 0x56, 0x67, 0x88, 0xe3 } };
    static const GUID iid_brush = { 0xab0d7608, 0x30c0, 0x40e9, { 0xb5, 0x68, 0xb6, 0x0a, 0x6b, 0xd1, 0xfb, 0x46 } };
    static const GUID iid_geometry = { 0xe985217c, 0x6a17, 0x4207, { 0xab, 0xd8, 0x5f, 0xd3, 0xdd, 0x61, 0x2a, 0x9d } };
    static const GUID iid_clip = { 0x1ccd2a52, 0xcfc7, 0x4ace, { 0x99, 0x83, 0x14, 0x6b, 0xb8, 0xeb, 0x6a, 0x3c } };

    PulseHostBackdrop *b = (PulseHostBackdrop *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*b));
    if (!b) return 0;

    b->combase = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!b->combase) goto fail;
    PulseWinCreateStringRef create_str = (PulseWinCreateStringRef)(void *)GetProcAddress(b->combase, "WindowsCreateStringReference");
    PulseRoActivateInstance ro_activate = (PulseRoActivateInstance)(void *)GetProcAddress(b->combase, "RoActivateInstance");
    if (!create_str || !ro_activate) goto fail;

    static const WCHAR class_name[] = L"Windows.UI.Composition.Compositor";
    PulseHStringHeader hdr = { 0 };
    void *hstr = NULL;
    if (FAILED(create_str(class_name, (UINT32)(sizeof(class_name) / sizeof(class_name[0]) - 1u), &hdr, &hstr))) goto fail;

    HRESULT hr = ro_activate(hstr, (void **)&b->raw_compositor);
    if (FAILED(hr) || !b->raw_compositor) {
        /* Lazily create a current-thread DispatcherQueue only if the host does not own one. */
        b->coremsg = LoadLibraryExW(L"coremessaging.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        PulseCreateDispatcherQueue create_dq = b->coremsg ? (PulseCreateDispatcherQueue)(void *)GetProcAddress(b->coremsg, "CreateDispatcherQueueController") : NULL;
        if (!create_dq) goto fail;
        PulseDispatcherQueueOptions opts = { sizeof(opts), 2 /* DQTYPE_THREAD_CURRENT */, 0 /* DQTAT_COM_NONE */ };
        if (FAILED(create_dq(opts, (void **)&b->dq_controller)) || !b->dq_controller) goto fail;
        hr = ro_activate(hstr, (void **)&b->raw_compositor);
        if (FAILED(hr) || !b->raw_compositor) goto fail;
    }

    if (FAILED(b->raw_compositor->lpVtbl->QueryInterface(b->raw_compositor, &iid_compositor, (void **)&b->compositor)) || !b->compositor) goto fail;
    if (FAILED(b->raw_compositor->lpVtbl->QueryInterface(b->raw_compositor, &iid_compositor3, (void **)&b->compositor3)) || !b->compositor3) goto fail;
    if (FAILED(b->raw_compositor->lpVtbl->QueryInterface(b->raw_compositor, &iid_compositor5, (void **)&b->compositor5)) || !b->compositor5) goto fail;
    if (FAILED(b->raw_compositor->lpVtbl->QueryInterface(b->raw_compositor, &iid_compositor6, (void **)&b->compositor6)) || !b->compositor6) goto fail;
    if (FAILED(b->raw_compositor->lpVtbl->QueryInterface(b->raw_compositor, &iid_desktop_interop, (void **)&b->interop)) || !b->interop) goto fail;

    /* Attach to isTopmost=FALSE so PulseCompPresenter's isTopmost=TRUE D2D foreground renders over us. */
    if (FAILED(b->interop->lpVtbl->CreateDesktopWindowTarget(b->interop, w, FALSE, (void **)&b->desktop_target)) || !b->desktop_target) goto fail;
    if (FAILED(b->desktop_target->lpVtbl->QueryInterface(b->desktop_target, &iid_comp_target, (void **)&b->target)) || !b->target) goto fail;

    if (FAILED(b->compositor3->lpVtbl->CreateHostBackdropBrush(b->compositor3, (void **)&b->backdrop_brush)) || !b->backdrop_brush) goto fail;
    if (FAILED(b->backdrop_brush->lpVtbl->QueryInterface(b->backdrop_brush, &iid_brush, (void **)&b->brush)) || !b->brush) goto fail;

    if (FAILED(b->compositor->lpVtbl->CreateSpriteVisual(b->compositor, (void **)&b->sprite)) || !b->sprite) goto fail;
    if (FAILED(((PulseWinUnk *)b->sprite)->lpVtbl->QueryInterface((PulseWinUnk *)b->sprite, &iid_visual, (void **)&b->visual)) || !b->visual) goto fail;
    if (FAILED(b->sprite->lpVtbl->SetBrush(b->sprite, b->brush))) goto fail;

    if (FAILED(b->compositor5->lpVtbl->CreateRoundedRectangleGeometry(b->compositor5, (void **)&b->round_geom)) || !b->round_geom) goto fail;
    if (FAILED(((PulseWinUnk *)b->round_geom)->lpVtbl->QueryInterface((PulseWinUnk *)b->round_geom, &iid_geometry, (void **)&b->geom_base)) || !b->geom_base) goto fail;

    if (FAILED(b->compositor6->lpVtbl->CreateGeometricClipWithGeometry(b->compositor6, b->geom_base, (void **)&b->geom_clip)) || !b->geom_clip) goto fail;
    if (FAILED(b->geom_clip->lpVtbl->QueryInterface(b->geom_clip, &iid_clip, (void **)&b->clip_base)) || !b->clip_base) goto fail;

    if (FAILED(b->visual->lpVtbl->SetClip(b->visual, b->clip_base))) goto fail;
    if (FAILED(b->target->lpVtbl->SetRoot(b->target, b->visual))) goto fail;

    if (!SetPropW(w, PULSE_HOST_BACKDROP_PROP, (HANDLE)b)) goto fail;
    RECT rc = { 0 };
    if (GetClientRect(w, &rc) && rc.right > 0 && rc.bottom > 0) {
        pulse_host_backdrop_update(w, rc.right, rc.bottom, (float)(rc.bottom < rc.right ? rc.bottom : rc.right) * 0.5f);
    }
    return 1;

fail:
    pulse_host_backdrop_free(b);
    return 0;
}

#endif
