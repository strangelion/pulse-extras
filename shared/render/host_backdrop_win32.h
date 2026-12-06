/* Official Windows 10/11 Windows.UI.Composition HostBackdropBrush +
 * D2D1 GaussianBlurEffect (via IGraphicsEffectD2D1Interop, zero Win2D DLL) +
 * RoundedRectangleGeometry GeometricClip attached to isTopmost=FALSE on a
 * WS_EX_NOREDIRECTIONBITMAP HWND. Provides zero-latency, zero-flicker, ~0% CPU
 * real DWM-blurred frosted desktop glass behind custom rounded pills without
 * screen capture. Gracefully falls back on older OSes or headless desktops. */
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
typedef HRESULT (WINAPI *PulseRoGetActivationFactory)(void *, REFIID, void **);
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
    void *reserved1[5];
    HRESULT (STDMETHODCALLTYPE *CreateEffectFactory)(PulseWinCompositor *, void *, void **);
    void *reserved2[10];
    HRESULT (STDMETHODCALLTYPE *CreateSpriteVisual)(PulseWinCompositor *, void **);
} PulseWinCompositorVtbl;
struct PulseWinCompositor { const PulseWinCompositorVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinCompositorVtbl, CreateEffectFactory) == 11 * sizeof(void *), "ICompositor CreateEffectFactory ABI");
_Static_assert(offsetof(PulseWinCompositorVtbl, CreateSpriteVisual) == 22 * sizeof(void *), "ICompositor CreateSpriteVisual ABI");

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

typedef struct PulseWinEffectFactory PulseWinEffectFactory;
typedef struct {
    void *inspectable[6];
    HRESULT (STDMETHODCALLTYPE *CreateBrush)(PulseWinEffectFactory *, void **);
} PulseWinEffectFactoryVtbl;
struct PulseWinEffectFactory { const PulseWinEffectFactoryVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinEffectFactoryVtbl, CreateBrush) == 6 * sizeof(void *), "ICompositionEffectFactory ABI");

typedef struct PulseWinEffectBrush PulseWinEffectBrush;
typedef struct {
    void *inspectable[6];
    void *reserved[1];
    HRESULT (STDMETHODCALLTYPE *SetSourceParameter)(PulseWinEffectBrush *, void *, void *);
} PulseWinEffectBrushVtbl;
struct PulseWinEffectBrush { const PulseWinEffectBrushVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinEffectBrushVtbl, SetSourceParameter) == 7 * sizeof(void *), "ICompositionEffectBrush ABI");

typedef struct PulseWinSourceParamFactory PulseWinSourceParamFactory;
typedef struct {
    void *inspectable[6];
    HRESULT (STDMETHODCALLTYPE *Create)(PulseWinSourceParamFactory *, void *, void **);
} PulseWinSourceParamFactoryVtbl;
struct PulseWinSourceParamFactory { const PulseWinSourceParamFactoryVtbl *lpVtbl; };
_Static_assert(offsetof(PulseWinSourceParamFactoryVtbl, Create) == 6 * sizeof(void *), "ICompositionEffectSourceParameterFactory ABI");

typedef struct PulsePropValueStatics PulsePropValueStatics;
typedef struct {
    void *inspectable[6];
    void *reserved1[5];
    HRESULT (STDMETHODCALLTYPE *CreateUInt32)(PulsePropValueStatics *, UINT32, void **);
    void *reserved2[2];
    HRESULT (STDMETHODCALLTYPE *CreateSingle)(PulsePropValueStatics *, float, void **);
} PulsePropValueStaticsVtbl;
struct PulsePropValueStatics { const PulsePropValueStaticsVtbl *lpVtbl; };
_Static_assert(offsetof(PulsePropValueStaticsVtbl, CreateUInt32) == 11 * sizeof(void *), "IPropertyValueStatics CreateUInt32 ABI");
_Static_assert(offsetof(PulsePropValueStaticsVtbl, CreateSingle) == 14 * sizeof(void *), "IPropertyValueStatics CreateSingle ABI");

/* Minimal pure-C COM object implementing IGraphicsEffect + IGraphicsEffectSource +
 * IGraphicsEffectD2D1Interop for CLSID_D2D1GaussianBlur (no Win2D DLL needed). */
typedef struct PulseBlurEffect PulseBlurEffect;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseBlurEffect *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseBlurEffect *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseBlurEffect *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(PulseBlurEffect *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(PulseBlurEffect *, void **);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(PulseBlurEffect *, int *);
    HRESULT (STDMETHODCALLTYPE *get_Name)(PulseBlurEffect *, void **);
    HRESULT (STDMETHODCALLTYPE *put_Name)(PulseBlurEffect *, void *);
} PulseGraphicsEffectVtbl;
_Static_assert(offsetof(PulseGraphicsEffectVtbl, get_Name) == 6 * sizeof(void *), "IGraphicsEffect ABI");

typedef struct PulseBlurInterop PulseBlurInterop;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PulseBlurInterop *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(PulseBlurInterop *);
    ULONG (STDMETHODCALLTYPE *Release)(PulseBlurInterop *);
    HRESULT (STDMETHODCALLTYPE *GetEffectId)(PulseBlurInterop *, GUID *);
    HRESULT (STDMETHODCALLTYPE *GetNamedPropertyMapping)(PulseBlurInterop *, LPCWSTR, UINT *, UINT *);
    HRESULT (STDMETHODCALLTYPE *GetPropertyCount)(PulseBlurInterop *, UINT *);
    HRESULT (STDMETHODCALLTYPE *GetProperty)(PulseBlurInterop *, UINT, void **);
    HRESULT (STDMETHODCALLTYPE *GetSource)(PulseBlurInterop *, UINT, void **);
    HRESULT (STDMETHODCALLTYPE *GetSourceCount)(PulseBlurInterop *, UINT *);
} PulseEffectInteropVtbl;
_Static_assert(offsetof(PulseEffectInteropVtbl, GetSourceCount) == 8 * sizeof(void *), "IGraphicsEffectD2D1Interop ABI");

struct PulseBlurInterop { const PulseEffectInteropVtbl *lpVtbl; };
struct PulseBlurEffect {
    const PulseGraphicsEffectVtbl *lpVtbl;
    PulseBlurInterop interop;
    LONG refs;
    float blur_sigma;
    PulseWinUnk *source_param;
    PulsePropValueStatics *prop_statics;
};

static inline int pulse_hb_guid_eq(REFIID a, REFIID b) {
    return a && b && memcmp(a, b, sizeof(GUID)) == 0;
}

static inline ULONG STDMETHODCALLTYPE pulse_blur_addref(PulseBlurEffect *self) {
    return (ULONG)InterlockedIncrement(&self->refs);
}
static inline ULONG STDMETHODCALLTYPE pulse_blur_release(PulseBlurEffect *self) {
    ULONG n = (ULONG)InterlockedDecrement(&self->refs);
    if (n == 0) {
        if (self->source_param) self->source_param->lpVtbl->Release(self->source_param);
        if (self->prop_statics) ((PulseWinUnk *)self->prop_statics)->lpVtbl->Release((PulseWinUnk *)self->prop_statics);
        HeapFree(GetProcessHeap(), 0, self);
    }
    return n;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_qi(PulseBlurEffect *self, REFIID riid, void **out) {
    static const GUID iid_unk = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
    static const GUID iid_insp = { 0xaf86e2e0, 0xb12d, 0x4c6a, { 0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90 } };
    static const GUID iid_ge = { 0xcb51c0ce, 0x8fe6, 0x4636, { 0xb2, 0x02, 0x86, 0x1f, 0xaa, 0x07, 0xd8, 0xf3 } };
    static const GUID iid_ges = { 0x2d8f9ddc, 0x4339, 0x4eb9, { 0x92, 0x16, 0xf9, 0xde, 0xb7, 0x56, 0x58, 0xa2 } };
    static const GUID iid_d2d = { 0x2fc57384, 0xa068, 0x44d7, { 0xa3, 0x31, 0x30, 0x98, 0x2f, 0xcf, 0x71, 0x77 } };
    if (!out) return E_POINTER;
    *out = NULL;
    if (pulse_hb_guid_eq(riid, &iid_unk) || pulse_hb_guid_eq(riid, &iid_insp) ||
        pulse_hb_guid_eq(riid, &iid_ge) || pulse_hb_guid_eq(riid, &iid_ges)) {
        *out = self;
        pulse_blur_addref(self);
        return S_OK;
    }
    if (pulse_hb_guid_eq(riid, &iid_d2d)) {
        *out = &self->interop;
        pulse_blur_addref(self);
        return S_OK;
    }
    return E_NOINTERFACE;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_iids(PulseBlurEffect *self, ULONG *count, IID **iids) {
    (void)self;
    if (count) *count = 0;
    if (iids) *iids = NULL;
    return S_OK;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_class(PulseBlurEffect *self, void **name) {
    (void)self;
    if (name) *name = NULL;
    return S_OK;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_trust(PulseBlurEffect *self, int *level) {
    (void)self;
    if (level) *level = 0;
    return S_OK;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_name(PulseBlurEffect *self, void **name) {
    (void)self;
    if (name) *name = NULL;
    return S_OK;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_put_name(PulseBlurEffect *self, void *name) {
    (void)self; (void)name;
    return S_OK;
}
static inline PulseBlurEffect *pulse_blur_from_interop(PulseBlurInterop *p) {
    return (PulseBlurEffect *)((char *)p - offsetof(PulseBlurEffect, interop));
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_i_qi(PulseBlurInterop *p, REFIID riid, void **out) {
    return pulse_blur_qi(pulse_blur_from_interop(p), riid, out);
}
static inline ULONG STDMETHODCALLTYPE pulse_blur_i_addref(PulseBlurInterop *p) {
    return pulse_blur_addref(pulse_blur_from_interop(p));
}
static inline ULONG STDMETHODCALLTYPE pulse_blur_i_release(PulseBlurInterop *p) {
    return pulse_blur_release(pulse_blur_from_interop(p));
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_effect_id(PulseBlurInterop *p, GUID *id) {
    (void)p;
    if (!id) return E_POINTER;
    /* CLSID_D2D1GaussianBlur = {1FEB6D69-2FE6-4AC9-8C58-1D7F93E7A6A5} */
    static const GUID clsid_blur = { 0x1feb6d69, 0x2fe6, 0x4ac9, { 0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5 } };
    *id = clsid_blur;
    return S_OK;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_mapping(PulseBlurInterop *p, LPCWSTR name, UINT *idx, UINT *map) {
    (void)p; (void)name; (void)idx; (void)map;
    return E_INVALIDARG;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_prop_count(PulseBlurInterop *p, UINT *count) {
    (void)p;
    if (!count) return E_POINTER;
    *count = 3u;
    return S_OK;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_prop(PulseBlurInterop *p, UINT idx, void **val) {
    PulseBlurEffect *self = pulse_blur_from_interop(p);
    if (!val || !self->prop_statics) return E_INVALIDARG;
    *val = NULL;
    if (idx == 0u) return self->prop_statics->lpVtbl->CreateSingle(self->prop_statics, self->blur_sigma, val);
    if (idx == 1u) return self->prop_statics->lpVtbl->CreateUInt32(self->prop_statics, 1u /* BALANCED */, val);
    if (idx == 2u) return self->prop_statics->lpVtbl->CreateUInt32(self->prop_statics, 1u /* HARD */, val);
    return E_INVALIDARG;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_source(PulseBlurInterop *p, UINT idx, void **src) {
    PulseBlurEffect *self = pulse_blur_from_interop(p);
    if (!src) return E_POINTER;
    *src = NULL;
    if (idx != 0u || !self->source_param) return E_INVALIDARG;
    self->source_param->lpVtbl->AddRef(self->source_param);
    *src = self->source_param;
    return S_OK;
}
static inline HRESULT STDMETHODCALLTYPE pulse_blur_get_source_count(PulseBlurInterop *p, UINT *count) {
    (void)p;
    if (!count) return E_POINTER;
    *count = 1u;
    return S_OK;
}

typedef struct {
    HMODULE combase, coremsg;
    PulseWinCreateStringRef create_str;
    PulseRoGetActivationFactory get_factory;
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
    PulseWinUnk *raw_brush;
    PulseWinUnk *effect_brush_unk;
    PulseWinUnk *active_brush;
    PulseWinRoundedRectGeom *round_geom;
    PulseWinUnk *geom_base;
    PulseWinUnk *geom_clip;
    PulseWinUnk *clip_base;
    int last_w, last_h;
    float last_r, blur_sigma;
} PulseHostBackdrop;

static inline void pulse_hb_release(void **ptr) {
    if (*ptr) {
        PulseWinUnk *u = (PulseWinUnk *)(*ptr);
        u->lpVtbl->Release(u);
        *ptr = NULL;
    }
}

static inline int pulse_hb_apply_blur(PulseHostBackdrop *b, float sigma) {
    if (!b || !b->compositor || !b->sprite || !b->raw_brush || !b->create_str || !b->get_factory) return 0;
    float clamped = sigma < 0.0f ? 0.0f : (sigma > 48.0f ? 48.0f : sigma);
    if (b->effect_brush_unk && fabsf(b->blur_sigma - clamped) < 0.25f) return 1;

    static const GUID iid_src_factory = { 0xb3d9f276, 0xaba3, 0x4724, { 0xac, 0xf3, 0xd0, 0x39, 0x74, 0x64, 0xdb, 0x1c } };
    static const GUID iid_ges = { 0x2d8f9ddc, 0x4339, 0x4eb9, { 0x92, 0x16, 0xf9, 0xde, 0xb7, 0x56, 0x58, 0xa2 } };
    static const GUID iid_prop_statics = { 0x629bdbc8, 0xd932, 0x4ff4, { 0x96, 0xb9, 0x8d, 0x96, 0xc5, 0xc1, 0xe8, 0x58 } };
    static const GUID iid_eff_factory = { 0xbe5624af, 0xba7e, 0x4510, { 0x98, 0x50, 0x41, 0xc0, 0xb4, 0xff, 0x74, 0xdf } };
    static const GUID iid_eff_brush = { 0xbf7f795e, 0x83cc, 0x44bf, { 0xa4, 0x47, 0x3e, 0x3c, 0x07, 0x17, 0x89, 0xec } };
    static const GUID iid_brush = { 0xab0d7608, 0x30c0, 0x40e9, { 0xb5, 0x68, 0xb6, 0x0a, 0x6b, 0xd1, 0xfb, 0x46 } };
    static const PulseGraphicsEffectVtbl ge_vtbl = {
        pulse_blur_qi, pulse_blur_addref, pulse_blur_release,
        pulse_blur_get_iids, pulse_blur_get_class, pulse_blur_get_trust,
        pulse_blur_get_name, pulse_blur_put_name
    };
    static const PulseEffectInteropVtbl d2d_vtbl = {
        pulse_blur_i_qi, pulse_blur_i_addref, pulse_blur_i_release,
        pulse_blur_get_effect_id, pulse_blur_get_mapping,
        pulse_blur_get_prop_count, pulse_blur_get_prop,
        pulse_blur_get_source, pulse_blur_get_source_count
    };

    static const WCHAR src_cls[] = L"Windows.UI.Composition.CompositionEffectSourceParameter";
    static const WCHAR prop_cls[] = L"Windows.Foundation.PropertyValue";
    static const WCHAR param_name[] = L"Backdrop";

    PulseHStringHeader h1 = { 0 }, h2 = { 0 }, h3 = { 0 };
    void *s_src_cls = NULL, *s_prop_cls = NULL, *s_param = NULL;
    PulseWinSourceParamFactory *src_fac = NULL;
    PulseWinUnk *src_param_raw = NULL, *src_param_ges = NULL;
    PulsePropValueStatics *prop_stat = NULL;
    PulseBlurEffect *blur_obj = NULL;
    PulseWinUnk *eff_fac_raw = NULL;
    PulseWinEffectFactory *eff_fac = NULL;
    PulseWinUnk *eff_brush_raw = NULL;
    PulseWinEffectBrush *eff_brush = NULL;
    PulseWinUnk *new_brush = NULL;
    int ok = 0;

    if (FAILED(b->create_str(src_cls, (UINT32)(sizeof(src_cls) / sizeof(src_cls[0]) - 1u), &h1, &s_src_cls))) goto cleanup;
    if (FAILED(b->create_str(prop_cls, (UINT32)(sizeof(prop_cls) / sizeof(prop_cls[0]) - 1u), &h2, &s_prop_cls))) goto cleanup;
    if (FAILED(b->create_str(param_name, (UINT32)(sizeof(param_name) / sizeof(param_name[0]) - 1u), &h3, &s_param))) goto cleanup;

    if (FAILED(b->get_factory(s_src_cls, &iid_src_factory, (void **)&src_fac)) || !src_fac) goto cleanup;
    if (FAILED(src_fac->lpVtbl->Create(src_fac, s_param, (void **)&src_param_raw)) || !src_param_raw) goto cleanup;
    if (FAILED(src_param_raw->lpVtbl->QueryInterface(src_param_raw, &iid_ges, (void **)&src_param_ges)) || !src_param_ges) goto cleanup;
    if (FAILED(b->get_factory(s_prop_cls, &iid_prop_statics, (void **)&prop_stat)) || !prop_stat) goto cleanup;

    blur_obj = (PulseBlurEffect *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*blur_obj));
    if (!blur_obj) goto cleanup;
    blur_obj->lpVtbl = &ge_vtbl;
    blur_obj->interop.lpVtbl = &d2d_vtbl;
    blur_obj->refs = 1;
    blur_obj->blur_sigma = clamped;
    blur_obj->source_param = src_param_ges; src_param_ges = NULL;
    blur_obj->prop_statics = prop_stat; prop_stat = NULL;

    if (FAILED(b->compositor->lpVtbl->CreateEffectFactory(b->compositor, blur_obj, (void **)&eff_fac_raw)) || !eff_fac_raw) goto cleanup;
    if (FAILED(eff_fac_raw->lpVtbl->QueryInterface(eff_fac_raw, &iid_eff_factory, (void **)&eff_fac)) || !eff_fac) goto cleanup;
    if (FAILED(eff_fac->lpVtbl->CreateBrush(eff_fac, (void **)&eff_brush_raw)) || !eff_brush_raw) goto cleanup;
    if (FAILED(eff_brush_raw->lpVtbl->QueryInterface(eff_brush_raw, &iid_eff_brush, (void **)&eff_brush)) || !eff_brush) goto cleanup;
    if (FAILED(eff_brush->lpVtbl->SetSourceParameter(eff_brush, s_param, b->raw_brush))) goto cleanup;
    if (FAILED(eff_brush_raw->lpVtbl->QueryInterface(eff_brush_raw, &iid_brush, (void **)&new_brush)) || !new_brush) goto cleanup;
    if (FAILED(b->sprite->lpVtbl->SetBrush(b->sprite, new_brush))) goto cleanup;

    pulse_hb_release((void **)&b->active_brush);
    pulse_hb_release((void **)&b->effect_brush_unk);
    b->effect_brush_unk = eff_brush_raw; eff_brush_raw = NULL;
    b->active_brush = new_brush; new_brush = NULL;
    b->blur_sigma = clamped;
    ok = 1;

cleanup:
    pulse_hb_release((void **)&new_brush);
    pulse_hb_release((void **)&eff_brush);
    pulse_hb_release((void **)&eff_brush_raw);
    pulse_hb_release((void **)&eff_fac);
    pulse_hb_release((void **)&eff_fac_raw);
    if (blur_obj) pulse_blur_release(blur_obj);
    pulse_hb_release((void **)&prop_stat);
    pulse_hb_release((void **)&src_param_ges);
    pulse_hb_release((void **)&src_param_raw);
    pulse_hb_release((void **)&src_fac);
    return ok;
}

static inline void pulse_host_backdrop_free(PulseHostBackdrop *b) {
    if (!b) return;
    if (b->target) (void)b->target->lpVtbl->SetRoot(b->target, NULL);
    pulse_hb_release((void **)&b->clip_base);
    pulse_hb_release((void **)&b->geom_clip);
    pulse_hb_release((void **)&b->geom_base);
    pulse_hb_release((void **)&b->round_geom);
    pulse_hb_release((void **)&b->active_brush);
    pulse_hb_release((void **)&b->effect_brush_unk);
    pulse_hb_release((void **)&b->raw_brush);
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

static inline void pulse_host_backdrop_set_blur(HWND w, float sigma) {
    if (!w) return;
    PulseHostBackdrop *b = (PulseHostBackdrop *)GetPropW(w, PULSE_HOST_BACKDROP_PROP);
    if (!b) return;
    (void)pulse_hb_apply_blur(b, sigma);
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
    b->create_str = (PulseWinCreateStringRef)(void *)GetProcAddress(b->combase, "WindowsCreateStringReference");
    PulseRoActivateInstance ro_activate = (PulseRoActivateInstance)(void *)GetProcAddress(b->combase, "RoActivateInstance");
    b->get_factory = (PulseRoGetActivationFactory)(void *)GetProcAddress(b->combase, "RoGetActivationFactory");
    if (!b->create_str || !ro_activate) goto fail;

    static const WCHAR class_name[] = L"Windows.UI.Composition.Compositor";
    PulseHStringHeader hdr = { 0 };
    void *hstr = NULL;
    if (FAILED(b->create_str(class_name, (UINT32)(sizeof(class_name) / sizeof(class_name[0]) - 1u), &hdr, &hstr))) goto fail;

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
    if (FAILED(b->backdrop_brush->lpVtbl->QueryInterface(b->backdrop_brush, &iid_brush, (void **)&b->raw_brush)) || !b->raw_brush) goto fail;

    if (FAILED(b->compositor->lpVtbl->CreateSpriteVisual(b->compositor, (void **)&b->sprite)) || !b->sprite) goto fail;
    if (FAILED(((PulseWinUnk *)b->sprite)->lpVtbl->QueryInterface((PulseWinUnk *)b->sprite, &iid_visual, (void **)&b->visual)) || !b->visual) goto fail;

    /* Upgrade HostBackdropBrush with a real DWM GaussianBlurEffect (falls back to raw brush if unsupported). */
    b->blur_sigma = -1.0f;
    if (!pulse_hb_apply_blur(b, 14.0f)) {
        if (FAILED(b->sprite->lpVtbl->SetBrush(b->sprite, b->raw_brush))) goto fail;
    }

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
