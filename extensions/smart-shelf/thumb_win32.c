/* Asynchronous Windows Shell file icon & image thumbnail loader for Smart Shelf.
 * Worker-thread only (invoked from host-managed async_host.Task); never runs on
 * the Pulse owner UI thread. Uses system-header IShellItemImageFactory::GetImage
 * for ordinary local paths only, converting each result to bounded 32x32 PBGRA. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define SHELF_THUMB_SLOTS 4u
#define SHELF_THUMB_SIZE 32u
#define SHELF_THUMB_BYTES (SHELF_THUMB_SIZE * SHELF_THUMB_SIZE * 4u)
#define SHELF_PHOTO_SLOTS 4u
#define SHELF_PHOTO_SIZE 64u
#define SHELF_PHOTO_BYTES (SHELF_PHOTO_SIZE * SHELF_PHOTO_SIZE * 4u)

typedef int (*ShelfThumbCancel)(void *);

typedef struct {
    uint32_t valid[SHELF_THUMB_SLOTS];
    uint8_t bgra[SHELF_THUMB_SLOTS][SHELF_THUMB_BYTES];
} ShelfThumbBatch;

typedef struct {
    uint32_t valid[SHELF_PHOTO_SLOTS];
    uint8_t bgra[SHELF_PHOTO_SLOTS][SHELF_PHOTO_BYTES];
} ShelfPhotoBatch;

static int hbitmap_to_pbgra(HBITMAP hbm, uint32_t dim, uint8_t *out_bgra) {
    if (!hbm || !out_bgra || dim == 0 || dim > 128u) return 0;
    size_t total = (size_t)dim * (size_t)dim * 4u;
    HDC screen = GetDC(NULL);
    if (!screen) return 0;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = (LONG)dim;
    bi.bmiHeader.biHeight = -(LONG)dim; /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    int got = GetDIBits(screen, hbm, 0, dim, out_bgra, &bi, DIB_RGB_COLORS);
    ReleaseDC(NULL, screen);
    if (got != (int)dim) return 0;

    /* Check if bitmap has any non-zero alpha; opaque photos/legacy DIBs may leave alpha 0. */
    int has_alpha = 0;
    for (size_t i = 0; i < total; i += 4) {
        if (out_bgra[i + 3] != 0) {
            has_alpha = 1;
            break;
        }
    }
    if (!has_alpha) {
        for (size_t i = 0; i < total; i += 4) {
            if (dim >= 64u || (out_bgra[i] | out_bgra[i + 1] | out_bgra[i + 2])) out_bgra[i + 3] = 255u;
        }
    } else {
        /* Ensure premultiplied alpha for Direct2D D2D1_ALPHA_MODE_PREMULTIPLIED. */
        for (size_t i = 0; i < total; i += 4) {
            uint32_t a = out_bgra[i + 3];
            if (a < 255u) {
                if (out_bgra[i] > a) out_bgra[i] = (uint8_t)((out_bgra[i] * a + 127u) / 255u);
                if (out_bgra[i + 1] > a) out_bgra[i + 1] = (uint8_t)((out_bgra[i + 1] * a + 127u) / 255u);
                if (out_bgra[i + 2] > a) out_bgra[i + 2] = (uint8_t)((out_bgra[i + 2] * a + 127u) / 255u);
            }
        }
    }
    return 1;
}

static int load_one_image(const unsigned char *utf8, size_t len, uint32_t dim, int prefer_thumb, uint8_t *out_bgra) {
    if (!utf8 || !len || len > 1024u || !out_bgra) return 0;
    WCHAR wpath[1028];
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)utf8, (int)len, wpath, 1024);
    if (wlen <= 0 || wlen >= 1024) return 0;
    wpath[wlen] = 0;

    static const GUID iid_img = {0xbcc18b79, 0xba16, 0x442f, {0x80, 0xc4, 0x8a, 0x59, 0xc3, 0x0c, 0x46, 0x3b}};
    IShellItemImageFactory *factory = NULL;
    HRESULT hr = SHCreateItemFromParsingName(wpath, NULL, &iid_img, (void **)&factory);
    if (FAILED(hr) || !factory) return 0;

    SIZE sz = {(LONG)dim, (LONG)dim};
    HBITMAP hbm = NULL;
    if (prefer_thumb) {
        hr = factory->lpVtbl->GetImage(factory, sz, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &hbm);
    }
    if (FAILED(hr) || !hbm) {
        hr = factory->lpVtbl->GetImage(factory, sz, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &hbm);
    }
    if (!prefer_thumb && (FAILED(hr) || !hbm)) {
        hr = factory->lpVtbl->GetImage(factory, sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm);
    }
    factory->lpVtbl->Release(factory);
    if (FAILED(hr) || !hbm) return 0;

    int ok = hbitmap_to_pbgra(hbm, dim, out_bgra);
    DeleteObject(hbm);
    return ok;
}

int shelf_thumb_load_batch(const unsigned char *const *paths, const size_t *lens, uint32_t count,
                           ShelfThumbBatch *out, ShelfThumbCancel cancel, void *user) {
    if (!out || !paths || !lens) return 0;
    for (uint32_t i = 0; i < SHELF_THUMB_SLOTS; i++) out->valid[i] = 0;
    if (count > SHELF_THUMB_SLOTS) count = SHELF_THUMB_SLOTS;
    if (!count) return 1;

    HRESULT co_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int co_owned = SUCCEEDED(co_hr);
    if (!co_owned && co_hr != RPC_E_CHANGED_MODE) return 0;

    for (uint32_t i = 0; i < count; i++) {
        if (cancel && cancel(user)) break;
        if (paths[i] && lens[i] > 0) {
            if (load_one_image(paths[i], lens[i], SHELF_THUMB_SIZE, 0, out->bgra[i])) {
                out->valid[i] = 1;
            }
        }
    }

    if (co_owned) CoUninitialize();
    return 1;
}

int shelf_photo_load_batch(const unsigned char *const *paths, const size_t *lens, uint32_t count,
                           ShelfPhotoBatch *out, ShelfThumbCancel cancel, void *user) {
    if (!out || !paths || !lens) return 0;
    for (uint32_t i = 0; i < SHELF_PHOTO_SLOTS; i++) out->valid[i] = 0;
    if (count > SHELF_PHOTO_SLOTS) count = SHELF_PHOTO_SLOTS;
    if (!count) return 1;

    HRESULT co_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int co_owned = SUCCEEDED(co_hr);
    if (!co_owned && co_hr != RPC_E_CHANGED_MODE) return 0;

    for (uint32_t i = 0; i < count; i++) {
        if (cancel && cancel(user)) break;
        if (paths[i] && lens[i] > 0) {
            if (load_one_image(paths[i], lens[i], SHELF_PHOTO_SIZE, 1, out->bgra[i])) {
                out->valid[i] = 1;
            }
        }
    }

    if (co_owned) CoUninitialize();
    return 1;
}
