#ifndef SHELF_RUNTIME_NET_POLICY_H
#define SHELF_RUNTIME_NET_POLICY_H
#include <stddef.h>
#define SHELF_NET_HOST_MAX 96u
#define SHELF_NET_BODY_MAX (16u * 1024u)
/* Exact lower-case DNS name, never an IP literal, port, URL, credentials or
 * path. The entire name is part of the reviewed definition permission. */
static int shelf_net_host_valid(const unsigned char *p,size_t n) {
    if(!p||n<3||n>SHELF_NET_HOST_MAX)return 0;
    size_t start=0,labels=0;int final_alpha=0;
    for(size_t i=0;i<=n;i++) {
        if(i==n||p[i]=='.') {
            if(i==start||i-start>63||p[start]=='-'||p[i-1]=='-')return 0;
            if(i==n){for(size_t j=start;j<i;j++)if(p[j]>='a'&&p[j]<='z')final_alpha=1;}
            labels++;start=i+1;continue;
        }
        unsigned char c=p[i];
        if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'))return 0;
    }
    return labels>=2&&final_alpha;
}
#endif
