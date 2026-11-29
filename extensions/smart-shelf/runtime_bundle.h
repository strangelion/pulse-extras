/* Included by lua_action_worker.c after its instruction hook. No OS API. */
#define BUNDLE_MAGIC "PULSE-SHELF-BUNDLE/1\n"
#define MODULE_MAX 8u
#define MODULE_NAME_MAX 48u
#define TASK_MAX 8u
#define RESUME_MAX 128u

typedef struct {
    const char *name, *source;
    size_t name_len, source_len;
    int ref, loading;
} ShelfModule;
typedef struct {
    ShelfModule modules[MODULE_MAX];
    unsigned count, resumes;
    int running;
} ShelfBundle;

static int module_name(const char *p,size_t n) {
    if(!n||n>MODULE_NAME_MAX||p[0]<'a'||p[0]>'z')return 0;
    for(size_t i=1;i<n;i++) {
        unsigned char ch=(unsigned char)p[i];
        if(!((ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='_'))return 0;
    }
    return 1;
}
/* Byte-counted sections: name SP decimal LF source LF; entry is last.
 * Source pointers borrow the digest-bound input until lua_close. */
static int parse_bundle(ShelfBundle *b,const char **source,size_t *len) {
    const char *p=*source,*end=p+*len;
    const size_t magic=sizeof(BUNDLE_MAGIC)-1;
    if(*len<magic||memcmp(p,BUNDLE_MAGIC,magic))return 1;
    p+=magic;
    while(p<end) {
        const char *space=memchr(p,' ',(size_t)(end-p));
        if(!space||!module_name(p,(size_t)(space-p)))return 0;
        const char *num=space+1,*nl=memchr(num,'\n',(size_t)(end-num));
        if(!nl||nl==num||nl-num>4||*num=='0')return 0;
        size_t n=0;
        for(const char *q=num;q<nl;q++) {
            if(*q<'0'||*q>'9')return 0;
            n=n*10u+(size_t)(*q-'0');
        }
        const char *data=nl+1;
        if(n>(size_t)(end-data)||n==0||data[0]=='\x1b'||memchr(data,0,n))return 0;
        const size_t name_len=(size_t)(space-p);
        if(name_len==5&&!memcmp(p,"entry",5)) {
            if(data+n!=end)return 0;
            *source=data;*len=n;return 1;
        }
        if(b->count>=MODULE_MAX||data+n==end||data[n]!='\n')return 0;
        for(unsigned i=0;i<b->count;i++)
            if(b->modules[i].name_len==name_len&&!memcmp(b->modules[i].name,p,name_len))return 0;
        b->modules[b->count++]=(ShelfModule){p,data,name_len,n,LUA_NOREF,0};
        p=data+n+1;
    }
    return 0;
}

static ShelfBundle *bundle_of(lua_State *L) {
    return (ShelfBundle *)lua_touserdata(L,lua_upvalueindex(1));
}
static int bundle_require(lua_State *L) {
    ShelfBundle *b=bundle_of(L);
    if(lua_gettop(L)!=1||lua_type(L,1)!=LUA_TSTRING)return luaL_error(L,"invalid module name");
    size_t n=0;const char *name=lua_tolstring(L,1,&n);
    if(!module_name(name,n))return luaL_error(L,"invalid module name");
    for(unsigned i=0;i<b->count;i++) {
        ShelfModule *m=&b->modules[i];
        if(n!=m->name_len||memcmp(name,m->name,n))continue;
        if(m->loading)return luaL_error(L,"cyclic module dependency");
        if(m->ref!=LUA_NOREF){lua_rawgeti(L,LUA_REGISTRYINDEX,m->ref);return 1;}
        m->loading=1;
        if(luaL_loadbufferx(L,m->source,m->source_len,"bundled module","t")!=LUA_OK)return lua_error(L);
        lua_call(L,0,1);
        if(lua_isnil(L,-1))return luaL_error(L,"module must return a value");
        lua_pushvalue(L,-1);m->ref=luaL_ref(L,LUA_REGISTRYINDEX);m->loading=0;
        return 1;
    }
    return luaL_error(L,"module not bundled");
}

static int scheduler_yield(lua_State *L) {
    ShelfBundle *b=bundle_of(L);
    if(!b->running||lua_gettop(L)!=0||!lua_isyieldable(L))return luaL_error(L,"yield outside scheduled task");
    return lua_yield(L,0);
}
/* One scheduler per execution; no exposed coroutine handles. Tasks share the
 * allocator, instruction budget, RPC quota and external process deadline. */
static int scheduler_run(lua_State *L) {
    ShelfBundle *b=bundle_of(L);
    int n=lua_gettop(L);
    if(b->running||n<1||n>(int)TASK_MAX)return luaL_error(L,"invalid task batch");
    for(int i=1;i<=n;i++)if(lua_type(L,i)!=LUA_TFUNCTION)return luaL_error(L,"task must be a function");
    lua_State *tasks[TASK_MAX]={0};
    unsigned left=(unsigned)n;
    b->running=1;
    for(int i=0;i<n;i++) {
        tasks[i]=lua_newthread(L); /* rooted on caller stack until return */
        lua_pushvalue(L,i+1);lua_xmove(L,tasks[i],1);
        lua_sethook(tasks[i],hook,LUA_MASKCOUNT,1000);
    }
    while(left) {
        for(int i=0;i<n;i++) {
            lua_State *co=tasks[i];
            if(!co)continue;
            if(++b->resumes>RESUME_MAX)return luaL_error(L,"resume quota exceeded");
            int results=0,status=lua_resume(co,L,0,&results);
            if(status!=LUA_OK&&status!=LUA_YIELD) {
                /* Do not expose a catchable failure or allow another task to run. */
                return luaL_error(L,"scheduled task failed");
            }
            if(results)lua_pop(co,results);
            if(status==LUA_OK){tasks[i]=NULL;--left;}
        }
    }
    b->running=0;return 0;
}

static void install_bundle_api(lua_State *L,ShelfBundle *b) {
    static const struct {const char *name;lua_CFunction fn;} methods[]={
        {"require",bundle_require},{"run",scheduler_run},{"yield",scheduler_yield}
    };
    lua_getglobal(L,"sdk");
    for(size_t i=0;i<sizeof(methods)/sizeof(methods[0]);i++) {
        lua_pushlightuserdata(L,b);lua_pushcclosure(L,methods[i].fn,1);
        lua_setfield(L,-2,methods[i].name);
    }
    lua_pop(L,1);
}
