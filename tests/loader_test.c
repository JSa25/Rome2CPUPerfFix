// The built dinput8.dll as a whole, in a scratch folder (it writes rome2fix.log / rome2fix.ini beside itself; nothing
// here touches the real game folder).
// usage: loader_test <mode> <folder with dinput8.dll> <empire.retail.dll>
//   mapped  the game DLL is mapped first (not started: no imports, no start-up code), then dinput8.dll is loaded as
//           Windows does it with the game: every fix must go in, in the loader's real order (Steam and GOG); the six
//           dinput8 exports pass on to Windows; a second copy stays out; the DLL cannot be unloaded.
//   ini     the same with an older, partly filled rome2fix.ini: its lines stay, missing settings are added, switches obeyed.
//   again   a second start on the folder "ini" left: nothing more is added.
//   late    dinput8.dll first, then the game DLL loaded for real from <folder> (a private copy of the game's DLLs): the
//           fixes go in from the DLL-load notification and the game DLL's own start-up code runs on the patched code.
//   normal  the game DLL loaded for real; Windows brings dinput8.dll in through its import, as in the game.
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed++; } } while (0)

static char text[1 << 20];
static const char *file(const char *dir, const char *name) {
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\%s", dir, name);
    FILE *f = fopen(p, "rb");
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    if (f) fclose(f);
    text[n] = 0;
    return text;
}
static int count(const char *s, const char *what) {
    int n = 0;
    for (const char *p = s; (p = strstr(p, what)); p += strlen(what)) n++;
    return n;
}
static LONG WINAPI crash(EXCEPTION_POINTERS *e) {
    printf("FAIL: exception %08lX at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    ExitProcess(3);
}

// 3 of the 14 settings (x87_rounding, string_functions, culling), the player's own lines, and an old header line
static const char OLD_INI[] = "; The mod writes this file once with the defaults and never changes it. Delete it to get the defaults back.\r\n"
                              "[fixes]\r\nx87_rounding=0\r\n; my own note\r\nstring_functions=off\r\nmy_key=1\r\n\r\n[tuning]\r\nculling=strong\r\n"
                              "my_tuning=768\r\n";

int main(int argc, char **argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(crash);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 4) return printf("usage: loader_test <mode> <folder with dinput8.dll> <empire.retail.dll>\n"), 2;
    const char *mode = argv[1], *dir = argv[2];
    char dll[MAX_PATH], p[MAX_PATH];
    snprintf(dll, sizeof dll, "%s\\dinput8.dll", dir);
    int real = !strcmp(mode, "late") || !strcmp(mode, "normal"), ini = !strcmp(mode, "ini"), again = !strcmp(mode, "again");
    if (ini) {
        snprintf(p, sizeof p, "%s\\rome2fix.ini", dir);
        FILE *f = fopen(p, "wb");
        fwrite(OLD_INI, 1, sizeof OLD_INI - 1, f);
        fclose(f);
    }
    SetCurrentDirectoryA(dir);

    HMODULE me = NULL, game;
    if (!real) {
        game = LoadLibraryExA(argv[3], NULL, DONT_RESOLVE_DLL_REFERENCES);
        CHECK(game != NULL, "cannot map %s (%lu)", argv[3], GetLastError());
        me = LoadLibraryA(dll);
    } else {
        void *taken = VirtualAlloc((void *)0x10000000, 0x100000, MEM_RESERVE, PAGE_NOACCESS);   // the game DLL must be moved
        CHECK(taken != NULL, "the game DLL's preferred address is not free in this test");
        SetDllDirectoryA(dir);
        if (!strcmp(mode, "late")) me = LoadLibraryA(dll);
        game = LoadLibraryA(argv[3]);   // its start-up code runs here
        CHECK(game != NULL && game != (HMODULE)0x10000000, "the game DLL did not load (%lu)", GetLastError());
        if (!me) me = GetModuleHandleA("dinput8.dll");
    }
    CHECK(me != NULL, "dinput8.dll is not loaded (%lu)", GetLastError());
    if (failed) return 1;
    GetModuleFileNameA(me, p, sizeof p);
    CHECK(!_strnicmp(p, dir, strlen(dir)), "the wrong dinput8.dll was loaded: %s", p);

    const char *log = file(dir, "rome2fix.log");
    CHECK(strstr(log, "======== Rome 2 Engine Performance Fix v") && strstr(log, " - game started 20"), "no header line");
    if (ini || again) {
        CHECK(strstr(log, "STATUS: 6 of 8 fixes are on"), "STATUS with two fixes switched off");
        CHECK(strstr(log, "  OFF  FPS: x87 rounding (switched off in rome2fix.ini, or by its _off.txt file)") &&
                  strstr(log, "  OFF  Loading: string functions (switched off in rome2fix.ini, or by its _off.txt file)"), "the two OFF lines");
        CHECK(strstr(log, "  Culling: strong (optional; F8 panel or rome2fix.ini [tuning] culling=)"), "culling=strong was not read");
        CHECK(count(log, "rome2fix.ini: new setting added") == 11, "settings added (3 of 14 were in the file): %d", count(log, "rome2fix.ini: new setting added"));
    } else {
        if (strstr(dir, "\\beta"))   // the beta's UI Draw is a different compile: no cache there (notes/uicache.md)
            CHECK(strstr(log, "STATUS: 7 of 8 fixes are on") && strstr(log, "uic_draw is not in this game version's code") &&
                      strstr(log, "  OFF  FPS: battle UI (unit cards drawn from a cache) (does not fit this game version"), "the beta's STATUS: all but the UI cache");
        else
            CHECK(strstr(log, "STATUS: all 8 fixes are on"), "not every fix went in");
        CHECK(strstr(log, "  Culling: light (optional; F8 panel or rome2fix.ini [tuning] culling=)"), "culling is not light");
        CHECK(!strstr(log, "is not the known one"), "a site did not verify");
    }
    if (!strcmp(mode, "late"))
        CHECK(strstr(log, "was loaded before empire.retail.dll") && strstr(log, "empire.retail.dll is loading now - installing the fixes") &&
                  strstr(log, "plugins NOT loaded: another program loaded dinput8.dll before the game"), "the late install's lines");
    if (!failed) printf("%s", strstr(log, "STATUS:"));

    const char *cfg = file(dir, "rome2fix.ini");
    if (ini || again) {
        CHECK(strstr(cfg, "[fixes]\r\nx87_rounding=0\r\n; my own note\r\nstring_functions=off\r\nmy_key=1\r\n") && strstr(cfg, "culling=strong\r\nmy_tuning=768\r\n"),
              "the player's lines were changed:\n%s", cfg);
        CHECK(!strstr(cfg, "never changes it") && strstr(cfg, "adds the lines a newer version brings"), "the old header line was not replaced:\n%s", cfg);
        CHECK(count(cfg, "\nculling=") == 1 && count(cfg, "\nx87_rounding=") == 1 && count(cfg, "\nstring_functions=") == 1, "a setting the file had was added again");
        CHECK(strstr(cfg, "battle_ui_cache=1") && strstr(cfg, "[mod]") && strstr(cfg, "launcher=1") && strstr(cfg, "plugins=1"), "missing settings were not added:\n%s", cfg);
    } else
        CHECK(!strncmp(cfg, "; Rome 2 Engine Performance Fix settings.", 41) && strstr(cfg, "[fixes]\r\n; FPS\r\ntile_feedback_scan=1\r\n") && strstr(cfg, "culling=light\r\n"),
              "rome2fix.ini was not written with the defaults");
    CHECK(atoi(file(dir, "rome2fix_seen.txt")) >= 25, "rome2fix_seen.txt");

    // the exports: Windows' own six, passed on; the three other mods call
    static const char *const names[9] = {"DirectInput8Create", "DllCanUnloadNow", "DllGetClassObject", "DllRegisterServer", "DllUnregisterServer", "GetdfDIJoystick",
                                         "fgb_motion_vectors", "fgb_state", "fgb_d3d11_original"};
    for (int i = 0; i < 9; i++) CHECK(GetProcAddress(me, names[i]) != NULL, "export %s is missing", names[i]);
    const void *(WINAPI *joy)(void) = (void *)GetProcAddress(me, "GetdfDIJoystick");
    HRESULT(WINAPI *unload)(void) = (void *)GetProcAddress(me, "DllCanUnloadNow");
    HRESULT(WINAPI *create)(HINSTANCE, DWORD, const GUID *, void **, void *) = (void *)GetProcAddress(me, "DirectInput8Create");
    static const GUID IID_IDirectInput8W = {0xBF798031, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
    void *di = NULL;
    CHECK(joy && joy() != NULL, "GetdfDIJoystick is not passed on");
    CHECK(unload && (unload() == S_OK || unload() == S_FALSE), "DllCanUnloadNow is not passed on");
    CHECK(create && create(GetModuleHandleA(NULL), 0x0800, &IID_IDirectInput8W, &di, NULL) == S_OK && di, "DirectInput8Create is not passed on");

    // pinned: no number of FreeLibrary calls unloads it
    for (int i = 0; i < 64; i++) FreeLibrary(me);
    HMODULE still = NULL;
    CHECK(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)me, &still) && still == me, "the DLL was unloaded");

    // a second copy under another name stays out
    snprintf(p, sizeof p, "%s\\second_copy.dll", dir);
    CopyFileA(dll, p, FALSE);
    HMODULE two = LoadLibraryA(p);
    log = file(dir, "rome2fix.log");
    CHECK(two && two != me && strstr(log, "another copy is already running in this game") && count(log, "STATUS:") == 1 + again, "the second copy did not stay out");

    printf(failed ? "loader %s: %d FAILED\n" : "loader %s: ok\n", mode, failed);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), failed != 0);   // the game DLL's own exit code is not what is tested
}
