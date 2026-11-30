#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include "../../extensions/smart-shelf/native_visuals.h"
#include <stdint.h>
#include <stdio.h>
typedef void (*SettingsCallback)(void *,uint32_t);
typedef struct {
    HWND window;void *user;SettingsCallback callback;
    HWND navigation,heading,status;HFONT font;
    HWND controls[80];uint32_t group,closing,liquid_allowed;
} Settings;
int shelf_settings_open(Settings *);
int shelf_settings_close(Settings *);
void shelf_settings_label(Settings *,uint32_t,const unsigned char *,size_t,int);
void shelf_settings_appearance(Settings *,const ShelfVisual *,uint32_t);
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;}}while(0)
static void called(void *user,uint32_t index){*(uint32_t *)user=index;}
int main(void){
    HDESK desktop=CreateDesktopW(L"PulseShelfSettingsFixture",NULL,NULL,0,DESKTOP_CREATEWINDOW|DESKTOP_READOBJECTS|DESKTOP_WRITEOBJECTS|DESKTOP_SWITCHDESKTOP,NULL);
    CHECK(desktop&&SetThreadDesktop(desktop));
    DWORD before=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS),warm=0;
    for(int i=0;i<16;i++){
        uint32_t result=0;
        Settings s={.user=&result,.callback=called};
        CHECK(shelf_settings_open(&s)&&s.window&&s.navigation&&s.controls[25]);
        HWND original=s.window;
        CHECK(shelf_settings_open(&s)&&s.window==original);
        CHECK(s.group==6&&IsWindowVisible(s.controls[53]));
        CHECK((GetWindowLongPtrW(s.controls[53],GWL_STYLE)&BS_TYPEMASK)==BS_OWNERDRAW);
        RECT caption={0};CHECK(GetWindowRect(original,&caption));
        int header_x=(caption.left+caption.right)/2,header_y=caption.top+16;
        CHECK(SendMessageW(original,WM_NCHITTEST,0,MAKELPARAM(header_x,header_y))==HTCAPTION);
        SendMessageW(original,WM_CLOSE,0,0);
        CHECK(result==9000&&s.window==original);
        SendMessageW(s.navigation,LB_SETCURSEL,0,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        const unsigned char label[]="Wheel layout";
        shelf_settings_label(&s,1,label,sizeof(label)-1,1);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(801,BN_CLICKED),(LPARAM)s.controls[1]);
        CHECK(result==1);
        SendMessageW(s.navigation,LB_SETCURSEL,1,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==1&&!IsWindowVisible(s.controls[1])&&IsWindowVisible(s.controls[8]));
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(801,BN_CLICKED),(LPARAM)s.controls[1]);
        CHECK(result==1);
        shelf_settings_label(&s,8,label,sizeof(label)-1,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(808,BN_CLICKED),(LPARAM)s.controls[8]);
        CHECK(result==1);
        SendMessageW(s.navigation,LB_SETCURSEL,4,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==4&&IsWindowVisible(s.controls[26])&&!IsWindowVisible(s.controls[8]));
        CHECK(SendMessageW(s.controls[26],CB_GETCOUNT,0,0)==10);
        ShelfVisual v={.island_position=8,.island_monitor=1,.island_palette=7,.island_style=6,.island_width=120,.island_height=90,.island_radius=20};
        shelf_settings_appearance(&s,&v,0);
        CHECK(SendMessageW(s.controls[28],CB_GETCURSEL,0,0)==7);
        CHECK(!s.controls[29]);
        CHECK(SendMessageW(s.controls[32],TBM_GETPOS,0,0)==120);
        CHECK(!IsWindowEnabled(s.controls[30]));
        CHECK(SendMessageW(s.controls[26],CB_GETCURSEL,0,0)==8);
        SendMessageW(s.controls[26],CB_SETCURSEL,7,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(826,CBN_SELCHANGE),(LPARAM)s.controls[26]);
        CHECK(result==107);
        v.island_position=9;shelf_settings_appearance(&s,&v,0);
        CHECK(IsWindowEnabled(s.controls[30]));
        SendMessageW(s.controls[30],TBM_SETPOS,TRUE,700);
        SendMessageW(s.window,WM_HSCROLL,TB_THUMBTRACK,(LPARAM)s.controls[30]);
        CHECK(result==1700);
        v.render_quality=4;v.island_style=7;shelf_settings_appearance(&s,&v,0);
        CHECK(SendMessageW(s.controls[40],CB_GETCURSEL,0,0)==4);
        SendMessageW(s.controls[40],CB_SETCURSEL,3,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(840,CBN_SELCHANGE),(LPARAM)s.controls[40]);
        CHECK(result==543);
        SendMessageW(s.navigation,LB_SETCURSEL,9,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==9&&IsWindowVisible(s.controls[75])&&IsWindowVisible(s.controls[79]));
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(878,BN_CLICKED),(LPARAM)s.controls[78]);
        CHECK(result==529);
        CHECK(!IsWindowEnabled(s.controls[41]));
        v.island_style=8;shelf_settings_appearance(&s,&v,1);
        CHECK(IsWindowEnabled(s.controls[41])&&s.liquid_allowed);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(841,BN_CLICKED),(LPARAM)s.controls[41]);
        CHECK(result==560);
        v.lens_refraction=17;v.lens_blur=8;v.lens_dispersion=3;v.lens_highlight=120;v.lens_refresh=3;
        shelf_settings_appearance(&s,&v,0);
        SendMessageW(s.navigation,LB_SETCURSEL,5,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==5&&!IsWindowVisible(s.controls[41])&&IsWindowVisible(s.controls[42]));
        CHECK(SendMessageW(s.controls[42],TBM_GETPOS,0,0)==17&&SendMessageW(s.controls[50],CB_GETCURSEL,0,0)==3);
        SendMessageW(s.controls[42],TBM_SETPOS,TRUE,19);
        SendMessageW(s.window,WM_HSCROLL,TB_THUMBTRACK,(LPARAM)s.controls[42]);
        CHECK(result==7019);
        SendMessageW(s.controls[50],CB_SETCURSEL,1,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(850,CBN_SELCHANGE),(LPARAM)s.controls[50]);
        CHECK(result==581);
        HFONT stock=(HFONT)GetStockObject(DEFAULT_GUI_FONT);
        CHECK(stock&&GetObjectType(stock)==OBJ_FONT&&!s.font);
        CHECK((HFONT)SendMessageW(s.navigation,WM_GETFONT,0,0)==stock);
        CHECK((HFONT)SendMessageW(s.controls[8],WM_GETFONT,0,0)==stock);
        CHECK(shelf_settings_close(&s)&&!s.window&&!s.callback&&!s.font);
        GdiFlush();
        CHECK(GetObjectType(stock)==OBJ_FONT);
        DWORD current=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        printf("settings cycle=%d GDI before=%lu current=%lu\n",i+1,(unsigned long)before,(unsigned long)current);
        /* Native controls can initialize process-lifetime system caches.
         * Separate warm-up from sustained growth; the stock-font checks
         * above ensure that no per-window private font was allocated. */
        if(i==3)warm=current;
        if(i>3)CHECK(current<=warm+8);
    }
    CHECK(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=warm+8);
    return 0;
}
