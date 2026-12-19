// dinput8.dll for Total War: ROME II (empire.retail.dll: Steam 69CE2041, "pantheon" beta 6AB978BD, GOG 6A564E92).
// empire.retail.dll imports DINPUT8.dll, so Windows loads this DLL with the game's DLL, before any of the game's own
// start-up code has run. The six functions Windows' own dinput8.dll exports are passed on to it; everything else here
// puts the fixes in, each from its own file, and writes rome2fix.log. Rebuilt on the Attila 7.7 design (Rome II 2.5).
#include "base.h"
#include "version.h"
#include "panel.h"
#include "heap.h"
#include <stdio.h>
#include <stdlib.h>

// ---- the parts (each file's notes/<part>.md says what it does and what it needs from here)
int frame_install(void), tilescan_install(void), round_install(void), sort_install(void), parsort_install(void);
int fileio_install(void), strfix_install(void), attrcache_install(void), soundguard_install(void), uicache_install(void);
int cull_install(void), menuver_install(void), diag_install(void), memwatch_install(void), script_install(void);
void sort_thread_exit(void), update_check(void), launcher_check(void), plugins_load(void);
extern int g_crash_logging, g_update_state;
extern volatile LONG g_partcull_on;
extern float g_partcull_px;

// ---- the D3D side: the game's renderer (gfx.c), the F8 panel (panel.c), the upscaling add-on (addon.c)
int gfx_install(void), addon_install(void);
void diag_log_open(void);   // diag.c: rome2fix.log, trimmed, with this start's header line

static int g_late;                        // installed from the DLL-load notification, not from DllMain

// ---- rome2fix.ini: written with these defaults when missing; the lines a newer version brings are added to an existing
// file (each with the comment lines right above it here, at the end of its section); otherwise only culling= changes
static const char INI[] =
    "; Rome 2 Engine Performance Fix settings. 1 = on, 0 = off. Restart the game after a change.\r\n"
    "; The mod writes this file with the defaults and adds the lines a newer version brings; otherwise it changes only\r\n"
    "; culling= (your pick in the F8 panel).\r\n"
    "; Delete it to get the defaults back.\r\n"
    "; (The older way still works too: an empty <name>_off.txt file in the game folder switches that fix off.)\r\n"
    "\r\n"
    "[fixes]\r\n"
    "; FPS\r\n"
    "tile_feedback_scan=1\r\n"
    "x87_rounding=1\r\n"
    "render_list_sorts=1\r\n"
    "parallel_sort=1\r\n"
    "; loading\r\n"
    "file_reading=1\r\n"
    "string_functions=1\r\n"
    "missing_file_cache=1\r\n"
    "; stability\r\n"
    "sound_crash_guard=1\r\n"
    "; FPS in battles: the unit cards shown from a cache, redrawn a few times a second and on input\r\n"
    "battle_ui_cache=1\r\n"
    "\r\n"
    "[mod]\r\n"
    "; which launcher Steam's Play button opens: 1 = Total War Mod Manager, 2 = CA's launcher\r\n"
    "launcher=1\r\n"
    "; copy a newer version from the Steam Workshop into the game folder at startup\r\n"
    "self_update=1\r\n"
    "; record crashes in rome2fix.log (EXCEPTION lines, a crash_*.dmp file for the first one)\r\n"
    "crash_logging=1\r\n"
    "; load other mods' DLLs from the plugins folder in the game folder (any name, e.g. plugins\\smoke.dll)\r\n"
    "plugins=1\r\n"
    "\r\n"
    "[tuning]\r\n"
    "; Culling: small parts of far-away soldiers (belts, quivers, bridles) are not drawn, for more fps in big battles:\r\n"
    "; off, light, normal or strong (also in the F8 panel, which saves its pick here)\r\n"
    "culling=light\r\n"
    "\r\n"
    "; The DLSS add-on has its own settings: FrameBridge\\settings.txt (F8 in game).\r\n";

// Header lines of older versions (they said the file is never changed), replaced by today's
static const char *const OLD_HEAD[][2] = {
    {"; The mod writes this file once with the defaults and never changes it. Delete it to get the defaults back.\r\n",
     "; The mod writes this file with the defaults and adds the lines a newer version brings; otherwise it changes only\r\n"
     "; culling= (your pick in the F8 panel). Delete it to get the defaults back.\r\n"},
    {"; The mod writes this file once with the defaults; after that it changes only culling= (your pick in the F8 panel).\r\n",
     "; The mod writes this file with the defaults and adds the lines a newer version brings; otherwise it changes only\r\n"
     "; culling= (your pick in the F8 panel).\r\n"}};

static const char *next_line(const char *p) {
    while (*p && *p != '\n') p++;
    return *p ? p + 1 : p;
}
static int is_section(const char *p, const char *sec, size_t n) { return p[0] == '[' && !_strnicmp(p + 1, sec, n) && p[n + 1] == ']'; }
static int is_key(const char *p, const char *key, size_t n) {
    if (_strnicmp(p, key, n)) return 0;
    for (p += n; *p == ' ' || *p == '\t'; p++) {}
    return *p == '=';
}
enum { INI_MAX = 65536 };
static int insert(char *buf, size_t *len, size_t at, const char *add, size_t n) {   // 0: does not fit
    if (*len + n >= INI_MAX) return 0;
    memmove(buf + at + n, buf + at, *len - at + 1);
    memcpy(buf + at, add, n);
    *len += n;
    return 1;
}

static wchar_t g_ini[MAX_PATH];
static void ini_open(void) {
    DWORD n = 0, w;
    _snwprintf(g_ini, MAX_PATH, L"%ls\\rome2fix.ini", g_dir);
    HANDLE f = CreateFileW(g_ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);   // only when missing
    if (f != INVALID_HANDLE_VALUE) {
        WriteFile(f, INI, sizeof INI - 1, &w, NULL);
        CloseHandle(f);
        return;
    }
    f = CreateFileW(g_ini, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char *buf = VirtualAlloc(NULL, INI_MAX, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    BOOL ok = buf && ReadFile(f, buf, INI_MAX - 1, &n, NULL) && n < INI_MAX - 1;   // a file this big is left alone
    CloseHandle(f);
    if (!ok) goto done;
    buf[n] = 0;
    size_t len = n;
    int changed = 0;
    for (unsigned r = 0; r < sizeof OLD_HEAD / sizeof OLD_HEAD[0]; r++) {
        char *at = strstr(buf, OLD_HEAD[r][0]);
        size_t a = strlen(OLD_HEAD[r][0]), b = strlen(OLD_HEAD[r][1]);
        if (!at || len - a + b >= INI_MAX) continue;
        memmove(at + b, at + a, len - (size_t)(at - buf) - a + 1);
        memcpy(at, OLD_HEAD[r][1], b);
        len = len - a + b;
        changed = 1;
    }
    // shortcut: the header replacements match Windows line ends only (as the mod and Notepad write them); a file with
    // bare \n ones still gets its missing lines
    char sec[32] = "";
    const char *comment = NULL;   // the first of the comment lines right above the current line of the defaults
    for (const char *d = INI; *d; d = next_line(d)) {
        const char *e = next_line(d), *eq = memchr(d, '=', (size_t)(e - d));
        if (*d == ';') {
            if (!comment) comment = d;
            continue;
        }
        if (*d == '[') {
            const char *c = memchr(d, ']', (size_t)(e - d));
            size_t sn = c ? (size_t)(c - d - 1) : 0;
            if (sn < sizeof sec) memcpy(sec, d + 1, sn), sec[sn] = 0;
        } else if (eq && sec[0]) {
            size_t sn = strlen(sec), kn = (size_t)(eq - d);
            const char *s0 = NULL, *s1 = buf + len, *last = NULL;   // the section in the file: after its header, the next header
            for (const char *p = buf; *p; p = next_line(p)) {
                if (s0 && *p == '[') { s1 = p; break; }
                if (!s0 && is_section(p, sec, sn)) s0 = next_line(p);
            }
            int have = 0;
            for (const char *p = s0; p && p < s1 && !have; p = next_line(p)) have = is_key(p, d, kn);
            if (!have) {
                for (const char *p = s0; p && p < s1; p = next_line(p))
                    if (*p != '\r' && *p != '\n' && *p != ';') last = next_line(p);   // after the section's last key line
                const char *from = comment ? comment : d;
                size_t at = s0 ? (size_t)((last ? last : s0) - buf) : len;
                if (at && buf[at - 1] != '\n' && insert(buf, &len, at, "\r\n", 2)) at += 2, changed = 1;   // a last line without its line end
                if (!s0) {
                    char head[40];
                    int hn = _snprintf(head, sizeof head, "%s[%s]\r\n", len ? "\r\n" : "", sec);
                    if (!insert(buf, &len, at, head, (size_t)hn)) break;
                    at += (size_t)hn;
                    changed = 1;
                }
                if (insert(buf, &len, at, from, (size_t)(e - from))) {
                    changed = 1;
                    say("rome2fix.ini: new setting added, [%s] %.*s", sec, (int)kn, d);
                }
            }
        }
        comment = NULL;
    }
    if (changed) {   // written beside it first, then put in its place: the old file stays whole if writing fails
        wchar_t tmp[MAX_PATH + 8];
        _snwprintf(tmp, MAX_PATH + 8, L"%ls.new", g_ini);
        f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            ok = WriteFile(f, buf, (DWORD)len, &w, NULL) && w == len;
            CloseHandle(f);
            if (!ok || !MoveFileExW(tmp, g_ini, MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp);
        }
    }
done:
    if (buf) VirtualFree(buf, 0, MEM_RELEASE);
}

// ---- Culling: off / light / normal / strong, from rome2fix.ini [tuning] culling=; the F8 panel's pick is saved there
static const wchar_t *const CULL[4] = {L"off", L"light", L"normal", L"strong"};
static int g_culling, g_cull_ok;
static void culling_choose(int c) {
    g_culling = c >= 0 && c < 4 ? c : 0;
    if (g_culling) g_partcull_px = g_panel_cull_px[g_culling];
    InterlockedExchange(&g_partcull_on, g_culling > 0);
}
void culling_pick(int c) {   // from the F8 panel: applied now and saved
    culling_choose(c);
    WritePrivateProfileStringW(L"tuning", L"culling", CULL[g_culling], g_ini);
    say("culling: %ls (picked in the F8 panel, saved in rome2fix.ini)", CULL[g_culling]);
}

// ---- a fix's switch: <key>=0 / off / false / no in [fixes] of rome2fix.ini, or the older <name>_off.txt in the game folder
enum { SWITCHED_OFF = -1, INACTIVE, ON, PARTLY };
static int off(const wchar_t *key, const wchar_t *file, const char *name, const char *then) {
    if (ini_int(L"fixes", key, 1) && !in_game_dir(file)) return 0;
    say("%s switched off (rome2fix.ini or %ls) - %s", name, file, then);
    return 1;
}
static int fix(const wchar_t *key, const wchar_t *file, const char *name, const char *then, int (*install)(void)) {
    int r = off(key, file, name, then) ? SWITCHED_OFF : install();
    return r == 2 ? PARTLY : r > 0 ? ON : r < 0 ? SWITCHED_OFF : INACTIVE;
}

// Everything that changes the game, once empire.retail.dll is in memory and before its own start-up code runs.
static void install(HMODULE game) {
    static int done;
    if (done) return;
    done = 1;
    game_is(game);
    ini_open();
    g_crash_logging = ini_int(L"mod", L"crash_logging", 1) != 0;
    diag_install();   // version, game build, system, settings, mods; crash records
    if (g_crash_logging) memwatch_install();   // failed file maps / allocations and low address space logged
    if (ini_int(L"mod", L"self_update", 1)) update_check();   // a newer Workshop copy replaces this DLL for the next start
    else say("self-update off (self_update=0 in rome2fix.ini)");
    launcher_check();   // Steam's Play button opens Total War Mod Manager; launcher=2 in rome2fix.ini: CA's, left alone
    {   // the panel's pop-ups: a newer version was installed; What's new on the first start of this one
        wchar_t seen[MAX_PATH];
        char v[16] = "";
        DWORD n = 0;
        _snwprintf(seen, MAX_PATH, L"%ls\\rome2fix_seen.txt", g_dir);
        HANDLE f = CreateFileW(seen, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
        panel_update(g_update_state);
        if (f != INVALID_HANDLE_VALUE && ReadFile(f, v, sizeof v - 1, &n, NULL) && atoi(v) != MOD_VERSION_NUM) {
            panel_whatsnew();
            n = (DWORD)_snprintf(v, sizeof v, "%d\n", MOD_VERSION_NUM);
            if (SetFilePointer(f, 0, NULL, FILE_BEGIN) == 0 && SetEndOfFile(f)) WriteFile(f, v, n, &n, NULL);
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    // The game's dlmalloc has been used = its start-up code has run = this DLL came into a running game (it was not
    // loaded with the game's DLL): its code is being executed by other threads and is left alone.
    if (heap_game_started()) {
        say("the game was already running when this DLL was loaded: nothing in it is changed (dinput8.dll must load with the game)");
        return;
    }
    // heap_install() (the pools, heap.c) is not called: never run in a Rome II game, and 2.4.1's release had no heap part
    // (heapfix_on.txt worked in the profiling build only). heap.c is linked for heap_game_started() above.

    enum { TILE, X87, SORTS, FILES, STRINGS, MISSING, SOUND, UI, ROWS };
    static const char *const row[ROWS] = {
        "FPS: tile feedback scan", "FPS: x87 rounding", "FPS: render-list sorts", "Loading: file reading", "Loading: string functions",
        "Loading: missing-file cache", "Stability: sound crash guard (huge battles)", "FPS: battle UI (unit cards drawn from a cache)"};
    int st[ROWS];
    wchar_t v[16];
    int frame = frame_install();   // the main loop's per-frame point: the x87 fix's checks, the UI cache, the script extender, fps_log.csv
    st[TILE] = fix(L"tile_feedback_scan", L"tilescan_off.txt", "tile feedback scan", "not installed", tilescan_install);
    if (frame) script_install();   // the Lua script extender: only with a lua_ext folder in the game folder
    // Culling and the UI cache before the x87 fix: it patches rounding blocks inside code these two check byte for byte
    if (in_game_dir(L"partcull_off.txt")) say("culling not installed (partcull_off.txt)");
    else g_cull_ok = cull_install() > 0;
    if (g_cull_ok) {
        ini_text(L"tuning", L"culling", L"light", v, 16);
        int c = v[0] >= L'0' && v[0] <= L'3' && !v[1] ? v[0] - L'0' : 0;
        for (int i = 1; i < 4; i++)
            if (!_wcsicmp(v, CULL[i])) c = i;
        culling_choose(c);
    }
    panel_culling(g_culling, g_cull_ok);
    st[FILES] = fix(L"file_reading", L"fileio_off.txt", "file I/O fix", "not installed", fileio_install);   // before the missing-file cache: its open hook passes on to this one
    st[STRINGS] = fix(L"string_functions", L"strfix_off.txt", "string functions", "not replaced", strfix_install);
    st[MISSING] = fix(L"missing_file_cache", L"attrcache_off.txt", "missing-file cache", "not installed", attrcache_install);
    st[SOUND] = fix(L"sound_crash_guard", L"soundguard_off.txt", "sound crash guard", "not installed", soundguard_install);
    st[SORTS] = fix(L"render_list_sorts", L"sortfix_off.txt", "render-list sorts", "not replaced", sort_install);
    if (st[SORTS] == ON || st[SORTS] == PARTLY) fix(L"parallel_sort", L"parsort_off.txt", "soldier draw lists on several threads", "sorted on one thread, as before", parsort_install);

    // The D3D side, all on the game's own renderer code. The panel first: the add-on wraps the game's present after it,
    // so its part runs outside the panel's and the panel is drawn into the frame before the frame goes to the helper.
    // The add-on checks for itself (FrameBridge\helper64.exe, addon=off).
    if (!gfx_install()) st[UI] = INACTIVE, say("the game's renderer is not the known code: no F8 panel, upscaling add-on or battle UI cache");
    else {
        // the UI cache wraps the renderer's draw methods (gfx), and must check Draw's code before the x87 fix rewrites it
        if (frame) st[UI] = fix(L"battle_ui_cache", L"uicache_off.txt", "battle UI cache", "the unit cards are drawn every frame, as the game does", uicache_install);
        else st[UI] = INACTIVE, say("battle UI cache not installed (needs the frame hook)");
        panel_install();
        addon_install();
    }
    menuver_install();   // the main menu: this mod's version under the game's

    // The x87 fix last of the code changes: it rewrites ~1,200 small blocks all over the game's code, and every other
    // part has by now checked the code it relies on as the game file has it (site() checks once). Its guard runs once a frame.
    if (frame) st[X87] = fix(L"x87_rounding", L"x87fix_off.txt", "x87 rounding fix", "not installed", round_install);
    else st[X87] = INACTIVE, say("x87 fix not installed (needs the frame hook)");

    int on = 0;
    for (int i = 0; i < ROWS; i++) on += st[i] == ON;
    if (on == ROWS) say("STATUS: all %d fixes are on", ROWS);
    else say("STATUS: %d of %d fixes are on", on, ROWS);
    for (int i = 0; i < ROWS; i++)
        say("  %-4s %s%s", st[i] == ON ? "on" : st[i] == PARTLY ? "part" : "OFF", row[i],
            st[i] == SWITCHED_OFF ? " (switched off in rome2fix.ini, or by its _off.txt file)"
            : st[i] == PARTLY ? " (only part of it fits this game version)"
            : st[i] == INACTIVE ? " (does not fit this game version, so it stays off; details above)" : "");
    say("  Culling: %ls%s", g_cull_ok ? CULL[g_culling] : L"not available", g_cull_ok ? " (optional; F8 panel or rome2fix.ini [tuning] culling=)" : "");

    // other mods' DLLs from <game>\plugins, after every fix is in
    if (!ini_int(L"mod", L"plugins", 1)) say("plugins off (plugins=0 in rome2fix.ini)");
    else if (g_late)   // Windows refuses LoadLibrary inside the DLL-load notification (error 1168)
        say("plugins NOT loaded: another program loaded dinput8.dll before the game, and Windows allows no DLL loading at that point - "
            "this game start runs without the plugins folder");
    else plugins_load();
}

// ---- the six exports of Windows' own dinput8.dll (loaded on first use, never inside DllMain)
static FARPROC real(const char *name) {
    static HMODULE m;
    wchar_t path[MAX_PATH];
    UINT n = m ? 0 : GetSystemDirectoryW(path, MAX_PATH - 14);   // SysWOW64 for this 32-bit game
    if (n && n < MAX_PATH - 14) wcscpy(path + n, L"\\dinput8.dll"), m = LoadLibraryW(path);
    return m ? GetProcAddress(m, name) : NULL;
}
HRESULT WINAPI stub_DirectInput8Create(HINSTANCE h, DWORD v, REFIID r, LPVOID *o, LPUNKNOWN u) {
    HRESULT(WINAPI *f)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN) = (void *)real("DirectInput8Create");
    return f ? f(h, v, r, o, u) : E_FAIL;
}
HRESULT WINAPI stub_DllCanUnloadNow(void) {
    HRESULT(WINAPI *f)(void) = (void *)real("DllCanUnloadNow");
    return f ? f() : S_FALSE;
}
HRESULT WINAPI stub_DllGetClassObject(REFCLSID c, REFIID r, LPVOID *o) {
    HRESULT(WINAPI *f)(REFCLSID, REFIID, LPVOID *) = (void *)real("DllGetClassObject");
    return f ? f(c, r, o) : E_FAIL;
}
HRESULT WINAPI stub_DllRegisterServer(void) {
    HRESULT(WINAPI *f)(void) = (void *)real("DllRegisterServer");
    return f ? f() : E_FAIL;
}
HRESULT WINAPI stub_DllUnregisterServer(void) {
    HRESULT(WINAPI *f)(void) = (void *)real("DllUnregisterServer");
    return f ? f() : E_FAIL;
}
const void *WINAPI stub_GetdfDIJoystick(void) {
    const void *(WINAPI *f)(void) = (void *)real("GetdfDIJoystick");
    return f ? f() : NULL;
}

// Another program in the process (an overlay, another hook DLL) can load dinput8.dll before the game loads
// empire.retail.dll, and Windows then never runs this DllMain again: so wait for the game's DLL and install when it is
// mapped, which is still before its own start-up code runs.
typedef struct { USHORT Length, MaximumLength; PWSTR Buffer; } NOTIF_STR;
typedef struct { ULONG Flags; const NOTIF_STR *FullDllName, *BaseDllName; PVOID DllBase; ULONG SizeOfImage; } NOTIF_DATA;
static VOID CALLBACK on_dll_loaded(ULONG reason, const NOTIF_DATA *d, PVOID context) {
    static const wchar_t want[] = L"empire.retail.dll";
    (void)context;
    if (reason != 1 || !d || !d->BaseDllName || d->BaseDllName->Length != sizeof want - sizeof(wchar_t) ||
        _wcsnicmp(d->BaseDllName->Buffer, want, sizeof want / sizeof(wchar_t) - 1) != 0)
        return;
    say("empire.retail.dll is loading now - installing the fixes");
    g_late = 1;
    install(d->DllBase);
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_THREAD_DETACH) heap_thread_exit(), sort_thread_exit();   // its cached blocks go back; its sort scratch is freed
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    wchar_t *slash = GetModuleFileNameW(self, g_dir, MAX_PATH) < MAX_PATH - 40 ? wcsrchr(g_dir, L'\\') : NULL;   // room for the names put behind it
    if (slash) *slash = 0;
    else g_dir[0] = 0;
    // One engine fix per game: a second copy (another dinput8.dll, one in plugins\, one under another name) would
    // patch the game twice. The first holds Local\Rome2EngineFix_<pid> while the game runs (other mods may open it to
    // see that the fix is there); a later copy finds it and stays out.
    wchar_t name[64], me[MAX_PATH] = L"";
    _snwprintf(name, 64, L"Local\\Rome2EngineFix_%lu", GetCurrentProcessId());
    HANDLE one = CreateMutexW(NULL, FALSE, name);
    int second = one && GetLastError() == ERROR_ALREADY_EXISTS;
    if (g_dir[0] && !second) diag_log_open();
    else if (g_dir[0]) {
        _snwprintf(me, MAX_PATH, L"%ls\\rome2fix.log", g_dir);
        g_log = CreateFileW(me, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS, 0, NULL);
    }
    if (second) {
        char shown[3 * MAX_PATH] = "";   // the path as UTF-8: the C library's %ls stops at a letter outside its code page
        GetModuleFileNameW(self, me, MAX_PATH);
        WideCharToMultiByte(CP_UTF8, 0, me, -1, shown, sizeof shown, NULL, NULL);
        say("Rome 2 Engine Performance Fix " MOD_VERSION_STR ": another copy is already running in this game (%ls) - this one (%s) stays out; only one "
            "engine fix should be installed", name, shown);
        CloseHandle(one);
        DisableThreadLibraryCalls(self);
        return TRUE;   // the dinput8 exports still pass on to Windows' own DLL
    }
    // Pinned until the process ends: the crash handler, the DLL-load notification, the threads and the jumps into this
    // DLL stay in place that long (some game exits unload it while the process still runs).
    HMODULE pinned;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)(void *)self, &pinned))
        say("could not pin this DLL in memory (error %lu): a game exit that unloads it early may crash", GetLastError());
    HMODULE game = GetModuleHandleW(L"empire.retail.dll");
    LONG(NTAPI *notify)(ULONG, VOID(CALLBACK *)(ULONG, const NOTIF_DATA *, PVOID), PVOID, PVOID *) =
        (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification");
    PVOID cookie;
    if (game) install(game);
    else if (notify && notify(0, on_dll_loaded, NULL, &cookie) == 0)
        say("dinput8.dll was loaded before empire.retail.dll (by another program or DLL) - the fixes install when the game loads it");
    else say("dinput8.dll was loaded without the game's empire.retail.dll and cannot wait for it: nothing is installed");
    return TRUE;
}
