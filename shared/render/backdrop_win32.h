/* Optional documented DWM Desktop Acrylic on ordinary redirected HWNDs.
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
static inline int pulse_backdrop_request(HWND w,int light) {
    if(!IsWindow(w)||GetWindowThreadProcessId(w,NULL)!=GetCurrentThreadId()||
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
    const int margins[4]={-1,-1,-1,-1};DWORD type=3;
    int ok=set&&extend&&enabled&&SUCCEEDED(enabled(&composed))&&composed&&
        SUCCEEDED(extend(w,margins))&&SUCCEEDED(set(w,38,&type,sizeof(type)));
    if(ok){(void)set(w,20,&dark,sizeof(dark));ok=SetPropW(w,PULSE_BACKDROP_PROP,(HANDLE)(uintptr_t)1)!=0;}
    FreeLibrary(module);return ok;
}
#endif
