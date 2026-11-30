#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
typedef void (*SettingsCallback)(void *,uint32_t);
typedef struct {
    HWND window;void *user;SettingsCallback callback;
    HWND navigation,heading,status;HFONT font;
    HWND controls[27];uint32_t group,closing;
} Settings;
int shelf_settings_open(Settings *);
int shelf_settings_close(Settings *);
void shelf_settings_label(Settings *,uint32_t,const unsigned char *,size_t,int);
void shelf_settings_position(Settings *,uint32_t);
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
        CHECK(SendMessageW(s.controls[26],CB_GETCOUNT,0,0)==9);
        shelf_settings_position(&s,8);
        CHECK(SendMessageW(s.controls[26],CB_GETCURSEL,0,0)==8);
        SendMessageW(s.controls[26],CB_SETCURSEL,7,0);
        SendMessageW(s.window,WM_COMMAND,MAKEWPARAM(826,CBN_SELCHANGE),(LPARAM)s.controls[26]);
        CHECK(result==107);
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
