/* Native, resizable settings window. Standard controls preserve system
 * keyboard/accessibility/theme behavior; all settings dispatch to one owner. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <stddef.h>
#include "native_visuals.h"
#define SETTINGS_COUNT 27
#define SETTINGS_POSITION 26
#define SETTINGS_POSITION_FIRST 100
#define SETTINGS_GROUPS 5
#define SETTINGS_NAV 700
#define SETTINGS_FIRST 800
typedef void (*SettingsCallback)(void *,uint32_t);
typedef struct {
    HWND window;void *user;SettingsCallback callback;
    HWND navigation,heading,status;HFONT font;
    HWND controls[SETTINGS_COUNT];uint32_t group,closing;
} Settings;
static const unsigned starts[]={0,8,13,19,26,27};
static const WCHAR *const groups[]={L"轮盘布局 / Wheel",L"交互方式 / Input",L"外观动画 / Appearance",L"配置管理 / Profiles",L"高级设置 / Advanced"};
static const WCHAR *const positions[]={L"灵动岛位置：顶部居中",L"灵动岛位置：左上",L"灵动岛位置：右上",L"灵动岛位置：左侧居中",L"灵动岛位置：屏幕中央",L"灵动岛位置：右侧居中",L"灵动岛位置：左下",L"灵动岛位置：底部居中",L"灵动岛位置：右下"};
static LRESULT CALLBACK settings_proc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
/* Standard controls borrow a process-independent stock GUI font.
 * No per-window font allocation or deletion, including DPI changes.
 * The ABI's font field remains reserved for owned resources (always NULL). */
static void set_font(Settings *s){
    WPARAM font=(WPARAM)GetStockObject(DEFAULT_GUI_FONT);
    if(!font)return;
    HWND fixed[]={s->navigation,s->heading,s->status};
    for(unsigned k=0;k<sizeof(fixed)/sizeof(fixed[0]);k++)
        if(fixed[k])SendMessageW(fixed[k],WM_SETFONT,font,TRUE);
    for(unsigned k=0;k<SETTINGS_COUNT;k++)
        if(s->controls[k])SendMessageW(s->controls[k],WM_SETFONT,font,TRUE);
}
static void layout(Settings *s){
    HWND w=s->window;RECT rc;
    if(!w||!GetClientRect(w,&rc))return;
    int pad=shelf_dpi_scale(w,16),nav=shelf_dpi_scale(w,184),gap=shelf_dpi_scale(w,10);
    int x=nav+pad*2,width=rc.right-x-pad;
    int status_h=shelf_dpi_scale(w,58),heading_h=shelf_dpi_scale(w,38);
    int top=pad+heading_h+gap,bottom=rc.bottom-pad-status_h-gap;
    if(width<1||bottom<=top)return;
    MoveWindow(s->navigation,pad,pad,nav,rc.bottom-pad*2,TRUE);
    MoveWindow(s->heading,x,pad,width,heading_h,TRUE);
    MoveWindow(s->status,x,bottom+gap,width,status_h,TRUE);
    unsigned group=s->group<SETTINGS_GROUPS?s->group:0;
    SetWindowTextW(s->heading,groups[group]);
    unsigned start=starts[group],end=starts[group+1],rows=(end-start+1)/2;
    int row_h=(bottom-top-(int)(rows-1)*gap)/(int)rows;
    int max_h=shelf_dpi_scale(w,68);if(row_h>max_h)row_h=max_h;
    if(row_h<1)return;
    int col=(width-gap)/2;
    for(unsigned k=0;k<SETTINGS_COUNT;k++){
        HWND ctrl=s->controls[k];if(!ctrl)continue;
        if(k<start||k>=end){ShowWindow(ctrl,SW_HIDE);continue;}
        unsigned n=k-start;
        if(k==SETTINGS_POSITION)MoveWindow(ctrl,x,top,width,shelf_dpi_scale(w,270),TRUE);
        else MoveWindow(ctrl,x+(int)(n%2)*(col+gap),top+(int)(n/2)*(row_h+gap),col,row_h,TRUE);
        ShowWindow(ctrl,SW_SHOWNA);
    }
}
/* Native child key routing only. The host need not use IsDialogMessage. */
static LRESULT CALLBACK settings_child(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    Settings *s=(Settings *)data;
    if(msg==WM_KEYDOWN&&wp==VK_TAB&&s->window&&!s->closing){
        HWND next=GetNextDlgTabItem(s->window,w,GetKeyState(VK_SHIFT)<0);
        if(next&&next!=w)SetFocus(next);
        return 0;
    }
    if(msg==WM_KEYDOWN&&wp==VK_ESCAPE){if(s->window)PostMessageW(s->window,WM_CLOSE,0,0);return 0;}
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(w,settings_child,id);
    return DefSubclassProc(w,msg,wp,lp);
}
static HWND control(HWND w,const WCHAR *kind,const WCHAR *label,DWORD style,int id){
    return CreateWindowExW(0,kind,label,WS_CHILD|style,0,0,0,0,w,(HMENU)(INT_PTR)id,NULL,NULL);
}
static LRESULT CALLBACK settings_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    Settings *s=(Settings *)data;
    switch(msg){
        case WM_SIZE:layout(s);return 0;
        case WM_GETMINMAXINFO:{
            MINMAXINFO *info=(MINMAXINFO *)lp;
            info->ptMinTrackSize.x=shelf_dpi_scale(w,650);
            info->ptMinTrackSize.y=shelf_dpi_scale(w,410);
            return 0;
        }
        case WM_DPICHANGED:{
            const RECT *r=(const RECT *)lp;
            SetWindowPos(w,NULL,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
            set_font(s);layout(s);return 0;
        }
        case WM_COMMAND:{
            unsigned code=LOWORD(wp);
            if(code==SETTINGS_NAV&&HIWORD(wp)==LBN_SELCHANGE){
                LRESULT group=SendMessageW(s->navigation,LB_GETCURSEL,0,0);
                if(group>=0&&group<SETTINGS_GROUPS){s->group=(uint32_t)group;layout(s);}return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_POSITION&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_POSITION]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT selected=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(selected>=0&&selected<9&&s->callback)s->callback(s->user,SETTINGS_POSITION_FIRST+(uint32_t)selected);
                return 0;
            }
            if(!s->closing&&code>SETTINGS_FIRST&&code<SETTINGS_FIRST+SETTINGS_POSITION&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[code-SETTINGS_FIRST]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                SettingsCallback cb=s->callback;void *user=s->user;
                if(cb)cb(user,code-SETTINGS_FIRST);
                return 0;
            }
            break;
        }
        case WM_CLOSE:DestroyWindow(w);return 0;
        case WM_NCDESTROY:
            RemoveWindowSubclass(w,settings_proc,id);
            s->window=NULL;s->navigation=NULL;s->heading=NULL;s->status=NULL;
            s->callback=NULL;s->user=NULL;s->closing=0;
            for(unsigned k=0;k<SETTINGS_COUNT;k++)s->controls[k]=NULL;
            s->font=NULL;
            break;
        default:break;
    }
    return DefSubclassProc(w,msg,wp,lp);
}
int shelf_settings_open(Settings *s){
    if(s->window){if(s->closing)return 0;ShowWindow(s->window,SW_RESTORE);SetForegroundWindow(s->window);return 1;}
    if(!s->callback)return 0;
    POINT cursor={0};GetCursorPos(&cursor);
    MONITORINFO mi={.cbSize=sizeof(mi)};
    int x=CW_USEDEFAULT,y=CW_USEDEFAULT,width=850,height=560;
    if(GetMonitorInfoW(MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST),&mi)){
        int aw=mi.rcWork.right-mi.rcWork.left,ah=mi.rcWork.bottom-mi.rcWork.top;
        if(width>aw)width=aw;
        if(height>ah)height=ah;
        x=mi.rcWork.left+(aw-width)/2;y=mi.rcWork.top+(ah-height)/2;
    }
    HWND w=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_CONTROLPARENT,L"STATIC",L"Smart Shelf · 设置",
        WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,x,y,width,height,NULL,NULL,NULL,NULL);
    if(!w)return 0;
    s->window=w;s->closing=0;s->group=0;
    if(!SetWindowSubclass(w,settings_proc,1,(DWORD_PTR)s)){DestroyWindow(w);s->window=NULL;return 0;}
    s->navigation=control(w,L"LISTBOX",L"",WS_VISIBLE|WS_TABSTOP|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_BORDER,SETTINGS_NAV);
    s->heading=control(w,L"STATIC",L"",WS_VISIBLE|SS_LEFT,0);
    s->status=control(w,L"STATIC",L"",WS_VISIBLE|SS_LEFT|SS_NOPREFIX,0);
    if(!s->navigation||!s->heading||!s->status)goto fail;
    if(!SetWindowSubclass(s->navigation,settings_child,1,(DWORD_PTR)s))goto fail;
    for(unsigned k=0;k<SETTINGS_GROUPS;k++)if(SendMessageW(s->navigation,LB_ADDSTRING,0,(LPARAM)groups[k])<0)goto fail;
    SendMessageW(s->navigation,LB_SETCURSEL,0,0);
    for(unsigned k=0;k<SETTINGS_COUNT;k++){
        s->controls[k]=k==SETTINGS_POSITION
            ?control(w,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS,SETTINGS_FIRST+(int)k)
            :control(w,k?L"BUTTON":L"STATIC",L"",k?WS_TABSTOP|BS_PUSHBUTTON|BS_MULTILINE:SS_LEFT|SS_NOPREFIX,SETTINGS_FIRST+(int)k);
        if(!s->controls[k])goto fail;
        if(k&&!SetWindowSubclass(s->controls[k],settings_child,1,(DWORD_PTR)s))goto fail;
    }
    for(unsigned k=0;k<9;k++)if(SendMessageW(s->controls[SETTINGS_POSITION],CB_ADDSTRING,0,(LPARAM)positions[k])<0)goto fail;
    SendMessageW(s->controls[SETTINGS_POSITION],CB_SETCURSEL,0,0);
    set_font(s);layout(s);ShowWindow(w,SW_SHOW);SetForegroundWindow(w);SetFocus(s->navigation);return 1;
fail:
    DestroyWindow(w);return 0;
}
int shelf_settings_close(Settings *s){
    s->closing=1;s->callback=NULL;s->user=NULL;
    if(!s->window){s->closing=0;return 1;}
    HWND w=s->window;
    if(DestroyWindow(w)||!IsWindow(w)){s->window=NULL;return 1;}
    HMODULE retained=NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,(LPCWSTR)(uintptr_t)&settings_proc,&retained);
    ShowWindow(w,SW_HIDE);return 0;
}
void shelf_settings_label(Settings *s,uint32_t index,const unsigned char *bytes,size_t len,int enabled){
    if(!s->window||s->closing||!bytes||len>2048)return;
    HWND ctrl=index==SETTINGS_COUNT?s->status:index<SETTINGS_COUNT?s->controls[index]:NULL;
    if(!ctrl)return;
    WCHAR value[2049];int n=0;
    if(len)n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)bytes,(int)len,value,2048);
    if(len&&n<=0)return;
    value[n]=0;
    SetWindowTextW(ctrl,value);
    if(index>0&&index<SETTINGS_COUNT)EnableWindow(ctrl,enabled!=0);
}

void shelf_settings_position(Settings *s,uint32_t anchor){
    if(!s->window||s->closing||anchor>8||!s->controls[SETTINGS_POSITION])return;
    HWND combo=s->controls[SETTINGS_POSITION];
    if(SendMessageW(combo,CB_GETCURSEL,0,0)!=(LRESULT)anchor)
        SendMessageW(combo,CB_SETCURSEL,anchor,0);
}
