/* ===========================================================================
 *  tools/ci/winstub/vswhere_stub.c - a stand-in for vswhere.exe
 *
 *  Prints %STUB_VSPATH% the way "vswhere -property installationPath" prints
 *  an install. STUB_VSWHERE=none finds nothing; STUB_VSWHERE=preonly answers
 *  only when -prerelease is passed (a Preview / Insiders-only machine).
 * ===========================================================================*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv) {
    int pre = 0;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "-prerelease") == 0) pre = 1;
    const char* mode = getenv("STUB_VSWHERE");
    const char* path = getenv("STUB_VSPATH");
    if (!path || (mode && strcmp(mode, "none") == 0)) return 0;
    if (mode && strcmp(mode, "preonly") == 0 && !pre) return 0;
    printf("%s\n", path);
    return 0;
}
