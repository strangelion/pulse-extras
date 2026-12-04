/* Silent one-shot Win32 Threadpool work item for Smart Shelf internal UI tasks
 * (weather, GSMTC media, Shell thumbnails, Photo Frame decode).
 * Keeps silent background I/O out of Pulse's user-visible Task Progress dialog
 * without spawning independent polling threads. Pins the module for the duration
 * of each callback via FreeLibraryWhenCallbackReturns. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>

typedef void (*ShelfBgFn)(void *user);

typedef struct {
    PTP_WORK work;
    ShelfBgFn fn;
    void *user;
    HMODULE mod;
    volatile LONG done;
} ShelfBgSlot;

static VOID CALLBACK shelf_bg_cb(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WORK work) {
    (void)work;
    ShelfBgSlot *slot = (ShelfBgSlot *)ctx;
    HMODULE mod = slot->mod;
    if (slot->fn) slot->fn(slot->user);
    InterlockedExchange(&slot->done, 1);
    if (mod) FreeLibraryWhenCallbackReturns(inst, mod);
}

void *shelf_bg_start(ShelfBgFn fn, void *user) {
    if (!fn) return NULL;
    ShelfBgSlot *slot = (ShelfBgSlot *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*slot));
    if (!slot) return NULL;
    slot->fn = fn;
    slot->user = user;
    (void)GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                             (LPCWSTR)(uintptr_t)&shelf_bg_cb, &slot->mod);
    slot->work = CreateThreadpoolWork(shelf_bg_cb, slot, NULL);
    if (!slot->work) {
        if (slot->mod) FreeLibrary(slot->mod);
        HeapFree(GetProcessHeap(), 0, slot);
        return NULL;
    }
    SubmitThreadpoolWork(slot->work);
    return slot;
}

int shelf_bg_poll(void *handle) {
    ShelfBgSlot *slot = (ShelfBgSlot *)handle;
    if (!slot) return 1;
    if (InterlockedCompareExchange(&slot->done, 1, 1) == 0) return 0;
    WaitForThreadpoolWorkCallbacks(slot->work, FALSE);
    CloseThreadpoolWork(slot->work);
    HeapFree(GetProcessHeap(), 0, slot);
    return 1;
}

void shelf_bg_wait_close(void *handle) {
    ShelfBgSlot *slot = (ShelfBgSlot *)handle;
    if (!slot) return;
    WaitForThreadpoolWorkCallbacks(slot->work, FALSE);
    CloseThreadpoolWork(slot->work);
    HeapFree(GetProcessHeap(), 0, slot);
}
