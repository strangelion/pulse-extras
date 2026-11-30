/* Optional documented DWM Acrylic and Mica on redirected HWNDs.
 * No desktop capture or undocumented accent-policy calls. The OS controls
 * transparency policy, blur and fallback. API acceptance != visible blur. */
#ifndef PULSE_RENDER_BACKDROP_WIN32_H
#define PULSE_RENDER_BACKDROP_WIN32_H
#include <windows.h>
#include <stdint.h>
#define PULSE_BACKDROP_PROP L"PulseExtras.Render.SystemBackdrop.v1"
typedef HRESULT (WINAPI *PulseDwmSet)(HWND,DWORD,LPCVOID,DWORD);
typedef HRESULT (WINAPI *PulseDwmExtend)(HWND,const void *);
typedef HRESULT (WINAPI *PulseDwmEnabled)(BOOL *);
static inline int pulse_backdrop_active(HWND w) {return GetPropW(w,PULSE_BACKDROP_PROP)!=NULL;}
static inline int pulse_backdrop_request(HWND w,int light,DWORD type) {
    if(type<2||type>4||!IsWindow(w)||GetWindowThreadProcessId(w,NULL)!=GetCurrentThreadId()||
       (GetWindowLongPtrW(w,GWL_EXSTYLE)&(WS_EX_LAYERED|WS_EX_NOREDIRECTIONBITMAP)))return 0;
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(GetSystemMetrics(SM_REMOTESESSION)||(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)))return 0;
    HMODULE module=LoadLibraryExW(L"dwmapi.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module)return 0;
    PulseDwmSet set=(PulseDwmSet)(void *)GetProcAddress(module,"DwmSetWindowAttribute");
    PulseDwmExtend extend=(PulseDwmExtend)(void *)GetProcAddress(module,"DwmExtendFrameIntoClientArea");
    PulseDwmEnabled enabled=(PulseDwmEnabled)(void *)GetProcAddress(module,"DwmIsCompositionEnabled");
    BOOL composed=FALSE,dark=!light;
    /* DWMWA_SYSTEMBACKDROP_TYPE=38; DWMSBT_TRANSIENTWINDOW=3 (22621+).
     * DWM's MARGINS consists of four signed int fields. */
    const int margins[4]={-1,-1,-1,-1};
    int ok=set&&extend&&enabled&&SUCCEEDED(enabled(&composed))&&composed&&
        SUCCEEDED(extend(w,margins))&&SUCCEEDED(set(w,38,&type,sizeof(type)));
    if(ok){
        const COLORREF no_border=0xfffffffeu; /* DWMWA_COLOR_NONE */
        (void)set(w,20,&dark,sizeof(dark));
        (void)set(w,34,&no_border,sizeof(no_border)); /* DWMWA_BORDER_COLOR */
        /* DWM owns the corners for its window-wide system materials.
         * A custom region opts the whole window out of this rounding. */
        const DWORD rounded=2; /* DWMWCP_ROUND */
        ok=SUCCEEDED(set(w,33,&rounded,sizeof(rounded)))&& /* DWMWA_WINDOW_CORNER_PREFERENCE */
            SetPropW(w,PULSE_BACKDROP_PROP,(HANDLE)(uintptr_t)type)!=0;
    }
    FreeLibrary(module);return ok;
}
#endif
