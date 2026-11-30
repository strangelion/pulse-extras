#ifndef SHELF_RUNTIME_FILE_POLICY_H
#define SHELF_RUNTIME_FILE_POLICY_H
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>
#define SHELF_FILE_MAX (64u * 1024u)
#define SHELF_FILE_PATH_MAX 240u
#define SHELF_FILE_COMPONENTS 32u
/* Only ordinary drive-rooted file names. Native open additionally verifies
 * each held parent and the final handle; lexical checking alone isn't a grant. */
static int shelf_file_path_valid(const wchar_t *p,size_t n) {
    if(!p||n<4||n>SHELF_FILE_PATH_MAX||!((p[0]>=L'A'&&p[0]<=L'Z')||(p[0]>=L'a'&&p[0]<=L'z'))||p[1]!=L':'||p[2]!=L'\\')return 0;
    size_t start=3,count=0;
    for(size_t i=3;i<=n;i++) {
        if(i==n||p[i]==L'\\') {
            if(i==start||p[i-1]==L'.'||p[i-1]==L' '||++count>SHELF_FILE_COMPONENTS)return 0;
            start=i+1;continue;
        }
        wchar_t ch=p[i];
        if(ch<32||ch==127||ch==L'/'||ch==L':'||ch==L'*'||ch==L'?'||ch==L'"'||ch==L'<'||ch==L'>'||ch==L'|')return 0;
    }
    return 1;
}
#endif
