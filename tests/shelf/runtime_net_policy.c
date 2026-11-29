#include <assert.h>
#include <string.h>
#include "../../extensions/smart-shelf/runtime_net_policy.h"
#define VALID(s) shelf_net_host_valid((const unsigned char *)(s),strlen(s))
int main(void) {
    assert(VALID("example.com"));
    assert(VALID("a-b.example.org"));
    assert(VALID("xn--bcher-kva.example"));
    const char *bad[]={"localhost","127.0.0.1","::1","EXAMPLE.com","example.com:443","example.com/x","a..b","a.b.","-a.b","a.b-","a@b.com","example.123","http://example.com","example.com?x=y","example.com#x","example.com\\x","example.com\n"};
    for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++)assert(!VALID(bad[i]));
    char huge[128];memset(huge,'a',sizeof(huge));huge[126]='.';huge[127]=0;
    assert(!VALID(huge));
    return 0;
}
