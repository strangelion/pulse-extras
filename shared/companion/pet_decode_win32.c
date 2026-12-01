#define COBJMACROS
#include "pet_demo_win32.h"
#include <wincodec.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include <string.h>
#ifdef PULSE_PET_LIBWEBP
#include "src/webp/decode.h"
#include "src/webp/demux.h"
#include "pet_webp_budget.h"
int pet_webp_budget_begin(pet_webp_budget *budget);
int pet_webp_budget_end(void);
static SRWLOCK webp_decode_lock = SRWLOCK_INIT;
#endif

#define MAX_COMPRESSED (16u * 1024u * 1024u)

static uint8_t *read_handle(const pet_memory *memory, HANDLE file, DWORD limit, DWORD *length) {
    *length = 0;
    uint8_t *data = NULL;
    BY_HANDLE_FILE_INFORMATION info;
    LARGE_INTEGER zero = {0};
    if (!file || file == INVALID_HANDLE_VALUE || GetFileType(file) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > limit ||
        !SetFilePointerEx(file, zero, NULL, FILE_BEGIN)) return NULL;
    data = pet_alloc(memory, info.nFileSizeLow);
    if (!data) return NULL;
    DWORD total = 0;
    while (total < info.nFileSizeLow) {
        DWORD count = 0;
        if (!ReadFile(file, data + total, info.nFileSizeLow - total, &count, NULL) ||
            !count || count > info.nFileSizeLow - total) goto cleanup;
        total += count;
    }
    BYTE extra = 0;
    DWORD count = 0;
    if (!ReadFile(file, &extra, 1, &count, NULL) || count) goto cleanup;
    *length = total;
cleanup:
    if (!*length) { pet_free(memory, data, info.nFileSizeLow); data = NULL; }
    return data;
}

static BOOL fixed_path(HANDLE file, wchar_t *resolved, DWORD capacity) {
    DWORD n = GetFinalPathNameByHandleW(file, resolved, capacity,
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n < 7 || n >= capacity || resolved[0] != L'\\' || resolved[1] != L'\\' ||
        resolved[2] != L'?' || resolved[3] != L'\\' || resolved[5] != L':' ||
        resolved[6] != L'\\') return FALSE;
    wchar_t root[] = {resolved[4], L':', L'\\', L'\0'};
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

static HANDLE tracked_open_shared(const pet_memory *memory, const wchar_t *path, DWORD access, DWORD flags, DWORD share) {
    const pet_resources *r = memory->resource_bridge;
    if (!pet_reserve(r, PET_RESOURCE_FILE, 1)) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE file = CreateFileW(path, access, share, NULL, OPEN_EXISTING, flags, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        pet_release(r, PET_RESOURCE_FILE, 1);
        SetLastError(error);
    }
    return file;
}

static HANDLE tracked_open(const pet_memory *memory, const wchar_t *path, DWORD access, DWORD flags) {
    return tracked_open_shared(memory, path, access, flags, FILE_SHARE_READ);
}

static void tracked_close(const pet_memory *memory, HANDLE file) {
    if (CloseHandle(file)) pet_release(memory->resource_bridge, PET_RESOURCE_FILE, 1);
    else pet_cleanup_failed(memory->resource_bridge, PET_RESOURCE_FILE);
}

static uint8_t *read_local(const pet_memory *memory, const wchar_t *path, DWORD limit, DWORD *length) {
    *length = 0;
    HANDLE file = tracked_open(memory, path, GENERIC_READ,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    wchar_t resolved[32768];
    uint8_t *data = fixed_path(file, resolved, 32768) ? read_handle(memory, file, limit, length) : NULL;
    tracked_close(memory, file);
    return data;
}

/* Canonical local paths with pinned handles, not a race-free directory walk. */
static HANDLE package_handle_shared(const pet_memory *memory, const wchar_t *path, BOOL directory, DWORD share) {
    HANDLE file = tracked_open_shared(memory, path, directory ? FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES : GENERIC_READ,
        FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_SEQUENTIAL_SCAN), share);
    if (file == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Package handle: open failed (Win32 %lu).\n", (unsigned long)GetLastError());
        return NULL;
    }
    BY_HANDLE_FILE_INFORMATION info;
    wchar_t resolved[1024];
    if (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        (!!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != !!directory) ||
        (!directory && info.nNumberOfLinks != 1)) {
        fputs("Package handle: unsafe file attributes or link count.\n", stderr);
        tracked_close(memory, file);
        return NULL;
    }
    if (!fixed_path(file, resolved, 1024)) {
        fputs("Package handle: not a normalized fixed-drive path.\n", stderr);
        tracked_close(memory, file);
        return NULL;
    }
    if (CompareStringOrdinal(resolved, -1, path, -1, TRUE) != CSTR_EQUAL) {
        fputs("Package handle: normalized path mismatch.\n", stderr);
        tracked_close(memory, file);
        return NULL;
    }
    return file;
}

static HANDLE package_handle(const pet_memory *memory, const wchar_t *path, BOOL directory) {
    return package_handle_shared(memory, path, directory, FILE_SHARE_READ);
}

static BOOL join_path(wchar_t *out, size_t capacity, const wchar_t *root, const wchar_t *leaf) {
    size_t a = wcslen(root), b = wcslen(leaf);
    if (a >= capacity || b >= capacity || a + b + 2 > capacity) return FALSE;
    memcpy(out, root, a * sizeof(wchar_t));
    out[a] = L'\\';
    memcpy(out + a + 1, leaf, (b + 1) * sizeof(wchar_t));
    return TRUE;
}

static BOOL leaf_wide(const uint8_t *leaf, wchar_t *out, size_t capacity) {
    size_t i = 0;
    for (; i + 1 < capacity && leaf[i]; ++i) {
        uint8_t c = leaf[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-' || c == '.')) return FALSE;
        out[i] = (wchar_t)c;
    }
    if (!i || leaf[i]) return FALSE;
    out[i] = 0;
    return TRUE;
}

void pet_package_close(const pet_memory *memory, pet_package *package) {
    if (!package) return;
    for (unsigned i = 0; i < PET_PACKAGE_MAX; ++i) {
        if (package->outfit_files[i]) tracked_close(memory, package->outfit_files[i]);
        for (unsigned j = 0; j < PET_OUTFIT_SLOTS; ++j)
            if (package->files[i][j]) tracked_close(memory, package->files[i][j]);
    }
    if (package->wardrobe) tracked_close(memory, package->wardrobe);
    if (package->atlas) tracked_close(memory, package->atlas);
    if (package->activities) tracked_close(memory, package->activities);
    if (package->metadata) tracked_close(memory, package->metadata);
    if (package->root) tracked_close(memory, package->root);
    ZeroMemory(package, sizeof(*package));
}

typedef struct {
    const uint8_t *leaf;
    HANDLE *handle;
} inventory_file;

/* Exact case-sensitive inventory of one declared flat directory. Each
 * successful open remains owned by the package, including partial failure. */
static BOOL pin_inventory(const pet_memory *memory, const wchar_t *root, const wchar_t *directory,
    HANDLE *dir_handle, inventory_file *files, unsigned count) {
    wchar_t folder[1024], path[1024], leaf[80];
    if (!join_path(folder, 1024, root, directory)) return FALSE;
    DWORD attr = GetFileAttributesW(folder);
    if (attr == INVALID_FILE_ATTRIBUTES)
        return !count && GetLastError() == ERROR_FILE_NOT_FOUND;
    *dir_handle = package_handle(memory, folder, TRUE);
    if (!*dir_handle || !join_path(path, 1024, folder, L"*")) return FALSE;
    WIN32_FIND_DATAW found;
    if (!pet_reserve(memory->resource_bridge, PET_RESOURCE_FILE, 1)) return FALSE;
    HANDLE enumeration = FindFirstFileW(path, &found);
    if (enumeration == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        pet_release(memory->resource_bridge, PET_RESOURCE_FILE, 1);
        return !count && error == ERROR_FILE_NOT_FOUND;
    }
    BOOL ok = FALSE;
    unsigned seen = 0;
    do {
        if (wcscmp(found.cFileName, L".") == 0 || wcscmp(found.cFileName, L"..") == 0) continue;
        if (found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) goto cleanup;
        unsigned i = 0;
        for (; i < count; ++i) {
            if (!leaf_wide(files[i].leaf, leaf, 80)) goto cleanup;
            if (wcscmp(found.cFileName, leaf) == 0) break;
        }
        if (i == count || *files[i].handle || !join_path(path, 1024, folder, leaf) ||
            !(*files[i].handle = package_handle(memory, path, FALSE))) goto cleanup;
        ++seen;
    } while (FindNextFileW(enumeration, &found));
    ok = GetLastError() == ERROR_NO_MORE_FILES && seen == count;
cleanup:
    if (FindClose(enumeration)) pet_release(memory->resource_bridge, PET_RESOURCE_FILE, 1);
    else { pet_cleanup_failed(memory->resource_bridge, PET_RESOURCE_FILE); ok = FALSE; }
    return ok;
}

/* Hash the validated bytes already read from the pinned handle, without
 * another file read or allocating another compressed image buffer. */
static BOOL hash_file(pet_fingerprint_file *files, size_t *count, pet_hash_fn hash,
    const char *prefix, const char *leaf, const uint8_t *data, DWORD length) {
    if (!hash) return TRUE;
    if (*count >= PET_FINGERPRINT_MAX_FILES) return FALSE;
    pet_fingerprint_file *file = &files[*count];
    int n = snprintf((char *)file->path, sizeof(file->path), "%s%s", prefix, leaf);
    if (n <= 0 || (size_t)n >= sizeof(file->path)) return FALSE;
    file->size = length;
    hash(data, length, file->digest);
    ++*count;
    return TRUE;
}

BOOL pet_package_open(const pet_memory *memory, pet_package *package, const wchar_t *folder,
    const wchar_t *id, pet_package_parse_fn parse,
    pet_demo_validate_fn validate, pet_demo_validate_fn validate_activity,
    pet_hash_fn hash, pet_fingerprint_fn fingerprint, uint8_t *digest) {
    if (!package || package->root || !folder || !id || !parse || !validate || !validate_activity ||
        (digest && (!hash || !fingerprint))) return FALSE;
    if (!digest) hash = NULL;
    pet_fingerprint_file hashes[PET_FINGERPRINT_MAX_FILES];
    size_t hash_count = 0;
    wchar_t root[1024] = L"\\\\?\\";
    wchar_t path[1024], full[1020];
    DWORD n = GetFullPathNameW(folder, 1020, full, NULL);
    if (n < 4 || n >= 1020 || full[1] != L':' || full[2] != L'\\') {
        fputs("Package path: expected a bounded local DOS directory.\n", stderr);
        return FALSE;
    }
    /* GetFullPathName does not expand 8.3 aliases (common in TEMP).
     * Expand spelling before the strict normalized handle comparison.
     * GetLongPathName does not replace final reparse-point inspection. */
    n = GetLongPathNameW(full, root + 4, 1020);
    if (n < 4 || n >= 1020 || root[5] != L':' || root[6] != L'\\') {
        fputs("Package path: long-name normalization failed.\n", stderr);
        return FALSE;
    }
    while (n > 3 && root[n + 3] == L'\\') root[--n + 4] = 0;
    if (n <= 3) return FALSE;
    uint8_t id8[64];
    size_t id_len = wcslen(id);
    if (!id_len || id_len > sizeof(id8)) return FALSE;
    for (size_t i = 0; i < id_len; ++i) {
        if (id[i] > 127) return FALSE;
        id8[i] = (uint8_t)id[i];
    }
    uint8_t *data = NULL;
    HANDLE metadata = NULL;
    DWORD length = 0;
    BOOL ok = FALSE;
    const char *stage = "root";
    package->root = package_handle(memory, root, TRUE);
    if (!package->root) goto cleanup;
    stage = "metadata-open";
    if (!join_path(path, 1024, root, L"pet.json") ||
        !(metadata = package_handle(memory, path, FALSE))) goto cleanup;
    stage = "metadata-read";
    data = read_handle(memory, metadata, 128u * 1024u, &length);
    if (!data) goto cleanup;
    stage = "metadata-parse";
    if (parse(memory, data, length, id8, id_len, &package->meta) ||
        package->meta.count > PET_PACKAGE_MAX || package->meta.outfit_count > PET_PACKAGE_MAX || package->meta.rule_count > 32 ||
        (package->meta.version != 1 && package->meta.version != 2)) goto cleanup;
    if (!hash_file(hashes, &hash_count, hash, "", "pet.json", data, length)) goto cleanup;
    pet_free(memory, data, length); data = NULL;
    stage = "base-open";
    if (!join_path(path, 1024, root, L"spritesheet.webp") ||
        !(package->atlas = package_handle(memory, path, FALSE))) goto cleanup;
    stage = "base-read";
    data = read_handle(memory, package->atlas, MAX_COMPRESSED, &length);
    if (!data) goto cleanup;
    stage = "base-header";
    if (validate(package->meta.version, data, length)) goto cleanup;
    if (!hash_file(hashes, &hash_count, hash, "", "spritesheet.webp", data, length)) goto cleanup;
    pet_free(memory, data, length); data = NULL;
    inventory_file files[PET_PACKAGE_MAX * PET_OUTFIT_SLOTS];
    unsigned count = 0;
    for (unsigned i = 0; i < package->meta.outfit_count; ++i)
        files[count++] = (inventory_file){package->meta.outfits[i].leaf, &package->outfit_files[i]};
    stage = "outfit-inventory";
    if (!pin_inventory(memory, root, L"outfits", &package->wardrobe, files, count)) goto cleanup;
    for (unsigned i = 0; i < count; ++i) {
        stage = "outfit-read";
        data = read_handle(memory, package->outfit_files[i], MAX_COMPRESSED, &length);
        if (!data) goto cleanup;
        stage = "outfit-header";
        if (validate(package->meta.version, data, length)) goto cleanup;
        if (!hash_file(hashes, &hash_count, hash, "outfits/", (const char *)package->meta.outfits[i].leaf, data, length)) goto cleanup;
        pet_free(memory, data, length); data = NULL;
    }
    count = 0;
    for (unsigned i = 0; i < package->meta.count; ++i)
        for (unsigned j = 0; j <= package->meta.outfit_count; ++j) {
            const pet_package_rep *rep = &package->meta.items[i].reps[j];
            if (rep->frames)
                files[count++] = (inventory_file){rep->leaf, &package->files[i][j]};
        }
    stage = "activity-inventory";
    if (!pin_inventory(memory, root, L"activities", &package->activities, files, count)) goto cleanup;
    size_t total = 0;
    for (unsigned i = 0; i < package->meta.count; ++i)
        for (unsigned j = 0; j <= package->meta.outfit_count; ++j) {
            const pet_package_rep *rep = &package->meta.items[i].reps[j];
            if (!rep->frames) continue;
            stage = "activity-read";
            data = read_handle(memory, package->files[i][j], 2u * 1024u * 1024u, &length);
            if (!data) goto cleanup;
            stage = "activity-size";
            if (length > 16u * 1024u * 1024u - total) goto cleanup;
            stage = "activity-header";
            if (validate_activity(rep->frames, data, length)) goto cleanup;
            total += length;
            if (!hash_file(hashes, &hash_count, hash, "activities/", (const char *)rep->leaf, data, length)) goto cleanup;
            pet_free(memory, data, length); data = NULL;
        }
    stage = "fingerprint";
    if (digest && fingerprint(hashes, hash_count, digest)) goto cleanup;
    ok = TRUE;
cleanup:
    if (ok) { package->metadata = metadata; metadata = NULL; }
    if (metadata) tracked_close(memory, metadata);
    pet_free(memory, data, length);
    if (!ok) {
        fprintf(stderr, "Package admission failed at %s.\n", stage);
        pet_package_close(memory, package);
    }
    return ok;
}

/* Copy only already-pinned declared files. Fixed streaming buffer, exclusive
 * destination, no recursive enumeration of user files, no source mutation. */
static BOOL stage_copy(const pet_memory *memory, HANDLE source, const wchar_t *dest, DWORD limit) {
    BY_HANDLE_FILE_INFORMATION info;
    LARGE_INTEGER zero = {0};
    if (!source || !GetFileInformationByHandle(source, &info) ||
        info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > limit ||
        !SetFilePointerEx(source, zero, NULL, FILE_BEGIN)) return FALSE;
    if (!pet_reserve(memory->resource_bridge, PET_RESOURCE_FILE, 1)) return FALSE;
    HANDLE out = CreateFileW(dest, GENERIC_WRITE, 0, NULL, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        pet_release(memory->resource_bridge, PET_RESOURCE_FILE, 1);
        return FALSE;
    }
    BYTE buffer[16384];
    DWORD remaining = info.nFileSizeLow;
    BOOL ok = TRUE;
    while (remaining) {
        DWORD got = 0, written = 0;
        DWORD want = remaining < sizeof(buffer) ? remaining : (DWORD)sizeof(buffer);
        if (!ReadFile(source, buffer, want, &got, NULL) || !got || got > want ||
            !WriteFile(out, buffer, got, &written, NULL) || written != got) {
            ok = FALSE;
            break;
        }
        remaining -= got;
    }
    DWORD extra = 0;
    if (ok && (!ReadFile(source, buffer, 1, &extra, NULL) || extra || !FlushFileBuffers(out))) ok = FALSE;
    if (!CloseHandle(out)) {
        pet_cleanup_failed(memory->resource_bridge, PET_RESOURCE_FILE);
        ok = FALSE;
    } else pet_release(memory->resource_bridge, PET_RESOURCE_FILE, 1);
    /* A failed stage is quarantined by its distinct pending name. No blind
     * deletion of paths when the outcome or ownership is ambiguous. */
    return ok;
}

BOOL pet_package_stage(const pet_memory *memory, const pet_package *package,
    const wchar_t *asset_root, const wchar_t *id_hex, wchar_t *stage, wchar_t *final, HANDLE *root_pin) {
    if (!package || !package->metadata || !asset_root || !id_hex || !stage || !final || !root_pin || *root_pin)
        return FALSE;
    if (wcslen(id_hex) != 16 || wcscmp(id_hex, L"0000000000000000") == 0) return FALSE;
    for (unsigned i = 0; i < 16; ++i) {
        wchar_t ch = id_hex[i];
        if (!((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f'))) return FALSE;
    }
    wchar_t full[1020], root[1024] = L"\\\\?\\";
    DWORD n = GetFullPathNameW(asset_root, 1020, full, NULL);
    if (n < 4 || n >= 960 || full[1] != L':' || full[2] != L'\\') {
        fputs("Package stage: root normalization failed.\n", stderr);
        return FALSE;
    }
    n = GetLongPathNameW(full, root + 4, 1020);
    if (n < 4 || n >= 900 || root[n + 3] == L'\\') {
        fputs("Package stage: root normalization failed.\n", stderr);
        return FALSE;
    }
    /* The private destination parent must allow directory mutations during
     * publication, unlike immutable source package files. Still deny delete
     * sharing on the parent itself. Caller controls the directory ACL. */
    *root_pin = package_handle_shared(memory, root, TRUE, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!*root_pin) {
        fputs("Package stage: root pin failed.\n", stderr);
        return FALSE;
    }
    int a = swprintf(stage, 1024, L"%ls\\pet-%ls.pending", root + 4, id_hex);
    int b = swprintf(final, 1024, L"%ls\\pet-%ls", root + 4, id_hex);
    if (a <= 0 || a >= 1024 || b <= 0 || b >= 1024) return FALSE;
    if (GetFileAttributesW(final) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) {
        fputs("Package stage: final path occupied or inaccessible.\n", stderr);
        return FALSE;
    }
    if (!CreateDirectoryW(stage, NULL)) {
        DWORD create_error = GetLastError();
        if (create_error == ERROR_ALREADY_EXISTS || create_error == ERROR_FILE_EXISTS)
            fputs("Package stage: pending path already exists.\n", stderr);
        else
            fprintf(stderr, "Package stage: pending directory creation failed (Win32 %lu).\n",
                (unsigned long)create_error);
        return FALSE;
    }
    wchar_t dest[1024], folder[1024], leaf[80];
    if (!join_path(dest, 1024, stage, L"pet.json") ||
        !stage_copy(memory, package->metadata, dest, 128u * 1024u) ||
        !join_path(dest, 1024, stage, L"spritesheet.webp") ||
        !stage_copy(memory, package->atlas, dest, MAX_COMPRESSED)) return FALSE;
    if (package->meta.outfit_count) {
        if (!join_path(folder, 1024, stage, L"outfits")) return FALSE;
        if (!CreateDirectoryW(folder, NULL)) {
            fprintf(stderr, "Package stage: outfits directory creation failed (Win32 %lu).\n",
                (unsigned long)GetLastError());
            return FALSE;
        }
        for (unsigned i = 0; i < package->meta.outfit_count; ++i) {
            if (!leaf_wide(package->meta.outfits[i].leaf, leaf, 80) ||
                !join_path(dest, 1024, folder, leaf) ||
                !stage_copy(memory, package->outfit_files[i], dest, MAX_COMPRESSED)) return FALSE;
        }
    }
    if (package->meta.count) {
        if (!join_path(folder, 1024, stage, L"activities")) return FALSE;
        if (!CreateDirectoryW(folder, NULL)) {
            fprintf(stderr, "Package stage: activities directory creation failed (Win32 %lu).\n",
                (unsigned long)GetLastError());
            return FALSE;
        }
        for (unsigned i = 0; i < package->meta.count; ++i)
            for (unsigned j = 0; j <= package->meta.outfit_count; ++j) {
                const pet_package_rep *rep = &package->meta.items[i].reps[j];
                if (!rep->frames) continue;
                if (!leaf_wide(rep->leaf, leaf, 80) ||
                    !join_path(dest, 1024, folder, leaf) ||
                    !stage_copy(memory, package->files[i][j], dest, 2u * 1024u * 1024u)) return FALSE;
            }
    }
    return TRUE;
}

void pet_package_stage_close(const pet_memory *memory, HANDLE root_pin) {
    if (root_pin) tracked_close(memory, root_pin);
}

/* Import-only still image decoder: invoked in the digest-approved helper,
 * never from the Pulse extension process. Output is a bounded cell-sized
 * RGBA packet on stdout, not an executable or a temporary file. */
static BOOL import_write(HANDLE out,const void *data,DWORD bytes){
    const uint8_t *p=data;
    while(bytes){
        DWORD n=0;
        if(!WriteFile(out,p,bytes,&n,NULL)||!n||n>bytes)return FALSE;
        p+=n;bytes-=n;
    }
    return TRUE;
}
static uint32_t import_le32(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static BOOL import_static_webp(const uint8_t *p,DWORD size){
    if(size<20||memcmp(p,"RIFF",4)||memcmp(p+8,"WEBP",4)||import_le32(p+4)!=size-8)return FALSE;
    BOOL image=FALSE;
    size_t at=12;
    while(at<size){
        if(size-at<8||image)return FALSE;
        uint32_t n=import_le32(p+at+4);
        if(n>size-at-8)return FALSE;
        const uint8_t *tag=p+at;
        const uint8_t *body=tag+8;
        if(!memcmp(tag,"VP8X",4)){
            if(at!=12||n!=10||(body[0]&0xef))return FALSE;
        }else if(!memcmp(tag,"VP8 ",4)||!memcmp(tag,"VP8L",4)){
            image=TRUE;
        }else if(memcmp(tag,"ALPH",4))return FALSE;
        at+=8u+(size_t)n;
        if(n&1u){if(at>=size||p[at])return FALSE;++at;}
    }
    return image;
}
static void import_fit(UINT w,UINT h,UINT *dw,UINT *dh){
    *dw=w;*dh=h;
    if(w<=176u&&h<=192u)return;
    if((uint64_t)w*192u>=(uint64_t)h*176u){
        *dw=176u;*dh=(UINT)((uint64_t)h*176u/w);if(!*dh)*dh=1;
    }else{
        *dh=192u;*dw=(UINT)((uint64_t)w*192u/h);if(!*dw)*dw=1;
    }
}
#ifdef PULSE_PET_LIBWEBP
/* libwebp composites the current frame and disposal history; only the
 * cell-sized snapshot crosses the process boundary. The scoped budget
 * covers demux, animation canvases and decoder scratch until Delete. */
static int import_animated_webp(const pet_memory *memory,const uint8_t *input,DWORD length){
    WebPBitstreamFeatures features;
    if(length<30||import_le32(input+4)!=length-8||
       WebPGetDecoderVersion()!=0x010600||
       WebPGetFeatures(input,length,&features)!=VP8_STATUS_OK||
       !features.has_animation||features.width<1||features.height<1||
       features.width>1024||features.height>1024)return 1;
    WebPAnimDecoderOptions options;
    if(!WebPAnimDecoderOptionsInit(&options))return 1;
    options.color_mode=MODE_RGBA;options.use_threads=0;
    WebPData data={input,length};
    pet_webp_budget budget={memory->context,memory->allocate,memory->release,0};
    WebPAnimDecoder *decoder=NULL;
    WebPAnimInfo info={0};
    uint8_t *pixels=NULL;
    UINT w=0,h=0,bytes=0;
    int rc=1;
    AcquireSRWLockExclusive(&webp_decode_lock);
    if(!pet_webp_budget_begin(&budget)){ReleaseSRWLockExclusive(&webp_decode_lock);return 1;}
    decoder=WebPAnimDecoderNew(&data,&options);
    if(!decoder||!WebPAnimDecoderGetInfo(decoder,&info)||
       info.canvas_width!=(uint32_t)features.width||info.canvas_height!=(uint32_t)features.height||
       !info.frame_count||info.frame_count>64u)goto done;
    import_fit(info.canvas_width,info.canvas_height,&w,&h);
    bytes=w*h*4u;
    pixels=pet_alloc(memory,bytes);if(!pixels)goto done;
    HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);
    const uint32_t header[5]={0x324d4e41u,w,h,info.frame_count,info.loop_count}; /* ANM2 */
    int previous_timestamp=0;
    if(!out||out==INVALID_HANDLE_VALUE||!import_write(out,header,sizeof(header)))goto done;
    for(uint32_t i=0;i<info.frame_count;++i){
        uint8_t *canvas=NULL;int timestamp=0;
        if(!WebPAnimDecoderGetNext(decoder,&canvas,&timestamp)||!canvas||timestamp<previous_timestamp)goto done;
        const uint32_t duration=(uint32_t)(timestamp-previous_timestamp);
        previous_timestamp=timestamp;
        for(UINT y=0;y<h;++y){
            UINT sy=y*info.canvas_height/h;
            for(UINT x=0;x<w;++x){
                UINT sx=x*info.canvas_width/w;
                memcpy(pixels+((size_t)y*w+x)*4u,canvas+((size_t)sy*info.canvas_width+sx)*4u,4u);
            }
        }
        if(!import_write(out,&duration,sizeof(duration))||!import_write(out,pixels,bytes))goto done;
    }
    if(WebPAnimDecoderHasMoreFrames(decoder))goto done;
    rc=0;
done:
    WebPAnimDecoderDelete(decoder);
    pet_free(memory,pixels,bytes);
    if(!pet_webp_budget_end())rc=1;
    ReleaseSRWLockExclusive(&webp_decode_lock);
    return rc;
}
#endif

int pet_import_still(const pet_memory *memory,const wchar_t *path,BOOL webp,BOOL allow_animation){
    DWORD length=0;
    uint8_t *input=read_local(memory,path,MAX_COMPRESSED,&length);
    if(!input)return 1;
    int rc=1,com=0;
    UINT width=0,height=0,w=0,h=0,bytes=0,count=0;
    uint8_t *pixels=NULL;
    IWICImagingFactory *factory=NULL;
    IWICStream *stream=NULL;
    IWICBitmapDecoder *decoder=NULL;
    IWICBitmapFrameDecode *frame=NULL;
    IWICBitmapScaler *scaler=NULL;
    IWICFormatConverter *converter=NULL;
    if(!pet_reserve(memory->resource_bridge,PET_RESOURCE_CODEC,1)){
        pet_free(memory,input,length);return 1;
    }
    if(webp){
        if(allow_animation&&length>=30&&!memcmp(input,"RIFF",4)&&!memcmp(input+8,"WEBPVP8X",8)&&(input[20]&2u)){
#ifdef PULSE_PET_LIBWEBP
            rc=import_animated_webp(memory,input,length);
#endif
            goto done;
        }
        if(!import_static_webp(input,length))goto done;
    }else if(length<4||input[0]!=0xff||input[1]!=0xd8||input[2]!=0xff)goto done;
#ifdef PULSE_PET_LIBWEBP
    if(webp){
        WebPDecoderConfig config;
        if(WebPGetDecoderVersion()!=0x010600||!WebPInitDecoderConfig(&config)||
           WebPGetFeatures(input,length,&config.input)!=VP8_STATUS_OK||config.input.has_animation||
           config.input.width<1||config.input.height<1||config.input.width>2048||config.input.height>2048)goto done;
        width=(UINT)config.input.width;height=(UINT)config.input.height;
        import_fit(width,height,&w,&h);bytes=w*h*4u;
        pixels=pet_alloc(memory,bytes);if(!pixels)goto done;
        config.options.use_scaling=(w!=width||h!=height);
        config.options.scaled_width=(int)w;config.options.scaled_height=(int)h;
        config.output.colorspace=MODE_RGBA;config.output.is_external_memory=1;
        config.output.u.RGBA.rgba=pixels;config.output.u.RGBA.stride=(int)(w*4u);config.output.u.RGBA.size=bytes;
        pet_webp_budget budget={memory->context,memory->allocate,memory->release,0};
        AcquireSRWLockExclusive(&webp_decode_lock);
        if(!pet_webp_budget_begin(&budget)){ReleaseSRWLockExclusive(&webp_decode_lock);goto done;}
        VP8StatusCode status=WebPDecode(input,length,&config);
        WebPFreeDecBuffer(&config.output);
        int drained=pet_webp_budget_end();ReleaseSRWLockExclusive(&webp_decode_lock);
        if(status!=VP8_STATUS_OK||!drained)goto done;
        goto output;
    }
#endif
    if(FAILED(CoInitializeEx(NULL,COINIT_APARTMENTTHREADED)))goto done;
    com=1;
    if(FAILED(CoCreateInstance(&CLSID_WICImagingFactory,NULL,CLSCTX_INPROC_SERVER,&IID_IWICImagingFactory,(void **)&factory))||
       FAILED(IWICImagingFactory_CreateStream(factory,&stream))||
       FAILED(IWICStream_InitializeFromMemory(stream,input,length)))goto done;
    if(webp){
        if(FAILED(IWICImagingFactory_CreateDecoderFromStream(factory,(IStream *)stream,NULL,WICDecodeMetadataCacheOnDemand,&decoder)))goto done;
    }else{
        if(FAILED(CoCreateInstance(&CLSID_WICJpegDecoder,NULL,CLSCTX_INPROC_SERVER,&IID_IWICBitmapDecoder,(void **)&decoder))||
           FAILED(IWICBitmapDecoder_Initialize(decoder,(IStream *)stream,WICDecodeMetadataCacheOnDemand)))goto done;
    }
    if(FAILED(IWICBitmapDecoder_GetFrameCount(decoder,&count))||count!=1||
       FAILED(IWICBitmapDecoder_GetFrame(decoder,0,&frame))||
       FAILED(IWICBitmapFrameDecode_GetSize(frame,&width,&height))||
       !width||!height||width>2048u||height>2048u)goto done;
    import_fit(width,height,&w,&h);bytes=w*h*4u;
    IWICBitmapSource *source=(IWICBitmapSource *)frame;
    if(w!=width||h!=height){
        if(FAILED(IWICImagingFactory_CreateBitmapScaler(factory,&scaler))||
           FAILED(IWICBitmapScaler_Initialize(scaler,source,w,h,WICBitmapInterpolationModeFant)))goto done;
        source=(IWICBitmapSource *)scaler;
    }
    if(FAILED(IWICImagingFactory_CreateFormatConverter(factory,&converter))||
       FAILED(IWICFormatConverter_Initialize(converter,source,&GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,NULL,0,WICBitmapPaletteTypeCustom)))goto done;
    pixels=pet_alloc(memory,bytes);if(!pixels)goto done;
    if(FAILED(IWICFormatConverter_CopyPixels(converter,NULL,w*4u,bytes,pixels)))goto done;
#ifdef PULSE_PET_LIBWEBP
output:
#endif
    {
        const uint32_t header[3]={0x31474d49u,w,h}; /* IMG1, LE */
        HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);
        if(out&&out!=INVALID_HANDLE_VALUE&&import_write(out,header,sizeof(header))&&import_write(out,pixels,bytes))rc=0;
    }
done:
    if(converter)IWICFormatConverter_Release(converter);
    if(scaler)IWICBitmapScaler_Release(scaler);
    if(frame)IWICBitmapFrameDecode_Release(frame);
    if(decoder)IWICBitmapDecoder_Release(decoder);
    if(stream)IWICStream_Release(stream);
    if(factory)IWICImagingFactory_Release(factory);
    if(com)CoUninitialize();
    pet_free(memory,pixels,bytes);pet_free(memory,input,length);
    pet_release(memory->resource_bridge,PET_RESOURCE_CODEC,1);
    if(rc)fputs("Still image import rejected or codec unavailable.\n",stderr);
    return rc;
}

static uint8_t *decode_static(const pet_memory *memory, const wchar_t *path, HANDLE pinned, unsigned kind,
    UINT width, UINT height, DWORD limit, pet_demo_validate_fn validate,
    size_t *decoded_bytes) {
    if (!decoded_bytes) return NULL;
    *decoded_bytes = 0;
    if ((!path && !pinned) || !validate) return NULL;
    if (!pet_reserve(memory->resource_bridge, PET_RESOURCE_CODEC, 1)) return NULL;
    const UINT stride = width * 4, bytes = stride * height;
    DWORD length = 0;
    uint8_t *input = pinned ? read_handle(memory, pinned, limit, &length) : read_local(memory, path, limit, &length);
    uint8_t *pixels = NULL;
#ifdef PULSE_PET_LIBWEBP
    const char *stage = "read-input";
    int width_actual = 0, height_actual = 0;
    if (!input) goto portable_cleanup;
    stage = "preflight";
    if (validate(kind, input, length)) goto portable_cleanup;
    stage = "libwebp-version";
    if (WebPGetDecoderVersion() != 0x010600) goto portable_cleanup;
    stage = "libwebp-header";
    if (!WebPGetInfo(input, length, &width_actual, &height_actual) ||
        width_actual != (int)width || height_actual != (int)height) goto portable_cleanup;
    stage = "pixel-allocation";
    pixels = pet_alloc(memory, bytes);
    if (!pixels) goto portable_cleanup;
    stage = "libwebp-decode";
    pet_webp_budget budget = {memory->context, memory->allocate, memory->release, 0};
    AcquireSRWLockExclusive(&webp_decode_lock);
    if (!pet_webp_budget_begin(&budget)) {
        ReleaseSRWLockExclusive(&webp_decode_lock);
        stage = "libwebp-budget-scope";
        goto portable_cleanup;
    }
    uint8_t *decoded = WebPDecodeRGBAInto(input, length, pixels, bytes, (int)stride);
    int drained = pet_webp_budget_end();
    ReleaseSRWLockExclusive(&webp_decode_lock);
    if (!drained) {
        stage = "libwebp-budget-not-drained";
        goto portable_cleanup;
    }
    if (decoded != pixels) goto portable_cleanup;
    *decoded_bytes = bytes;
portable_cleanup:
    pet_free(memory, input, length);
    pet_release(memory->resource_bridge, PET_RESOURCE_CODEC, 1);
    if (!*decoded_bytes) {
        pet_free(memory, pixels, bytes);
        pixels = NULL;
        fprintf(stderr, "WebP static decoder rejected asset (stage=%s).\n", stage);
    }
    return pixels;
#else
    IWICImagingFactory *factory = NULL;
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    int com = 0;
    HRESULT hr = E_FAIL;
    const char *stage = "read-input";
    UINT count = 0, actual_width = 0, actual_height = 0;
    if (!input) goto cleanup;
    stage = "preflight";
    if (validate(kind, input, length)) { hr = E_INVALIDARG; goto cleanup; }
    stage = "com-initialize";
    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) goto cleanup;
    com = 1;
    stage = "wic-factory";
    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
        &IID_IWICImagingFactory, (void **)&factory);
    if (FAILED(hr)) goto cleanup;
    stage = "wic-stream";
    hr = IWICImagingFactory_CreateStream(factory, &stream);
    if (FAILED(hr)) goto cleanup;
    stage = "wic-stream-input";
    hr = IWICStream_InitializeFromMemory(stream, input, length);
    if (FAILED(hr)) goto cleanup;
    stage = "wic-decoder";
    hr = IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream,
        NULL, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) goto cleanup;
    stage = "wic-frame-count";
    hr = IWICBitmapDecoder_GetFrameCount(decoder, &count);
    if (FAILED(hr)) goto cleanup;
    if (count != 1) { hr = E_INVALIDARG; goto cleanup; }
    stage = "wic-frame";
    hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (FAILED(hr)) goto cleanup;
    stage = "wic-size";
    hr = IWICBitmapFrameDecode_GetSize(frame, &actual_width, &actual_height);
    if (FAILED(hr)) goto cleanup;
    if (actual_width != width || actual_height != height) { hr = E_INVALIDARG; goto cleanup; }
    stage = "wic-converter";
    hr = IWICImagingFactory_CreateFormatConverter(factory, &converter);
    if (FAILED(hr)) goto cleanup;
    stage = "wic-converter-init";
    hr = IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)frame,
        &GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) goto cleanup;
    stage = "pixel-allocation";
    pixels = pet_alloc(memory, bytes);
    if (!pixels) { hr = E_OUTOFMEMORY; goto cleanup; }
    stage = "wic-copy-pixels";
    hr = IWICFormatConverter_CopyPixels(converter, NULL, stride, bytes, pixels);
    if (FAILED(hr)) goto cleanup;
    *decoded_bytes = bytes;
cleanup:
    if (converter) IWICFormatConverter_Release(converter);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    if (factory) IWICImagingFactory_Release(factory);
    if (com) CoUninitialize();
    pet_release(memory->resource_bridge, PET_RESOURCE_CODEC, 1);
    pet_free(memory, input, length);
    if (!*decoded_bytes) {
        pet_free(memory, pixels, bytes);
        pixels = NULL;
        fprintf(stderr, "WebP asset rejected or local WIC codec unavailable (stage=%s HRESULT 0x%08lx).\n",
            stage, (unsigned long)(uint32_t)hr);
    }
    return pixels;
#endif
}

uint8_t *pet_demo_load_webp(const pet_memory *memory, const wchar_t *path, unsigned version,
    pet_demo_validate_fn validate, size_t *decoded_bytes) {
    if (decoded_bytes) *decoded_bytes = 0;
    if (version != 1 && version != 2) return NULL;
    return decode_static(memory, path, NULL, version, 1536, version == 1 ? 1872 : 2288,
        MAX_COMPRESSED, validate, decoded_bytes);
}

uint8_t *pet_demo_load_activity(const pet_memory *memory, const wchar_t *path, unsigned frames,
    pet_demo_validate_fn validate, size_t *decoded_bytes) {
    if (decoded_bytes) *decoded_bytes = 0;
    if (frames < 4 || frames > 32) return NULL;
    return decode_static(memory, path, NULL, frames, PET_FRAME_WIDTH * frames, PET_FRAME_HEIGHT,
        2u * 1024u * 1024u, validate, decoded_bytes);
}

uint8_t *pet_package_load_atlas(const pet_memory *memory, const pet_package *package, unsigned outfit,
    pet_demo_validate_fn validate, size_t *decoded_bytes) {
    if (decoded_bytes) *decoded_bytes = 0;
    if (!package || outfit > PET_PACKAGE_MAX || outfit > package->meta.outfit_count ||
        (package->meta.version != 1 && package->meta.version != 2)) return NULL;
    HANDLE file = outfit ? package->outfit_files[outfit - 1] : package->atlas;
    if (!file) return NULL;
    unsigned version = package->meta.version;
    return decode_static(memory, NULL, file, version, 1536,
        version == 1 ? 1872 : 2288, MAX_COMPRESSED, validate, decoded_bytes);
}

uint8_t *pet_package_load_activity(const pet_memory *memory, const pet_package *package, unsigned index, unsigned outfit,
    pet_demo_validate_fn validate, size_t *decoded_bytes) {
    if (decoded_bytes) *decoded_bytes = 0;
    if (!package || index >= PET_PACKAGE_MAX || index >= package->meta.count ||
        outfit >= PET_OUTFIT_SLOTS || outfit > package->meta.outfit_count || !package->files[index][outfit]) return NULL;
    unsigned frames = package->meta.items[index].reps[outfit].frames;
    if (frames < 4 || frames > 32) return NULL;
    return decode_static(memory, NULL, package->files[index][outfit], frames, PET_FRAME_WIDTH * frames,
        PET_FRAME_HEIGHT, 2u * 1024u * 1024u, validate, decoded_bytes);
}
