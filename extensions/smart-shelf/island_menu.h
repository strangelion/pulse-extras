/* Custom unified-style popup context menu for Smart Shelf Island.
 * Uses anti-aliased Direct2D + per-pixel layered presentation (matching the
 * Island's PulseMaterialVisual palette, rounded frame, luminous border, and
 * vector icons) with automatic GDI/high-contrast fallback. */
#ifndef PULSE_SHELF_ISLAND_MENU_H
#define PULSE_SHELF_ISLAND_MENU_H
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <wchar.h>
#include "native_visuals.h"

#define SHELF_MENU_MAX 10
typedef void (*ShelfMenuCallback)(void *ctx,LONG action);
typedef struct {
    WCHAR label[64];
    LONG action;
    int danger;
    int icon;
} ShelfMenuItem;
typedef struct {
    HWND window;
    HWND *owner_slot;
    void *ctx;
    ShelfMenuCallback callback;
    HFONT font;
    COLORREF base,accent,ink;
    int count,hover,pressed,row_h,pad;
    uint32_t layer_mode;
    ShelfMenuItem items[SHELF_MENU_MAX];
} ShelfMenu;

static void shelf_menu_close(HWND *slot){
    if(!slot||!*slot)return;
    HWND w=*slot;*slot=NULL;
    if(IsWindow(w))DestroyWindow(w);
}

static int shelf_menu_hit(const ShelfMenu *m,int y){
    int idx=(y-m->pad)/m->row_h;
    return (y>=m->pad&&idx>=0&&idx<m->count)?idx:-1;
}

static void shelf_menu_draw_scene(ShelfMenu *m,HWND w,HDC dc,RECT rc,int q,PulseD2D *d,int high){
    rc.right*=q;rc.bottom*=q;
    COLORREF bg=high?GetSysColor(COLOR_WINDOW):m->base;
    COLORREF fg=high?GetSysColor(COLOR_WINDOWTEXT):m->ink;
    COLORREF border=high?GetSysColor(COLOR_WINDOWFRAME):shelf_blend(bg,m->accent,.55f);
    if(d){
        pulse_d2d_clear(d,bg);
        if(!high){
            COLORREF top=shelf_blend(bg,RGB(255,255,255),.08f);
            COLORREF bot=shelf_blend(bg,m->accent,.10f);
            (void)pulse_d2d_gradient(d,rc,top,bot);
        }
    }else{
        SetDCBrushColor(dc,bg);
        FillRect(dc,&rc,(HBRUSH)GetStockObject(DC_BRUSH));
    }
    int rad=shelf_dpi_scale(w,14)*q;
    if(d){
        RECT edge={q,q,rc.right-q,rc.bottom-q};
        pulse_d2d_round(d,edge,(float)rad*.5f,border,(float)q);
    }else{
        SelectObject(dc,GetStockObject(NULL_BRUSH));
        SelectObject(dc,GetStockObject(DC_PEN));
        SetDCPenColor(dc,border);
        RoundRect(dc,0,0,rc.right,rc.bottom,rad,rad);
    }
    int item_rad=shelf_dpi_scale(w,8)*q;
    int inset=shelf_dpi_scale(w,6)*q;
    int ic_sz=shelf_dpi_scale(w,14)*q;
    HGDIOBJ old_font=NULL;
    if(!d){
        HFONT font=m->font?m->font:(HFONT)GetStockObject(DEFAULT_GUI_FONT);
        old_font=SelectObject(dc,font);
        SetBkMode(dc,TRANSPARENT);
    }
    for(int i=0;i<m->count;i++){
        RECT row={inset,(m->pad+i*m->row_h+2)*q,rc.right-inset,(m->pad+(i+1)*m->row_h-2)*q};
        if(i==m->hover){
            COLORREF hl=high?GetSysColor(COLOR_HIGHLIGHT):shelf_blend(bg,m->items[i].danger?RGB(220,90,92):m->accent,i==m->pressed?.44f:.28f);
            COLORREF hborder=high?GetSysColor(COLOR_HIGHLIGHT):shelf_blend(bg,m->items[i].danger?RGB(230,110,110):m->accent,.62f);
            if(d){
                pulse_d2d_round(d,row,(float)item_rad*.5f,hl,0.0f);
                pulse_d2d_round(d,row,(float)item_rad*.5f,hborder,(float)q);
            }else{
                SetDCBrushColor(dc,hl);
                SetDCPenColor(dc,hborder);
                SelectObject(dc,GetStockObject(DC_BRUSH));
                RoundRect(dc,row.left,row.top,row.right,row.bottom,item_rad,item_rad);
            }
        }
        COLORREF tc=high?(i==m->hover?GetSysColor(COLOR_HIGHLIGHTTEXT):fg):(m->items[i].danger?shelf_blend(fg,RGB(255,140,140),.65f):fg);
        RECT text=row;
        if(d&&m->items[i].icon>0&&!high){
            int ix=row.left+shelf_dpi_scale(w,9)*q;
            int iy=(row.top+row.bottom-ic_sz)/2;
            RECT ib={ix,iy,ix+ic_sz,iy+ic_sz};
            pulse_d2d_icon(d,m->items[i].icon,ib,tc,(float)q*1.4f);
            text.left=ib.right+shelf_dpi_scale(w,8)*q;
        }else{
            text.left+=shelf_dpi_scale(w,10)*q;
        }
        text.right-=shelf_dpi_scale(w,8)*q;
        if(d){
            pulse_d2d_text_left(d,m->items[i].label,text,tc);
        }else{
            SetTextColor(dc,tc);
            DrawTextW(dc,m->items[i].label,-1,&text,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
        }
    }
    if(old_font)SelectObject(dc,old_font);
}

static void shelf_menu_paint(ShelfMenu *m,HWND w){
    PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
    if(!dc)return;
    RECT rc={0};GetClientRect(w,&rc);
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};
    int high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
    int rad=shelf_dpi_scale(w,14);
    ShelfPaint buffer=shelf_begin_buffer_motion(w,dc,rc.right,rc.bottom,0,0);
    if(buffer.skip){EndPaint(w,&ps);return;}
    HDC target=buffer.dc;int q=buffer.scale;
    int drawn=0;
    if(buffer.cache&&!high&&!GetSystemMetrics(SM_REMOTESESSION)&&m->layer_mode!=2){
        PulseD2D *d=&buffer.cache->d2d;
        if(pulse_d2d_begin(d,target,rc.right*q,rc.bottom*q,shelf_dpi_scale(w,13)*q)){
            shelf_menu_draw_scene(m,w,target,rc,q,d,high);
            drawn=pulse_d2d_end(d);
        }
    }
    if(!drawn)shelf_menu_draw_scene(m,w,target,rc,q,NULL,high);
    shelf_present(&buffer,w,rad*2,0,248,&m->layer_mode);
    EndPaint(w,&ps);
}

static LRESULT CALLBACK shelf_menu_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    ShelfMenu *m=(ShelfMenu *)data;
    switch(msg){
        case WM_NCHITTEST:return HTCLIENT;
        case WM_MOUSEACTIVATE:return MA_ACTIVATE;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:shelf_menu_paint(m,w);return 0;
        case WM_MOUSEMOVE:{
            TRACKMOUSEEVENT t={sizeof(t),TME_LEAVE,w,0};
            TrackMouseEvent(&t);
            int next=shelf_menu_hit(m,(short)HIWORD(lp));
            if(next!=m->hover){m->hover=next;InvalidateRect(w,NULL,FALSE);}
            return 0;
        }
        case WM_MOUSELEAVE:
            if(m->hover!=-1){m->hover=-1;InvalidateRect(w,NULL,FALSE);}
            return 0;
        case WM_LBUTTONDOWN:
            m->pressed=shelf_menu_hit(m,(short)HIWORD(lp));
            SetCapture(w);
            InvalidateRect(w,NULL,FALSE);
            return 0;
        case WM_LBUTTONUP:{
            if(GetCapture()==w)ReleaseCapture();
            int hit=shelf_menu_hit(m,(short)HIWORD(lp));
            int ok=(hit>=0&&(m->pressed<0||hit==m->pressed));
            m->pressed=-1;
            LONG action=ok?m->items[hit].action:-1;
            ShelfMenuCallback cb=ok?m->callback:NULL;
            void *ctx=m->ctx;
            DestroyWindow(w);
            if(cb&&action>=0)cb(ctx,action);
            return 0;
        }
        case WM_RBUTTONUP:
            DestroyWindow(w);
            return 0;
        case WM_KEYDOWN:
            if(wp==VK_ESCAPE){DestroyWindow(w);return 0;}
            if(wp==VK_UP){m->hover=(m->hover<=0?m->count-1:m->hover-1);InvalidateRect(w,NULL,FALSE);return 0;}
            if(wp==VK_DOWN){m->hover=(m->hover<0||m->hover+1>=m->count?0:m->hover+1);InvalidateRect(w,NULL,FALSE);return 0;}
            if((wp==VK_RETURN||wp==VK_SPACE)&&m->hover>=0&&m->hover<m->count){
                LONG action=m->items[m->hover].action;
                ShelfMenuCallback cb=m->callback;void *ctx=m->ctx;
                DestroyWindow(w);
                if(cb)cb(ctx,action);
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if(LOWORD(wp)==WA_INACTIVE){DestroyWindow(w);return 0;}
            break;
        case WM_KILLFOCUS:
            DestroyWindow(w);return 0;
        case WM_NCDESTROY:
            if(GetCapture()==w)ReleaseCapture();
            shelf_cache_destroy(w);
            if(m->owner_slot&&*m->owner_slot==w)*m->owner_slot=NULL;
            if(m->font){DeleteObject(m->font);m->font=NULL;}
            RemoveWindowSubclass(w,shelf_menu_proc,id);
            HeapFree(GetProcessHeap(),0,m);
            break;
        default:break;
    }
    return DefSubclassProc(w,msg,wp,lp);
}

static int shelf_menu_open(HWND *owner_slot,HWND parent,POINT screen_pt,PulseMaterialVisual mat,
                           const ShelfMenuItem *items,int count,void *ctx,ShelfMenuCallback callback){
    shelf_menu_close(owner_slot);
    if(!items||count<=0||count>SHELF_MENU_MAX||!callback)return 0;
    ShelfMenu *m=(ShelfMenu *)HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*m));
    if(!m)return 0;
    m->owner_slot=owner_slot;m->ctx=ctx;m->callback=callback;
    m->base=pulse_window_rgb(mat.base);m->accent=pulse_window_rgb(mat.accent);m->ink=pulse_window_rgb(mat.ink);
    m->count=count;m->hover=-1;m->pressed=-1;
    for(int i=0;i<count;i++)m->items[i]=items[i];
    m->row_h=shelf_dpi_scale(parent,34);
    m->pad=shelf_dpi_scale(parent,8);
    int w=shelf_dpi_scale(parent,212);
    int h=m->pad*2+m->row_h*count;
    MONITORINFO mi={.cbSize=sizeof(mi)};
    POINT pos=screen_pt;
    if(GetMonitorInfoW(MonitorFromPoint(screen_pt,MONITOR_DEFAULTTONEAREST),&mi)){
        pos=pulse_window_clamp_origin(mi.rcWork,w,h,screen_pt);
    }
    HWND hwnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED,L"STATIC",L"Smart Shelf Menu",
        WS_POPUP|SS_NOTIFY,pos.x,pos.y,w,h,parent,NULL,NULL,NULL);
    if(!hwnd){HeapFree(GetProcessHeap(),0,m);return 0;}
    m->window=hwnd;
    m->font=pulse_window_font(hwnd,13);
    if(!SetWindowSubclass(hwnd,shelf_menu_proc,97,(DWORD_PTR)m)){
        if(m->font)DeleteObject(m->font);
        HeapFree(GetProcessHeap(),0,m);
        DestroyWindow(hwnd);return 0;
    }
    if(owner_slot)*owner_slot=hwnd;
    ShowWindow(hwnd,SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    InvalidateRect(hwnd,NULL,FALSE);
    UpdateWindow(hwnd);
    return 1;
}
#endif
