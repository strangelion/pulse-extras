/* Read-only local action catalog. Notifications are hints, not authorization. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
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
    out[0]=1;
    size_t pos=1,count=0;
    if(!scan_pattern(wide,n,L"*.shelf-action",L".shelf-action",out,cap,&pos,&count))return 0;
    if(!scan_pattern(wide,n,L"*.lua",L".lua",out,cap,&pos,&count))return 0;
    wide[n]=0;
    /* Create change notification AFTER scanning and omit FILE_NOTIFY_CHANGE_ATTRIBUTES
     * so reading directory entries or NTFS metadata updates never trigger an infinite loop. */
    HANDLE notify=FindFirstChangeNotificationW(wide,FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_DIR_NAME|FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_SIZE);
    if(notify!=INVALID_HANDLE_VALUE)*watch=notify;
    return pos;
}
int shelf_catalog_dirty(HANDLE watch){return watch&&WaitForSingleObject(watch,0)==WAIT_OBJECT_0;}
void shelf_catalog_close(HANDLE watch){if(watch)FindCloseChangeNotification(watch);}
size_t shelf_catalog_private_dir(unsigned char *out,size_t cap) {
    if(!out||cap<32)return 0;
    WCHAR wide[512]={0};
    DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",wide,420);
    if(n<3||n>=420||wide[1]!=L':'||wide[2]!=L'\\')return 0;
    while(n>3&&wide[n-1]==L'\\')wide[--n]=0;
    static const WCHAR *const parts[]={L"\\PulseExtras",L"\\SmartShelf",L"\\scripts"};
    for(unsigned i=0;i<3;i++) {
        size_t add=wcslen(parts[i]);
        if(n+add>=480)return 0;
        lstrcpyW(wide+n,parts[i]);
        n+=(DWORD)add;
        if(!CreateDirectoryW(wide,NULL)&&GetLastError()!=ERROR_ALREADY_EXISTS)return 0;
    }
    int utf8_len=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,(int)n,(char *)out,(int)(cap-1),NULL,NULL);
    if(utf8_len<=0)return 0;
    out[utf8_len]=0;
    WCHAR verify[2048]={0};
    return ordinary_directory(out,(size_t)utf8_len,verify)?(size_t)utf8_len:0;
}
int shelf_catalog_open_dir(const unsigned char *path,size_t len) {
    WCHAR wide[2048]={0};
    if(!ordinary_directory(path,len,wide))return 0;
    HINSTANCE res=ShellExecuteW(NULL,L"open",wide,NULL,NULL,SW_SHOWNORMAL);
    return (INT_PTR)res>32?1:0;
}
typedef struct {
    WCHAR dir_wide[2048];
    WCHAR src_wide[2048];
    WCHAR dst_wide[2048];
    unsigned char data[MAX_DEF];
} CatalogImportScratch;
int shelf_catalog_import_file(const unsigned char *src_utf8,size_t src_len,
                              const unsigned char *dir_utf8,size_t dir_len,
                              unsigned char *name_out,size_t name_cap) {
    if(!src_utf8||!src_len||src_len>2048||!dir_utf8||!dir_len)return 0;
    for(size_t j=0;j<src_len;j++)if(!src_utf8[j])return 0;
    CatalogImportScratch *sc=(CatalogImportScratch *)HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*sc));
    if(!sc)return 0;
    int ok=0;
    int dn=ordinary_directory(dir_utf8,dir_len,sc->dir_wide);
    if(!dn)goto done;
    int sn=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)src_utf8,(int)src_len,sc->src_wide,2047);
    if(sn<4||sn>=2047||sc->src_wide[1]!=L':'||sc->src_wide[2]!=L'\\')goto done;
    sc->src_wide[sn]=0;
    /* Find leaf filename and validate extension (.lua or .shelf-action) */
    const WCHAR *leaf=wcsrchr(sc->src_wide,L'\\');
    if(!leaf||!leaf[1])goto done;
    ++leaf;
    size_t leaf_len=wcslen(leaf);
    const WCHAR *ext=NULL;
    size_t ext_len=0;
    if(leaf_len>4&&lstrcmpiW(leaf+leaf_len-4,L".lua")==0){ext=L".lua";ext_len=4;}
    else if(leaf_len>13&&lstrcmpiW(leaf+leaf_len-13,L".shelf-action")==0){ext=L".shelf-action";ext_len=13;}
    else goto done;
    /* Sanitize stem into portable ASCII [A-Za-z0-9_-] (<= 56 chars) */
    WCHAR clean[80]={0};
    size_t stem_src=leaf_len-ext_len,ci=0;
    for(size_t j=0;j<stem_src&&ci<56;j++){
        WCHAR ch=leaf[j];
        if((ch>=L'a'&&ch<=L'z')||(ch>=L'A'&&ch<=L'Z')||(ch>=L'0'&&ch<=L'9')||ch==L'_'||ch==L'-')clean[ci++]=ch;
        else if(ci==0||clean[ci-1]!=L'_')clean[ci++]=L'_';
    }
    while(ci>0&&clean[ci-1]==L'_')--ci;
    if(ci==0){lstrcpyW(clean,L"script");ci=6;}
    lstrcpyW(clean+ci,ext);
    if(!portable_name_ext(clean,ext))goto done;
    /* Open and validate source file (ordinary disk file, no reparse, <= 4096 bytes, no NUL) */
    HANDLE in=CreateFileW(sc->src_wide,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(in==INVALID_HANDLE_VALUE)goto done;
    BY_HANDLE_FILE_INFORMATION info={0};
    DWORD got=0;
    int read_ok=GetFileType(in)==FILE_TYPE_DISK&&GetFileInformationByHandle(in,&info)&&
        !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&
        info.nNumberOfLinks==1&&info.nFileSizeHigh==0&&info.nFileSizeLow>0&&info.nFileSizeLow<=MAX_DEF&&
        ReadFile(in,sc->data,info.nFileSizeLow,&got,NULL)&&got==info.nFileSizeLow&&
        memchr(sc->data,0,got)==NULL;
    CloseHandle(in);
    if(!read_ok)goto done;
    /* Build destination path and refuse reparse targets */
    if((size_t)dn+1+wcslen(clean)>=2040)goto done;
    lstrcpyW(sc->dst_wide,sc->dir_wide);
    sc->dst_wide[dn]=L'\\';
    lstrcpyW(sc->dst_wide+dn+1,clean);
    DWORD existing=GetFileAttributesW(sc->dst_wide);
    if(existing!=INVALID_FILE_ATTRIBUTES&&(existing&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))goto done;
    HANDLE out=CreateFileW(sc->dst_wide,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(out==INVALID_HANDLE_VALUE)goto done;
    DWORD written=0;
    ok=WriteFile(out,sc->data,got,&written,NULL)&&written==got;
    CloseHandle(out);
    if(ok&&name_out&&name_cap>1){
        int nlen=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,clean,-1,(char *)name_out,(int)name_cap,NULL,NULL);
        if(nlen<=0)name_out[0]=0;
    }
done:
    HeapFree(GetProcessHeap(),0,sc);
    return ok;
}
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
