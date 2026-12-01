/* Native, resizable settings window. Standard controls preserve system
 * keyboard/accessibility/theme behavior; all settings dispatch to one owner. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include "native_visuals.h"
#define SETTINGS_COUNT 80
#define SETTINGS_MATERIAL 75
#define SETTINGS_MANAGER 51
#define SETTINGS_SEARCH 64
#define SETTINGS_SEARCH_BUTTON 65
#define SETTINGS_BINDING 4
#define SETTINGS_BINDING_FIRST 9100
#define SETTINGS_CLOSE_REQUEST 9000
#define SETTINGS_OPTICS 42
#define SETTINGS_OPTICS_LABEL 46
#define SETTINGS_REFRESH 50
#define SETTINGS_LIQUID 41
#define SETTINGS_QUALITY 40
#define SETTINGS_MONITOR 27
#define SETTINGS_PALETTE 28
#define SETTINGS_STYLE 29
#define SETTINGS_SLIDER 30
#define SETTINGS_SLIDER_LABEL 35
#define SETTINGS_POSITION 26
#define SETTINGS_POSITION_FIRST 100
#define SETTINGS_GROUPS 10
#define SETTINGS_NAV 700
#define SETTINGS_FIRST 800
typedef void (*SettingsCallback)(void *,uint32_t);
typedef struct {
    HWND window;void *user;SettingsCallback callback;
    HWND navigation,heading,status;HFONT font;
    HWND controls[SETTINGS_COUNT];uint32_t group,closing,liquid_allowed;
} Settings;
static const unsigned starts[]={0,8,13,19,26,42,51,61,69,75,80};
static const WCHAR *const groups[]={L"轮盘布局 / Wheel",L"交互方式 / Input",L"外观动画 / Appearance",L"配置管理 / Profiles",L"高级设置 / Advanced",L"玻璃光学 / Optics",L"总览 / Overview",L"搜索动作 / Catalog",L"动作授权 / Actions",L"窗口效果 / Effects"};
static const WCHAR *const optics_names[]={L"折射位移",L"模糊半径",L"色散偏移",L"高光强度"};
static const unsigned optics_max[]={20,12,4,200};
static const WCHAR *const refresh_names[]={L"背景刷新：自适应",L"背景刷新：经济 (~15Hz)",L"背景刷新：标准 (~30Hz)",L"背景刷新：快速 (~60Hz)"};
static const WCHAR *const positions[]={L"灵动岛位置：顶部居中",L"灵动岛位置：左上",L"灵动岛位置：右上",L"灵动岛位置：左侧居中",L"灵动岛位置：屏幕中央",L"灵动岛位置：右侧居中",L"灵动岛位置：左下",L"灵动岛位置：底部居中",L"灵动岛位置：右下",L"灵动岛位置：自由拖动"};
static const WCHAR *const palettes[]={L"配色：跟随轮盘",L"配色：石墨",L"配色：海蓝",L"配色：靛紫",L"配色：青绿",L"配色：玫瑰",L"配色：琥珀",L"配色：象牙白"};
static const WCHAR *const materials[]={L"纯色",L"亚克力",L"Mica",L"Mica Alt",L"液态玻璃"};
static const uint32_t material_ids[]={0,6,7,9,8};
static const WCHAR selection_prop[]=L"PulseExtras.Shelf.SettingsSelection.v1";
static const WCHAR *const qualities[]={L"渲染精度：自动",L"渲染精度：经济",L"渲染精度：标准",L"渲染精度：高",L"渲染精度：极高"};
static const WCHAR *const slider_names[]={L"水平位置",L"垂直位置",L"宽度",L"高度",L"圆角半径"};
static const unsigned slider_min[]={0,0,75,75,0},slider_max[]={1000,1000,150,150,80};
static LRESULT CALLBACK settings_proc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
static const WCHAR material_prop[]=L"PulseExtras.Shelf.SettingsMaterial.v1";
static int settings_material(HWND w,COLORREF *base,COLORREF *ink) {
    UINT_PTR saved=(UINT_PTR)GetPropW(w,material_prop);
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    if(!saved||(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON)))return 0;
    *base=(COLORREF)(saved-1);
    unsigned brightness=54u*GetRValue(*base)+183u*GetGValue(*base)+19u*GetBValue(*base);
    *ink=brightness>=150u*256u?RGB(26,33,42):RGB(242,245,250);
    return 1;
}
static void apply_material(HWND w,const ShelfVisual *v) {
    PulseMaterialVisual material=pulse_render_material(v->island_palette,v->theme,v->island_style);
    COLORREF base=pulse_window_rgb(material.base),ink;
    UINT_PTR token=(UINT_PTR)base+1;
    if((UINT_PTR)GetPropW(w,material_prop)==token||!SetPropW(w,material_prop,(HANDLE)token))return;
    HMODULE dwm=LoadLibraryExW(L"dwmapi.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(dwm){
        PulseDwmSet attr=(PulseDwmSet)(void *)GetProcAddress(dwm,"DwmSetWindowAttribute");
        BOOL dark=settings_material(w,&base,&ink)&&ink==RGB(242,245,250);
        DWORD corner=2; /* DWMWCP_ROUND */
        if(attr){(void)attr(w,20,&dark,sizeof(dark));(void)attr(w,33,&corner,sizeof(corner));}
        FreeLibrary(dwm);
    }
    RedrawWindow(w,NULL,NULL,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
}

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
static void combo_select(HWND combo,uint32_t value){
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
    EnumDisplayMonitors(NULL,NULL,monitor_option,(LPARAM)combo);
    LRESULT count=SendMessageW(combo,CB_GETCOUNT,0,0);int found=0;
    for(LRESULT i=0;i<count;i++)if(SendMessageW(combo,CB_GETITEMDATA,i,0)==(LRESULT)selected)found=1;
    if(!found&&selected>1&&selected<=257){
        WCHAR label[96];swprintf(label,96,L"显示器 %u（未连接，暂用主屏）",selected-1);combo_add(combo,label,selected);
    }
    combo_select(combo,selected);
}
static void slider_label(Settings *s,unsigned n,uint32_t value){
    WCHAR text[80];
    if(n<2)swprintf(text,80,L"%ls：%u.%u%%",slider_names[n],value/10,value%10);
    else swprintf(text,80,n==4?L"%ls：%u DIP":L"%ls：%u%%",slider_names[n],value);
    SetWindowTextW(s->controls[SETTINGS_SLIDER_LABEL+n],text);
}
static void optics_label(Settings *s,unsigned n,uint32_t value){
    WCHAR text[80];swprintf(text,80,n==3?L"%ls：%u%%":L"%ls：%u px",optics_names[n],value);
    SetWindowTextW(s->controls[SETTINGS_OPTICS_LABEL+n],text);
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
    if(group==9){
        int columns=width>=shelf_dpi_scale(w,540)?5:3;
        int col=(width-(columns-1)*gap)/columns,height=shelf_dpi_scale(w,92);
        for(unsigned k=0;k<SETTINGS_COUNT;k++){
            HWND ctrl=s->controls[k];if(!ctrl)continue;
            if(k!=SETTINGS_LIQUID&&k<SETTINGS_MATERIAL){ShowWindow(ctrl,SW_HIDE);continue;}
            if(k==SETTINGS_LIQUID)MoveWindow(ctrl,x,top+(columns==5?1:2)*(height+gap),width,shelf_dpi_scale(w,56),TRUE);
            else{
                int index=(int)(k-SETTINGS_MATERIAL);
                MoveWindow(ctrl,x+(index%columns)*(col+gap),top+(index/columns)*(height+gap),col,height,TRUE);
            }
            ShowWindow(ctrl,SW_SHOWNA);
        }
        return;
    }
    if(group==7){
        int col=(width-gap)/2,row=(bottom-top-5*gap)/6;
        if(row<1)return;
        for(unsigned k=0;k<SETTINGS_COUNT;k++){
            HWND ctrl=s->controls[k];if(!ctrl)continue;
            if(k<61||k>=69){ShowWindow(ctrl,SW_HIDE);continue;}
            unsigned line=k==61?0:k<=63?1:k<=65?2:k-63;
            int second=k==63||k==65,paired=k>=62&&k<=65;
            MoveWindow(ctrl,x+(second?col+gap:0),top+(int)line*(row+gap),paired?col:width,row,TRUE);
            ShowWindow(ctrl,SW_SHOWNA);
        }
        return;
    }
    if(group==5){
        int col=(width-gap)/2,step=(bottom-top-2*gap)/3,label=shelf_dpi_scale(w,22);
        if(step<=label)return;
        for(unsigned k=0;k<SETTINGS_COUNT;k++){
            HWND ctrl=s->controls[k];if(!ctrl)continue;
            if(k<SETTINGS_OPTICS||k>=SETTINGS_MANAGER){ShowWindow(ctrl,SW_HIDE);continue;}
            if(k==SETTINGS_REFRESH)MoveWindow(ctrl,x,top+2*(step+gap),width,shelf_dpi_scale(w,180),TRUE);
            else{
                unsigned n=k>=SETTINGS_OPTICS_LABEL?k-SETTINGS_OPTICS_LABEL:k-SETTINGS_OPTICS;
                int y=top+(int)(n/2)*(step+gap),left=x+(int)(n%2)*(col+gap);
                MoveWindow(ctrl,left,y+(k<SETTINGS_OPTICS_LABEL?label:0),col,k<SETTINGS_OPTICS_LABEL?step-label:label,TRUE);
            }
            ShowWindow(ctrl,SW_SHOWNA);
        }
        return;
    }
    if(group==4){
        int col=(width-gap)/2,step=(bottom-top-5*gap)/6;
        if(step<1)return;
        int label_h=shelf_dpi_scale(w,17),track_h=step-label_h;
        if(track_h<1)track_h=1;
        for(unsigned k=0;k<SETTINGS_COUNT;k++){
            HWND ctrl=s->controls[k];if(!ctrl)continue;
            if(k<SETTINGS_POSITION||k>=SETTINGS_OPTICS||k==SETTINGS_LIQUID){ShowWindow(ctrl,SW_HIDE);continue;}
            if(k==SETTINGS_QUALITY){
                MoveWindow(ctrl,x+col+gap,top+4*(step+gap),col,shelf_dpi_scale(w,180),TRUE);
            }else if(k<SETTINGS_SLIDER){
                unsigned n=k-SETTINGS_POSITION;
                MoveWindow(ctrl,x+(int)(n%2)*(col+gap),top+(int)(n/2)*(step+gap),col,shelf_dpi_scale(w,270),TRUE);
            }else{
                unsigned n=k>=SETTINGS_SLIDER_LABEL?k-SETTINGS_SLIDER_LABEL:k-SETTINGS_SLIDER;
                int y=top+(int)(2+n/2)*(step+gap),left=x+(int)(n%2)*(col+gap);
                MoveWindow(ctrl,left,y+(k<SETTINGS_SLIDER_LABEL?label_h:0),col,k<SETTINGS_SLIDER_LABEL?track_h:label_h,TRUE);
            }
            ShowWindow(ctrl,SW_SHOWNA);
        }
        return;
    }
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
        else MoveWindow(ctrl,x+(int)(n%2)*(col+gap),top+(int)(n/2)*(row_h+gap),col,k==SETTINGS_BINDING?shelf_dpi_scale(w,270):row_h,TRUE);
        ShowWindow(ctrl,SW_SHOWNA);
    }
}
/* Native child key routing only. The host need not use IsDialogMessage. */
static LRESULT CALLBACK settings_child(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    Settings *s=(Settings *)data;
    if(msg==WM_KEYDOWN&&wp==VK_RETURN&&w==s->controls[SETTINGS_SEARCH]&&s->callback&&!s->closing){
        s->callback(s->user,SETTINGS_SEARCH_BUTTON);return 0;
    }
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
            COLORREF fill=custom?shelf_blend(base,ink,disabled?.06f:(draw->itemState&ODS_SELECTED)?.23f:.12f):GetSysColor(COLOR_BTNFACE);
            COLORREF stroke=custom?shelf_blend(base,ink,.28f):GetSysColor(COLOR_BTNSHADOW);
            COLORREF text_color=custom?(disabled?shelf_blend(base,ink,.5f):ink):GetSysColor(disabled?COLOR_GRAYTEXT:COLOR_BTNTEXT);
            HDC dc=draw->hDC;
            int saved=SaveDC(dc);if(!saved)return TRUE;
            RECT box=draw->rcItem;
            SetDCBrushColor(dc,custom?base:GetSysColor(COLOR_WINDOW));
            FillRect(dc,&box,(HBRUSH)GetStockObject(DC_BRUSH));
            SelectObject(dc,GetStockObject(DC_BRUSH));SetDCBrushColor(dc,fill);
            SelectObject(dc,GetStockObject(DC_PEN));SetDCPenColor(dc,stroke);
            int card=draw->CtlID>=SETTINGS_FIRST+SETTINGS_MATERIAL&&draw->CtlID<SETTINGS_FIRST+SETTINGS_COUNT;
            if(card&&custom){
                unsigned index=draw->CtlID-SETTINGS_FIRST-SETTINGS_MATERIAL;
                if((UINT_PTR)GetPropW(w,selection_prop)==material_ids[index]+1u){
                    stroke=RGB(100,183,235);SetDCPenColor(dc,stroke);
                    fill=shelf_blend(base,stroke,.19f);SetDCBrushColor(dc,fill);
                }
            }
            int diameter=custom?shelf_dpi_scale(w,10):0;
            if(diameter)RoundRect(dc,box.left,box.top,box.right,box.bottom,diameter,diameter);
            else Rectangle(dc,box.left,box.top,box.right,box.bottom);
            HFONT font=(HFONT)SendMessageW(draw->hwndItem,WM_GETFONT,0,0);
            if(font)SelectObject(dc,font);
            SetTextColor(dc,text_color);SetBkMode(dc,TRANSPARENT);
            if(card&&custom){
                unsigned index=draw->CtlID-SETTINGS_FIRST-SETTINGS_MATERIAL;
                int padding=shelf_dpi_scale(w,10),middle=(box.left+box.right)/2;
                int y=box.top+shelf_dpi_scale(w,18),h=shelf_dpi_scale(w,26);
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
            RECT text=box;InflateRect(&text,-shelf_dpi_scale(w,9),0);
            if(card&&custom)text.top+=shelf_dpi_scale(w,43);
            RECT extent=text;DrawTextW(dc,label,n,&extent,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
            int inset=((text.bottom-text.top)-(extent.bottom-extent.top))/2;
            if(inset>0)text.top+=inset;
            DrawTextW(dc,label,n,&text,DT_CENTER|DT_WORDBREAK|DT_NOPREFIX|DT_END_ELLIPSIS);
            if(draw->itemState&ODS_FOCUS){InflateRect(&box,-3,-3);DrawFocusRect(dc,&box);}
            RestoreDC(dc,saved);return TRUE;
        }
        case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:case WM_CTLCOLORLISTBOX:{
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
            /* STATIC is only the window's allocation class. Use the
               standard top-level hit test for the caption and resize edges. */
            return DefWindowProcW(w,msg,wp,lp);
        case WM_SIZE:layout(s);return 0;
        case WM_GETMINMAXINFO:{
            MINMAXINFO *info=(MINMAXINFO *)lp;
            info->ptMinTrackSize.x=shelf_dpi_scale(w,650);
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
                if(group>=0&&group<SETTINGS_GROUPS){s->group=(uint32_t)group;layout(s);}return 0;
            }
            if(!s->closing&&code>=SETTINGS_FIRST+SETTINGS_MATERIAL&&code<SETTINGS_FIRST+SETTINGS_COUNT&&
               HIWORD(wp)==BN_CLICKED&&(HWND)lp==s->controls[code-SETTINGS_FIRST]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                if(s->callback)s->callback(s->user,520+material_ids[code-SETTINGS_FIRST-SETTINGS_MATERIAL]);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_BINDING&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_BINDING]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                LRESULT choice=row<0?-1:SendMessageW((HWND)lp,CB_GETITEMDATA,row,0);
                if(choice>=0&&choice<28&&s->callback)s->callback(s->user,SETTINGS_BINDING_FIRST+(uint32_t)choice);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_POSITION&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_POSITION]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT selected=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(selected>=0&&selected<10&&s->callback)s->callback(s->user,SETTINGS_POSITION_FIRST+(uint32_t)selected);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_REFRESH&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_REFRESH]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(row>=0&&row<4&&s->callback)s->callback(s->user,580+(uint32_t)row);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_LIQUID&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[SETTINGS_LIQUID]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                /* Selection reveals the disclosure in the status area.
                 * This separate explicit button grants/revokes consent.
                 * No nested modal message loop across plugin lifetime. */
                if(s->callback)s->callback(s->user,560);
                return 0;
            }
            if(!s->closing&&code==SETTINGS_FIRST+SETTINGS_QUALITY&&HIWORD(wp)==CBN_SELCHANGE&&
               (HWND)lp==s->controls[SETTINGS_QUALITY]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                if(row>=0&&row<5&&s->callback)s->callback(s->user,540+(uint32_t)row);
                return 0;
            }
            if(!s->closing&&code>=SETTINGS_FIRST+SETTINGS_MONITOR&&code<=SETTINGS_FIRST+SETTINGS_PALETTE&&
               HIWORD(wp)==CBN_SELCHANGE&&(HWND)lp==s->controls[code-SETTINGS_FIRST]&&
               IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                LRESULT row=SendMessageW((HWND)lp,CB_GETCURSEL,0,0);
                LRESULT value=row>=0?SendMessageW((HWND)lp,CB_GETITEMDATA,row,0):-1;
                uint32_t first=code==SETTINGS_FIRST+SETTINGS_MONITOR?200:500;
                int limit=code==SETTINGS_FIRST+SETTINGS_MONITOR?257:7;
                if(value>=0&&value<=limit&&s->callback)s->callback(s->user,first+(uint32_t)value);
                return 0;
            }
            if(!s->closing&&((code>SETTINGS_FIRST&&code<SETTINGS_FIRST+SETTINGS_POSITION)||
               (code>=SETTINGS_FIRST+SETTINGS_MANAGER&&code<SETTINGS_FIRST+SETTINGS_COUNT))&&HIWORD(wp)==BN_CLICKED&&
               (HWND)lp==s->controls[code-SETTINGS_FIRST]&&IsWindowVisible((HWND)lp)&&IsWindowEnabled((HWND)lp)){
                SettingsCallback cb=s->callback;void *user=s->user;
                if(cb)cb(user,code-SETTINGS_FIRST);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if(!s->closing&&s->callback){s->callback(s->user,SETTINGS_CLOSE_REQUEST);return 0;}
            DestroyWindow(w);return 0;
        case WM_NCDESTROY:
            RemovePropW(w,material_prop);
            RemovePropW(w,selection_prop);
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
    INITCOMMONCONTROLSEX common={sizeof(common),ICC_BAR_CLASSES};
    if(!InitCommonControlsEx(&common))return 0;
    POINT cursor={0};GetCursorPos(&cursor);
    MONITORINFO mi={.cbSize=sizeof(mi)};
    int x=CW_USEDEFAULT,y=CW_USEDEFAULT,width=850,height=680;
    if(GetMonitorInfoW(MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST),&mi)){
        int aw=mi.rcWork.right-mi.rcWork.left,ah=mi.rcWork.bottom-mi.rcWork.top;
        if(width>aw)width=aw;
        if(height>ah)height=ah;
        x=mi.rcWork.left+(aw-width)/2;y=mi.rcWork.top+(ah-height)/2;
    }
    HWND w=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_CONTROLPARENT,L"STATIC",L"Smart Shelf · 灵动架",
        WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,x,y,width,height,NULL,NULL,NULL,NULL);
    if(!w)return 0;
    s->window=w;s->closing=0;s->group=6;
    if(!SetWindowSubclass(w,settings_proc,1,(DWORD_PTR)s)){DestroyWindow(w);s->window=NULL;return 0;}
    s->navigation=control(w,L"LISTBOX",L"",WS_VISIBLE|WS_TABSTOP|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_BORDER,SETTINGS_NAV);
    s->heading=control(w,L"STATIC",L"",WS_VISIBLE|SS_LEFT,0);
    s->status=control(w,L"STATIC",L"",WS_VISIBLE|SS_LEFT|SS_NOPREFIX,0);
    if(!s->navigation||!s->heading||!s->status)goto fail;
    if(!SetWindowSubclass(s->navigation,settings_child,1,(DWORD_PTR)s))goto fail;
    for(unsigned k=0;k<SETTINGS_GROUPS;k++)if(SendMessageW(s->navigation,LB_ADDSTRING,0,(LPARAM)groups[k])<0)goto fail;
    SendMessageW(s->navigation,LB_SETCURSEL,s->group,0);
    for(unsigned k=0;k<SETTINGS_COUNT;k++){
        if(k==SETTINGS_STYLE)continue;
        if(k>=SETTINGS_MANAGER){
            int label=k==51||k==52||k==61||k==67||k==68;
            int edit=k==SETTINGS_SEARCH;
            s->controls[k]=control(w,label?L"STATIC":edit?L"EDIT":L"BUTTON",L"",
                label?SS_LEFT|SS_NOPREFIX:edit?WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL:WS_TABSTOP|BS_OWNERDRAW,SETTINGS_FIRST+(int)k);
        }else if(k==SETTINGS_REFRESH||k==SETTINGS_BINDING)
            s->controls[k]=control(w,L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS,SETTINGS_FIRST+(int)k);
        else if(k>=SETTINGS_OPTICS_LABEL)
            s->controls[k]=control(w,L"STATIC",L"",SS_LEFT|SS_NOPREFIX,SETTINGS_FIRST+(int)k);
        else if(k>=SETTINGS_OPTICS)
            s->controls[k]=control(w,TRACKBAR_CLASSW,L"",WS_TABSTOP|TBS_HORZ|TBS_NOTICKS,SETTINGS_FIRST+(int)k);
        else if(k==SETTINGS_LIQUID)
            s->controls[k]=control(w,L"BUTTON",L"启用本次屏幕采样",WS_TABSTOP|BS_OWNERDRAW,SETTINGS_FIRST+(int)k);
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
        if(k&&(k<SETTINGS_SLIDER_LABEL||(k>=SETTINGS_QUALITY&&k<SETTINGS_OPTICS_LABEL)||k>=SETTINGS_REFRESH)&&!SetWindowSubclass(s->controls[k],settings_child,1,(DWORD_PTR)s))goto fail;
    }
    SendMessageW(s->controls[SETTINGS_SEARCH],EM_SETLIMITTEXT,128,0);
    SendMessageW(s->controls[SETTINGS_SEARCH],EM_SETCUEBANNER,TRUE,(LPARAM)L"搜索动作 ID、名称或分类");
    for(unsigned k=0;k<10;k++)if(!combo_add(s->controls[SETTINGS_POSITION],positions[k],k))goto fail;
    for(unsigned k=0;k<8;k++)if(!combo_add(s->controls[SETTINGS_PALETTE],palettes[k],k))goto fail;
    for(unsigned k=0;k<5;k++)if(!combo_add(s->controls[SETTINGS_QUALITY],qualities[k],k))goto fail;
    combo_select(s->controls[SETTINGS_QUALITY],0);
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
    if(!ctrl||index==SETTINGS_BINDING)return;
    WCHAR value[2049];int n=0;
    if(len)n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)bytes,(int)len,value,2048);
    if(len&&n<=0)return;
    value[n]=0;
    SetWindowTextW(ctrl,value);
    if(index>0&&index<SETTINGS_COUNT)EnableWindow(ctrl,enabled!=0);
}

void shelf_settings_appearance(Settings *s,const ShelfVisual *v,uint32_t allowed){
    if(!s->window||s->closing||!v)return;
    apply_material(s->window,v);
    combo_select(s->controls[SETTINGS_POSITION],v->island_position);
    combo_select(s->controls[SETTINGS_PALETTE],v->island_palette);
    UINT_PTR selected=(UINT_PTR)v->island_style+1u;
    if((UINT_PTR)GetPropW(s->window,selection_prop)!=selected&&SetPropW(s->window,selection_prop,(HANDLE)selected)){
        for(unsigned i=0;i<5;++i){
            WCHAR title[40];
            swprintf(title,40,L"%ls%ls",materials[i],material_ids[i]==v->island_style?L" ✓":L"");
            HWND card=s->controls[SETTINGS_MATERIAL+i];SetWindowTextW(card,title);InvalidateRect(card,NULL,FALSE);
        }
    }
    combo_select(s->controls[SETTINGS_QUALITY],v->render_quality);
    combo_select(s->controls[SETTINGS_REFRESH],v->lens_refresh);
    uint32_t optics[]={v->lens_refraction,v->lens_blur,v->lens_dispersion,v->lens_highlight};
    for(unsigned n=0;n<4;n++){
        HWND track=s->controls[SETTINGS_OPTICS+n];
        if(SendMessageW(track,TBM_GETPOS,0,0)!=(LRESULT)optics[n])SendMessageW(track,TBM_SETPOS,TRUE,optics[n]);
        optics_label(s,n,optics[n]);
    }
    s->liquid_allowed=allowed!=0;
    SetWindowTextW(s->controls[SETTINGS_LIQUID],allowed?L"撤销屏幕采样授权":L"允许本次屏幕采样（GPU 局部，不保存、不上传；岛从录屏排除）");
    EnableWindow(s->controls[SETTINGS_LIQUID],v->island_style==8);
    HWND combo=s->controls[SETTINGS_MONITOR];
    LRESULT count=SendMessageW(combo,CB_GETCOUNT,0,0);int found=0;
    for(LRESULT i=0;i<count;i++)if(SendMessageW(combo,CB_GETITEMDATA,i,0)==(LRESULT)v->island_monitor)found=1;
    if(!found)refresh_monitors(s,v->island_monitor);else combo_select(combo,v->island_monitor);
    uint32_t values[]={v->island_x,v->island_y,v->island_width,v->island_height,v->island_radius};
    for(unsigned n=0;n<5;n++){
        HWND track=s->controls[SETTINGS_SLIDER+n];
        if(SendMessageW(track,TBM_GETPOS,0,0)!=(LRESULT)values[n])SendMessageW(track,TBM_SETPOS,TRUE,values[n]);
        slider_label(s,n,values[n]);
        EnableWindow(track,n>=2||v->island_position==9);
    }
}

void shelf_settings_reset_bindings(Settings *s){
    if(s->window&&!s->closing)SendMessageW(s->controls[SETTINGS_BINDING],CB_RESETCONTENT,0,0);
}
void shelf_settings_add_binding(Settings *s,uint32_t index,const unsigned char *text,size_t len,int selected){
    if(!s->window||s->closing||!text||!len||len>512||index>=28)return;
    WCHAR wide[513];
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)text,(int)len,wide,512);
    if(n<=0)return;
    wide[n]=0;
    HWND combo=s->controls[SETTINGS_BINDING];
    if(combo_add(combo,wide,index)&&selected)combo_select(combo,index);
}
void shelf_settings_focus_binding(Settings *s){
    if(!s->window||s->closing)return;
    s->group=0;SendMessageW(s->navigation,LB_SETCURSEL,0,0);layout(s);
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
