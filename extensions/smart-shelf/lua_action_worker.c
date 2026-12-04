/* Standalone, bounded Lua source-to-action binding compiler.
 * No io/os/package/debug/coroutine, native FFI, loaders or host handles.
 * Input is text on stdin; output is one inert allowlisted action ID.
 * This is a language restriction, not an OS security sandbox. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#define INPUT_MAX (64u*1024u)
#define MEMORY_MAX (16u*1024u*1024u)
#define ISLAND_WIDGET_BIT (1u<<23)
#define ISLAND_IMAGE_BIT (1u<<24)
#define ISLAND_BADGE_MAX 48u
#define ISLAND_DETAIL_MAX 96u
typedef struct {
    size_t used;
    unsigned ticks, runtime, mask, selected, tray, rpc_seq;
    FILE *reply;
    void *bundle;
    int island_set, island_clear;
    int island_progress;
    char island_accent[7];
    int island_image_set;
    unsigned island_image_slot;
    int island_refresh_set;
    unsigned island_refresh_sec;
    char island_badge[ISLAND_BADGE_MAX+1];
    char island_detail[ISLAND_DETAIL_MAX+1];
} Budget;
static const char *const steps[]={"copy.path","copy.name","select.next","refresh.none","reveal.path","search.name"};
#define STEP_COUNT (sizeof(steps)/sizeof(steps[0]))
#define PLAN_MAX 4u
static int step_index(const char *s,size_t n) {
    for(size_t i=0;i<STEP_COUNT;i++)if(strlen(steps[i])==n&&!memcmp(steps[i],s,n))return (int)i;
    return -1;
}
static Budget *budget_of(lua_State *L) {void *ctx=NULL;(void)lua_getallocf(L,&ctx);return ctx;}
static int island_text_ok(const char *s,size_t n,size_t limit) {
    if(n>limit)return 0;
    for(size_t i=0;i<n;i++){unsigned char ch=(unsigned char)s[i];if(ch<32||ch==127)return 0;}
    return 1;
}
static int hex_digit(unsigned char c) {
    return (c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F');
}
static int sdk_time(lua_State *L) {
    time_t now=time(NULL);
    struct tm lt;
#ifdef _WIN32
    if(localtime_s(&lt,&now)!=0)return luaL_error(L,"time unavailable");
#else
    if(!localtime_r(&now,&lt))return luaL_error(L,"time unavailable");
#endif
    lua_pushinteger(L,lt.tm_hour);
    lua_pushinteger(L,lt.tm_min);
    lua_pushinteger(L,lt.tm_sec);
    lua_pushinteger(L,lt.tm_wday);
    lua_pushinteger(L,lt.tm_year+1900);
    lua_pushinteger(L,lt.tm_mon+1);
    lua_pushinteger(L,lt.tm_mday);
    return 7;
}
static int sdk_context(lua_State *L) {
    Budget *b=budget_of(L);
    lua_createtable(L,0,3);
    lua_pushinteger(L,b->selected);lua_setfield(L,-2,"selected");
    lua_pushinteger(L,b->tray);lua_setfield(L,-2,"tray");
    lua_pushinteger(L,b->reply?3:b->runtime?2:1);lua_setfield(L,-2,"version");
    return 1;
}
static int sdk_island_set(lua_State *L) {
    Budget *b=budget_of(L);
    if(!(b->mask&ISLAND_WIDGET_BIT))return luaL_error(L,"island.widget permission required");
    int argc=lua_gettop(L);
    if(argc<1||argc>4||lua_type(L,1)!=LUA_TSTRING||(argc>=2&&lua_type(L,2)!=LUA_TSTRING&&lua_type(L,2)!=LUA_TNIL))
        return luaL_error(L,"island_set expects (badge [, detail [, progress [, accent_hex]]])");
    size_t blen=0,dlen=0;
    const char *badge=lua_tolstring(L,1,&blen);
    const char *detail=(argc>=2&&lua_type(L,2)==LUA_TSTRING)?lua_tolstring(L,2,&dlen):"";
    if((!blen&&!dlen)||!island_text_ok(badge,blen,ISLAND_BADGE_MAX)||!island_text_ok(detail,dlen,ISLAND_DETAIL_MAX))
        return luaL_error(L,"invalid island widget text");
    int progress=-1;
    if(argc>=3&&lua_type(L,3)!=LUA_TNIL){
        if(!lua_isinteger(L,3))return luaL_error(L,"progress must be integer 0..100");
        lua_Integer pv=lua_tointeger(L,3);
        if(pv<0||pv>100)return luaL_error(L,"progress out of range 0..100");
        progress=(int)pv;
    }
    char accent[7]={0};
    if(argc>=4&&lua_type(L,4)!=LUA_TNIL){
        if(lua_type(L,4)!=LUA_TSTRING)return luaL_error(L,"accent must be #RRGGBB string");
        size_t alen=0;const char *as=lua_tolstring(L,4,&alen);
        if(alen==7&&as[0]=='#'){as++;alen=6;}
        if(alen!=6)return luaL_error(L,"accent must be #RRGGBB");
        for(size_t i=0;i<6;i++){
            if(!hex_digit((unsigned char)as[i]))return luaL_error(L,"accent must be hex");
            accent[i]=(as[i]>='a'&&as[i]<='f')?(char)(as[i]-'a'+'A'):as[i];
        }
        accent[6]=0;
    }
    memcpy(b->island_badge,badge,blen);b->island_badge[blen]=0;
    memcpy(b->island_detail,detail,dlen);b->island_detail[dlen]=0;
    b->island_progress=progress;
    memcpy(b->island_accent,accent,sizeof(accent));
    b->island_set=1;b->island_clear=0;
    lua_pushboolean(L,1);
    return 1;
}
static int sdk_island_image(lua_State *L) {
    Budget *b=budget_of(L);
    if(!(b->mask&ISLAND_IMAGE_BIT))return luaL_error(L,"island.image permission required");
    if(lua_gettop(L)!=1||!lua_isinteger(L,1))return luaL_error(L,"island_image expects integer slot 0..4");
    lua_Integer slot=lua_tointeger(L,1);
    if(slot<0||slot>4)return luaL_error(L,"island_image slot must be 0..4");
    b->island_image_set=1;
    b->island_image_slot=(unsigned)slot;
    b->island_clear=0;
    lua_pushboolean(L,1);
    return 1;
}
static int sdk_island_refresh(lua_State *L) {
    Budget *b=budget_of(L);
    if(!(b->mask&ISLAND_WIDGET_BIT))return luaL_error(L,"island.widget permission required");
    if(lua_gettop(L)!=1||!lua_isinteger(L,1))return luaL_error(L,"island_refresh expects integer seconds (0 or 10..3600)");
    lua_Integer sec=lua_tointeger(L,1);
    if(sec<0||sec>3600)return luaL_error(L,"island_refresh seconds out of range");
    if(sec>0&&sec<10)sec=10;
    b->island_refresh_set=1;
    b->island_refresh_sec=(unsigned)sec;
    b->island_clear=0;
    lua_pushinteger(L,sec);
    return 1;
}
static int sdk_island_clear(lua_State *L) {
    Budget *b=budget_of(L);
    if(!(b->mask&ISLAND_WIDGET_BIT))return luaL_error(L,"island.widget permission required");
    b->island_badge[0]=0;b->island_detail[0]=0;b->island_progress=-1;b->island_accent[0]=0;
    b->island_image_set=0;b->island_image_slot=0;b->island_refresh_set=0;b->island_refresh_sec=0;
    b->island_set=0;b->island_clear=1;
    lua_pushboolean(L,1);
    return 1;
}
/* The transport has no Lua-controlled file descriptor, sequence or raw payload. */
static int rpc_call(lua_State *L) {
    Budget *b=budget_of(L);
    int argc=lua_gettop(L);
    if(!b->reply||(argc!=1&&argc!=2)||lua_type(L,1)!=LUA_TSTRING||b->rpc_seq>=32)return luaL_error(L,"RPC unavailable or quota exhausted");
    uint32_t arg=0;
    if(argc==2) {
        if(!lua_isinteger(L,2)||lua_tointeger(L,2)<0||(uint64_t)lua_tointeger(L,2)>UINT32_MAX)return luaL_error(L,"invalid uint32 argument");
        arg=(uint32_t)lua_tointeger(L,2);
    }
    size_t n=0;const char *method=lua_tolstring(L,1,&n);
    if(!n||n>64)return luaL_error(L,"invalid method");
    for(size_t j=0;j<n;j++) {
        unsigned char ch=(unsigned char)method[j];
        if(!((ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='_'||ch=='.'))return luaL_error(L,"invalid method");
    }
    unsigned seq=++b->rpc_seq;
    int written=argc==2?printf("PULSE-RPC/1 %u %.*s %lu\n",seq,(int)n,method,(unsigned long)arg):printf("PULSE-RPC/1 %u %.*s\n",seq,(int)n,method);
    if(written<0||fflush(stdout))return luaL_error(L,"RPC write failed");
    unsigned char reply[20];uint32_t values[5]={0};
    if(fread(reply,1,sizeof(reply),b->reply)!=sizeof(reply))return luaL_error(L,"RPC reply missing");
    for(size_t i=0;i<5;i++)for(size_t j=0;j<4;j++)values[i]|=(uint32_t)reply[i*4+j]<<(8*j);
    if(values[0]!=seq||values[1]>1)return luaL_error(L,"invalid RPC response");
    if(values[1]){lua_pushnil(L);lua_pushliteral(L,"unavailable");return 2;}
    lua_pushinteger(L,values[2]);lua_pushinteger(L,values[3]);lua_pushinteger(L,values[4]);return 3;
}
static void safe_base(lua_State *L) {
    /* Replace globals with an exact whitelist, rather than rely on a denylist
     * that might miss future base functions. No pcall/xpcall to swallow budget
     * errors, no loader, print, GC controls, metatable or global-table access. */
    static const char *const names[]={"assert","error","ipairs","next","pairs","rawequal","rawget","rawlen","select","tonumber","tostring","type"};
    luaopen_base(L);
    lua_newtable(L);
    for(size_t j=0;j<sizeof(names)/sizeof(names[0]);j++){lua_getfield(L,-2,names[j]);lua_setfield(L,-2,names[j]);}
    lua_rawseti(L,LUA_REGISTRYINDEX,LUA_RIDX_GLOBALS);
    lua_pop(L,1);
}
static FILE *reply_stream(const char *s) {
    if(!s||!*s)return NULL;
    for(const char *p=s;*p;p++)if(*p<'0'||*p>'9')return NULL;
    char *end=NULL;errno=0;unsigned long long value=strtoull(s,&end,10);
    if(errno||!end||*end||value>UINTPTR_MAX||value<3)return NULL;
#ifdef _WIN32
    int fd=_open_osfhandle((intptr_t)(uintptr_t)value,_O_RDONLY|_O_BINARY);
    if(fd<0)return NULL;
    FILE *f=_fdopen(fd,"rb");if(!f)_close(fd);return f;
#else
    if(value>INT_MAX)return NULL;
    return fdopen((int)value,"rb");
#endif
}
static int plan(lua_State *L) {
    int n=lua_gettop(L);
    if(n<0||n>(int)PLAN_MAX)return luaL_error(L,"too many steps");
    lua_createtable(L,n,0);
    for(int j=1;j<=n;j++) {
        if(lua_type(L,j)!=LUA_TSTRING)return luaL_error(L,"invalid step");
        lua_pushvalue(L,j);lua_rawseti(L,-2,j);
    }
    return 1;
}
static int runtime_result(lua_State *L,Budget *b) {
    size_t n=0;
    int ids[PLAN_MAX];
    if(lua_type(L,-1)==LUA_TNIL&&(b->island_set||b->island_clear||b->island_image_set||b->island_refresh_set)) {
        n=0;
    } else {
        if(lua_type(L,-1)!=LUA_TTABLE)return 0;
        n=lua_rawlen(L,-1);size_t keys=0;
        if(n>PLAN_MAX)return 0;
        lua_pushnil(L);
        while(lua_next(L,-2)) {
            if(!lua_isinteger(L,-2)||lua_tointeger(L,-2)<1||(size_t)lua_tointeger(L,-2)>n||++keys>n) {
                lua_pop(L,2);return 0;
            }
            lua_pop(L,1);
        }
        if(keys!=n)return 0;
        unsigned used=0;
        for(size_t j=0;j<n;j++) {
            lua_rawgeti(L,-1,(lua_Integer)j+1);
            size_t len=0;const char *s=lua_type(L,-1)==LUA_TSTRING?lua_tolstring(L,-1,&len):NULL;
            int i=s?step_index(s,len):-1;lua_pop(L,1);
            if(i<0||!(b->mask&(1u<<i))||(used&(1u<<i))||(i>=2&&j+1<n))return 0;
            used|=1u<<i;ids[j]=i;
        }
    }
    fputs("PULSE-SHELF-RUNTIME-RESULT/1\n",stdout);
    for(size_t j=0;j<n;j++)printf("%s\n",steps[ids[j]]);
    if(b->island_clear)fputs("island.clear\n",stdout);
    else {
        if(b->island_set){
            if(b->island_badge[0])printf("island.badge=%s\n",b->island_badge);
            if(b->island_detail[0])printf("island.detail=%s\n",b->island_detail);
            if(b->island_progress>=0&&b->island_progress<=100)printf("island.progress=%d\n",b->island_progress);
            if(b->island_accent[0])printf("island.accent=%s\n",b->island_accent);
        }
        if(b->island_image_set)printf("island.image=%u\n",b->island_image_slot);
        if(b->island_refresh_set)printf("island.refresh=%u\n",b->island_refresh_sec);
    }
    return !ferror(stdout);
}
static int number_line(const unsigned char *src,size_t n,size_t *pos,unsigned *out) {
    unsigned value=0,digits=0;
    while(*pos<n&&src[*pos]!='\n') {
        unsigned char ch=src[(*pos)++];
        if(ch<'0'||ch>'9'||++digits>8)return 0;
        value=value*10u+(unsigned)(ch-'0');
    }
    if(!digits||*pos>=n)return 0;
    ++*pos;*out=value;return 1;
}
static int runtime_header(const unsigned char *src,size_t n,size_t *offset,Budget *b) {
    const char magic[]="PULSE-SHELF-RUNTIME/1\n";
    size_t pos=sizeof(magic)-1;
    if(n<=pos||memcmp(src,magic,pos))return 0;
    /* RPC runtime can carry all SDK 3 capabilities; SDK 2 carries step bits + island.widget + island.image. */
    unsigned allowed_mask=b->reply?((1u<<25)-1u):(((1u<<STEP_COUNT)-1u)|ISLAND_WIDGET_BIT|ISLAND_IMAGE_BIT);
    if(!number_line(src,n,&pos,&b->mask)||!number_line(src,n,&pos,&b->selected)||
       !number_line(src,n,&pos,&b->tray)||!b->mask||(b->mask&~allowed_mask)||((b->mask&(1u<<22))&&!(b->mask&(1u<<21)))||
       b->selected>b->tray||b->tray>256u||pos>=n||n-pos>4096u||memchr(src+pos,0,n-pos))return 0;
    *offset=pos;return 1;
}
static const char *const actions[]={"shelf.copy_path","shelf.select_next","shelf.refresh"};
static const char *known(const char *s,size_t n) {
    for(size_t i=0;i<sizeof(actions)/sizeof(actions[0]);i++)
        if(strlen(actions[i])==n&&!memcmp(actions[i],s,n)) return actions[i];
    return NULL;
}
static void *limited(void *ctx,void *p,size_t old,size_t n) {
    Budget *b=ctx;
    if(!p) old=0;
    if(old>b->used) return NULL;
    if(!n) { free(p);b->used-=old;return NULL; }
    if(n>MEMORY_MAX-(b->used-old)) return NULL;
    void *next=realloc(p,n);
    if(next) b->used=b->used-old+n;
    return next;
}
static void hook(lua_State *L,lua_Debug *ar) {
    (void)ar;
    void *ctx=NULL;
    (void)lua_getallocf(L,&ctx);
    Budget *b=ctx;
    if(++b->ticks>=4000) luaL_error(L,"instruction budget exceeded");
}
#include "runtime_bundle.h"
static int action(lua_State *L) {
    size_t n=0;
    const char *s=luaL_checklstring(L,1,&n);
    const char *id=known(s,n);
    if(!id||lua_gettop(L)!=1) return luaL_error(L,"unknown action");
    lua_pushstring(L,id);
    return 1;
}
static int init(lua_State *L) {
    Budget *b=budget_of(L);
    if(b->runtime)safe_base(L);
    luaL_requiref(L,LUA_MATHLIBNAME,luaopen_math,1);lua_pop(L,1);
    luaL_requiref(L,LUA_STRLIBNAME,luaopen_string,1);
    lua_pushnil(L);lua_setfield(L,-2,"dump");lua_pop(L,1);
    luaL_requiref(L,LUA_TABLIBNAME,luaopen_table,1);lua_pop(L,1);
    luaL_requiref(L,LUA_UTF8LIBNAME,luaopen_utf8,1);lua_pop(L,1);
    lua_newtable(L);
    lua_pushinteger(L,b->reply?3:b->runtime?2:1);lua_setfield(L,-2,"version");
    if(b->runtime) {
        lua_pushinteger(L,b->selected);lua_setfield(L,-2,"selection_count");
        lua_pushinteger(L,b->tray);lua_setfield(L,-2,"tray_count");
        lua_pushcfunction(L,plan);lua_setfield(L,-2,"plan");
        lua_pushcfunction(L,sdk_time);lua_setfield(L,-2,"time");
        lua_pushcfunction(L,sdk_context);lua_setfield(L,-2,"context");
        lua_pushcfunction(L,sdk_island_set);lua_setfield(L,-2,"island_set");
        lua_pushcfunction(L,sdk_island_image);lua_setfield(L,-2,"island_image");
        lua_pushcfunction(L,sdk_island_refresh);lua_setfield(L,-2,"island_refresh");
        lua_pushcfunction(L,sdk_island_clear);lua_setfield(L,-2,"island_clear");
        if(b->reply){lua_pushcfunction(L,rpc_call);lua_setfield(L,-2,"call");}
    } else {lua_pushcfunction(L,action);lua_setfield(L,-2,"action");}
    lua_setglobal(L,"sdk");
    if(b->reply)install_bundle_api(L,(ShelfBundle *)b->bundle);
    return 0;
}
int main(int argc,char **argv) {
    int rpc=argc==3&&!strcmp(argv[1],"--runtime-rpc");
    int runtime=rpc||(argc==2&&!strcmp(argv[1],"--runtime"));
    if(argc!=1&&!runtime)return 2;
#ifdef _WIN32
    /* Protocol is bytes, not CRT text: no CRLF rewriting or Ctrl-Z EOF. */
    if(_setmode(_fileno(stdin),_O_BINARY)==-1||_setmode(_fileno(stdout),_O_BINARY)==-1) return 2;
#endif
    unsigned char *src=malloc(INPUT_MAX+1u);
    if(!src) return 2;
    size_t n=fread(src,1,INPUT_MAX+1u,stdin);
    if(ferror(stdin)||!n||n>INPUT_MAX) { free(src);fputs("invalid source size\n",stderr);return 2; }
    Budget budget={0};budget.runtime=(unsigned)runtime;budget.island_progress=-1;
    if(rpc&&!(budget.reply=reply_stream(argv[2]))){free(src);return 2;}
    size_t offset=0;
    if(runtime&&!runtime_header(src,n,&offset,&budget)){free(src);if(budget.reply)fclose(budget.reply);fputs("invalid runtime request\n",stderr);return 2;}
    ShelfBundle bundle={0};budget.bundle=&bundle;
    const char *entry=(const char *)src+offset;size_t entry_len=n-offset;
    if(rpc&&!parse_bundle(&bundle,&entry,&entry_len)){free(src);fclose(budget.reply);return 2;}
    lua_State *L=lua_newstate(limited,&budget);
    if(!L) {free(src);if(budget.reply)fclose(budget.reply);return 2;}
    lua_pushcfunction(L,init);
    int status=lua_pcall(L,0,0,0);
    if(status==LUA_OK) status=luaL_loadbufferx(L,entry,entry_len,"action","t");
    if(status==LUA_OK) {
        lua_sethook(L,hook,LUA_MASKCOUNT,1000);
        status=lua_pcall(L,0,1,0);
    }
    if(runtime) {
        int ok=status==LUA_OK&&runtime_result(L,&budget);
        if(!ok)fputs("runtime plan rejected: syntax, budget, permission or result\n",stderr);
        lua_close(L);free(src);if(budget.reply)fclose(budget.reply);return ok?0:1;
    }
    const char *id=NULL;
    if(status==LUA_OK&&lua_type(L,-1)==LUA_TSTRING) {
        size_t len=0;
        const char *s=lua_tolstring(L,-1,&len);
        id=known(s,len);
    }
    if(id) printf("PULSE-SHELF-ACTION/1\n%s\n",id);
    else fputs("action rejected: unsupported result, syntax, runtime or resource limit\n",stderr);
    lua_close(L);free(src);
    return id?0:1;
}
