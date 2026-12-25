/* ===========================================================================
 *  tools/ci/winstub/cl_stub.c - a stand-in for cl.exe in check_build_bat.sh
 *
 *  With no arguments it behaves like the real compiler: usage on stdout and
 *  the banner, naming the target architecture, on stderr. With arguments it
 *  appends them to %STUB_LOG% and, for the x64 build only, copies the real
 *  Windows runtime (%STUB_EXE%) to the /Fe path so build.bat's self-test runs
 *  the genuine program. The x86 build refuses to compile: build.bat must never
 *  hand it the runtime.
 * ===========================================================================*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("usage: cl [ option... ] filename... [ /link linkoption... ]\n");
        fprintf(stderr, "Microsoft (R) C/C++ Optimizing Compiler Version 19.51.36231 for " STUB_ARCH "\n");
        return 0;
    }
    const char* log = getenv("STUB_LOG");
    FILE* f = log ? fopen(log, "a") : NULL;
    const char* out = NULL;
    if (f) fprintf(f, "%s cl:", STUB_ARCH);
    for (int i = 1; i < argc; ++i) {
        if (f) fprintf(f, " %s", argv[i]);
        if (strncmp(argv[i], "/Fe", 3) == 0) out = argv[i] + 3;
    }
    if (f) { fprintf(f, "\n"); fclose(f); }
    if (strcmp(STUB_ARCH, "x64") != 0) {
        fprintf(stderr, "cl stub: the 32-bit compiler was used\n");
        return 2;
    }
    const char* exe = getenv("STUB_EXE");
    if (out && exe && !CopyFileA(exe, out, FALSE)) {
        fprintf(stderr, "cl stub: could not write %s\n", out);
        return 3;
    }
    return 0;
}
