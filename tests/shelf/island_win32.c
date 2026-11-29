#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <psapi.h>

typedef void (*Event)(void *,uint32_t);
typedef int (*Drop)(void *,const void *,size_t);
typedef struct {
    HWND window; void *target,*user; Event event; Drop drop;
    uint32_t count,selected,expanded,drop_ready;
} Island;
int shelf_island_open(Island *);
int shelf_island_close(Island *);
void shelf_island_update(Island *);
static int reject(void *ctx,const void *paths,size_t n) {
    (void)ctx;(void)paths;(void)n;return 0;
}
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL line %d\n",__LINE__);return 1; } } while(0)
int main(void) {
    HDESK desktop=CreateDesktopW(L"PulseShelfNativeFixture",NULL,NULL,0,DESKTOP_CREATEWINDOW|DESKTOP_READOBJECTS|DESKTOP_WRITEOBJECTS|DESKTOP_SWITCHDESKTOP,NULL);
    CHECK(desktop!=NULL);
    CHECK(SetThreadDesktop(desktop));
    DWORD before=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for(int i=0;i<24;i++) {
        Island s={0};s.count=4;s.selected=1;s.drop=reject;s.drop_ready=1;
        CHECK(shelf_island_open(&s)&&IsWindow(s.window));
        s.count=5;shelf_island_update(&s);
        SendMessageW(s.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        CHECK(s.expanded==1);
        CHECK(shelf_island_close(&s));
        CHECK(!s.window&&!s.target);
    }
    DWORD after=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    printf("island repeated open/expand/close: GDI before=%lu after=%lu\n",(unsigned long)before,(unsigned long)after);
    CHECK(after<=before+8);
    PROCESS_MEMORY_COUNTERS pm={.cb=sizeof(pm)};
    CHECK(GetProcessMemoryInfo(GetCurrentProcess(),&pm,sizeof(pm)));
    printf("working_set=%llu peak=%llu bytes\n",(unsigned long long)pm.WorkingSetSize,(unsigned long long)pm.PeakWorkingSetSize);
    return 0;
}
