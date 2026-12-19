// diag.c with the real game DLL mapped: the log's trimming and header, the start-up lines, crash records for faults of
// every kind (in the game's own code: its page-touch function run on a failed map, the crash a failed pack map would
// give at empire+0x11AA70), the minidump, the limits (8 records, one more for the fatal one, none twice), and the freeze
// watchdog, which the game's own state-change function keeps quiet during a load, and the game's crash reporter on the
// main thread's stack keeps quiet after a crash. Every line of every log must be one of the formats Rome II 2.4.1 writes.
// Each case is a child process of this program (the handlers, the one dump and the command line are per process); the
// 25 s watchdog cases run side by side. usage: diag_test <empire.retail.dll>
#include "t.h"
#include "../src/diag.sites.h"
#include "version.h"
#include <shellapi.h>

int diag_install(void);
void diag_log_open(void);
extern int g_crash_logging;
volatile LONG g_frames;        // stands in for frame.c's count
volatile DWORD g_frame_tick;   // and frame.c's time of the last frame
static void frame(void) { g_frame_tick = GetTickCount(), g_frames++; }   // the main loop finishes a frame

__declspec(dllexport) int __cdecl diag_test_named(void) { return 1; }   // an export table: records call this exe's code by its name

// ---- deliberate faults, and getting back from them
DWORD g_safe[6];
static volatile int g_pass;   // 1: this program does not handle the next fault
__attribute__((naked, noinline, returns_twice)) static int guarded(void) {   // 0 now; 1 when a fault after it was caught
    __asm__("movl %ebx, _g_safe\n movl %esi, _g_safe+4\n movl %edi, _g_safe+8\n movl %ebp, _g_safe+12\n leal 4(%esp), %eax\n movl %eax, _g_safe+16\n"
            "movl (%esp), %eax\n movl %eax, _g_safe+20\n xorl %eax, %eax\n ret\n");
}
static void WINAPI overflow_done(void) { ExitThread(0); }
static LONG CALLBACK recover(EXCEPTION_POINTERS *e) {   // added after diag's handler, as the game's own handling comes after it
    CONTEXT *c = e->ContextRecord;
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_STACK_OVERFLOW) {   // the thread ends, from the top of its stack
        c->Esp = (DWORD)(uintptr_t)((NT_TIB *)NtCurrentTeb())->StackBase - 256;
        c->Eip = (DWORD)(uintptr_t)overflow_done;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (g_pass || (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO)) return EXCEPTION_CONTINUE_SEARCH;
    c->Ebx = g_safe[0], c->Esi = g_safe[1], c->Edi = g_safe[2], c->Ebp = g_safe[3], c->Esp = g_safe[4], c->Eip = g_safe[5], c->Eax = 1;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static LONG WINAPI quiet(EXCEPTION_POINTERS *e) { (void)e; return EXCEPTION_EXECUTE_HANDLER; }   // a fatal fault ends the child without a Windows box

static __attribute__((noinline)) void write_0(void) { __asm__ volatile("movl $1, 0" ::: "memory"); }
static __attribute__((noinline)) void bad_code(void) { __asm__ volatile("ud2"); }
static __attribute__((noinline)) void divide_by_0(void) { __asm__ volatile("xorl %%edx, %%edx\n xorl %%ecx, %%ecx\n idivl %%ecx" ::: "eax", "ecx", "edx"); }
static __attribute__((noinline)) int deep(volatile int n) {
    volatile char pad[200];
    pad[0] = (char)n;
    return n < 0 ? 0 : deep(n + 1) + pad[0];   // never: n only grows
}
static DWORD WINAPI overflow_thread(LPVOID x) { (void)x; return (DWORD)deep(0); }

// ---- the game's own code
static void(__cdecl *g_mark)(int, float);                // FUN_10119b30: the main loop calls it around every state change
static void(__cdecl *g_touch)(const void *, unsigned);   // FUN_1011aa50: reads a byte of every page of a file view
static uint8_t *g_reporter;                              // FUN_100db7d0: the game's crash handler calls Windows Error Reporting there
// The main thread as it is inside that call: the call's return address is on its stack for as long as Windows takes.
static __attribute__((noinline)) void in_crash_reporter(DWORD ms) {
    volatile DWORD return_address = (DWORD)(uintptr_t)g_reporter + 0xCC;
    Sleep(ms);
    CHECK(return_address != 0, "the return address");
}
static volatile LONG *g_mark_value;

// ---- files
static wchar_t g_tmp[MAX_PATH], g_self[MAX_PATH], g_dll[MAX_PATH];
static void in(const wchar_t *what, const wchar_t *name, wchar_t *path) { _snwprintf(path, MAX_PATH, L"%ls%ls\\%ls", g_tmp, what, name); }
static void file(const wchar_t *what, const wchar_t *name, const void *bytes, size_t n) {
    wchar_t p[MAX_PATH];
    in(what, name, p);
    HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD w;
    CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, bytes, (DWORD)n, &w, NULL), "could not write %ls", p);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}
static void folder(const wchar_t *what, int scripts) {   // a game folder of its own, which is the child's %APPDATA% too
    static const wchar_t *const sub[] = {L"", L"The Creative Assembly", L"The Creative Assembly\\Rome2", L"The Creative Assembly\\Rome2\\scripts"};
    wchar_t p[MAX_PATH];
    for (int i = 0; i < (scripts ? 4 : 1); i++) in(what, sub[i], p), CreateDirectoryW(p, NULL);
}
static void wipe(const wchar_t *dir) {
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    _snwprintf(p, MAX_PATH, L"%ls\\*", dir);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) wipe(p);
            else DeleteFileW(p);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}
static int dumps(const wchar_t *what, wchar_t *newest) {
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    int n = 0;
    in(what, L"crash_*.dmp", p);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do if (!n++ || wcscmp(fd.cFileName, newest) > 0) wcscpy(newest, fd.cFileName); while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}
static char *log_of(const wchar_t *what) {
    static char text[1 << 21];
    wchar_t p[MAX_PATH];
    in(what, L"rome2fix.log", p);
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD n = 0;
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, text, sizeof text - 1, &n, NULL), CloseHandle(f);
    text[n] = 0;
    return text;
}
// with this program's file name in it: what a record calls this exe's code (it has an export table)
static const char *mine(const char *fmt) {
    static char text[8][160], name[64];
    static unsigned k;
    const wchar_t *base = wcsrchr(g_self, L'\\');
    _snprintf(name, sizeof name - 1, "%ls", base ? base + 1 : g_self);
    _snprintf(text[++k & 7], 159, fmt, name);
    return text[k & 7];
}
static int count(const char *text, const char *what) {
    int n = 0;
    for (const char *s = text; (s = strstr(s, what)) != NULL; s++) n++;
    return n;
}

// ---- every line Rome II 2.4.1 writes in these cases. In a pattern: \1 digits, \2 hex digits (upper case), \3 a run
// without a space, \4 anything. Lines that went through say() end with \r, a record's own lines do not.
#define TS "[\1:\1:\1.\1] "
static const char *const g_formats[] = {
    TS "Rome 2 Engine Performance Fix v" MOD_VERSION_STR " loaded into \4\r",
    TS "game: empire.retail.dll build \2, image \1 bytes, loaded at \2; Rome2.exe large-address-aware: \3\r",
    TS "Game version: normal Steam version (2026-09-17) - supported\r",
    TS "Game version: \"pantheon\" beta (2026-10-01) - supported\r",
    TS "Game version: GOG version - supported\r",
    TS "system: Windows \1.\1 build \1; \4, \1 logical CPUs; RAM \1 MB; address space \1 MB\r",
    TS "GPU: \4, driver \4, \1 MB\r",
    TS "display: \1x\1 at \1 Hz (main screen, desktop)\r",
    TS "memory: RAM \1 of \1 MB free, commit (RAM + page file) \1 of \1 MB free\r",
    TS "memory: RAM \1 of \1 MB free, commit (RAM + page file) \1 of \1 MB free; laptop ON BATTERY (slower)\r",
    TS "memory: RAM \1 of \1 MB free, commit (RAM + page file) \1 of \1 MB free; laptop plugged in\r",
    TS "preferences: number_of_threads \3, explicit_thread_affinity \3, gfx_video_memory \3, \3x\3, fullscreen \3, vsync \3\r",
    TS "preferences: preferences.script.txt not found or empty\r",
    TS "mods on: 0\r",
    TS "mods on: \1 - \4\r",
    TS "game drive: \1 of \1 GB free\r",
    TS "other hook DLLs in the game folder: \4\r",
    TS "crash logging off (crash_logging=0 in rome2fix.ini)\r",
    TS "crash logging on: exceptions are recorded here as EXCEPTION lines, the first one with a crash_*.dmp file (the newest 3 kept); a main thread stuck for "
      "20 s is logged as FREEZE?\r",
    TS "EXCEPTION \1: 0x\2 \4 at \3, main thread \1 (first chance: the game may still handle it)",
    TS "EXCEPTION \1: 0x\2 \4 at \3, worker thread \1 (first chance: the game may still handle it)",
    "  -> inside this mod (please report it). If the game closed or froze right now, this is why; if it kept running, it recovered.",
    "  -> in the game's own code, not in this mod. If the game closed or froze right now, this is why; if it kept running, it recovered.",
    "  -> not in this mod, in \4. If the game closed or froze right now, this is why; if it kept running, it recovered.",
    "  game running \1 min \1 s",
    "  game running \1 min \1 s, \1 frames, last frame about \1 s ago",
    "  read of address \2", "  write to address \2", "  execute at address \2",
    "  address space: \1 MB free, largest free block \1 MB",
    "  address space: \1 MB free, largest free block \1 MB - VERY LOW: likely out of memory space (32-bit game, 4 GB at most)",
    "  eax=\2 ebx=\2 ecx=\2 edx=\2 esi=\2 edi=\2 ebp=\2 esp=\2",
    "  stack:\4",
    "  stack used \1 KB; module-pointing values:\4",
    "  outside the loop (from \1 KB below the stack top, outward):\4",
    "  (record \1)",
    "  modules not from Windows: \4",
    "  crash dump: crash_\1_\1.dmp (\1 KB) in the game folder - please attach it to a crash report",
    "  crash dump: could not be written (crash_\1_\1.dmp)",
    "  crash dump: not written (dbghelp.dll not available)",
    "  crash dump: not written (it did not finish in 5 s)",
    "  crash dump: skipped (the crash is in Windows' memory manager)",
    "  crash dump: skipped (it happened while Windows was loading a DLL)",
    TS "FREEZE? the main thread has finished no frame for 20 s (a long loading screen can do this too; if the game froze, this is where)",
    "  at \3",
    "[watchdog] main thread finished a frame again after \1 s",
};
static int like(const char *p, const char *s, const char *end) {
    for (; *p; p++) {
        if ((unsigned char)*p > 4) {
            if (s == end || *s++ != *p) return 0;
            continue;
        }
        const char *e = s;   // a wildcard: as far as its kind of character goes, then every length up to that
        while (e < end && (*p == 1 ? *e >= '0' && *e <= '9' : *p == 2 ? (*e >= '0' && *e <= '9') || (*e >= 'A' && *e <= 'F') : *p == 3 ? *e != ' ' : 1)) e++;
        for (const char *t = *p == 4 ? s : s + 1; t <= e; t++)
            if (like(p + 1, t, end)) return 1;
        return 0;
    }
    return s == end;
}
// Every line of a log is one of the formats; the addresses in a list are "module+0xOFFSET", and the list of modules
// that fill an overflowed stack is "module count" pairs.
static void formats(const wchar_t *what, const char *text) {
    for (const char *s = text, *e; *s; s = e + 1) {
        if (!(e = strchr(s, '\n'))) { CHECK(0, "%ls: the log does not end with a line end: %s", what, s); break; }
        unsigned i = 0, n = sizeof g_formats / sizeof *g_formats;
        while (i < n && !like(g_formats[i], s, e)) i++;
        CHECK(i < n, "%ls: a line in no known format: %.*s", what, (int)(e - s), s);
        int pairs = !strncmp(s, "  stack used", 12);
        const char *list = !strncmp(s, "  stack:", 8) || !strncmp(s, "  outside the loop", 18) || pairs ? (const char *)memchr(s, pairs ? ';' : ':', (size_t)(e - s)) : NULL;
        if (pairs && list) list = memchr(list, ':', (size_t)(e - list));
        for (int k = 0; list && ++list < e; k++) {   // list: the ':' or the last character of an entry; behind it " entry"
            const char *tok = list + 1;
            CHECK(*list == ' ' && tok < e && *tok != ' ', "%ls: a list not of single-spaced entries: %.*s", what, (int)(e - s), s);
            for (list = tok; list + 1 < e && list[1] != ' ';) list++;
            CHECK(pairs ? like(k & 1 ? "\1" : "\3", tok, list + 1) : like("\3+0x\2", tok, list + 1) && !memchr(tok, ',', (size_t)(list + 1 - tok)), "%ls: list entry %.*s in: %.*s",
                  what, (int)(list + 1 - tok), tok, (int)(e - s), s);
        }
    }
}

// ---- a child: one case in a folder of its own
static HANDLE start(const wchar_t *what, const wchar_t *tail) {
    wchar_t cmd[4 * MAX_PATH];
    _snwprintf(cmd, 4 * MAX_PATH, L"\"%ls\" \"%ls\" %ls \"%ls%ls\" %ls", g_self, g_dll, what, g_tmp, what, tail);
    STARTUPINFOW si = {.cb = sizeof si};
    PROCESS_INFORMATION pi = {0};
    CHECK(CreateProcessW(g_self, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi), "could not start the %ls case", what);
    if (pi.hThread) CloseHandle(pi.hThread);
    return pi.hProcess;
}
static DWORD finish(HANDLE child, DWORD ms) {
    DWORD code = 0xDEAD;
    if (!child) return code;
    if (WaitForSingleObject(child, ms) != WAIT_OBJECT_0) TerminateProcess(child, 0xDEAD), WaitForSingleObject(child, 5000);
    GetExitCodeProcess(child, &code);
    CloseHandle(child);
    return code;
}
static void one_fault(void) {
    if (!guarded()) write_0();
}

static int child(const wchar_t *what, const wchar_t *dir) {
    wchar_t p[MAX_PATH];
    wcsncpy(g_dir, dir, MAX_PATH - 1);
    _snwprintf(p, MAX_PATH, L"%ls\\rome2fix.log", g_dir);
    g_log = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS, 0, NULL);
    SetEnvironmentVariableW(L"APPDATA", dir);
    HANDLE th;
    if (!wcscmp(what, L"crash")) {
        CHECK(diag_install() == 1, "diag_install with crash logging on");
        AddVectoredExceptionHandler(0, recover);
        for (int i = 0; i < 3; i++) frame();
        th = CreateThread(NULL, 256 << 10, overflow_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);   // 1: a runaway recursion, on a thread with no stack left
        WaitForSingleObject(th, INFINITE);
        if (!guarded()) g_touch(NULL, 4096);          // 2: the game's own code reads a view that was not mapped
        g_pass = 1;
        const char *volatile bad = (const char *)1;
        CHECK(lstrlenA(bad) == 0, "lstrlenA of a bad pointer");   // 3: in a Windows DLL, which handles it itself
        g_pass = 0;
        if (!guarded()) ((void (*)(void))0x10)();     // 4: a call of an address that is no code
        if (!guarded()) bad_code();                   // 5
        if (!guarded()) divide_by_0();                // 6
        for (int i = 0; i < 4; i++) one_fault();      // 7, 8, and two that are not recorded
    } else if (!wcscmp(what, L"freeze") || !wcscmp(what, L"loading") || !wcscmp(what, L"report")) {
        CHECK(diag_install() == 1, "diag_install with crash logging on");
        AddVectoredExceptionHandler(0, recover);
        g_mark(0, 8.0f);   // the game's first load is over
        for (int i = 0; i < 5; i++) frame();
        Sleep(2500);
        if (what[0] == L'f') Sleep(22000);            // no frame for 22 s, and nothing that explains it
        if (what[0] == L'l') {                        // 25 s without a frame: 13 s of them a load, as the game's main loop marks one
            g_mark(10000, 0.0f);
            Sleep(13000);
            g_mark(0, 8.0f);
            Sleep(12000);
        }
        if (what[0] == L'r') in_crash_reporter(22000);   // the game has crashed: its handler waits for Windows Error Reporting
        frame();
        Sleep(2500);
    } else if (!wcscmp(what, L"ntdll")) {   // the first record is a fault inside ntdll: nothing that takes the heap's lock
        size_t(__cdecl *len)(const char *) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "strlen");
        CHECK(diag_install() == 1 && len, "diag_install with crash logging on");
        AddVectoredExceptionHandler(0, recover);
        if (!guarded()) len((const char *)1);
    } else if (!wcscmp(what, L"loader")) {   // the first record with this thread holding the loader's lock: no dump
        LONG(NTAPI *lock)(ULONG, ULONG *, void **) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrLockLoaderLock");
        LONG(NTAPI *unlock)(ULONG, void *) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrUnlockLoaderLock");
        void *cookie = NULL;
        CHECK(diag_install() == 1 && lock && unlock, "diag_install with crash logging on");
        AddVectoredExceptionHandler(0, recover);
        CHECK(lock(0, NULL, &cookie) == 0, "the loader's lock was not taken");
        one_fault();
        unlock(0, cookie);
    } else if (!wcscmp(what, L"fatal1") || !wcscmp(what, L"fatal9")) {
        SetUnhandledExceptionFilter(quiet);   // diag's filter passes on to this one
        CHECK(diag_install() == 1, "diag_install with crash logging on");
        AddVectoredExceptionHandler(0, recover);
        for (int i = 0; what[5] == L'9' && i < 10; i++) one_fault();   // 10 faults the program gets over: 8 records
        if (t_failed) return 1;
        g_pass = 1;
        write_0();   // nothing handles this one: the process ends here
        return 1;
    } else {   // "off" (no crash logging, an empty game folder), "mods1" and "mods2" (the launcher's mod list): start-up lines only
        g_crash_logging = 0;
        CHECK(diag_install() == 0, "diag_install with crash logging off");
        AddVectoredExceptionHandler(0, recover);
        one_fault();
    }
    return t_failed != 0;
}

// ---- rome2fix.log at start: kept as it is up to 1 MB; past that the newest game starts that fit in 256 KB; a header
static void log_open_cases(void) {
    wchar_t dir[MAX_PATH], p[MAX_PATH];
    HANDLE was = g_log;
    char *text;
    wcscpy(dir, g_tmp), wcscat(dir, L"logopen"), wcscpy(g_dir, dir);
    CreateDirectoryW(dir, NULL);
    _snwprintf(p, MAX_PATH, L"%ls\\rome2fix.log", dir);
    static char big[1300 << 10];
    // 13 game starts of 100 KB: the last two lie inside the newest 256 KB, and the one before begins outside it
    for (int s = 0, n = 0; s < 13; s++) {
        n += _snprintf(big + n, 200, "\r\n======== Rome 2 Engine Performance Fix v2.4 - game started 2026-01-%02d 10:00 ========\r\n", s + 1);
        while (n < (s + 1) * 100000) n += _snprintf(big + n, 200, "[10:00:00.000] start %02d line\r\n", s + 1);
        if (s == 12) file(L"logopen", L"rome2fix.log", big, (size_t)n);
    }
    for (int round = 0; round < 3; round++) {
        diag_log_open();
        CloseHandle(g_log);
        text = log_of(L"logopen");
        const char *head = NULL;   // the last header: this start's
        for (const char *h = text; (h = strstr(h, "\r\n======== Rome 2 Engine Performance Fix v" MOD_VERSION_STR " - game started 20")) != NULL; h++) head = h;
        // the kept part begins at the "\n" before its first header (or line), as the old trim_log cut it
        if (round == 0) {
            CHECK(!strncmp(text, "(older lines removed to keep this log short)\n\n======== Rome 2 Engine Performance Fix v2.4 - game started 2026-01-12 10:00 ========\r\n", 132),
                  "a log over 1 MB: from the first game start in its newest 256 KB, the note first: %.140s", text);
            CHECK(count(text, "========\r\n") == 3 && strstr(text, "start 13 line") && !strstr(text, "start 11 line"), "a log over 1 MB keeps the starts 12 and 13: %d starts",
                  count(text, "========\r\n"));
        }
        if (round == 1) CHECK(count(text, "(older lines removed") == 1 && count(text, "========\r\n") == 4, "a short log is kept as it is, the header appended");
        CHECK(head && like("\r\n======== Rome 2 Engine Performance Fix v" MOD_VERSION_STR " - game started \1-\1-\1 \1:\1 ========\r\n", head, text + strlen(text)), "the header line: %s",
              head ? head : "none");
        if (round == 1) {   // one game start longer than 256 KB, in a log over 1 MB: its newest whole lines
            for (int n = 0; n < (1100 << 10);) n += _snprintf(big + n, 200, "[10:00:00.000] one long start, line %07d\r\n", n);
            file(L"logopen", L"rome2fix.log", big, strlen(big) - 2);   // its last line unfinished (the game died): the header still begins a line
        }
        if (round == 2) CHECK(!strncmp(text, "(older lines removed to keep this log short)\n\n[10:00:00.000] one long start, line ", 82) && count(text, "========\r\n") == 1 &&
                                  strlen(text) < (257 << 10) && strlen(text) > (255 << 10),
                              "one start longer than 256 KB: its newest whole lines (%u bytes): %.90s", (unsigned)strlen(text), text);
    }
    g_log = was;
    wipe(dir);
}

int main(int argc, char **argv) {
    int wargc;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    t_game(argc, argv);
    uint8_t *mark = site(&S_state_mark);
    CHECK(mark != NULL, "the state-change function is not the known code");
    if (t_failed) return t_done("diag");
    g_mark = (void *)mark;
    g_mark_value = *(volatile LONG **)(mark + 0xB);
    // the page-touch function, the same code in the three builds (tools: +0x11AA50 Steam and GOG, +0x115200 beta)
    static const unsigned touch[NBUILDS] = {0x11AA50, 0x115200, 0x11AA50};
    g_touch = (void *)(g_game + touch[g_build]);
    g_reporter = site(&S_crash_report);
    CHECK(g_reporter && g_reporter[0xCA] == 0xFF && g_reporter[0xCB] == 0xD0, "the game's ReportFault call is not the known code");
    CHECK(!memcmp(g_touch, "\x53\x56\x57\xE8", 4) && !memcmp((uint8_t *)g_touch + 0x20, "\x0F\xB6\x02\x03\xF7", 5), "the page-touch function is not where it was");
    if (wargc > 3) return child(wargv[2], wargv[3]);

    // the game's own function: the mark is 10000 in the game file, and what the main loop passes is what it holds
    CHECK(*g_mark_value == 10000, "the game file's state-change mark is %ld, not 10000", *g_mark_value);
    g_mark(0, 8.0f);
    CHECK(*g_mark_value == 0, "FUN_10119b30(0, 8.0) left %ld in the mark", *g_mark_value);
    g_mark(10000, 0.0f);
    CHECK(*g_mark_value == 10000, "FUN_10119b30(10000, 0.0) left %ld in the mark", *g_mark_value);

    wchar_t p[MAX_PATH], q[MAX_PATH];
    GetModuleFileNameW(NULL, g_self, MAX_PATH);
    wcsncpy(g_dll, wargv[1], MAX_PATH - 1);
    GetTempPathW(MAX_PATH, g_tmp);
    _snwprintf(g_tmp + wcslen(g_tmp), 48, L"enginefix32_diag_%lu_", GetCurrentProcessId());
    static const wchar_t *const cases[] = {L"freeze", L"loading", L"report", L"crash", L"ntdll", L"loader", L"fatal1", L"fatal9", L"off", L"mods1", L"mods2"};
    enum { CASES = sizeof cases / sizeof *cases };
    for (int i = 0; i < CASES; i++) folder(cases[i], i != 8);
    // the crash case's game folder: preferences, a mod list in user.script.txt, two hook files, four older dumps
    static const char prefs[] = "write_preferences_at_exit true;\r\nx_res 3840;\r\ny_res 2160;\r\nmax_x_res 9;\r\ngfx_fullscreen false;\r\ngfx_video_memory -4000;\r\n"
                                "number_of_threads 8;\r\nexplicit_thread_affinity 0;\r\ngfx_vsync true;\r\n";
    static const char user[] = "add_working_directory \"C:\\mod \"x.pack\";\";\r\nmod \"a_first.pack\";\r\nx_mod \"not_one.pack\";\r\nmod \"b_second.pack\";\r\n";
    file(L"crash", L"The Creative Assembly\\Rome2\\scripts\\preferences.script.txt", prefs, sizeof prefs - 1);
    file(L"crash", L"The Creative Assembly\\Rome2\\scripts\\user.script.txt", user, sizeof user - 1);
    file(L"crash", L"dxgi.dll", "", 0);
    file(L"crash", L"ReShade.ini", "", 0);
    for (int i = 1; i <= 4; i++) _snwprintf(q, MAX_PATH, L"crash_20200101_00000%d.dmp", i), file(L"crash", q, "old", 3);
    // the launcher's forms of the mod list: named on the command line, in the game folder, UTF-16 with a byte-order
    // mark; and a mod manager's: the full path quoted, a space in it, 100 mods
    static const wchar_t list1[] = L"\xFEFFmod \"a_first.pack\";\r\nmod \"b_second.pack\";\r\n";
    static char list2[2801];
    for (int i = 0; i < 100; i++) _snprintf(list2 + 28 * i, 29, "mod \"mod_number_%03d.pack\";\r\n", i);
    file(L"mods1", L"diag_mods.txt", list1, sizeof list1 - sizeof *list1);
    file(L"mods2", L"diag mods.txt", list2, 2800);
    file(L"mods2", L"The Creative Assembly\\Rome2\\scripts\\user.script.txt", user, sizeof user - 1);   // not this one: the command line's
    HANDLE slow[3] = {0};
    const char *text, *r[10], *fz;
    int n;
    if (t_failed) goto done;
    for (int i = 0; i < 3; i++) slow[i] = start(cases[i], L"");
    log_open_cases();

    // ---- crash: the start-up lines, 10 faults of every kind, 8 records, the dump, and the program runs to its end
    CHECK(finish(start(L"crash", L""), 60000) == 0, "the crash case did not run to its end");
    text = log_of(L"crash");
    formats(L"crash", text);
    static const char *const game_line[NBUILDS] = {"] game: empire.retail.dll build 69CE2041, image ", "] game: empire.retail.dll build 6AB978BD, image ",
                                                   "] game: empire.retail.dll build 6A564E92, image "};
    static const char *const version_line[NBUILDS] = {"] Game version: normal Steam version (2026-09-17) - supported\r", "] Game version: \"pantheon\" beta (2026-10-01) - supported\r",
                                                      "] Game version: GOG version - supported\r"};
    CHECK(strstr(text, game_line[g_build]) && strstr(text, version_line[g_build]), "the game and game version lines");
    CHECK(strstr(text, "] system: Windows ") && strstr(text, "] display: ") && strstr(text, "] memory: RAM ") && strstr(text, "] game drive: "), "the system lines");
    CHECK(strstr(text, "] preferences: number_of_threads 8, explicit_thread_affinity 0, gfx_video_memory -4000, 3840x2160, fullscreen false, vsync true\r"), "the preferences line");
    CHECK(strstr(text, "] mods on: 2 - a_first.pack, b_second.pack\r"), "the mods line (user.script.txt)");
    CHECK(strstr(text, "] other hook DLLs in the game folder: dxgi.dll ReShade.ini\r"), "the hook DLL line");
    CHECK(strstr(text, "] crash logging on: ") && !strstr(text, "FREEZE? the"), "crash logging on, no freeze");
    CHECK(count(text, "] EXCEPTION ") == 8 && count(text, "  game running ") == 8 && count(text, ", 3 frames, last frame about ") == 8 && count(text, "  eax=") == 8,
          "%d records for 10 faults, not 8", count(text, "] EXCEPTION "));
    if (count(text, "] EXCEPTION ") == 8) {
        char name[32];
        for (int i = 1; i <= 8; i++) _snprintf(name, 32, "] EXCEPTION %d: ", i), r[i] = strstr(text, name);
        r[9] = text + strlen(text);
        for (int i = 1; i <= 8; i++) CHECK(r[i] && r[i] < r[i + 1], "record %d is missing or out of order", i);
        if (t_failed) goto done;
#define HAS(i, what) (strstr(r[i], what) && strstr(r[i], what) < r[(i) + 1])
        CHECK(HAS(1, mine(": 0xC00000FD stack overflow at %s+0x")) && HAS(1, ", worker thread ") && HAS(1, "\n  -> inside this mod (please report it). ") && HAS(1, mine("\n  stack: %s+0x")) &&
                  HAS(1, "\n  stack used ") && HAS(1, mine(" KB; module-pointing values: %s ")) && HAS(1, "\n  outside the loop (from ") && !HAS(1, " address "), "the stack overflow's record");
        CHECK(HAS(1, "\n  (record 1)\n  modules not from Windows: ") && HAS(1, mine(" %s")) && HAS(1, " empire.retail.dll") && HAS(1, "\n  crash dump: crash_20") &&
                  HAS(1, " KB) in the game folder - please attach it to a crash report\n") && count(text, "(record ") == 1 && count(text, "modules not from") == 1 &&
                  count(text, "crash dump:") == 1, "the first record's modules and dump lines");
        char at[96];
        _snprintf(at, sizeof at, ": 0xC0000005 access violation at empire.retail.dll+0x%X, main thread ", touch[g_build] + 0x20);
        CHECK(HAS(2, at) && HAS(2, "\n  -> in the game's own code, not in this mod. ") && HAS(2, "\n  read of address 00000000\n  address space: ") && HAS(2, "\n  stack: "),
              "the record of the fault in the game's code");
        CHECK(HAS(3, ": 0xC0000005 access violation at ") && HAS(3, ".dll+0x") && HAS(3, "\n  -> not in this mod, in ") && HAS(3, ".dll. If the game") && HAS(3, "\n  read of address 00000001\n"),
              "the record of the fault in a Windows DLL");
        CHECK(HAS(4, ": 0xC0000005 access violation at 00000010, main thread ") && HAS(4, "\n  -> not in this mod, in code outside any DLL. ") && HAS(4, "\n  execute at address 00000010\n"),
              "the record of the call into no code");
        CHECK(HAS(5, mine(": 0xC000001D illegal instruction at %s+0x")) && HAS(5, "\n  -> inside this mod") && !HAS(5, " address "), "the illegal instruction's record");
        CHECK(HAS(6, mine(": 0xC0000094 integer divide by zero at %s+0x")) && !HAS(6, " address "), "the divide's record");
        CHECK(HAS(7, mine(": 0xC0000005 access violation at %s+0x")) && HAS(7, "\n  write to address 00000000\n"), "record 7");
        CHECK(HAS(8, mine(": 0xC0000005 access violation at %s+0x")) && HAS(8, "\n  write to address 00000000\n"), "record 8");
    }
    n = dumps(L"crash", q);
    WIN32_FILE_ATTRIBUTE_DATA fa = {0};
    in(L"crash", q, p);
    CHECK(n == 3 && wcsncmp(q, L"crash_2020", 10) > 0 && GetFileAttributesExW(p, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 4096, "%d dumps, the newest %ls of %lu bytes", n, q,
          fa.nFileSizeLow);
    in(L"crash", L"crash_20200101_000002.dmp", p), in(L"crash", L"crash_20200101_000003.dmp", q);
    CHECK(GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(q) != INVALID_FILE_ATTRIBUTES, "the two newest older dumps were not the ones kept");

    // ---- the first record where a lock is at risk
    CHECK(finish(start(L"ntdll", L""), 30000) == 0, "the ntdll case did not run to its end");
    formats(L"ntdll", text = log_of(L"ntdll"));
    CHECK(strstr(text, " access violation at ntdll.dll+0x") && strstr(text, "\n  (record 1)\n  crash dump: skipped (the crash is in Windows' memory manager)\n") && !strstr(text, "modules not") &&
              !dumps(L"ntdll", q), "a fault inside ntdll: no module list, no dump");
    CHECK(finish(start(L"loader", L""), 30000) == 0, "the loader case did not run to its end");
    formats(L"loader", text = log_of(L"loader"));
    CHECK(strstr(text, "\n  (record 1)\n  modules not from Windows: ") && strstr(text, "\n  crash dump: skipped (it happened while Windows was loading a DLL)\n") && !dumps(L"loader", q),
          "a fault with the loader's lock held: modules, no dump");

    // ---- the fault nothing handles: its record once; past the limit a record of its own
    CHECK(finish(start(L"fatal1", L""), 30000) == 0xC0000005, "the fatal1 case did not end with its access violation");
    formats(L"fatal1", text = log_of(L"fatal1"));
    CHECK(count(text, "] EXCEPTION ") == 1 && strstr(text, mine("] EXCEPTION 1: 0xC0000005 access violation at %s+0x")) && dumps(L"fatal1", q) == 1 && !strstr(text, " frames"),
          "one fatal fault before the first frame: %d records", count(text, "] EXCEPTION "));
    CHECK(finish(start(L"fatal9", L""), 30000) == 0xC0000005, "the fatal9 case did not end with its access violation");
    formats(L"fatal9", text = log_of(L"fatal9"));
    CHECK(count(text, "] EXCEPTION ") == 9 && strstr(text, mine("] EXCEPTION 9: 0xC0000005 access violation at %s+0x")), "10 handled faults and a fatal one: %d records, not 9",
          count(text, "] EXCEPTION "));

    // ---- no crash logging, an empty game folder; the mod list's two other sources
    CHECK(finish(start(L"off", L""), 30000) == 0, "the off case failed");
    formats(L"off", text = log_of(L"off"));
    CHECK(strstr(text, "] crash logging off (crash_logging=0 in rome2fix.ini)\r") && !strstr(text, "EXCEPTION") && strstr(text, "] preferences: preferences.script.txt not found or empty\r") &&
              strstr(text, "] mods on: 0\r") && strstr(text, "] other hook DLLs in the game folder: none\r"), "crash logging off, an empty game folder");
    CHECK(finish(start(L"mods1", L"diag_mods.txt;"), 30000) == 0, "the mods1 case failed");
    formats(L"mods1", text = log_of(L"mods1"));
    CHECK(strstr(text, "] mods on: 2 - a_first.pack, b_second.pack\r"), "the mod list named on the command line (UTF-16)");
    in(L"mods2", L"diag mods.txt;", p);
    _snwprintf(q, MAX_PATH, L"\"%ls\"", p);
    CHECK(finish(start(L"mods2", q), 30000) == 0, "the mods2 case failed");
    formats(L"mods2", text = log_of(L"mods2"));
    CHECK(strstr(text, "] mods on: 100 - mod_number_000.pack, mod_number_001.pack, ") && strstr(text, ", ...\r") && !strstr(text, "mod_number_099"), "a quoted path with a space, 100 mods");

    // ---- the watchdog (not waited for when something above has failed already)
    if (t_failed) goto done;
    n = (int)finish(slow[0], 60000), slow[0] = NULL;
    CHECK(n == 0, "the freeze case failed");
    formats(L"freeze", text = log_of(L"freeze"));
    fz = strstr(text, "] FREEZE? the main thread has finished no frame for 20 s");
    CHECK(fz && count(text, "FREEZE?") == 2 && strstr(fz, "\n  at ") && strstr(fz, "\n  stack: ") && strstr(fz, "\n[watchdog] main thread finished a frame again after 2"),
          "22 s without a frame: one FREEZE? with place and stack, then the frame-again line");
    n = (int)finish(slow[1], 60000), slow[1] = NULL;
    CHECK(n == 0, "the loading case failed");
    formats(L"loading", text = log_of(L"loading"));
    CHECK(count(text, "FREEZE?") == 1 && !strstr(text, "[watchdog]"), "25 s without a frame, 13 s of them a load: a FREEZE? or frame-again line was logged");
    n = (int)finish(slow[2], 60000), slow[2] = NULL;
    CHECK(n == 0, "the report case failed");
    formats(L"report", text = log_of(L"report"));
    CHECK(count(text, "FREEZE?") == 1 && !strstr(text, "[watchdog]"), "22 s in the game's crash reporter: a FREEZE? or frame-again line was logged");

done:
    for (int i = 0; i < 3; i++) finish(slow[i], 0);   // after a failure: the watchdog cases are not waited for
    if (GetEnvironmentVariableW(L"DIAG_KEEP", p, 8)) printf("the cases' folders are kept: %ls*\n", g_tmp);
    else for (int i = 0; i < CASES; i++) _snwprintf(p, MAX_PATH, L"%ls%ls", g_tmp, cases[i]), wipe(p);
    return t_done("diag");
}
