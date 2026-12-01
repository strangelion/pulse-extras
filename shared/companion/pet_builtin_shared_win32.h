#ifndef PULSE_PET_BUILTIN_SHARED_WIN32_H
#define PULSE_PET_BUILTIN_SHARED_WIN32_H
#include <windows.h>
#include "pet_builtin_art.h"

/* Owner-only anonymous section. Fill and validate before publication.
 * No writable handle or view survives a successful return. No named
 * object, disk cache, external assets or child-supplied pixel data. */
static inline HANDLE pet_builtin_shared_create(void){
    HANDLE writable=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,
        (DWORD)PET_ART_ATLAS_BYTES,NULL);
    if(!writable)return NULL;
    uint8_t *view=MapViewOfFile(writable,FILE_MAP_WRITE,0,0,PET_ART_ATLAS_BYTES);
    HANDLE readonly=NULL;
    if(view){
        BOOL valid=pet_art_fill_atlas(view,PET_ART_ATLAS_BYTES)&&
            pet_art_check_atlas(view,PET_ART_ATLAS_BYTES);
        if(UnmapViewOfFile(view)&&valid)
            (void)DuplicateHandle(GetCurrentProcess(),writable,GetCurrentProcess(),
                &readonly,SECTION_MAP_READ,FALSE,0);
    }
    if(!CloseHandle(writable)){
        if(readonly)CloseHandle(readonly);
        return NULL;
    }
    return readonly;
}
#endif
