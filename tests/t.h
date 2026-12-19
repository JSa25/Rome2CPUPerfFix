// What every test uses: the real game DLL mapped at a moved address (so relocations are in play), its imports from
// Windows' own DLLs filled in so the game's code can run, and checks that count. A crash is a failure, never a dialog.
#include <stdio.h>
#include "../src/base.h"

static int t_failed;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); t_failed++; } } while (0)

static LONG WINAPI t_crash(EXCEPTION_POINTERS *e) {
    printf("FAIL: exception %08lX at %p (game at %p)\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress, g_game);
    ExitProcess(3);
}
static void t_trap(void) {
    printf("FAIL: the game's code called an import this test does not provide\n");
    ExitProcess(4);
}

static void t_game(int argc, char **argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(t_crash);
    setvbuf(stdout, NULL, _IONBF, 0);
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    HMODULE m = argc > 1 ? LoadLibraryExA(argv[1], NULL, DONT_RESOLVE_DLL_REFERENCES) : NULL;
    if (!m) { printf("usage: %s <empire.retail.dll>  (could not load it: %lu)\n", argv[0], GetLastError()); ExitProcess(2); }
    game_is(m);
    const IMAGE_NT_HEADERS32 *nt = (const void *)(g_game + ((const IMAGE_DOS_HEADER *)g_game)->e_lfanew);
    const IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (const IMAGE_IMPORT_DESCRIPTOR *d = (const void *)(g_game + dd->VirtualAddress); d->Name; d++) {
        HMODULE h = LoadLibraryExA((const char *)(g_game + d->Name), NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);   // NULL: not Windows' own
        const IMAGE_THUNK_DATA32 *names = (const void *)(g_game + d->OriginalFirstThunk);
        IMAGE_THUNK_DATA32 *iat = (void *)(g_game + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++) {
            void *f = h ? (void *)GetProcAddress(h, IMAGE_SNAP_BY_ORDINAL32(names->u1.Ordinal) ? (const char *)(uintptr_t)IMAGE_ORDINAL32(names->u1.Ordinal)
                                                         : (const char *)((const IMAGE_IMPORT_BY_NAME *)(g_game + names->u1.AddressOfData))->Name) : NULL;
            if (!f) f = (void *)t_trap;
            poke(&iat->u1.Function, &f, sizeof f);
        }
    }
    DWORD stamp = nt->FileHeader.TimeDateStamp;
    printf("%s build at %p\n", stamp == 0x69CE2041 ? "Steam 69CE2041" : stamp == 0x6AB978BD ? "beta 6AB978BD" : stamp == 0x6A564E92 ? "GOG 6A564E92" : "unknown", g_game);
}

static int t_done(const char *what) {
    printf(t_failed ? "%s: %d FAILED\n" : "%s: ok\n", what, t_failed);
    return t_failed != 0;
}
