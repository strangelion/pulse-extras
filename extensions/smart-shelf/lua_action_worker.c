/* Standalone, bounded Lua source-to-action binding compiler.
 * No io/os/package/debug/coroutine, native FFI, loaders or host handles.
 * Input is text on stdin; output is one inert allowlisted action ID.
 * This is a language restriction, not an OS security sandbox. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#define INPUT_MAX (64u*1024u)
#define MEMORY_MAX (16u*1024u*1024u)
typedef struct { size_t used; unsigned ticks; } Budget;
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
    if(++b->ticks>=1000) luaL_error(L,"instruction budget exceeded");
}
static int action(lua_State *L) {
    size_t n=0;
    const char *s=luaL_checklstring(L,1,&n);
    const char *id=known(s,n);
    if(!id||lua_gettop(L)!=1) return luaL_error(L,"unknown action");
    lua_pushstring(L,id);
    return 1;
}
static int init(lua_State *L) {
    luaL_requiref(L,LUA_MATHLIBNAME,luaopen_math,1);lua_pop(L,1);
    luaL_requiref(L,LUA_STRLIBNAME,luaopen_string,1);
    lua_pushnil(L);lua_setfield(L,-2,"dump");lua_pop(L,1);
    luaL_requiref(L,LUA_TABLIBNAME,luaopen_table,1);lua_pop(L,1);
    luaL_requiref(L,LUA_UTF8LIBNAME,luaopen_utf8,1);lua_pop(L,1);
    lua_newtable(L);
    lua_pushinteger(L,1);lua_setfield(L,-2,"version");
    lua_pushcfunction(L,action);lua_setfield(L,-2,"action");
    lua_setglobal(L,"sdk");
    return 0;
}
int main(void) {
#ifdef _WIN32
    /* Protocol is bytes, not CRT text: no CRLF rewriting or Ctrl-Z EOF. */
    if(_setmode(_fileno(stdin),_O_BINARY)==-1||_setmode(_fileno(stdout),_O_BINARY)==-1) return 2;
#endif
    unsigned char *src=malloc(INPUT_MAX+1u);
    if(!src) return 2;
    size_t n=fread(src,1,INPUT_MAX+1u,stdin);
    if(ferror(stdin)||!n||n>INPUT_MAX) { free(src);fputs("invalid source size\n",stderr);return 2; }
    Budget budget={0,0};
    lua_State *L=lua_newstate(limited,&budget);
    if(!L) {free(src);return 2;}
    lua_pushcfunction(L,init);
    int status=lua_pcall(L,0,0,0);
    if(status==LUA_OK) status=luaL_loadbufferx(L,(const char *)src,n,"action","t");
    free(src);
    if(status==LUA_OK) {
        lua_sethook(L,hook,LUA_MASKCOUNT,1000);
        status=lua_pcall(L,0,1,0);
    }
    const char *id=NULL;
    if(status==LUA_OK&&lua_type(L,-1)==LUA_TSTRING) {
        size_t len=0;
        const char *s=lua_tolstring(L,-1,&len);
        id=known(s,len);
    }
    if(id) printf("PULSE-SHELF-ACTION/1\n%s\n",id);
    else fputs("action rejected: unsupported result, syntax, runtime or resource limit\n",stderr);
    lua_close(L);
    return id?0:1;
}
