/* Optional diagnostic, never invoked at activation or in a frame callback.
 * No Vulkan SDK/import library required; only query loader ABI version.
 * No instance, driver/device enumeration, implicit layers, or device creation. */
#ifndef PULSE_RENDER_PROBE_WIN32_H
#define PULSE_RENDER_PROBE_WIN32_H
#include <windows.h>
#include <stdint.h>
typedef struct {
    uint32_t d2d_loader,dwrite_loader,d3d11_loader,dcomp_loader;
    uint32_t vulkan_loader,vulkan_api_version;
} PulseRenderProbe;
typedef int32_t (WINAPI *PulseVkEnumerateInstanceVersion)(uint32_t *);
static inline uint32_t pulse_render_probe_export(const WCHAR *dll,const char *symbol) {
    HMODULE lib=LoadLibraryExW(dll,NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return 0;
    uint32_t ok=GetProcAddress(lib,symbol)!=NULL;
    FreeLibrary(lib);return ok;
}
static inline PulseRenderProbe pulse_render_probe(void) {
    PulseRenderProbe p={0};
    p.d2d_loader=pulse_render_probe_export(L"d2d1.dll","D2D1CreateFactory");
    p.dwrite_loader=pulse_render_probe_export(L"dwrite.dll","DWriteCreateFactory");
    p.d3d11_loader=pulse_render_probe_export(L"d3d11.dll","D3D11CreateDevice");
    p.dcomp_loader=pulse_render_probe_export(L"dcomp.dll","DCompositionCreateDevice");
    HMODULE lib=LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return p;
    if(GetProcAddress(lib,"vkGetInstanceProcAddr")&&GetProcAddress(lib,"vkCreateInstance")){
        p.vulkan_loader=1;
        PulseVkEnumerateInstanceVersion version=(PulseVkEnumerateInstanceVersion)(void *)GetProcAddress(lib,"vkEnumerateInstanceVersion");
        uint32_t v=1u<<22; /* 1.0 loaders need not export the 1.1 query. */
        if(!version)p.vulkan_api_version=v;
        else if(version(&v)==0)p.vulkan_api_version=v;
    }
    FreeLibrary(lib);
    return p;
}
#endif
