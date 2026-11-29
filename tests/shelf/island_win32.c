#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <stdint.h>
#include <stdio.h>
#include <psapi.h>
#include "../../extensions/smart-shelf/native_visuals.h"
#include "../../extensions/smart-shelf/native_drag.h"
#include "../../extensions/smart-shelf/native_accessible.h"

typedef void (*Event)(void *,uint32_t);
typedef int (*Drop)(void *,const void *,size_t);
typedef struct {
    HWND window; void *target,*user; Event event; Drop drop;
    uint32_t count,selected,expanded,drop_ready;
    ShelfTrack expansion,opacity;
    ShelfVisual visual;uint32_t feedback;ShelfTrack feedback_track;
    uint32_t hotkey_registered,drag_active,focus_part;
    uint32_t recording,registered_key,registered_mods,closing,task_active;
    ShelfTrack task_phase;
    uint32_t drag_ready,drag_armed,dragging;
    POINT drag_start;
    ShelfAccess *access;
} Island;
int shelf_island_open(Island *);
int shelf_island_close(Island *);
void shelf_island_update(Island *);
static int reject(void *ctx,const void *paths,size_t n) {
    (void)ctx;(void)paths;(void)n;return 0;
}
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL line %d\n",__LINE__);return 1; } } while(0)
int main(void) {
    ShelfTrack track={0};
    shelf_retarget(&track,1.0f,100,210,1);
    CHECK(track.active&&track.current==0.0f);
    CHECK(shelf_advance(&track,160,210)&&track.current>0.0f&&track.current<1.0f);
    float before_reverse=track.current;
    shelf_retarget(&track,0.0f,160,210,1);
    CHECK(track.current==before_reverse&&track.active);
    CHECK(shelf_advance(&track,370,210)&&!track.active&&track.current==0.0f);
    shelf_retarget(&track,1.0f,400,210,0);
    CHECK(!track.active&&track.current==1.0f);
    HDESK desktop=CreateDesktopW(L"PulseShelfNativeFixture",NULL,NULL,0,DESKTOP_CREATEWINDOW|DESKTOP_READOBJECTS|DESKTOP_WRITEOBJECTS|DESKTOP_SWITCHDESKTOP,NULL);
    CHECK(desktop!=NULL);
    CHECK(SetThreadDesktop(desktop));
    CHECK(SUCCEEDED(OleInitialize(NULL)));
    const unsigned char source_path[]="C:\\fixture\\sample.txt";
    ShelfData *data=shelf_drag_data(source_path,sizeof(source_path)-1);
    CHECK(data!=NULL);
    FORMATETC format={CF_HDROP,NULL,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM payload={0};
    CHECK(IDataObject_GetData(&data->iface,&format,&payload)==S_OK);
    CHECK(DragQueryFileW((HDROP)payload.hGlobal,0xffffffffu,NULL,0)==1);
    WCHAR copied[128];
    CHECK(DragQueryFileW((HDROP)payload.hGlobal,0,copied,128)>0&&lstrcmpW(copied,L"C:\\fixture\\sample.txt")==0);
    ReleaseStgMedium(&payload);
    IDataObject_Release(&data->iface);
    OleUninitialize();
    DWORD before=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for(int i=0;i<24;i++) {
        Island s={0};s.count=4;s.selected=1;s.drop=reject;s.drop_ready=1;s.visual=(ShelfVisual){.motion=1,.opacity=255,.icons=1,.hotkey_key=VK_SPACE,.hotkey_mods=3,.effect=1};
        CHECK(shelf_island_open(&s)&&IsWindow(s.window));
        CHECK(s.target!=NULL);
        IAccessible *accessible=NULL;
        CHECK(AccessibleObjectFromWindow(s.window,OBJID_CLIENT,&IID_IAccessible,(void **)&accessible)==S_OK&&accessible!=NULL);
        LONG child_count=0;
        CHECK(IAccessible_get_accChildCount(accessible,&child_count)==S_OK&&child_count==1);
        VARIANT child;sa_variant(&child,1);
        BSTR name=NULL;
        CHECK(IAccessible_get_accName(accessible,child,&name)==S_OK&&name!=NULL);
        SysFreeString(name);IAccessible_Release(accessible);
        IDropTarget *drop=(IDropTarget *)s.target;
        void *queried=NULL;
        CHECK(IDropTarget_QueryInterface(drop,&IID_IDropTarget,&queried)==S_OK&&queried==drop);
        IDropTarget_Release((IDropTarget *)queried);
        s.count=5;shelf_island_update(&s);
        SendMessageW(s.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        CHECK(s.expanded==1);
        SendMessageW(s.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        CHECK(s.expanded==0);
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
