#include <assert.h>
#include <wchar.h>
#include "../../extensions/smart-shelf/runtime_file_policy.h"
#define VALID(s) shelf_file_path_valid((s),wcslen(s))
int main(void) {
    assert(VALID(L"C:\\test.txt"));
    assert(VALID(L"d:\\dir\\中文.txt"));
    assert(!VALID(L"C:\\"));
    assert(!VALID(L"C:\\dir\\..\\secret"));
    assert(!VALID(L"C:\\dir\\.\\secret"));
    assert(!VALID(L"C:\\dir \\secret"));
    assert(!VALID(L"C:\\dir\\secret:stream"));
    assert(!VALID(L"C:\\dir\\file."));
    assert(!VALID(L"C:\\dir\\file "));
    assert(!VALID(L"C:\\dir\\\\file"));
    assert(!VALID(L"C:/dir/file"));
    assert(!VALID(L"\\\\server\\share\\file"));
    assert(!VALID(L"\\\\?\\C:\\dir\\file"));
    assert(!VALID(L"C:relative"));
    assert(!VALID(L"C:\\dir\\*"));
    assert(!VALID(L"C:\\dir\\file\n"));
    wchar_t huge[300]; for(size_t i=0;i<300;i++)huge[i]=L'a';
    huge[0]=L'C';huge[1]=L':';huge[2]=L'\\';huge[299]=0;
    assert(!VALID(huge));
    wchar_t deep[100];deep[0]=L'C';deep[1]=L':';deep[2]=L'\\';
    for(size_t i=3;i<70;i++){deep[i]=(i%2)?L'a':L'\\';}deep[70]=0;
    assert(!VALID(deep));
    return 0;
}
