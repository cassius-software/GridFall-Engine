/* ===========================================================================
 *  tools/ci/winstub/where_stub.c - where.exe for Wine, whose own is a no-op
 *
 *  Searches PATH x PATHEXT for argv[1], prints each hit, exits 0 when found
 *  and 1 when not - the part of where.exe that build.bat relies on.
 * ===========================================================================*/
#include <stdio.h>
#include <string.h>
#include <windows.h>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    static char path[32768], exts[2048];
    if (!GetEnvironmentVariableA("PATH", path, sizeof path)) return 1;
    if (!GetEnvironmentVariableA("PATHEXT", exts, sizeof exts)) strcpy(exts, ".COM;.EXE;.BAT;.CMD");
    int found = 0;
    char* dsave = NULL;
    for (char* dir = strtok_s(path, ";", &dsave); dir; dir = strtok_s(NULL, ";", &dsave)) {
        char e2[2048];
        strcpy(e2, exts);
        char* esave = NULL;
        for (char* ext = strtok_s(e2, ";", &esave); ext; ext = strtok_s(NULL, ";", &esave)) {
            char full[4096];
            snprintf(full, sizeof full, "%s\\%s%s", dir, argv[1], ext);
            if (GetFileAttributesA(full) != INVALID_FILE_ATTRIBUTES) { printf("%s\n", full); found = 1; }
        }
    }
    return found ? 0 : 1;
}
