/* Native, resizable 5-tab settings window. Standard controls preserve system
 * keyboard/accessibility/theme behavior; all settings dispatch to one owner. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include <string.h>
#include "native_visuals.h"

#define SETTINGS_COUNT 98
#define SETTINGS_EXTRA 80
#define SETTINGS_ACTION_LIST 94
#define SETTINGS_RENDERER 95
#define SETTINGS_IMPORT_LUA 96
#define SETTINGS_OPEN_SCRIPTS 97
#define SETTINGS_MATERIAL 75
#define SETTINGS_MANAGER 51
#define SETTINGS_SEARCH 64
#define SETTINGS_SEARCH_BUTTON 65
#define SETTINGS_INNER_COMBO 1
#define SETTINGS_OUTER_COMBO 2
#define SETTINGS_BINDING 4
#define SETTINGS_DWELL 11
#define SETTINGS_GESTURE 12
#define SETTINGS_POSITION 26
#define SETTINGS_MONITOR 27
#define SETTINGS_PALETTE 28
#define SETTINGS_CITY 29
#define SETTINGS_SLIDER 30
#define SETTINGS_SLIDER_LABEL 35
#define SETTINGS_QUALITY 40
#define SETTINGS_LIQUID 41
#define SETTINGS_OPTICS 42
#define SETTINGS_OPTICS_LABEL 46
#define SETTINGS_REFRESH 50

#define SETTINGS_BINDING_FIRST 9100
#define SETTINGS_ACTION_SELECT_FIRST 9500
#define SETTINGS_DROP_FILES 9600
#define SETTINGS_CLOSE_REQUEST 9000
#define SETTINGS_POSITION_FIRST 100
#define SETTINGS_MONITOR_FIRST 200
#define SETTINGS_PALETTE_FIRST 500
#define SETTINGS_STYLE_FIRST 520
#define SETTINGS_QUALITY_FIRST 540
#define SETTINGS_RENDERER_FIRST 550
#define SETTINGS_LIQUID_TOGGLE 560
#define SETTINGS_REFRESH_FIRST 580
#define SETTINGS_INNER_FIRST 600
#define SETTINGS_OUTER_FIRST 620
#define SETTINGS_CITY_FIRST 640
#define SETTINGS_EXTRA_FIRST 700
#define SETTINGS_SHORTCUT_FIRST 20000u
#define SETTINGS_SHORTCUT_CARD 9
#define SETTINGS_GROUPS 5
#define SETTINGS_NAV 700
#define SETTINGS_FIRST 800

typedef void (*SettingsCallback)(void *,uint32_t);
typedef struct {
    HWND window;void *user;SettingsCallback callback;
    HWND navigation,heading,status;HFONT font;
    HWND controls[SETTINGS_COUNT];uint32_t group,closing,liquid_allowed;
    uint32_t recording_shortcut,hotkey_registered;
    ShelfVisual cached_visual;
} Settings;

static const WCHAR *const groups[SETTINGS_GROUPS]={
    L"总览与托盘 / Overview",
    L"轮盘与交互 / Wheel & Input",
    L"灵动岛与组件 / Island & Widgets",
    L"外观与材质 / Appearance & Effects",
    L"动作与配置 / Actions & Profiles"
};
static const WCHAR *const optics_names[]={L"折射位移",L"模糊半径",L"色散偏移",L"高光强度"};
static const unsigned optics_max[]={20,12,4,200};
static const WCHAR *const refresh_names[]={L"背景刷新：自适应",L"背景刷新：经济 (~15Hz)",L"背景刷新：标准 (~30Hz)",L"背景刷新：快速 (~60Hz)"};
static const WCHAR *const positions[]={L"停靠位置：顶部居中",L"停靠位置：左上",L"停靠位置：右上",L"停靠位置：左侧居中",L"停靠位置：屏幕中央",L"停靠位置：右侧居中",L"停靠位置：左下",L"停靠位置：底部居中",L"停靠位置：右下",L"停靠位置：自由拖动"};
static const WCHAR *const palettes[]={L"灵动岛配色：跟随轮盘",L"配色：石墨",L"配色：海蓝",L"配色：靛紫",L"配色：青绿",L"配色：玫瑰",L"配色：琥珀",L"配色：象牙白"};
static const WCHAR *const cities[]={
    L"天气城市：北京",L"天气城市：上海",L"天气城市：深圳",L"天气城市：广州",L"天气城市：杭州",L"天气城市：成都",
    L"天气城市：东京",L"天气城市：新加坡",L"天气城市：伦敦",L"天气城市：纽约",L"天气城市：旧金山",L"天气城市：悉尼",
    L"天气城市：南京",L"天气城市：武汉",L"天气城市：西安",L"天气城市：重庆",L"天气城市：台北",L"天气城市：香港",
    L"天气城市：首尔",L"天气城市：大阪",L"天气城市：曼谷",L"天气城市：柏林",L"天气城市：巴黎",L"天气城市：多伦多"
};
static const WCHAR *const materials[]={L"纯色",L"亚克力",L"Mica",L"Mica Alt",L"液态玻璃"};
static const uint32_t material_ids[]={0,6,7,9,8};
static const WCHAR selection_prop[]=L"PulseExtras.Shelf.SettingsSelection.v1";
static const WCHAR hover_prop[]=L"PulseExtras.Shelf.SettingsHover.v1";
static const WCHAR material_prop[]=L"PulseExtras.Shelf.SettingsMaterial.v1";
static const WCHAR drop_prop[]=L"PulseExtras.Shelf.SettingsDrop.v1";
static const WCHAR *const qualities[]={L"渲染精度：自动",L"渲染精度：经济",L"渲染精度：标准",L"渲染精度：高",L"渲染精度：极高"};
static const WCHAR *const renderers[]={L"渲染器：Vulkan 优先（默认）",L"渲染器：D3D11 + DirectComposition",L"渲染器：CPU 软件渲染"};
static const WCHAR *const slider_names[]={L"水平位置",L"垂直位置",L"宽度",L"高度",L"圆角半径"};
static const unsigned slider_min[]={0,0,75,75,0},slider_max[]={1000,1000,150,150,80};

typedef struct {
    size_t len;
    unsigned char data[8192];
} SettingsDropBuf;

static void settings_drop_clear(HWND w){
    if(!w)return;
    SettingsDropBuf *b=(SettingsDropBuf *)RemovePropW(w,drop_prop);
    if(b)HeapFree(GetProcessHeap(),0,b);
}

static LRESULT CALLBACK settings_proc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);

static int settings_material(HWND w,COLORREF *base,COLORREF *ink) {
    UINT_PTR saved=(UINT_PTR)GetPropW(w,material_prop);
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(!saved||(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)))return 0;
    *base=(COLORREF)(saved-1);
    unsigned brightness=54u*GetRValue(*base)+183u*GetGValue(*base)+19u*GetBValue(*base);
    *ink=brightness>=150u*256u?RGB(26,33,42):RGB(242,245,250);
    return 1;
}
typedef HRESULT (WINAPI *ShelfSetTheme)(HWND,LPCWSTR,LPCWSTR);
static void apply_material(Settings *s,const ShelfVisual *v) {
    HWND w=s->window;
    PulseMaterialVisual material=pulse_render_material(v->island_palette,v->theme,v->island_style);
    COLORREF base=pulse_window_rgb(material.base),ink;
    UINT_PTR token=(UINT_PTR)base+1;
    if((UINT_PTR)GetPropW(w,material_prop)==token||!SetPropW(w,material_prop,(HANDLE)token))return;
    BOOL dark=settings_material(w,&base,&ink)&&ink==RGB(242,245,250);
    HMODULE dwm=LoadLibraryExW(L"dwmapi.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(dwm){
        PulseDwmSet attr=(PulseDwmSet)(void *)GetProcAddress(dwm,"DwmSetWindowAttribute");
        DWORD corner=2; /* DWMWCP_ROUND */
        if(attr){(void)attr(w,20,&dark,sizeof(dark));(void)attr(w,33,&corner,sizeof(corner));}
        FreeLibrary(dwm);
    }
    HMODULE ux=LoadLibraryExW(L"uxtheme.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(ux){
        ShelfSetTheme set_theme=(ShelfSetTheme)(void *)GetProcAddress(ux,"SetWindowTheme");
        if(set_theme){
            const WCHAR *theme=dark?L"DarkMode_Explorer":L"Explorer";
            if(s->navigation)(void)set_theme(s->navigation,theme,NULL);
            for(unsigned k=0;k<SETTINGS_COUNT;k++){
                if(!s->controls[k])continue;
                WCHAR cls[20]={0};
                if(GetClassNameW(s->controls[k],cls,20)>0&&(lstrcmpiW(cls,L"COMBOBOX")==0||lstrcmpiW(cls,L"LISTBOX")==0||lstrcmpiW(cls,L"EDIT")==0||lstrcmpiW(cls,L"msctls_trackbar32")==0)){
                    (void)set_theme(s->controls[k],theme,NULL);
                }
            }
        }
        FreeLibrary(ux);
    }
    RedrawWindow(w,NULL,NULL,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
}

/* Per-window DPI-scaled Segoe UI font owned strictly by Settings and freed
 * on DPI change and WM_NCDESTROY (falls back cleanly to stock GUI font). */
static void set_font(Settings *s){
    HFONT fresh=s->window?pulse_window_font(s->window,13):NULL;
    HFONT old=s->font;
    WPARAM font=(WPARAM)(fresh?fresh:(HFONT)GetStockObject(DEFAULT_GUI_FONT));
    if(fresh)s->font=fresh;
    HWND fixed[]={s->navigation,s->heading,s->status};
    for(unsigned k=0;k<sizeof(fixed)/sizeof(fixed[0]);k++)
        if(fixed[k])SendMessageW(fixed[k],WM_SETFONT,font,TRUE);
    for(unsigned k=0;k<SETTINGS_COUNT;k++)
        if(s->controls[k])SendMessageW(s->controls[k],WM_SETFONT,font,TRUE);
    if(old&&old!=s->font)DeleteObject(old);
}
static void combo_select(HWND combo,uint32_t value){
    if(!combo)return;
    LRESULT n=SendMessageW(combo,CB_GETCOUNT,0,0);
    for(LRESULT i=0;i<n;i++)if(SendMessageW(combo,CB_GETITEMDATA,i,0)==(LRESULT)value){
        if(SendMessageW(combo,CB_GETCURSEL,0,0)!=i)SendMessageW(combo,CB_SETCURSEL,i,0);
        return;
    }
}
static int combo_add(HWND combo,const WCHAR *label,uint32_t value){
    LRESULT index=SendMessageW(combo,CB_ADDSTRING,0,(LPARAM)label);
    return index>=0&&SendMessageW(combo,CB_SETITEMDATA,index,value)!=CB_ERR;
}
static BOOL CALLBACK monitor_option(HMONITOR monitor,HDC dc,LPRECT rect,LPARAM data){
    (void)dc;(void)rect;
    MONITORINFOEXW info={0};info.cbSize=sizeof(info);
    if(GetMonitorInfoW(monitor,(MONITORINFO *)&info)){
        uint32_t key=pulse_window_monitor_key(info.szDevice);
        if(key){
            WCHAR label[96];
            swprintf(label,96,L"显示器 %u · %ld × %ld",key-1,info.rcMonitor.right-info.rcMonitor.left,info.rcMonitor.bottom-info.rcMonitor.top);
            (void)combo_add((HWND)data,label,key);
        }
    }
    return TRUE;
}
static void refresh_monitors(Settings *s,uint32_t selected){
    HWND combo=s->controls[SETTINGS_MONITOR];if(!combo)return;
    SendMessageW(combo,CB_RESETCONTENT,0,0);
    combo_add(combo,L"显示器：打开时光标所在屏幕",0);
    combo_add(combo,L"显示器：主屏幕",1);
    combo_add(combo,L"显示器：跟随鼠标屏幕",PULSE_MONITOR_FOLLOW_CURSOR);
    EnumDisplayMonitors(NULL,NULL,monitor_option,(LPARAM)combo);
    LRESULT count=SendMessageW(combo,CB_GETCOUNT,0,0);int found=0;
    for(LRESULT i=0;i<count;i++)if(SendMessageW(combo,CB_GETITEMDATA,i,0)==(LRESULT)selected)found=1;
    if(!found&&selected>1&&selected<=257){
        WCHAR label[96];swprintf(label,96,L"显示器 %u（未连接，暂用主屏）",selected-1);combo_add(combo,label,selected);
    }
    combo_select(combo,selected);
}
static void set_text_diff(HWND ctrl,const WCHAR *text){
    if(!ctrl||!text)return;
    int new_len=lstrlenW(text);
    int cur_len=GetWindowTextLengthW(ctrl);
    if(cur_len==new_len){
        if(cur_len==0)return;
        if(cur_len<256){
            WCHAR cur[256];
            if(GetWindowTextW(ctrl,cur,256)==cur_len&&wcscmp(cur,text)==0)return;
        }else{
            WCHAR *cur=(WCHAR *)HeapAlloc(GetProcessHeap(),0,(size_t)(cur_len+1)*sizeof(WCHAR));
            if(cur){
                int same=(GetWindowTextW(ctrl,cur,cur_len+1)==cur_len&&wcscmp(cur,text)==0);
                HeapFree(GetProcessHeap(),0,cur);
                if(same)return;
            }
        }
    }
    SetWindowTextW(ctrl,text);
}
static void set_enabled_diff(HWND ctrl,int enabled){
    if(!ctrl)return;
    BOOL want=enabled!=0?TRUE:FALSE;
    if((IsWindowEnabled(ctrl)!=0)!=(want!=FALSE))EnableWindow(ctrl,want);
}
static void slider_label(Settings *s,unsigned n,uint32_t value){
    WCHAR text[80];
    if(n<2)swprintf(text,80,L"%ls：%u.%u%%",slider_names[n],value/10,value%10);
    else swprintf(text,80,n==4?L"%ls：%u DIP":L"%ls：%u%%",slider_names[n],value);
    if(s->controls[SETTINGS_SLIDER_LABEL+n])set_text_diff(s->controls[SETTINGS_SLIDER_LABEL+n],text);
}
static void optics_label(Settings *s,unsigned n,uint32_t value){
    WCHAR text[80];swprintf(text,80,n==3?L"%ls：%u%%":L"%ls：%u px",optics_names[n],value);
    if(s->controls[SETTINGS_OPTICS_LABEL+n])set_text_diff(s->controls[SETTINGS_OPTICS_LABEL+n],text);
}
static void place(Settings *s,unsigned idx,int x,int y,int w,int h){
    if(idx>=SETTINGS_COUNT||!s->controls[idx]||w<1||h<1)return;
    MoveWindow(s->controls[idx],x,y,w,h,TRUE);
    ShowWindow(s->controls[idx],SW_SHOWNA);
}
static void hide_all(Settings *s){
    for(unsigned k=0;k<SETTINGS_COUNT;k++)if(s->controls[k])ShowWindow(s->controls[k],SW_HIDE);
}
static void layout(Settings *s){
    HWND w=s->window;RECT rc;
    if(!w||!GetClientRect(w,&rc))return;
    int pad=shelf_dpi_scale(w,16),nav=shelf_dpi_scale(w,196),gap=shelf_dpi_scale(w,8);
    int x=nav+pad*2,width=rc.right-x-pad;
    int status_h=shelf_dpi_scale(w,46),heading_h=shelf_dpi_scale(w,34);
    int top=pad+heading_h+gap,bottom=rc.bottom-pad-status_h-gap;
    if(width<1||bottom<=top)return;
    MoveWindow(s->navigation,pad,pad,nav,rc.bottom-pad*2,TRUE);
    MoveWindow(s->heading,x,pad,width,heading_h,TRUE);
    MoveWindow(s->status,x,bottom+gap,width,status_h,TRUE);
    unsigned group=s->group<SETTINGS_GROUPS?s->group:0;
    SetWindowTextW(s->heading,groups[group]);
    hide_all(s);
    int avail=bottom-top;
    int col2=(width-gap)/2;
    int combo_drop=shelf_dpi_scale(w,260);
    if(group==0){
        /* Tab 0: Overview & Tray */
        int info_h=shelf_dpi_scale(w,26);
        int y=top;
        place(s,51,x,y,width,info_h);y+=info_h+gap/2;
        place(s,52,x,y,width,info_h);y+=info_h+gap;
        static const unsigned grid[]={53,86,87,88,54,55,57,56,60,59};
        int rows=5;
        int rh=(bottom-y-(rows-1)*gap)/rows;
        int max_h=shelf_dpi_scale(w,52);if(rh>max_h)rh=max_h;
        for(unsigned i=0;i<sizeof(grid)/sizeof(grid[0]);i++){
            int cx=x+(int)(i%2)*(col2+gap),cy=y+(int)(i/2)*(rh+gap);
            place(s,grid[i],cx,cy,col2,rh);
        }
        return;
    }
    if(group==1){
        /* Tab 1: Wheel & Input */
        int info_h=shelf_dpi_scale(w,24);
        int y=top;
        place(s,0,x,y,width,info_h);y+=info_h+gap;
        int card_h=shelf_dpi_scale(w,60);
        int rows=5;
        int rh=(bottom-y-card_h-rows*gap)/rows;
        int max_h=shelf_dpi_scale(w,44);if(rh>max_h)rh=max_h;
        if(rh<24)rh=24;
        place(s,SETTINGS_INNER_COMBO,x,y,col2,combo_drop);
        place(s,SETTINGS_OUTER_COMBO,x+col2+gap,y,col2,combo_drop);
        y+=rh+gap;
        place(s,3,x,y,col2,rh);
        place(s,SETTINGS_BINDING,x+col2+gap,y,col2,combo_drop);
        y+=rh+gap;
        place(s,6,x,y,col2,rh);
        place(s,7,x+col2+gap,y,col2,rh);
        y+=rh+gap;
        place(s,5,x,y,col2,rh);
        place(s,8,x+col2+gap,y,col2,rh);
        y+=rh+gap;
        /* Full-width Pulse-style Keycap Shortcut Viewer & Direct Recorder */
        place(s,SETTINGS_SHORTCUT_CARD,x,y,width,card_h);
        y+=card_h+gap;
        int col3=(width-2*gap)/3;
        place(s,10,x,y,col3,rh);
        place(s,11,x+col3+gap,y,col3,rh);
        place(s,12,x+2*(col3+gap),y,width-2*(col3+gap),rh);
        return;
    }
    if(group==2){
        /* Tab 2: Island & Widgets */
        int rows=9;
        int rh=(avail-(rows-1)*gap)/rows;
        if(rh<20)rh=20;
        int y=top;
        int col3=(width-2*gap)/3;
        place(s,18,x,y,col3,rh);
        place(s,84,x+col3+gap,y,col3,rh);
        place(s,91,x+2*(col3+gap),y,width-2*(col3+gap),rh);
        y+=rh+gap;
        place(s,89,x,y,col2,rh);
        place(s,90,x+col2+gap,y,col2,rh);
        y+=rh+gap;
        place(s,SETTINGS_POSITION,x,y,col2,combo_drop);
        place(s,SETTINGS_MONITOR,x+col2+gap,y,col2,combo_drop);
        y+=rh+gap;
        int lbl_h=shelf_dpi_scale(w,18),trk_h=rh-lbl_h;
        if(trk_h<12)trk_h=12;
        for(unsigned n=0;n<5;n++){
            int cx=x+(int)(n%2)*(col2+gap),cy=y+(int)(n/2)*(rh+gap);
            place(s,SETTINGS_SLIDER_LABEL+n,cx,cy,col2,lbl_h);
            place(s,SETTINGS_SLIDER+n,cx,cy+lbl_h,col2,trk_h);
        }
        place(s,80,x+col2+gap,y+2*(rh+gap),col2,rh);
        y+=3*(rh+gap);
        place(s,81,x,y,col2,rh);
        place(s,82,x+col2+gap,y,col2,rh);
        y+=rh+gap;
        place(s,SETTINGS_CITY,x,y,col2,combo_drop);
        place(s,83,x+col2+gap,y,col2,rh);
        y+=rh+gap;
        place(s,92,x,y,col2,rh);
        place(s,93,x+col2+gap,y,col2,rh);
        return;
    }
    if(group==3){
        /* Tab 3: Appearance & Effects (Unified) */
        int y=top;
        int btn_h=shelf_dpi_scale(w,36);
        int card_h=shelf_dpi_scale(w,78);
        int col3=(width-2*gap)/3;
        place(s,SETTINGS_PALETTE,x,y,col3,combo_drop);
        place(s,SETTINGS_QUALITY,x+col3+gap,y,col3,combo_drop);
        place(s,SETTINGS_RENDERER,x+2*(col3+gap),y,width-2*(col3+gap),combo_drop);
        y+=btn_h+gap;
        int col5=(width-4*gap)/5;
        static const unsigned vis_btns[]={14,15,13,17,16};
        for(unsigned i=0;i<5;i++)place(s,vis_btns[i],x+(int)i*(col5+gap),y,col5,btn_h);
        y+=btn_h+gap;
        for(unsigned i=0;i<5;i++)place(s,SETTINGS_MATERIAL+i,x+(int)i*(col5+gap),y,col5,card_h);
        y+=card_h+gap;
        place(s,SETTINGS_LIQUID,x,y,width,btn_h);
        y+=btn_h+gap;
        int rem=bottom-y-btn_h-gap;
        int step=(rem-gap)/2;
        int lbl_h=shelf_dpi_scale(w,18);
        if(step<lbl_h+14)step=lbl_h+14;
        for(unsigned n=0;n<4;n++){
            int cx=x+(int)(n%2)*(col2+gap),cy=y+(int)(n/2)*(step+gap);
            place(s,SETTINGS_OPTICS_LABEL+n,cx,cy,col2,lbl_h);
            place(s,SETTINGS_OPTICS+n,cx,cy+lbl_h,col2,step-lbl_h);
        }
        y+=2*(step+gap);
        place(s,SETTINGS_REFRESH,x,y,width,combo_drop);
        return;
    }
    /* Tab 4: Actions & Profiles (Private Scripts Dir + 3 Import Modes + Clickable List) */
    int y=top;
    int info_h=shelf_dpi_scale(w,22);
    int btn_h=shelf_dpi_scale(w,34);
    int col4=(width-3*gap)/4;
    int col5=(width-4*gap)/5;
    place(s,61,x,y,width,info_h);y+=info_h+gap/2;
    static const unsigned dir_btns[]={SETTINGS_IMPORT_LUA,SETTINGS_OPEN_SCRIPTS,62,63,74};
    for(unsigned i=0;i<5;i++)place(s,dir_btns[i],x+(int)i*(col5+gap),y,col5,btn_h);
    y+=btn_h+gap;
    int edit_w=width-2*(col5+gap);
    place(s,SETTINGS_SEARCH,x,y,edit_w,btn_h);
    place(s,SETTINGS_SEARCH_BUTTON,x+edit_w+gap,y,col5,btn_h);
    place(s,66,x+edit_w+col5+2*gap,y,width-edit_w-col5-2*gap,btn_h);
    y+=btn_h+gap;
    int detail_h=bottom-y-(btn_h*3+gap*3)-gap;
    if(detail_h<shelf_dpi_scale(w,88))detail_h=shelf_dpi_scale(w,88);
    /* Left half: clickable loaded actions ListBox; Right half: detail + risk/SDK stacked */
    place(s,SETTINGS_ACTION_LIST,x,y,col2,detail_h);
    int top_h=(detail_h-gap)/2;
    place(s,67,x+col2+gap,y,col2,top_h);
    place(s,68,x+col2+gap,y+top_h+gap,col2,detail_h-top_h-gap);
    y+=detail_h+gap;
    static const unsigned cat_btns[]={69,70,71,72,73};
    for(unsigned i=0;i<5;i++)place(s,cat_btns[i],x+(int)i*(col5+gap),y,col5,btn_h);
    y+=btn_h+gap;
    static const unsigned prof_row1[]={85,19,20,58};
    for(unsigned i=0;i<4;i++)place(s,prof_row1[i],x+(int)i*(col4+gap),y,col4,btn_h);
    y+=btn_h+gap;
    static const unsigned prof_row2[]={21,22,23,24,25};
    for(unsigned i=0;i<5;i++)place(s,prof_row2[i],x+(int)i*(col5+gap),y,col5,btn_h);
}
static void set_hovered_ctrl(Settings *s,HWND ctrl){
    if(!s->window)return;
    HWND prev=(HWND)GetPropW(s->window,hover_prop);
    if(prev==ctrl)return;
    if(ctrl)SetPropW(s->window,hover_prop,(HANDLE)ctrl);
    else RemovePropW(s->window,hover_prop);
    if(prev&&IsWindow(prev))InvalidateRect(prev,NULL,FALSE);
    if(ctrl&&IsWindow(ctrl))InvalidateRect(ctrl,NULL,FALSE);
}
static void settings_vk_name(uint32_t vk,WCHAR *out,size_t cap){
    if(vk==VK_SPACE)lstrcpynW(out,L"Space",(int)cap);
    else if(vk==VK_XBUTTON1)lstrcpynW(out,L"鼠标侧键 1 (X1)",(int)cap);
    else if(vk==VK_XBUTTON2)lstrcpynW(out,L"鼠标侧键 2 (X2)",(int)cap);
    else if(vk==VK_MBUTTON)lstrcpynW(out,L"鼠标中键",(int)cap);
    else if((vk>='A'&&vk<='Z')||(vk>='0'&&vk<='9')){out[0]=(WCHAR)vk;out[1]=0;}
    else if(vk>=VK_F1&&vk<=VK_F24)swprintf(out,cap,L"F%u",(unsigned)(vk-VK_F1+1));
    else lstrcpynW(out,L"Key",(int)cap);
}
static int settings_draw_keycap(HDC dc,HWND w,int right_x,int cy,int cap_h,const WCHAR *text,COLORREF cap_bg,COLORREF cap_edge,COLORREF cap_shadow,COLORREF ink){
    RECT meas={0,0,400,cap_h};
    DrawTextW(dc,text,-1,&meas,DT_CALCRECT|DT_SINGLELINE|DT_NOPREFIX);
    int pad_x=shelf_dpi_scale(w,10);
    int min_w=shelf_dpi_scale(w,28);
    int cap_w=(meas.right-meas.left)+pad_x*2;
    if(cap_w<min_w)cap_w=min_w;
    int x0=right_x-cap_w;
    int y0=cy-cap_h/2;
    int rad=shelf_dpi_scale(w,6);
    SelectObject(dc,GetStockObject(DC_BRUSH));
    SelectObject(dc,GetStockObject(DC_PEN));
    /* Crisp bottom 3D bevel matching Pulse's keycap style */
    SetDCBrushColor(dc,cap_shadow);
    SetDCPenColor(dc,cap_shadow);
    RoundRect(dc,x0,y0+shelf_dpi_scale(w,2),right_x,y0+cap_h+shelf_dpi_scale(w,2),rad,rad);
    SetDCBrushColor(dc,cap_bg);
    SetDCPenColor(dc,cap_edge);
    RoundRect(dc,x0,y0,right_x,y0+cap_h,rad,rad);
    RECT tr={x0,y0,right_x,y0+cap_h};
    SetTextColor(dc,ink);
    DrawTextW(dc,text,-1,&tr,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    return x0;
}
static void settings_draw_shortcut_card(Settings *s,HWND w,HDC dc,RECT box,COLORREF base,COLORREF ink,int custom,int hovered,int recording){
    COLORREF accent=RGB(100,183,235);
    COLORREF fill=custom?(recording?shelf_blend(base,accent,.20f):shelf_blend(base,ink,hovered?.18f:.10f)):GetSysColor(hovered?COLOR_3DLIGHT:COLOR_BTNFACE);
    COLORREF stroke=recording?accent:(custom?shelf_blend(base,ink,hovered?.48f:.26f):GetSysColor(COLOR_BTNSHADOW));
    COLORREF fg=custom?ink:GetSysColor(COLOR_BTNTEXT);
    COLORREF sub=recording?(custom?shelf_blend(ink,accent,.72f):RGB(20,108,180)):(custom?shelf_blend(base,ink,.64f):GetSysColor(COLOR_GRAYTEXT));
    SetDCBrushColor(dc,custom?base:GetSysColor(COLOR_WINDOW));
    FillRect(dc,&box,(HBRUSH)GetStockObject(DC_BRUSH));
    SelectObject(dc,GetStockObject(DC_BRUSH));SetDCBrushColor(dc,fill);
    SelectObject(dc,GetStockObject(DC_PEN));SetDCPenColor(dc,stroke);
    int rad=custom?shelf_dpi_scale(w,10):0;
    if(rad)RoundRect(dc,box.left,box.top,box.right,box.bottom,rad,rad);
    else Rectangle(dc,box.left,box.top,box.right,box.bottom);
    /* Right-aligned Pulse-style keycaps */
    const WCHAR *caps[5]={0};
    WCHAR keybuf[32]={0};
    int cap_count=0;
    if(recording){
        if(GetKeyState(VK_CONTROL)<0)caps[cap_count++]=L"Ctrl";
        if(GetKeyState(VK_MENU)<0)caps[cap_count++]=L"Alt";
        if(GetKeyState(VK_SHIFT)<0)caps[cap_count++]=L"Shift";
        caps[cap_count++]=L"按键 / 侧键...";
    }else if(s->cached_visual.trigger==4){
        settings_vk_name(s->cached_visual.hotkey_key==VK_XBUTTON1?VK_XBUTTON1:VK_XBUTTON2,keybuf,32);
        caps[cap_count++]=keybuf;
    }else if(s->cached_visual.trigger==1){
        caps[cap_count++]=L"鼠标中键";
    }else if(s->cached_visual.trigger==0){
        caps[cap_count++]=L"未绑定";
    }else{
        uint32_t mods=s->cached_visual.hotkey_mods;
        if(mods&2u)caps[cap_count++]=L"Ctrl";
        if(mods&1u)caps[cap_count++]=L"Alt";
        if(mods&4u)caps[cap_count++]=L"Shift";
        settings_vk_name(s->cached_visual.hotkey_key?s->cached_visual.hotkey_key:VK_SPACE,keybuf,32);
        caps[cap_count++]=keybuf;
    }
    int pad_x=shelf_dpi_scale(w,14);
    int cap_h=shelf_dpi_scale(w,26);
    int cy=(box.top+box.bottom)/2;
    int rx=box.right-pad_x;
    int cap_gap=shelf_dpi_scale(w,6);
    COLORREF cap_bg=recording?shelf_blend(fill,accent,.28f):(custom?shelf_blend(base,ink,.16f):GetSysColor(COLOR_WINDOW));
    COLORREF cap_edge=recording?accent:(custom?shelf_blend(base,ink,.42f):GetSysColor(COLOR_BTNSHADOW));
    COLORREF cap_shadow=custom?shelf_blend(base,RGB(0,0,0),.45f):GetSysColor(COLOR_3DSHADOW);
    for(int i=cap_count-1;i>=0;--i){
        rx=settings_draw_keycap(dc,w,rx,cy,cap_h,caps[i],cap_bg,cap_edge,cap_shadow,fg);
        if(i>0){
            int plus_w=shelf_dpi_scale(w,12);
            RECT pr={rx-plus_w,cy-cap_h/2,rx,cy+cap_h/2};
            SetTextColor(dc,sub);
            DrawTextW(dc,L"+",-1,&pr,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            rx-=plus_w;
        }else{
            rx-=cap_gap;
        }
    }
    /* Left-aligned title & status subtitle */
    int left_right=rx-shelf_dpi_scale(w,8);
    if(left_right>box.left+pad_x+40){
        RECT title_rc={box.left+pad_x,box.top+shelf_dpi_scale(w,8),left_right,cy};
        RECT sub_rc={box.left+pad_x,cy,left_right,box.bottom-shelf_dpi_scale(w,7)};
        SetTextColor(dc,fg);
        DrawTextW(dc,L"呼出快捷轮盘 · 快捷键 / 侧键",-1,&title_rc,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
        const WCHAR *hint=recording?L"● 正在录制：请按组合键、鼠标侧键(X1/X2)或中键（Esc 取消）":
            s->cached_visual.trigger==4?L"点击重新录入 · 全局鼠标侧键（灵动岛开启后全局生效）":
            s->cached_visual.trigger==1?L"点击重新录入 · 全局鼠标中键（灵动岛开启后全局生效）":
            s->cached_visual.trigger==2?(s->hotkey_registered?L"点击重新录入 · 全局热键已生效":L"点击重新录入 · 打开灵动岛后全局生效"):
            L"点击此处直接录入键盘组合键、鼠标侧键或中键";
        SetTextColor(dc,sub);
        DrawTextW(dc,hint,-1,&sub_rc,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
    }
}
static int settings_handle_shortcut_input(Settings *s,UINT msg,WPARAM wp,LPARAM lp){
    if(!s->recording_shortcut||s->closing)return 0;
    HWND card=s->controls[SETTINGS_SHORTCUT_CARD];
    if(msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN){
        if(wp==VK_ESCAPE){
            s->recording_shortcut=0;
            if(card)InvalidateRect(card,NULL,FALSE);
            return 1;
        }
        if(wp==VK_CONTROL||wp==VK_MENU||wp==VK_SHIFT||wp==VK_LCONTROL||wp==VK_RCONTROL||wp==VK_LMENU||wp==VK_RMENU||wp==VK_LSHIFT||wp==VK_RSHIFT){
            if(card)InvalidateRect(card,NULL,FALSE);
            return 1;
        }
        if(lp&(1L<<30))return 1;
        uint32_t mods=(GetKeyState(VK_MENU)<0?1u:0u)|(GetKeyState(VK_CONTROL)<0?2u:0u)|(GetKeyState(VK_SHIFT)<0?4u:0u);
        if(shelf_valid_chord((uint32_t)wp,mods)){
            uint32_t trig=(s->cached_visual.trigger==2||s->cached_visual.trigger==3)?s->cached_visual.trigger:2u;
            s->recording_shortcut=0;
            s->cached_visual.trigger=trig;s->cached_visual.hotkey_key=(uint32_t)wp;s->cached_visual.hotkey_mods=mods;
            if(card)InvalidateRect(card,NULL,FALSE);
            if(s->callback)s->callback(s->user,SETTINGS_SHORTCUT_FIRST+((trig&7u)<<12)+((mods&7u)<<8)+((uint32_t)wp&0xFFu));
        }
        return 1;
    }
    if(msg==WM_KEYUP||msg==WM_SYSKEYUP){
        if(card)InvalidateRect(card,NULL,FALSE);
        return 1;
    }
    if(msg==WM_XBUTTONUP){
        UINT btn=HIWORD(wp);
        if(btn==XBUTTON1||btn==XBUTTON2){
            uint32_t key=(btn==XBUTTON1)?VK_XBUTTON1:VK_XBUTTON2;
            s->recording_shortcut=0;
            s->cached_visual.trigger=4u;s->cached_visual.hotkey_key=key;s->cached_visual.hotkey_mods=0;
            if(card)InvalidateRect(card,NULL,FALSE);
            if(s->callback)s->callback(s->user,SETTINGS_SHORTCUT_FIRST+(4u<<12)+(key&0xFFu));
            return 1;
        }
    }
    if(msg==WM_MBUTTONUP){
        s->recording_shortcut=0;
        s->cached_visual.trigger=1u;s->cached_visual.hotkey_key=VK_MBUTTON;s->cached_visual.hotkey_mods=0;
        if(card)InvalidateRect(card,NULL,FALSE);
        if(s->callback)s->callback(s->user,SETTINGS_SHORTCUT_FIRST+(1u<<12)+(VK_MBUTTON&0xFFu));
        return 1;
    }
    return 0;
}
/* Native child key routing and owner-drawn hover tracking. */
static LRESULT CALLBACK settings_child(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    Settings *s=(Settings *)data;
    if(s->recording_shortcut&&settings_handle_shortcut_input(s,msg,wp,lp))return (msg==WM_XBUTTONUP)?TRUE:0;
    if(msg==WM_MOUSEMOVE){
        if((GetWindowLongPtrW(w,GWL_STYLE)&BS_TYPEMASK)==BS_OWNERDRAW){
            TRACKMOUSEEVENT t={sizeof(t),TME_LEAVE,w,0};
            TrackMouseEvent(&t);
            set_hovered_ctrl(s,w);
        }
    }else if(msg==WM_MOUSELEAVE){
        if(s->window&&(HWND)GetPropW(s->window,hover_prop)==w)set_hovered_ctrl(s,NULL);
    }else if(msg==WM_KEYDOWN&&wp==VK_RETURN&&w==s->controls[SETTINGS_SEARCH]&&s->callback&&!s->closing){
        s->callback(s->user,SETTINGS_SEARCH_BUTTON);return 0;
    }else if(msg==WM_KEYDOWN&&wp==VK_TAB&&s->window&&!s->closing){
        HWND next=GetNextDlgTabItem(s->window,w,GetKeyState(VK_SHIFT)<0);
        if(next&&next!=w)SetFocus(next);
        return 0;
    }else if(msg==WM_KEYDOWN&&wp==VK_ESCAPE){
        /* Do not slam WM_CLOSE when the user is dismissing an open ComboBox
         * dropdown or editing a text query in the search input. */
        if(w==s->controls[SETTINGS_SEARCH]){
            if(GetWindowTextLengthW(w)>0){SetWindowTextW(w,L"");return 0;}
            if(s->navigation)SetFocus(s->navigation);
            return 0;
        }
        WCHAR cls[16]={0};
        if(GetClassNameW(w,cls,16)>0&&lstrcmpiW(cls,L"COMBOBOX")==0&&SendMessageW(w,CB_GETDROPPEDSTATE,0,0)){
            SendMessageW(w,CB_SHOWDROPDOWN,FALSE,0);
            return 0;
        }
        if(s->window)PostMessageW(s->window,WM_CLOSE,0,0);
        return 0;
    }
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(w,settings_child,id);
    return DefSubclassProc(w,msg,wp,lp);
}
static HWND control(HWND w,const WCHAR *kind,const WCHAR *label,DWORD style,int id){
    return CreateWindowExW(0,kind,label,WS_CHILD|style,0,0,0,0,w,(HMENU)(INT_PTR)id,NULL,NULL);
}
static LRESULT CALLBACK settings_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    Settings *s=(Settings *)data;
    if(s->recording_shortcut&&settings_handle_shortcut_input(s,msg,wp,lp))return (msg==WM_XBUTTONUP)?TRUE:0;
    switch(msg){
        case WM_PAINT:{
            COLORREF base,ink;
            if(settings_material(w,&base,&ink)){
                PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
                if(dc){SetDCBrushColor(dc,base);FillRect(dc,&ps.rcPaint,(HBRUSH)GetStockObject(DC_BRUSH));}
                EndPaint(w,&ps);return 0;
            }
            break;
        }
        case WM_DRAWITEM:{
            const DRAWITEMSTRUCT *draw=(const DRAWITEMSTRUCT *)lp;
            if(!draw||draw->CtlType!=ODT_BUTTON)break;
            COLORREF base,ink;
            int custom=settings_material(w,&base,&ink);
            int disabled=(draw->itemState&ODS_DISABLED)!=0;
            int selected=(draw->itemState&ODS_SELECTED)!=0;
            int hovered=!disabled&&((HWND)GetPropW(w,hover_prop)==draw->hwndItem);
            HDC dc=draw->hDC;
            int saved=SaveDC(dc);if(!saved)return TRUE;
            RECT box=draw->rcItem;
            HFONT font=(HFONT)SendMessageW(draw->hwndItem,WM_GETFONT,0,0);
            if(font)SelectObject(dc,font);
            SetBkMode(dc,TRANSPARENT);
            if(draw->CtlID==SETTINGS_FIRST+SETTINGS_SHORTCUT_CARD){
                settings_draw_shortcut_card(s,w,dc,box,base,ink,custom,hovered,s->recording_shortcut!=0);
                if(draw->itemState&ODS_FOCUS){InflateRect(&box,-3,-3);DrawFocusRect(dc,&box);}
                RestoreDC(dc,saved);return TRUE;
            }
            COLORREF fill=custom?shelf_blend(base,ink,disabled?.05f:selected?.26f:hovered?.19f:.11f):GetSysColor(hovered?COLOR_3DLIGHT:COLOR_BTNFACE);
            COLORREF stroke=custom?shelf_blend(base,ink,hovered?.48f:.26f):GetSysColor(COLOR_BTNSHADOW);
            COLORREF text_color=custom?(disabled?shelf_blend(base,ink,.45f):ink):GetSysColor(disabled?COLOR_GRAYTEXT:COLOR_BTNTEXT);
            SetDCBrushColor(dc,custom?base:GetSysColor(COLOR_WINDOW));
            FillRect(dc,&box,(HBRUSH)GetStockObject(DC_BRUSH));
            SelectObject(dc,GetStockObject(DC_BRUSH));SetDCBrushColor(dc,fill);
            SelectObject(dc,GetStockObject(DC_PEN));SetDCPenColor(dc,stroke);
            int card=draw->CtlID>=SETTINGS_FIRST+SETTINGS_MATERIAL&&draw->CtlID<SETTINGS_FIRST+SETTINGS_MATERIAL+5;
            if(card&&custom){
                unsigned index=draw->CtlID-SETTINGS_FIRST-SETTINGS_MATERIAL;
                if((UINT_PTR)GetPropW(w,selection_prop)==material_ids[index]+1u){
                    stroke=RGB(100,183,235);SetDCPenColor(dc,stroke);
                    fill=shelf_blend(base,stroke,hovered?.26f:.19f);SetDCBrushColor(dc,fill);
                }
            }
            int diameter=custom?shelf_dpi_scale(w,10):0;
            if(diameter)RoundRect(dc,box.left,box.top,box.right,box.bottom,diameter,diameter);
            else Rectangle(dc,box.left,box.top,box.right,box.bottom);
            SetTextColor(dc,text_color);
            if(card&&custom){
                unsigned index=draw->CtlID-SETTINGS_FIRST-SETTINGS_MATERIAL;
                int padding=shelf_dpi_scale(w,10),middle=(box.left+box.right)/2;
                int y=box.top+shelf_dpi_scale(w,12),h=shelf_dpi_scale(w,22);
                RECT swatch={box.left+padding,y,box.right-padding,y+h};
                if(swatch.left<swatch.right){
                    COLORREF swatches[]={RGB(68,82,97),RGB(74,115,135),RGB(78,92,126),RGB(96,90,132),RGB(56,126,143)};
                    SetDCBrushColor(dc,shelf_blend(base,swatches[index],.9f));
                    SetDCPenColor(dc,shelf_blend(base,swatches[index],.92f));
                    RoundRect(dc,swatch.left,swatch.top,swatch.right,swatch.bottom,h,h);
                    if(index){
                        SetDCPenColor(dc,shelf_blend(swatches[index],RGB(214,240,248),.65f));
                        MoveToEx(dc,middle-h/3,y+h/3,NULL);LineTo(dc,middle,y+h/4);LineTo(dc,middle+h/3,y+h/3);
                    }
                }
            }
            WCHAR label[768];int n=GetWindowTextW(draw->hwndItem,label,768);
            RECT text=box;InflateRect(&text,-shelf_dpi_scale(w,8),0);
            if(card&&custom)text.top+=shelf_dpi_scale(w,36);
            RECT extent=text;DrawTextW(dc,label,n,&extent,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
            int inset=((text.bottom-text.top)-(extent.bottom-extent.top))/2;
            if(inset>0)text.top+=inset;
            DrawTextW(dc,label,n,&text,DT_CENTER|DT_WORDBREAK|DT_NOPREFIX|DT_END_ELLIPSIS);
            if(draw->itemState&ODS_FOCUS){InflateRect(&box,-3,-3);DrawFocusRect(dc,&box);}
            RestoreDC(dc,saved);return TRUE;
        }
        case WM_ACTIVATE:
            if(LOWORD(wp)==WA_INACTIVE&&s->recording_shortcut){
                s->recording_shortcut=0;
                if(s->controls[SETTINGS_SHORTCUT_CARD])InvalidateRect(s->controls[SETTINGS_SHORTCUT_CARD],NULL,FALSE);
            }
            break;
        case WM_CTLCOLORBTN:case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:case WM_CTLCOLORLISTBOX:{
            COLORREF base,ink;
            if(settings_material(w,&base,&ink)){
                HDC dc=(HDC)wp;
                SetTextColor(dc,ink);SetBkColor(dc,base);SetDCBrushColor(dc,base);
                return (LRESULT)GetStockObject(DC_BRUSH);
            }
            break;
        }
        case WM_SETTINGCHANGE:RedrawWindow(w,NULL,NULL,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);break;
        case WM_NCHITTEST:case WM_NCLBUTTONDOWN:case WM_NCLBUTTONDBLCLK:case WM_NCRBUTTONUP:
            return DefWindowProcW(w,msg,wp,lp);
        case WM_SIZE:layout(s);return 0;
        case WM_GETMINMAXINFO:{
            MINMAXINFO *info=(MINMAXINFO *)lp;
            info->ptMinTrackSize.x=shelf_dpi_scale(w,740);
            info->ptMinTrackSize.y=shelf_dpi_scale(w,600);
            return 0;
        }
        case WM_DPICHANGED:{
            const RECT *r=(const RECT *)lp;
            SetWindowPos(w,NULL,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
            set_font(s);layout(s);return 0;
        }
        case WM_DISPLAYCHANGE:{
            HWND combo=s->controls[SETTINGS_MONITOR];
            LRESULT row=SendMessageW(combo,CB_GETCURSEL,0,0);
            LRESULT key=row>=0?SendMessageW(combo,CB_GETITEMDATA,row,0):0;
            refresh_monitors(s,key>=0&&key<=257?(uint32_t)key:0);return 0;
        }
        case WM_HSCROLL:{
            HWND ctrl=(HWND)lp;
            if(!s->closing&&ctrl&&IsWindowVisible(ctrl)&&IsWindowEnabled(ctrl)){
                for(unsigned n=0;n<4;n++)if(ctrl==s->controls[SETTINGS_OPTICS+n]){
                    LRESULT value=SendMessageW(ctrl,TBM_GETPOS,0,0);
                    if(value>=0&&value<=(LRESULT)optics_max[n]){
                        optics_label(s,n,(uint32_t)value);
                        if(s->callback)s->callback(s->user,7000+n*256+(uint32_t)value);
                    }
                    return 0;
                }
                for(unsigned n=0;n<5;n++)if(ctrl==s->controls[SETTINGS_SLIDER+n]){
                    LRESULT value=SendMessageW(ctrl,TBM_GETPOS,0,0);
                    if(value>=(LRESULT)slider_min[n]&&value<=(LRESULT)slider_max[n]){
                        slider_label(s,n,(uint32_t)value);
                        if(s->callback)s->callback(s->user,1000+n*1024+(uint32_t)value);
                    }
                    return 0;
                }
            }
            break;
        }
        case WM_COMMAND:{
            unsigned code=LOWORD(wp);
            if(code==SETTINGS_NAV&&HIWORD(wp)==LBN_SELCHANGE){
                LRESULT group=SendMessageW(s->navigation,LB_GETCURSEL,0,0);
                if(group>=0&&group<SETTINGS_GROUPS){s->recording_shortcut=0;s->group=(uint32_t)group;layout(s);}return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_SHORTCUT_CARD&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[SETTINGS_SHORTCUT_CARD]&&IsWindowVisible((HWND)lp)){
                s->recording_shortcut=!s->recording_shortcut;
                SetFocus((HWND)lp);
                InvalidateRect((HWND)lp,NULL,FALSE);
                return 0;
            }
            if(!s->closing&&code>=SETTINGS_FIRST+SETTINGS_MATERIAL&&code<SETTINGS_FIRST+SETTINGS_MATERIAL+5&&
               HIWORD(wp)==BN_CLICKED&&(HWND)lp==s->controls[code-SETTINGS_FIRST]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                if(s->callback)s->callback(s->user,SETTINGS_STYLE_FIRST+material_ids[code-SETTINGS_FIRST-SETTINGS_MATERIAL]);
                return 0;
            }
            if(!s->closing&&(code==SETTINGS_FIRST+SETTINGS_INNER_COMBO||code==SETTINGS_FIRST+SETTINGS_OUTER_COMBO)&&
               HIWORD(wp)==CBN_SELCHANGE&&(HWND)lp==s->controls[code-SETTINGS_FIRST]&&
               IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                LRESULT val=row>=0?SendMessageW((HWND)lp,CB_GETITEMDATA,row,0):-1;
                if(val>=2&&val<=16&&s->callback){
                    uint32_t base=code==SETTINGS_FIRST+SETTINGS_INNER_COMBO?SETTINGS_INNER_FIRST:SETTINGS_OUTER_FIRST;
                    s->callback(s->user,base+(uint32_t)val);
                }
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_BINDING&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_BINDING]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                LRESULT choice=row<0?-1:SendMessageW((HWND)lp,CB_GETITEMDATA,row,0);
                if(choice>=0&&choice<40&&s->callback)s->callback(s->user,SETTINGS_BINDING_FIRST+(uint32_t)choice);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_POSITION&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_POSITION]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT selected=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(selected>=0&&selected<10&&s->callback)s->callback(s->user,SETTINGS_POSITION_FIRST+(uint32_t)selected);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_CITY&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_CITY]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(row>=0&&row<24&&s->callback)s->callback(s->user,SETTINGS_CITY_FIRST+(uint32_t)row);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_REFRESH&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_REFRESH]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(row>=0&&row<4&&s->callback)s->callback(s->user,SETTINGS_REFRESH_FIRST+(uint32_t)row);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_LIQUID&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[SETTINGS_LIQUID]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                if(s->callback)s->callback(s->user,SETTINGS_LIQUID_TOGGLE);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_QUALITY&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_QUALITY]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(row>=0&&row<5&&s->callback)s->callback(s->user,SETTINGS_QUALITY_FIRST+(uint32_t)row);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_RENDERER&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_RENDERER]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(row>=0&&row<3&&s->callback)s->callback(s->user,SETTINGS_RENDERER_FIRST+(uint32_t)row);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_ACTION_LIST&&HIWORD(wp)==LBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_ACTION_LIST]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,LB_GETCURSEL,0,0);
                LRESULT idx=row>=0?SendMessageW((HWND)lp,LB_GETITEMDATA,row,0):-1;
                if(idx>=0&&idx<24&&s->callback)s->callback(s->user,SETTINGS_ACTION_SELECT_FIRST+(uint32_t)idx);
                return 0;
            }
            if(!s->closing&&(code==SETTINGS_FIRST+SETTINGS_MONITOR||code==SETTINGS_FIRST+SETTINGS_PALETTE)&&
               HIWORD(wp)==CBN_SELCHANGE&&(HWND)lp==s->controls[code-SETTINGS_FIRST]&&
               IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                LRESULT value=row>=0?SendMessageW((HWND)lp,CB_GETITEMDATA,row,0):-1;
                uint32_t first=code==SETTINGS_FIRST+SETTINGS_MONITOR?SETTINGS_MONITOR_FIRST:SETTINGS_PALETTE_FIRST;
                int limit=code==SETTINGS_FIRST+SETTINGS_MONITOR?(int)PULSE_MONITOR_FOLLOW_CURSOR:7;
                if(value>=0&&value<=limit&&s->callback)s->callback(s->user,first+(uint32_t)value);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_IMPORT_LUA&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[SETTINGS_IMPORT_LUA]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                if(s->callback)s->callback(s->user,SETTINGS_EXTRA_FIRST+14u);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_OPEN_SCRIPTS&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[SETTINGS_OPEN_SCRIPTS]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                if(s->callback)s->callback(s->user,SETTINGS_EXTRA_FIRST+15u);
                return 0;
            }
            if(!s->closing&&code>=SETTINGS_FIRST+SETTINGS_EXTRA&&code<SETTINGS_FIRST+SETTINGS_ACTION_LIST&&
               HIWORD(wp)==BN_CLICKED&&(HWND)lp==s->controls[code-SETTINGS_FIRST]&&
               IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                if(s->callback)s->callback(s->user,SETTINGS_EXTRA_FIRST+(code-SETTINGS_FIRST-SETTINGS_EXTRA));
                return 0;
            }
            if(!s->closing&&((code>SETTINGS_FIRST&&code<SETTINGS_FIRST+SETTINGS_POSITION)||
               (code>=SETTINGS_FIRST+SETTINGS_MANAGER&&code<SETTINGS_FIRST+SETTINGS_MATERIAL))&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[code-SETTINGS_FIRST]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                SettingsCallback cb=s->callback;void *user=s->user;
                if(cb)cb(user,code-SETTINGS_FIRST);
                return 0;
            }
            break;
        }
        case WM_DROPFILES:{
            HDROP drop=(HDROP)wp;
            if(!s->closing&&s->callback&&drop){
                UINT count=DragQueryFileW(drop,0xFFFFFFFFu,NULL,0);
                if(count>16u)count=16u;
                SettingsDropBuf *buf=(SettingsDropBuf *)HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*buf));
                if(buf){
                    WCHAR wide[512];
                    for(UINT i=0;i<count;i++){
                        UINT wn=DragQueryFileW(drop,i,wide,511);
                        if(!wn||wn>=511)continue;
                        wide[wn]=0;
                        int remain=(int)(sizeof(buf->data)-buf->len);
                        if(remain<=2)break;
                        int un=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,(int)wn,(char *)(buf->data+buf->len),remain-1,NULL,NULL);
                        if(un>0){buf->len+=(size_t)un;buf->data[buf->len++]=0;}
                    }
                    settings_drop_clear(w);
                    if(buf->len>0&&SetPropW(w,drop_prop,(HANDLE)buf)){
                        DragFinish(drop);
                        s->callback(s->user,SETTINGS_DROP_FILES);
                        return 0;
                    }
                    HeapFree(GetProcessHeap(),0,buf);
                }
            }
            if(drop)DragFinish(drop);
            return 0;
        }
        case WM_CLOSE:
            s->recording_shortcut=0;
            if(!s->closing&&s->callback){s->callback(s->user,SETTINGS_CLOSE_REQUEST);return 0;}
            DestroyWindow(w);return 0;
        case WM_NCDESTROY:
            settings_drop_clear(w);
            RemovePropW(w,material_prop);
            RemovePropW(w,selection_prop);
            RemovePropW(w,hover_prop);
            RemoveWindowSubclass(w,settings_proc,id);
            if(s->font){DeleteObject(s->font);s->font=NULL;}
            s->window=NULL;s->navigation=NULL;s->heading=NULL;s->status=NULL;
            s->callback=NULL;s->user=NULL;s->closing=0;s->recording_shortcut=0;
            for(unsigned k=0;k<SETTINGS_COUNT;k++)s->controls[k]=NULL;
            break;
        default:break;
    }
    return DefSubclassProc(w,msg,wp,lp);
}
int shelf_settings_open(Settings *s){
    if(s->window){if(s->closing)return 0;ShowWindow(s->window,SW_RESTORE);SetForegroundWindow(s->window);return 1;}
    if(!s->callback)return 0;
    INITCOMMONCONTROLSEX common={sizeof(common),ICC_BAR_CLASSES};
    if(!InitCommonControlsEx(&common))return 0;
    POINT cursor={0};GetCursorPos(&cursor);
    MONITORINFO mi={.cbSize=sizeof(mi)};
    int x=CW_USEDEFAULT,y=CW_USEDEFAULT,width=880,height=680;
    if(GetMonitorInfoW(MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST),&mi)){
        int aw=mi.rcWork.right-mi.rcWork.left,ah=mi.rcWork.bottom-mi.rcWork.top;
        if(width>aw)width=aw;
        if(height>ah)height=ah;
        x=mi.rcWork.left+(aw-width)/2;y=mi.rcWork.top+(ah-height)/2;
    }
    HWND w=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_CONTROLPARENT,L"STATIC",L"Smart Shelf · 灵动架",
        WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,x,y,width,height,NULL,NULL,NULL,NULL);
    if(!w)return 0;
    s->window=w;s->closing=0;s->group=0;s->font=NULL;s->recording_shortcut=0;
    if(!SetWindowSubclass(w,settings_proc,1,(DWORD_PTR)s)){DestroyWindow(w);s->window=NULL;return 0;}
    DragAcceptFiles(w,TRUE);
    s->navigation=control(w,L"LISTBOX",L"",WS_VISIBLE|WS_TABSTOP|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_BORDER,SETTINGS_NAV);
    s->heading=control(w,L"STATIC",L"",WS_VISIBLE|SS_LEFT,0);
    s->status=control(w,L"STATIC",L"",WS_VISIBLE|SS_LEFT|SS_NOPREFIX,0);
    if(!s->navigation||!s->heading||!s->status)goto fail;
    if(!SetWindowSubclass(s->navigation,settings_child,1,(DWORD_PTR)s))goto fail;
    for(unsigned k=0;k<SETTINGS_GROUPS;k++)if(SendMessageW(s->navigation,LB_ADDSTRING,0,(LPARAM)groups[k])<0)goto fail;
    SendMessageW(s->navigation,LB_SETCURSEL,s->group,0);
    for(unsigned k=0;k<SETTINGS_COUNT;k++){
        if(k==SETTINGS_ACTION_LIST){
            s->controls[k]=control(w,L"LISTBOX",L"",WS_TABSTOP|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_BORDER|WS_VSCROLL,SETTINGS_FIRST+(int)k);
        }else if(k==SETTINGS_RENDERER){
            s->controls[k]=control(w,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS,SETTINGS_FIRST+(int)k);
        }else if(k>=SETTINGS_EXTRA){
            s->controls[k]=control(w,L"BUTTON",L"",WS_TABSTOP|BS_OWNERDRAW,SETTINGS_FIRST+(int)k);
        }else if(k>=SETTINGS_MANAGER){
            int label=k==51||k==52||k==61||k==67||k==68;
            int edit=k==SETTINGS_SEARCH;
            s->controls[k]=control(w,label?L"STATIC":edit?L"EDIT":L"BUTTON",L"",
                label?SS_LEFT|SS_NOPREFIX:edit?WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL:WS_TABSTOP|BS_OWNERDRAW,SETTINGS_FIRST+(int)k);
        }else if(k==SETTINGS_REFRESH||k==SETTINGS_BINDING||k==SETTINGS_INNER_COMBO||k==SETTINGS_OUTER_COMBO)
            s->controls[k]=control(w,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS,SETTINGS_FIRST+(int)k);
        else if(k>=SETTINGS_OPTICS_LABEL)
            s->controls[k]=control(w,L"STATIC",L"",SS_LEFT|SS_NOPREFIX,SETTINGS_FIRST+(int)k);
        else if(k>=SETTINGS_OPTICS)
            s->controls[k]=control(w,TRACKBAR_CLASSW,L"",WS_TABSTOP|TBS_HORZ|TBS_NOTICKS,SETTINGS_FIRST+(int)k);
        else if(k==SETTINGS_LIQUID)
            s->controls[k]=control(w,L"BUTTON",L"开启实验性光学折射",WS_TABSTOP|BS_OWNERDRAW,SETTINGS_FIRST+(int)k);
        else if(k==SETTINGS_QUALITY)
            s->controls[k]=control(w,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS,SETTINGS_FIRST+(int)k);
        else if(k>=SETTINGS_SLIDER_LABEL)
            s->controls[k]=control(w,L"STATIC",L"",SS_LEFT|SS_NOPREFIX,SETTINGS_FIRST+(int)k);
        else if(k>=SETTINGS_SLIDER)
            s->controls[k]=control(w,TRACKBAR_CLASSW,L"",WS_TABSTOP|TBS_HORZ|TBS_NOTICKS,SETTINGS_FIRST+(int)k);
        else if(k>=SETTINGS_POSITION)
            s->controls[k]=control(w,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS,SETTINGS_FIRST+(int)k);
        else s->controls[k]=control(w,k?L"BUTTON":L"STATIC",L"",k?WS_TABSTOP|BS_OWNERDRAW:SS_LEFT|SS_NOPREFIX,SETTINGS_FIRST+(int)k);
        if(!s->controls[k])goto fail;
        int is_static=(k==0)||(k>=SETTINGS_SLIDER_LABEL&&k<SETTINGS_QUALITY)||(k>=SETTINGS_OPTICS_LABEL&&k<SETTINGS_REFRESH)||(k==51||k==52||k==61||k==67||k==68);
        if(!is_static&&!SetWindowSubclass(s->controls[k],settings_child,1,(DWORD_PTR)s))goto fail;
    }
    SendMessageW(s->controls[SETTINGS_SEARCH],EM_SETLIMITTEXT,128,0);
    SendMessageW(s->controls[SETTINGS_SEARCH],EM_SETCUEBANNER,TRUE,(LPARAM)L"搜索动作 ID、名称或分类");
    for(unsigned n=2;n<=16;n++){
        WCHAR buf[32];
        swprintf(buf,32,L"内圈扇区：%u 个",n);
        if(!combo_add(s->controls[SETTINGS_INNER_COMBO],buf,n))goto fail;
        swprintf(buf,32,L"外圈扇区：%u 个",n);
        if(!combo_add(s->controls[SETTINGS_OUTER_COMBO],buf,n))goto fail;
    }
    combo_select(s->controls[SETTINGS_INNER_COMBO],6);
    combo_select(s->controls[SETTINGS_OUTER_COMBO],10);
    for(unsigned k=0;k<10;k++)if(!combo_add(s->controls[SETTINGS_POSITION],positions[k],k))goto fail;
    for(unsigned k=0;k<8;k++)if(!combo_add(s->controls[SETTINGS_PALETTE],palettes[k],k))goto fail;
    for(unsigned k=0;k<24;k++)if(!combo_add(s->controls[SETTINGS_CITY],cities[k],k))goto fail;
    for(unsigned k=0;k<5;k++)if(!combo_add(s->controls[SETTINGS_QUALITY],qualities[k],k))goto fail;
    combo_select(s->controls[SETTINGS_QUALITY],0);
    for(unsigned k=0;k<3;k++)if(!combo_add(s->controls[SETTINGS_RENDERER],renderers[k],k))goto fail;
    combo_select(s->controls[SETTINGS_RENDERER],0);
    for(unsigned n=0;n<4;n++){
        if(!combo_add(s->controls[SETTINGS_REFRESH],refresh_names[n],n))goto fail;
        SendMessageW(s->controls[SETTINGS_OPTICS+n],TBM_SETRANGE,TRUE,MAKELPARAM(0,optics_max[n]));
        SendMessageW(s->controls[SETTINGS_OPTICS+n],TBM_SETPAGESIZE,0,n==3?10:1);
        optics_label(s,n,0);
    }
    combo_select(s->controls[SETTINGS_REFRESH],0);
    refresh_monitors(s,0);
    for(unsigned k=0;k<5;k++){
        SendMessageW(s->controls[SETTINGS_SLIDER+k],TBM_SETRANGE,TRUE,MAKELPARAM(slider_min[k],slider_max[k]));
        SendMessageW(s->controls[SETTINGS_SLIDER+k],TBM_SETLINESIZE,0,k<2?10:1);
        SendMessageW(s->controls[SETTINGS_SLIDER+k],TBM_SETPAGESIZE,0,k<2?100:5);
        slider_label(s,k,slider_min[k]);
    }
    combo_select(s->controls[SETTINGS_POSITION],0);
    combo_select(s->controls[SETTINGS_PALETTE],0);
    combo_select(s->controls[SETTINGS_CITY],0);
    set_font(s);layout(s);ShowWindow(w,SW_SHOW);SetForegroundWindow(w);SetFocus(s->navigation);return 1;
fail:
    DestroyWindow(w);return 0;
}
int shelf_settings_close(Settings *s){
    s->closing=1;s->recording_shortcut=0;s->callback=NULL;s->user=NULL;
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
    if(!ctrl||index==SETTINGS_BINDING||index==SETTINGS_INNER_COMBO||index==SETTINGS_OUTER_COMBO||index==SETTINGS_ACTION_LIST||index==SETTINGS_RENDERER)return;
    WCHAR value[2049];int n=0;
    if(len)n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)bytes,(int)len,value,2048);
    if(len&&n<=0)return;
    value[n]=0;
    set_text_diff(ctrl,value);
    if(index==SETTINGS_SHORTCUT_CARD){
        set_enabled_diff(ctrl,1);
    }else if(index>0&&index<SETTINGS_COUNT){
        set_enabled_diff(ctrl,enabled!=0);
    }
}
void shelf_settings_appearance(Settings *s,const ShelfVisual *v,uint32_t allowed,uint32_t inner_count,uint32_t outer_count){
    if(!s->window||s->closing||!v)return;
    int shortcut_changed=(s->cached_visual.trigger!=v->trigger||s->cached_visual.hotkey_key!=v->hotkey_key||
        s->cached_visual.hotkey_mods!=v->hotkey_mods||s->cached_visual.island_palette!=v->island_palette||
        s->cached_visual.theme!=v->theme);
    s->cached_visual=*v;
    if(shortcut_changed&&s->controls[SETTINGS_SHORTCUT_CARD])InvalidateRect(s->controls[SETTINGS_SHORTCUT_CARD],NULL,FALSE);
    apply_material(s,v);
    combo_select(s->controls[SETTINGS_INNER_COMBO],inner_count);
    combo_select(s->controls[SETTINGS_OUTER_COMBO],outer_count);
    combo_select(s->controls[SETTINGS_POSITION],v->island_position);
    combo_select(s->controls[SETTINGS_PALETTE],v->island_palette);
    combo_select(s->controls[SETTINGS_CITY],v->weather_city);
    set_enabled_diff(s->controls[SETTINGS_CITY],v->widget_weather!=0);
    set_enabled_diff(s->controls[SETTINGS_DWELL],v->confirm==2);
    set_enabled_diff(s->controls[SETTINGS_GESTURE],v->confirm==3);
    UINT_PTR selected=(UINT_PTR)v->island_style+1u;
    if((UINT_PTR)GetPropW(s->window,selection_prop)!=selected&&SetPropW(s->window,selection_prop,(HANDLE)selected)){
        for(unsigned i=0;i<5;++i){
            WCHAR title[48];
            swprintf(title,48,L"%ls%ls",materials[i],material_ids[i]==v->island_style?L" ✓":L"");
            HWND card=s->controls[SETTINGS_MATERIAL+i];set_text_diff(card,title);InvalidateRect(card,NULL,FALSE);
        }
    }
    combo_select(s->controls[SETTINGS_QUALITY],v->render_quality);
    combo_select(s->controls[SETTINGS_RENDERER],v->render_backend<=2u?v->render_backend:0u);
    combo_select(s->controls[SETTINGS_REFRESH],v->lens_refresh);
    int is_liquid=(v->island_style==8);
    set_enabled_diff(s->controls[SETTINGS_REFRESH],is_liquid);
    uint32_t optics[]={v->lens_refraction,v->lens_blur,v->lens_dispersion,v->lens_highlight};
    for(unsigned n=0;n<4;n++){
        HWND track=s->controls[SETTINGS_OPTICS+n];
        if(SendMessageW(track,TBM_GETPOS,0,0)!=(LRESULT)optics[n])SendMessageW(track,TBM_SETPOS,TRUE,optics[n]);
        optics_label(s,n,optics[n]);
        set_enabled_diff(track,is_liquid);
    }
    s->liquid_allowed=allowed!=0;
    set_text_diff(s->controls[SETTINGS_LIQUID],allowed?L"关闭实验性光学折射（切回零延迟 DWM 液态玻璃）":L"可选：开启光学折射畸变（默认已启用零延迟 DWM 液态玻璃）");
    set_enabled_diff(s->controls[SETTINGS_LIQUID],is_liquid&&v->render_backend!=2u);
    HWND combo=s->controls[SETTINGS_MONITOR];
    LRESULT count=SendMessageW(combo,CB_GETCOUNT,0,0);int found=0;
    for(LRESULT i=0;i<count;i++)if(SendMessageW(combo,CB_GETITEMDATA,i,0)==(LRESULT)v->island_monitor)found=1;
    if(!found)refresh_monitors(s,v->island_monitor);else combo_select(combo,v->island_monitor);
    int dwm_corners=(v->island_style==6||v->island_style==7||v->island_style==9);
    uint32_t values[]={v->island_x,v->island_y,v->island_width,v->island_height,v->island_radius};
    for(unsigned n=0;n<5;n++){
        HWND track=s->controls[SETTINGS_SLIDER+n];
        if(SendMessageW(track,TBM_GETPOS,0,0)!=(LRESULT)values[n])SendMessageW(track,TBM_SETPOS,TRUE,values[n]);
        slider_label(s,n,values[n]);
        int enabled=(n<2)?(v->island_position==9):(n==4?!dwm_corners:1);
        set_enabled_diff(track,enabled);
    }
}
void shelf_settings_reset_bindings(Settings *s){
    if(s->window&&!s->closing)SendMessageW(s->controls[SETTINGS_BINDING],CB_RESETCONTENT,0,0);
}
void shelf_settings_add_binding(Settings *s,uint32_t index,const unsigned char *text,size_t len,int selected){
    if(!s->window||s->closing||!text||!len||len>512||index>=40)return;
    WCHAR wide[513];
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)text,(int)len,wide,512);
    if(n<=0)return;
    wide[n]=0;
    HWND combo=s->controls[SETTINGS_BINDING];
    if(combo_add(combo,wide,index)&&selected)combo_select(combo,index);
}
void shelf_settings_reset_actions(Settings *s){
    if(s->window&&!s->closing&&s->controls[SETTINGS_ACTION_LIST])
        SendMessageW(s->controls[SETTINGS_ACTION_LIST],LB_RESETCONTENT,0,0);
}
void shelf_settings_add_action(Settings *s,uint32_t index,const unsigned char *text,size_t len,int selected){
    if(!s->window||s->closing||!text||!len||len>512||index>=24||!s->controls[SETTINGS_ACTION_LIST])return;
    WCHAR wide[513];
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)text,(int)len,wide,512);
    if(n<=0)return;
    wide[n]=0;
    HWND list=s->controls[SETTINGS_ACTION_LIST];
    LRESULT row=SendMessageW(list,LB_ADDSTRING,0,(LPARAM)wide);
    if(row>=0){
        SendMessageW(list,LB_SETITEMDATA,row,(LPARAM)index);
        if(selected)SendMessageW(list,LB_SETCURSEL,row,0);
    }
}
size_t shelf_settings_take_dropped(Settings *s,unsigned char *out,size_t cap){
    if(!s->window||!out||!cap)return 0;
    SettingsDropBuf *buf=(SettingsDropBuf *)RemovePropW(s->window,drop_prop);
    if(!buf)return 0;
    size_t n=buf->len<=cap?buf->len:cap;
    if(n)memcpy(out,buf->data,n);
    HeapFree(GetProcessHeap(),0,buf);
    return n;
}
void shelf_settings_focus_binding(Settings *s){
    if(!s->window||s->closing)return;
    s->group=1;SendMessageW(s->navigation,LB_SETCURSEL,1,0);layout(s);
    HWND combo=s->controls[SETTINGS_BINDING];
    SetForegroundWindow(s->window);SetFocus(combo);SendMessageW(combo,CB_SHOWDROPDOWN,TRUE,0);
}
int shelf_settings_query(Settings *s,unsigned char (*out)[129]){
    HWND edit=s->window?s->controls[SETTINGS_SEARCH]:NULL;
    if(!edit||!out||s->closing)return -1;
    WCHAR wide[129];
    int n=GetWindowTextW(edit,wide,129);
    if(!n)return 0;
    int len=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,n,(char *)*out,128,NULL,NULL);
    return len>0?len:-1;
}
void shelf_settings_set_query(Settings *s,const unsigned char *text,size_t len){
    HWND edit=s->window?s->controls[SETTINGS_SEARCH]:NULL;
    if(!edit||!text||len>128||s->closing)return;
    WCHAR wide[129];
    int n=len?MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)text,(int)len,wide,128):0;
    if(len&&!n)return;
    wide[n]=0;
    SetWindowTextW(edit,wide);
}
