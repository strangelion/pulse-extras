/* Read-only local action catalog. Notifications are hints, not authorization. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
#include <string.h>
#define MAX_DEFS 24u
#define MAX_DEF 4096u
#define SCAN_CAP (1u+MAX_DEFS*(MAX_DEF+1u))
#define PREF_KEY L"Software\\PulseExtras\\SmartShelf"
#define PREF_VALUE L"ActionConsentV1"
static int ordinary_directory(const unsigned char *path,size_t len,WCHAR *wide) {
    if(!path||!len||len>2048)return 0;
    for(size_t j=0;j<len;j++)if(!path[j])return 0;
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)path,(int)len,wide,2047);
    if(n<4||n>240||wide[1]!=L':'||wide[2]!=L'\\'||wide[n-1]==L'\\')return 0;
    wide[n]=0;
    WCHAR root[4]={wide[0],L':',L'\\',0};
    if(GetDriveTypeW(root)!=DRIVE_FIXED)return 0;
    int component=3;
    for(int j=3;j<=n;j++) {
        WCHAR ch=wide[j];
        if(ch==L':'||ch==L'/'||ch==L'*'||ch==L'?'||ch==L'"'||ch==L'<'||ch==L'>'||ch==L'|')return 0;
        if(ch==L'\\'||j==n) {
            if(j<=component||wide[j-1]==L'.'||wide[j-1]==L' ')return 0;
            WCHAR saved=wide[j];wide[j]=0;
            DWORD attrs=GetFileAttributesW(wide);wide[j]=saved;
            if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY)||(attrs&FILE_ATTRIBUTE_REPARSE_POINT))return 0;
            component=j+1;
        }
    }
    return n;
}
static int portable_name_ext(const WCHAR *name,const WCHAR *suffix) {
    size_t n=wcslen(name),ext=wcslen(suffix);
    if(n<=ext||n>64+ext||lstrcmpiW(name+n-ext,suffix)!=0)return 0;
    for(size_t j=0;j<n-ext;j++) {
        WCHAR ch=name[j];
        if(!((ch>=L'a'&&ch<=L'z')||(ch>=L'A'&&ch<=L'Z')||(ch>=L'0'&&ch<=L'9')||ch==L'_'||ch==L'-'))return 0;
    }
    return 1;
}
static int scan_pattern(WCHAR *wide,int n,const WCHAR *pattern,const WCHAR *suffix,unsigned char *out,size_t cap,size_t *pos,size_t *count) {
    wide[n]=L'\\';lstrcpyW(wide+n+1,pattern);
    WIN32_FIND_DATAW found;
    HANDLE iter=FindFirstFileW(wide,&found);
    if(iter==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND?1:0;
    int ok=1;
    do {
        if(!portable_name_ext(found.cFileName,suffix)||(found.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||
           ++(*count)>MAX_DEFS||found.nFileSizeHigh||!found.nFileSizeLow||found.nFileSizeLow>MAX_DEF){ok=0;break;}
        lstrcpyW(wide+n+1,found.cFileName);
        HANDLE file=CreateFileW(wide,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
        if(file==INVALID_HANDLE_VALUE){ok=0;break;}
        BY_HANDLE_FILE_INFORMATION before,after;
        DWORD got=0;
        ok=GetFileType(file)==FILE_TYPE_DISK&&GetFileInformationByHandle(file,&before)&&
            !(before.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&before.nNumberOfLinks==1&&
            before.nFileSizeHigh==0&&before.nFileSizeLow>0&&before.nFileSizeLow<=MAX_DEF&&(*pos)+before.nFileSizeLow+1<=cap&&
            ReadFile(file,out+(*pos),before.nFileSizeLow,&got,NULL)&&got==before.nFileSizeLow&&
            GetFileInformationByHandle(file,&after)&&after.nFileSizeLow==before.nFileSizeLow&&after.nFileSizeHigh==0&&
            CompareFileTime(&before.ftLastWriteTime,&after.ftLastWriteTime)==0&&memchr(out+(*pos),0,got)==NULL;
        CloseHandle(file);
        if(!ok)break;
        *pos+=got;out[(*pos)++]=0;
    }while(FindNextFileW(iter,&found));
    if(ok&&GetLastError()!=ERROR_NO_MORE_FILES)ok=0;
    FindClose(iter);
    return ok;
}
size_t shelf_catalog_scan(const unsigned char *path,size_t len,unsigned char *out,size_t cap,HANDLE *watch) {
    if(!watch)return 0;
    *watch=NULL;
    if(!out||cap!=SCAN_CAP)return 0;
    WCHAR wide[2048]={0};
    int n=ordinary_directory(path,len,wide);
    if(!n)return 0;
    HANDLE notify=FindFirstChangeNotificationW(wide,FALSE,FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_DIR_NAME|FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_SIZE|FILE_NOTIFY_CHANGE_ATTRIBUTES);
    if(notify!=INVALID_HANDLE_VALUE)*watch=notify;
    out[0]=1;
    size_t pos=1,count=0;
    if(!scan_pattern(wide,n,L"*.shelf-action",L".shelf-action",out,cap,&pos,&count))return 0;
    if(!scan_pattern(wide,n,L"*.lua",L".lua",out,cap,&pos,&count))return 0;
    return pos;
}
int shelf_catalog_dirty(HANDLE watch){return watch&&WaitForSingleObject(watch,0)!=WAIT_TIMEOUT;}
void shelf_catalog_close(HANDLE watch){if(watch)FindCloseChangeNotification(watch);}
size_t shelf_catalog_prefs(unsigned char *bytes,size_t len,int write_value) {
    if(!bytes||!len||len>4096)return 0;
    if(write_value) {
        HKEY key=NULL;
        if(RegCreateKeyExW(HKEY_CURRENT_USER,PREF_KEY,0,NULL,REG_OPTION_NON_VOLATILE,KEY_SET_VALUE,NULL,&key,NULL)!=ERROR_SUCCESS)return 0;
        LSTATUS status=RegSetValueExW(key,PREF_VALUE,0,REG_BINARY,bytes,(DWORD)len);
        RegCloseKey(key);return status==ERROR_SUCCESS?len:0;
    }
    DWORD n=(DWORD)len;
    LSTATUS status=RegGetValueW(HKEY_CURRENT_USER,PREF_KEY,PREF_VALUE,RRF_RT_REG_BINARY|RRF_ZEROONFAILURE,NULL,bytes,&n);
    return status==ERROR_SUCCESS&&n<=len?n:0;
}

#include "runtime_persist_win32.h"
