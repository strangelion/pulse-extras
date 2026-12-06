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
    HWND controls[98];uint32_t group,closing,liquid_allowed;
    uint32_t recording_shortcut,hotkey_registered;
    ShelfVisual cached_visual;
} Settings;
int shelf_settings_open(Settings *);
int shelf_settings_close(Settings *);
void shelf_settings_label(Settings *,uint32_t,const unsigned char *,size_t,int);
void shelf_settings_appearance(Settings *,const ShelfVisual *,uint32_t,uint32_t,uint32_t);
void shelf_settings_reset_actions(Settings *);
void shelf_settings_add_action(Settings *,uint32_t,const unsigned char *,size_t,int);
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
        /* Starts cleanly on Tab 0 (Overview & Tray) */
        CHECK(s.group==0&&IsWindowVisible(s.controls[53]));
        CHECK((GetWindowLongPtrW(s.controls[53],GWL_STYLE)&BS_TYPEMASK)==BS_OWNERDRAW);
        RECT caption={0};CHECK(GetWindowRect(original,&caption));
        int header_x=(caption.left+caption.right)/2,header_y=caption.top+16;
        CHECK(SendMessageW(original,WM_NCHITTEST,0,MAKELPARAM(header_x,header_y))==HTCAPTION);
        SendMessageW(original,WM_CLOSE,0,0);
        CHECK(result==9000&&s.window==original);
        /* Tab 1: Wheel & Input (inner/outer ComboBoxes + in-place keycap shortcut recorder) */
        SendMessageW(s.navigation,LB_SETCURSEL,1,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==1&&IsWindowVisible(s.controls[1])&&IsWindowVisible(s.controls[8])&&IsWindowVisible(s.controls[9])&&!IsWindowVisible(s.controls[53]));
        SendMessageW(s.controls[1],CB_SETCURSEL,6,0); /* count = 8 */
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(801,CBN_SELCHANGE),(LPARAM)s.controls[1]);
        CHECK(result==608);
        const unsigned char label[]="Wheel input";
        shelf_settings_label(&s,8,label,sizeof(label)-1,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(808,BN_CLICKED),(LPARAM)s.controls[8]);
        CHECK(result==608);
        /* Click Keycap Card (control 9) -> direct in-place recording: XBUTTON2, MBUTTON, Escape cancel */
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(809,BN_CLICKED),(LPARAM)s.controls[9]);
        CHECK(s.recording_shortcut==1);
        SendMessageW(s.window,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON2),0);
        CHECK(s.recording_shortcut==0&&result==20000u+(4u<<12)+VK_XBUTTON2);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(809,BN_CLICKED),(LPARAM)s.controls[9]);
        CHECK(s.recording_shortcut==1);
        SendMessageW(s.window,WM_KEYDOWN,VK_ESCAPE,0);
        CHECK(s.recording_shortcut==0&&s.window==original);
        /* Tab 2: Island & Widgets */
        SendMessageW(s.navigation,LB_SETCURSEL,2,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==2&&IsWindowVisible(s.controls[26])&&IsWindowVisible(s.controls[29])&&IsWindowVisible(s.controls[89])&&IsWindowVisible(s.controls[90])&&IsWindowVisible(s.controls[91])&&IsWindowVisible(s.controls[92])&&IsWindowVisible(s.controls[93])&&!IsWindowVisible(s.controls[8]));
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(889,BN_CLICKED),(LPARAM)s.controls[89]);
        CHECK(result==709);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(890,BN_CLICKED),(LPARAM)s.controls[90]);
        CHECK(result==710);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(891,BN_CLICKED),(LPARAM)s.controls[91]);
        CHECK(result==711);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(892,BN_CLICKED),(LPARAM)s.controls[92]);
        CHECK(result==712);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(893,BN_CLICKED),(LPARAM)s.controls[93]);
        CHECK(result==713);
        CHECK(SendMessageW(s.controls[26],CB_GETCOUNT,0,0)==10);
        CHECK(SendMessageW(s.controls[29],CB_GETCOUNT,0,0)==24);
        CHECK(SendMessageW(s.controls[27],CB_GETITEMDATA,2,0)==PULSE_MONITOR_FOLLOW_CURSOR);
        ShelfVisual v={.confirm=1,.island_position=8,.island_monitor=1,.island_palette=7,.island_style=6,.island_width=120,.island_height=90,.island_radius=20,.widget_clock=1,.widget_media=1,.widget_weather=0,.weather_city=3,.hide_fullscreen=1,.auto_hide=1};
        shelf_settings_appearance(&s,&v,0,6,10);
        CHECK(SendMessageW(s.controls[28],CB_GETCURSEL,0,0)==7);
        CHECK(SendMessageW(s.controls[32],TBM_GETPOS,0,0)==120);
        CHECK(!IsWindowEnabled(s.controls[30]));
        CHECK(!IsWindowEnabled(s.controls[34])); /* radius disabled under DWM Acrylic */
        CHECK(!IsWindowEnabled(s.controls[29])); /* city disabled when weather is off */
        CHECK(!IsWindowEnabled(s.controls[11])&&!IsWindowEnabled(s.controls[12])); /* dwell/gesture disabled in release mode */
        CHECK(SendMessageW(s.controls[26],CB_GETCURSEL,0,0)==8);
        SendMessageW(s.controls[26],CB_SETCURSEL,7,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(826,CBN_SELCHANGE),(LPARAM)s.controls[26]);
        CHECK(result==107);
        v.island_position=9;v.widget_weather=1;v.island_style=0;v.confirm=2;v.island_monitor=PULSE_MONITOR_FOLLOW_CURSOR;
        shelf_settings_appearance(&s,&v,0,6,10);
        CHECK(IsWindowEnabled(s.controls[30])&&IsWindowEnabled(s.controls[34])&&IsWindowEnabled(s.controls[29])&&IsWindowEnabled(s.controls[11]));
        CHECK(SendMessageW(s.controls[27],CB_GETCURSEL,0,0)==2);
        SendMessageW(s.controls[30],TBM_SETPOS,TRUE,700);
        SendMessageW(s.window,WM_HSCROLL,TB_THUMBTRACK,(LPARAM)s.controls[30]);
        CHECK(result==1700);
        SendMessageW(s.controls[29],CB_SETCURSEL,17,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(829,CBN_SELCHANGE),(LPARAM)s.controls[29]);
        CHECK(result==657);
        /* Tab 3: Unified Appearance, Materials, Renderer & Optics */
        SendMessageW(s.navigation,LB_SETCURSEL,3,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==3&&IsWindowVisible(s.controls[75])&&IsWindowVisible(s.controls[79])&&IsWindowVisible(s.controls[42])&&IsWindowVisible(s.controls[95]));
        CHECK(SendMessageW(s.controls[95],CB_GETCOUNT,0,0)==3);
        v.render_quality=4;v.island_style=7;v.render_backend=1;shelf_settings_appearance(&s,&v,0,6,10);
        CHECK(SendMessageW(s.controls[40],CB_GETCURSEL,0,0)==4);
        CHECK(SendMessageW(s.controls[95],CB_GETCURSEL,0,0)==1);
        SendMessageW(s.controls[95],CB_SETCURSEL,2,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(895,CBN_SELCHANGE),(LPARAM)s.controls[95]);
        CHECK(result==552);
        v.render_backend=0;
        CHECK(!IsWindowEnabled(s.controls[41])&&!IsWindowEnabled(s.controls[42])&&!IsWindowEnabled(s.controls[50]));
        SendMessageW(s.controls[40],CB_SETCURSEL,3,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(840,CBN_SELCHANGE),(LPARAM)s.controls[40]);
        CHECK(result==543);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(878,BN_CLICKED),(LPARAM)s.controls[78]);
        CHECK(result==529);
        v.island_style=8;v.lens_refraction=17;v.lens_blur=8;v.lens_dispersion=3;v.lens_highlight=120;v.lens_refresh=3;
        shelf_settings_appearance(&s,&v,1,6,10);
        CHECK(IsWindowEnabled(s.controls[41])&&IsWindowEnabled(s.controls[42])&&IsWindowEnabled(s.controls[50])&&s.liquid_allowed);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(841,BN_CLICKED),(LPARAM)s.controls[41]);
        CHECK(result==560);
        CHECK(SendMessageW(s.controls[42],TBM_GETPOS,0,0)==17&&SendMessageW(s.controls[50],CB_GETCURSEL,0,0)==3);
        SendMessageW(s.controls[42],TBM_SETPOS,TRUE,19);
        SendMessageW(s.window,WM_HSCROLL,TB_THUMBTRACK,(LPARAM)s.controls[42]);
        CHECK(result==7019);
        SendMessageW(s.controls[50],CB_SETCURSEL,1,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(850,CBN_SELCHANGE),(LPARAM)s.controls[50]);
        CHECK(result==581);
        /* Tab 4: Unified Actions, Clickable ListBox, Import/Open-Dir & Profiles */
        SendMessageW(s.navigation,LB_SETCURSEL,4,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(700,LBN_SELCHANGE),(LPARAM)s.navigation);
        CHECK(s.group==4&&IsWindowVisible(s.controls[64])&&IsWindowVisible(s.controls[69])&&IsWindowVisible(s.controls[19])&&IsWindowVisible(s.controls[94])&&IsWindowVisible(s.controls[96])&&IsWindowVisible(s.controls[97]));
        shelf_settings_reset_actions(&s);
        const unsigned char a0[]="Demo Action A";
        const unsigned char a1[]="Demo Action B";
        shelf_settings_add_action(&s,0,a0,sizeof(a0)-1,1);
        shelf_settings_add_action(&s,1,a1,sizeof(a1)-1,0);
        SendMessageW(s.controls[94],LB_SETCURSEL,1,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(894,LBN_SELCHANGE),(LPARAM)s.controls[94]);
        CHECK(result==9501);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(896,BN_CLICKED),(LPARAM)s.controls[96]);
        CHECK(result==714);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(897,BN_CLICKED),(LPARAM)s.controls[97]);
        CHECK(result==715);
        /* Owned DPI-scaled Segoe UI font is cleanly destroyed on close (zero GDI leaks) */
        CHECK(!s.font||GetObjectType(s.font)==OBJ_FONT);
        CHECK(shelf_settings_close(&s)&&!s.window&&!s.callback&&!s.font);
        GdiFlush();
        DWORD current=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        printf("settings cycle=%d GDI before=%lu current=%lu\n",i+1,(unsigned long)before,(unsigned long)current);
        if(i==3)warm=current;
        if(i>3)CHECK(current<=warm+8);
    }
    CHECK(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=warm+8);
    return 0;
}
