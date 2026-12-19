// script.c on the real game DLL, with the game's own Lua doing the work.
//  1. The 11 functions script.c calls are the Lua 5.1 functions of those names: the same calls made on the game's Lua
//     and on Lua 5.1.5 built from lua.org's source (compiled into this test, numbers as floats like the game's) give the
//     same answers, text for text; and the game's own environment constructor calls five of them at those addresses.
//  2. A game file in which any of the 14 stretches of code is changed leaves the extender off (one child run for each).
//  3. The extender itself: a state made by the game's lua_newstate, environments made with the game's functions the way
//     its constructor makes them, linked into the game's own chain; frames come through the main loop's call as frame.c
//     leaves it (the x87 / SSE state is put back after each: the game's set_fp_state runs at its end).
//     Scripts in name order, errors, a console's lines, environments opening, closing and coming back, a suspended one,
//     globals that raise errors; lua_ext.log appended by a second start and started afresh past 8 MB.
// Not covered: the console window itself and its Ctrl+` key (they need a desktop).
// usage: script_test <empire.retail.dll>
#include "t.h"
#include "../src/frame.sites.h"
#include "../src/script.sites.h"
#include <stdlib.h>
#include <xmmintrin.h>
#define CODE(s) s, sizeof s - 1

#define LUA_CORE     // the reference Lua's source is at the end of this file
#define luaall_c
#include "../../../external/lua-5.1.5/src/luaconf.h"
#undef LUA_NUMBER
#define LUA_NUMBER float   // as in the game: its number-to-text code takes a float (and prints it with "%.14g", as lua.org's does)
#include "../../../external/lua-5.1.5/src/lua.h"
#include "../../../external/lua-5.1.5/src/lauxlib.h"
#include "../../../external/lua-5.1.5/src/lualib.h"

int frame_install(void);
int script_install(void);
void script_line(const char *line);

struct api {   // what script.c calls, in the order of its //@ lines
    int (*gettop)(lua_State *L);
    void (*settop)(lua_State *L, int index);
    void (*pushvalue)(lua_State *L, int index);
    void (*pushstring)(lua_State *L, const char *text);
    void (*getfield)(lua_State *L, int index, const char *key);
    void (*setfield)(lua_State *L, int index, const char *key);
    void (*pushcclosure)(lua_State *L, lua_CFunction f, int upvalues);
    int (*pcall)(lua_State *L, int arguments, int results, int handler);
    int (*status)(lua_State *L);
    const char *(*tolstring)(lua_State *L, int index, size_t *length);
    int (*loadbuffer)(lua_State *L, const char *text, size_t length, const char *name);
};
static const struct api reference = {lua_gettop, lua_settop, lua_pushvalue, lua_pushstring, lua_getfield, lua_setfield, lua_pushcclosure, lua_pcall, lua_status, lua_tolstring, luaL_loadbuffer};
static struct api game;
static struct site *const g_sites[14] = {&S_lua_gettop, &S_lua_settop, &S_lua_pushvalue, &S_lua_pushstring, &S_lua_getfield, &S_lua_setfield, &S_lua_pushcclosure, &S_lua_pcall,
                                         &S_lua_status, &S_lua_tolstring, &S_luaL_loadbuffer, &S_env_new, &S_env_new_link, &S_env_remove};

// More of the game's Lua, for this test only: found as the targets of calls in the two verified functions.
static struct {
    lua_State *(*newstate)(lua_Alloc f, void *ud);
    void (*close)(lua_State *L);
    void (*call)(lua_State *L, int arguments, int results);
    lua_State *(*newthread)(lua_State *L);
    void (*createtable)(lua_State *L, int array, int fields);
    int (*setmetatable)(lua_State *L, int index);
    int (*setfenv)(lua_State *L, int index);
    int (*ref)(lua_State *L, int table);
    const luaL_Reg *libs;
    void **first, *end;   // the chain of environments
} g;

static void *t_alloc(void *ud, void *p, size_t old, size_t size) {
    (void)ud, (void)old;
    if (size) return p ? HeapReAlloc(GetProcessHeap(), 0, p, size) : HeapAlloc(GetProcessHeap(), 0, size);
    if (p) HeapFree(GetProcessHeap(), 0, p);
    return NULL;
}
// The libraries both Luas get. Not "package": its opener asks the game's C library for an environment variable, and
// that library is never started in a test (the game DLL is only mapped).
static void open_libs(const struct api *a, lua_State *L, const luaL_Reg *lib, void (*call)(lua_State *L, int arguments, int results)) {
    for (; lib->func; lib++)
        if (!lib->name[0] || !strcmp(lib->name, "table") || !strcmp(lib->name, "string") || !strcmp(lib->name, "math") || !strcmp(lib->name, "debug")) {
            a->pushcclosure(L, lib->func, 0);
            a->pushstring(L, lib->name);
            call(L, 1, 0);
        }
}
static const luaL_Reg g_reference_libs[] = {{"", luaopen_base}, {"table", luaopen_table}, {"string", luaopen_string}, {"math", luaopen_math}, {"debug", luaopen_debug}, {NULL, NULL}};

// The game's C library, started as the DLL's entry point starts it, without the game's constructors: entry point +0x17
// dllmain_dispatch, +0x54 dllmain_crt_dispatch, +0x36 dllmain_crt_process_attach, +0xE __scrt_initialize_crt (cdecl, 0:
// a DLL; returns al). The beta's printf (lua_tolstring of a number) needs its per-thread data; Steam's and GOG's do not.
static int crt_start(void) {
    const IMAGE_NT_HEADERS32 *nt = (const void *)(g_game + ((const IMAGE_DOS_HEADER *)g_game)->e_lfanew);
    uint8_t *f = g_game + nt->OptionalHeader.AddressOfEntryPoint;
    static const uint8_t at[] = {0x17, 0x54, 0x36, 0xE};
    for (int i = 0; i < 4; i++) {
        if (f[at[i]] != 0xE8) return 0;
        f = call_target(f + at[i]);
    }
    if (memcmp(f, "\x55\x8B\xEC\x83\x7D\x08\x00\x75", 8)) return 0;
    return ((uint8_t(__cdecl *)(int))f)(0) == 1;
}

// ---- 1. the same questions to both Luas
static const struct api *Lua;   // the one being asked
static char *g_notes;
static lua_State *g_inside;
static void note(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    g_notes += vsprintf(g_notes, fmt, a);
    va_end(a);
}
static const char *text(lua_State *L, int index) {
    static char out[4][300];
    static unsigned turn;
    size_t len = 77;
    const char *s = Lua->tolstring(L, index, &len);
    if (s) _snprintf(out[turn & 3], sizeof out[0], "'%.200s' (%u)", s, (unsigned)len);
    else _snprintf(out[turn & 3], sizeof out[0], "no text (%u)", (unsigned)len);
    return out[turn++ & 3];
}
static int two_upvalues(lua_State *L) {   // (...): upvalue 2, upvalue 1, then its arguments
    int n = Lua->gettop(L);
    Lua->pushvalue(L, LUA_GLOBALSINDEX - 2);
    Lua->pushvalue(L, LUA_GLOBALSINDEX - 1);
    for (int i = 1; i <= n; i++) Lua->pushvalue(L, i);
    return n + 2;
}
static int where_am_i(lua_State *L) {
    g_inside = L;
    note("    inside the coroutine: status %d\n", Lua->status(L));
    return 0;
}
static int handler(lua_State *L) {
    Lua->pushstring(L, "handled");
    return 1;
}
static void run_code(lua_State *L, const char *code, const char *name, int results) {
    int top = Lua->gettop(L), r = Lua->loadbuffer(L, code, strlen(code), name);
    note("  %s (as %s, %d results): load %d", code, name, results, r);
    if (!r) note(", call %d", r = Lua->pcall(L, 0, results, 0));
    note(", %d on the stack:", Lua->gettop(L) - top);
    for (int i = top + 1; i <= Lua->gettop(L); i++) note(" %s", text(L, i));
    note("\n");
    Lua->settop(L, top);
}
static void questions(const struct api *a, lua_State *L, char *out) {
    Lua = a, g_notes = out;
    note("the stack\n  empty: %d", Lua->gettop(L));
    Lua->pushstring(L, "a"), Lua->pushstring(L, "b");
    note("; two strings: %d", Lua->gettop(L));
    Lua->pushvalue(L, 1);
    note("; a copy of the first on top: %d, %s", Lua->gettop(L), text(L, -1));
    Lua->pushvalue(L, -2);
    note("; a copy of the one below the top: %s", text(L, -1));
    Lua->settop(L, 1);
    note("; cut to 1: %d, %s", Lua->gettop(L), text(L, 1));
    Lua->settop(L, 4);
    note("; grown to 4: %d, the new ones: %s %s", Lua->gettop(L), text(L, 3), text(L, 4));
    Lua->settop(L, -2);
    note("; one popped: %d", Lua->gettop(L));
    Lua->pushstring(L, NULL);
    note("; a null string pushed: %d, %s", Lua->gettop(L), text(L, -1));
    Lua->pushstring(L, "");
    note("; an empty one: %s", text(L, -1));
    Lua->settop(L, 0);
    note("; cut to 0: %d\n", Lua->gettop(L));

    note("globals and fields\n");
    Lua->getfield(L, LUA_GLOBALSINDEX, "_VERSION");
    note("  _VERSION: %s", text(L, -1));
    Lua->getfield(L, LUA_GLOBALSINDEX, "nosuch");
    note("; a global that is not there: %s", text(L, -1));
    Lua->getfield(L, LUA_GLOBALSINDEX, "tostring");
    note("; a function: %s; on the stack: %d", text(L, -1), Lua->gettop(L));
    Lua->pushstring(L, "v1");
    Lua->setfield(L, LUA_GLOBALSINDEX, "g1");
    note("; after setting a global: %d\n", Lua->gettop(L));
    Lua->settop(L, 0);
    run_code(L, "return g1", "=t", 1);
    Lua->pushvalue(L, LUA_GLOBALSINDEX);
    Lua->getfield(L, -1, "g1");
    note("  the globals table pushed, its g1: %s\n", text(L, -1));
    Lua->settop(L, 0);
    Lua->loadbuffer(L, CODE("return setmetatable({plain = 'p'}, {__index = function(t, k) return 'via ' .. k end, __newindex = function(t, k, v) rawset(t, k, v .. '!') end})"), "=t");
    note("  a table with __index and __newindex: call %d", Lua->pcall(L, 0, 1, 0));
    Lua->getfield(L, 1, "plain");
    Lua->getfield(L, 1, "zz");
    note("; its own field: %s; through __index: %s", text(L, -2), text(L, -1));
    Lua->pushstring(L, "v");
    Lua->setfield(L, 1, "kk");
    Lua->getfield(L, 1, "kk");
    note("; set through __newindex and read back: %s; on the stack: %d\n", text(L, -1), Lua->gettop(L));
    Lua->settop(L, 0);

    note("code\n");
    static const char *const code[] = {"return 1+1", "return 16777217", "return 0.1", "return 1/3", "return 2^24 + 1", "return 'a'..'b'", "return 1, 'two', nil, true", "error('boom')", "error({})",
                                       "local x return x.y", "return nosuch()", "return (", "x = = 1", "return 7 // 2", "return 0x10, 1e3, .5", "return tostring(nil), tostring(true), tostring(12)",
                                       "return type(print), type(coroutine.create), type(string.format)", "return ('%5.2f|%d|%s'):format(3.14159, 42, 'x')", "return select('#', 1, 2, 3)",
                                       "return math.floor(-2.5), math.max(1, 9), 10 % 3, -7 % 3", "local t = {} for i = 1, 200 do t[#t + 1] = i * i end return #t, t[200]",
                                       "return string.rep('ab', 3), ('x'):byte(), #'four'", "return 'a' < 'b', 2 < 10, '2' < '10'", "return 1 == 1.0, 100000000 + 1, 255 / 5",
                                       "local s = 0 for i = 1, 1000 do s = s + i end return s", "return (function(...) return select('#', ...) end)(nil, nil)", "return pcall(error, 'inner')", ""};
    for (unsigned i = 0; i < sizeof code / sizeof *code; i++) run_code(L, code[i], "=t", LUA_MULTRET);
    run_code(L, "return 1, 2, 3", "=t", 1);
    run_code(L, "return 1", "=t", 3);
    run_code(L, "return 1, 2", "=t", 0);
    run_code(L, "x = = 1", "@lua_ext/b.lua", 0);
    run_code(L, "x = = 1", "a plain name", 0);
    run_code(L, "error('at line 3')", "@lua_ext/b.lua", 0);
    run_code(L, "\n\nerror('line three')", "=console", 0);
    note("  only the given length is read: load %d", Lua->loadbuffer(L, "return 12345", 8, "=t"));
    note(", call %d, %s\n", Lua->pcall(L, 0, 1, 0), text(L, -1));
    Lua->settop(L, 0);

    note("calls\n");
    Lua->loadbuffer(L, CODE("local a, b = ... return b, a"), "=t");
    Lua->pushstring(L, "x"), Lua->pushstring(L, "y");
    note("  two arguments, two results: call %d", Lua->pcall(L, 2, 2, 0));
    note(", %d on the stack: %s %s\n", Lua->gettop(L), text(L, 1), text(L, 2));
    Lua->settop(L, 0);
    Lua->pushcclosure(L, handler, 0);
    Lua->loadbuffer(L, CODE("error('boom')"), "=t");
    note("  with an error handler below the function: call %d", Lua->pcall(L, 0, 0, 1));
    note(", %d on the stack, the top: %s\n", Lua->gettop(L), text(L, -1));
    Lua->settop(L, 0);
    Lua->pushstring(L, "u1"), Lua->pushstring(L, "u2"), Lua->pushstring(L, "below");
    Lua->pushvalue(L, 1), Lua->pushvalue(L, 2);
    Lua->pushcclosure(L, two_upvalues, 2);
    note("  a C function with two upvalues: %d on the stack", Lua->gettop(L));
    Lua->pushstring(L, "arg");
    note(", call %d", Lua->pcall(L, 1, LUA_MULTRET, 0));
    note(", %d on the stack: %s %s %s\n", Lua->gettop(L), text(L, 4), text(L, 5), text(L, 6));
    Lua->settop(L, 0);

    note("threads\n  the main one: status %d\n", Lua->status(L));
    Lua->pushcclosure(L, where_am_i, 0);
    Lua->setfield(L, LUA_GLOBALSINDEX, "where_am_i");
    g_inside = NULL;
    run_code(L, "co = coroutine.create(function() where_am_i() coroutine.yield('y') error('later') end) return coroutine.resume(co)", "=t", LUA_MULTRET);
    if (g_inside) note("    after it yielded: status %d\n", Lua->status(g_inside));
    run_code(L, "return coroutine.resume(co)", "=t", LUA_MULTRET);
    if (g_inside) note("    after it ended with an error: status %d\n", Lua->status(g_inside));
}

// ---- 3. the extender on the game's Lua
static wchar_t g_ext[MAX_PATH];   // <test folder>\lua_ext
static void(__cdecl *g_frame)(int);   // the main loop's call of set_fp_state(0), as frame.c left it
static void tick(void) {
    unsigned csr = _mm_getcsr();
    unsigned short cw;
    __asm__("fnstcw %0" : "=m"(cw));
    g_frame(0);
    _mm_setcsr(csr);
    __asm__("fldcw %0" : : "m"(cw));
}
static const wchar_t *in_ext(const char *name) {
    static wchar_t p[MAX_PATH];
    _snwprintf(p, MAX_PATH, L"%ls\\%hs", g_ext, name);
    return p;
}
static void put_file(const char *name, const char *bytes, size_t n) {
    DWORD w = 0;
    HANDLE f = CreateFileW(in_ext(name), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, bytes, (DWORD)n, &w, NULL) && w == n, "could not write %s", name);
    CloseHandle(f);
}
static char g_log_text[1 << 20];
static const char *log_text(void) {
    DWORD n = 0;
    HANDLE f = CreateFileW(in_ext("lua_ext.log"), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, g_log_text, sizeof g_log_text - 1, &n, NULL), CloseHandle(f);
    g_log_text[n] = 0;
    return g_log_text;
}
static int in_order(const char *t, ...) {   // each text is in t, after the one before
    va_list a;
    va_start(a, t);
    for (const char *s; t && (s = va_arg(a, const char *)) != NULL;) t = strstr(t, s) ? strstr(t, s) + strlen(s) : NULL;
    va_end(a);
    return t != NULL;
}

// What the game's constructor does with the 11 functions and the four others, in its order: a thread whose globals
// are a table of its own that falls back to the shared ones, kept alive by a reference. script.c reads the thread at
// the environment's +0, and the chain's nodes at +4 (next) and +8 (environment).
struct environment { lua_State *T; void *rest[3]; };
struct link { void *prev, *next; struct environment *env; lua_State *root; int ref; };
static void environment_make(lua_State *L, struct environment *e) {
    e->T = g.newthread(L);
    g.createtable(L, 0, 0);
    g.createtable(L, 0, 1);
    game.pushvalue(L, LUA_GLOBALSINDEX);
    game.setfield(L, -2, "__index");
    g.setmetatable(L, -2);
    g.setfenv(L, -2);
    g.ref(L, LUA_REGISTRYINDEX);
}
static void chain(struct link *a, struct link *b, struct link *c) {   // the game's chain is now these nodes
    struct link *n[4] = {a, b, c, NULL};
    *g.first = a ? (void *)a : g.end;
    for (int i = 0; n[i]; i++) n[i]->next = n[i + 1] ? (void *)n[i + 1] : g.end;
}
// The game's coroutine.resume runs the thread up to its yield, or from there to its end. T must be the newest
// reference in L's registry (the game's Lua has no call that turns a lua_State into a value).
static void resume_thread(lua_State *L, lua_State *T, int status_after) {
    if (status_after) game.loadbuffer(T, CODE("coroutine.yield() return 'done'"), "=t");
    game.loadbuffer(L, CODE("local r = debug.getregistry() return coroutine.resume(r[#r])"), "=t");
    CHECK(game.pcall(L, 0, 0, 0) == 0 && game.status(T) == status_after, "the test could not %s a thread", status_after ? "suspend" : "finish");
    if (!status_after) game.settop(T, 0);
}

static void wipe(const wchar_t *dir) {
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    _snwprintf(p, MAX_PATH, L"%ls\\*", dir);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) wipe(p), RemoveDirectoryW(p);
        else DeleteFileW(p);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
// This test again as another process: <dll> <what> <number> <folder>. Its exit code.
static DWORD child(const char *dll, const char *what, int i) {
    char me[MAX_PATH], cmd[MAX_PATH * 4];
    STARTUPINFOA si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    DWORD code = 99;
    GetModuleFileNameA(NULL, me, MAX_PATH);
    _snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" %s %d \"%ls\"", me, dll, what, i, g_dir);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) return 98;
    WaitForSingleObject(pi.hProcess, 100000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

int main(int argc, char **argv) {
    if (argc == 2) {   // the test proper runs as a child: script.c keeps lua_ext.log open, and the folder is to go afterwards
        setvbuf(stdout, NULL, _IONBF, 0);
        GetTempPathW(MAX_PATH, g_dir);
        _snwprintf(g_dir + wcslen(g_dir), 48, L"enginefix32_script_test_%lu", GetCurrentProcessId());
        CreateDirectoryW(g_dir, NULL);
        DWORD code = child(argv[1], "all", 0);
        wipe(g_dir);
        CHECK(code == 0, "the test's own process ended with %lu", code);
        CHECK(RemoveDirectoryW(g_dir), "the test's folder could not be removed");
        return t_done("script");
    }
    t_game(argc, argv);
    if (argc == 5) MultiByteToWideChar(CP_ACP, 0, argv[4], -1, g_dir, MAX_PATH);
    _snwprintf(g_ext, MAX_PATH, L"%ls\\lua_ext", g_dir);
    if (argc != 5 || strcmp(argv[2], "all")) {   // changed <site>: one byte of that stretch of the game is another; start: as it is. 40: the extender is off, 41: on
        if (argc == 5 && !strcmp(argv[2], "changed")) {
            struct site *s = g_sites[atoi(argv[3])];
            uint8_t *at = g_game + s->rva[g_build] + s->len / 2, other = *at ^ 1;
            poke(at, &other, 1);
        }
        return 40 + script_install();
    }
    uint8_t *make = site(&S_env_new), *link = site(&S_env_new_link), *unmake = site(&S_env_remove), *loop = site(&S_frame_call);
    void *at[11];
    for (int i = 0; i < 11; i++) CHECK((at[i] = site(g_sites[i])) != NULL, "%s is not the known code", g_sites[i]->name);
    CHECK(make && link == make + 0x130 && unmake && loop, "the environment functions or the main loop's call are not the known code");
    if (t_failed) return t_done("script, in its own process");
    memcpy(&game, at, sizeof game);

    // the game's own constructor calls these five at the addresses script.c uses (and so with its conventions)
    CHECK(call_target(make + 0x20) == (void *)game.pushcclosure && call_target(make + 0xB8) == (void *)game.pushvalue && call_target(make + 0xC5) == (void *)game.setfield &&
              call_target(make + 0xE3) == (void *)game.pushstring && call_target(make + 0x10D) == (void *)game.settop, "the game's environment constructor calls other functions than script.c");
    uint8_t *state_new = call_target(make + 0xF), *openlibs = call_target(state_new + 0x11);
    CHECK(openlibs[6] == 0xBE && openlibs[0xB] == 0xB8 && openlibs[0x26] == 0xE8, "the game's luaL_openlibs is not the known code");
    g.newstate = call_target(state_new + 9);
    g.libs = *(const luaL_Reg **)(openlibs + 7);
    g.call = call_target(openlibs + 0x26);
    g.newthread = call_target(make + 0x93);
    g.createtable = call_target(make + 0xA3);
    g.setmetatable = call_target(make + 0xCD);
    g.setfenv = call_target(make + 0xD5);
    g.ref = call_target(make + 0x120);
    g.close = call_target(unmake + 0xAC);
    memcpy(&g.first, unmake + 2, 4);
    memcpy(&g.end, unmake + 0x11, 4);
    CHECK(!memcmp(link + 0x22, &g.first, 4) && !memcmp(link + 0x26, &g.end, 4), "the constructor and the remover do not use the same chain");
    CHECK(*g.first == g.end, "the chain is not empty in a game that has not started");
    CHECK(crt_start(), "the game's C library could not be started");
    if (t_failed) return t_done("script, in its own process");

    // ---- 1.
    static char from_game[32768], from_reference[32768];
    lua_State *L = g.newstate(t_alloc, NULL), *R = lua_newstate(t_alloc, NULL);
    open_libs(&game, L, g.libs, g.call);
    open_libs(&reference, R, g_reference_libs, lua_call);
    questions(&game, L, from_game);
    questions(&reference, R, from_reference);
    lua_close(R);
    g.close(L);
    printf("%s", from_game);
    const char *a = from_game, *b = from_reference;
    while (*a && *a == *b) a++, b++;
    CHECK(!*a && !*b, "the game's Lua and Lua 5.1.5 answer differently, from here on:\n  the game:   %.300s\n  Lua 5.1.5: %.300s", a, b);
    CHECK(strstr(from_game, "_VERSION: 'Lua 5.1' (7)") && strstr(from_game, "return 16777217 (as =t, -1 results): load 0, call 0, 1 on the stack: '16777216' (8)"),
          "the game's Lua does not call itself 5.1, or its numbers are not floats");
    CHECK(strstr(from_game, "after it yielded: status 1") && strstr(from_game, "ended with an error: status 2"), "lua_status on a coroutine");

    // ---- 2.
    CHECK(script_install() == 0, "on without a lua_ext folder");
    CloseHandle(CreateFileW(g_ext, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    CHECK(script_install() == 0, "on with a file named lua_ext");
    DeleteFileW(g_ext);
    CreateDirectoryW(g_ext, NULL);
    for (int i = 0; i < 14; i++) CHECK(child(argv[1], "changed", i) == 40, "a game file with %s changed: the extender must stay off", g_sites[i]->name);
    DeleteFileW(in_ext("lua_ext.log"));

    // ---- 3. Names: NTFS lists AB_BOOM, AB_THIRD, A_FIRST (by the names in capitals); the order without regard to case
    // is a_first, ab_boom, ab_third, and ab_third needs what a_first set.
    static char big[(8 << 20) + 16];
    memset(big, ' ', 1 << 20);
    put_file("ab_third.lua", CODE("from_c = from_a + 1\n"));
    put_file("ab_boom.lua", CODE("error('boom in b')\n"));
    put_file("a_first.lua", CODE("from_a = 7\next_print('hello', 2, nil)\n"));
    put_file("zz_big.lua", big, 1 << 20);
    put_file("notes.txt", CODE("from_txt = 1"));
    CreateDirectoryW(in_ext("folder.lua"), NULL);
    put_file("lua_ext.log", CODE("S2GLEV from the first start\r\n"));
    CHECK(frame_install() == 1, "frame_install");
    CHECK(script_install() == 1, "script_install with a lua_ext folder");
    g_frame = call_target(loop + 0x2C);
    CHECK(in_order(log_text(), "S2GLEV from the first start\r\n---- 20", " process ", " ----\r\n", NULL), "the log's first lines:\n%.200s", g_log_text);

    L = g.newstate(t_alloc, NULL);
    open_libs(&game, L, g.libs, g.call);
    struct environment e1, e2, e4, e5;
    struct link n1 = {.env = &e1}, n2 = {.env = &e2}, n4 = {.env = &e4}, n5 = {.env = &e5};
    tick();
    script_line("1+1");
    tick();
    CHECK(in_order(log_text(), "> 1+1\r\nno script environment yet (load a campaign or battle)\r\n", NULL), "a line with no environment");

    environment_make(L, &e1);
    chain(&n1, NULL, NULL);
    tick();
    CHECK(!strstr(log_text(), "running") && !strstr(g_log_text, "opened"), "an environment was used in the frame it appeared");
    tick();
    CHECK(in_order(log_text(), "env 1 opened\r\nrunning lua_ext/a_first.lua\r\nhello\t2\tnil\r\nrunning lua_ext/ab_boom.lua\r\nerror: lua_ext/ab_boom.lua:1: boom in b\r\nrunning lua_ext/ab_third.lua\r\n"
                                           "lua_ext/zz_big.lua: over 1 MB, not run\r\n", NULL), "the first environment's scripts:\n%s", g_log_text);
    CHECK(!strstr(g_log_text, "notes.txt") && !strstr(g_log_text, "folder.lua"), "something that is not a script was run");
    game.getfield(L, LUA_GLOBALSINDEX, "from_a");
    CHECK(game.tolstring(L, -1, NULL) == NULL && game.gettop(e1.T) == 0, "a script's global went to the shared globals, or the thread's stack was left changed");
    game.settop(L, 0);

    static const char *const typed[] = {"from_c", "1+1", "y = 5", "y * 2", "print('p', nil, true)", "nosuch()", "return 1, 'two'", "/envs", "/nonsense", "ext_print(('x'):rep(3000))"};
    for (int i = 0; i < 10; i++) script_line(typed[i]);
    tick();
    CHECK(in_order(log_text(), "> from_c\r\n8\r\n> 1+1\r\n2\r\n> y = 5\r\n> y * 2\r\n10\r\n> print('p', nil, true)\r\np\tnil\ttrue\r\n> nosuch()\r\nerror: console:1: attempt to call global 'nosuch' (a nil value)\r\n"
                                           "> return 1, 'two'\r\n1\r\ntwo\r\n> /envs\r\n* env 1: \r\n> /nonsense\r\ncommands: /envs, /env N, /reload\r\n> ext_print(('x'):rep(3000))\r\nxxxx", NULL),
          "the console's lines:\n%s", g_log_text);
    CHECK(game.gettop(e1.T) == 0, "the console left the thread's stack changed");

    environment_make(L, &e2);   // a second one (a battle beside the campaign)
    chain(&n1, &n2, NULL);
    tick();
    tick();
    static const char *const typed2[] = {"from_a", "y", "/env 1", "y", "scripting = {}", "/envs"};   // the newest is asked first: its own from_a, and no y
    for (int i = 0; i < 6; i++) script_line(typed2[i]);
    tick();
    CHECK(in_order(log_text(), "env 2 opened\r\nrunning lua_ext/a_first.lua", "> from_a\r\n7\r\n> y\r\nnil\r\n> /env 1\r\n* env 1: \r\n  env 2: \r\n> y\r\n5\r\n> scripting = {}\r\n> /envs\r\n* env 1: scripting \r\n  env 2: \r\n",
                   NULL), "two environments:\n%s", g_log_text);

    chain(&n2, NULL, NULL);   // the first one goes, and it was the one picked
    tick();
    static const char *const typed3[] = {"y", "/env 0", "1", "/reload"};
    for (int i = 0; i < 4; i++) script_line(typed3[i]);
    tick();
    CHECK(in_order(log_text(), "env 1 closed\r\n> y\r\nthat environment is gone (/env 0 selects the newest)\r\n> /env 0\r\n* env 2: \r\n> 1\r\n1\r\n> /reload\r\nrunning lua_ext/a_first.lua\r\n", NULL),
          "an environment closing:\n%s", g_log_text);

    environment_make(L, &e1);   // another thread at the first one's address: a new environment
    chain(&n2, &n1, NULL);
    tick();
    tick();
    CHECK(in_order(log_text(), "env 1 closed", "env 3 opened\r\n", NULL), "a new environment at an old one's address");

    // an environment whose thread is suspended is left alone until it is not
    environment_make(L, &e4);
    resume_thread(L, e4.T, 1);
    chain(&n2, &n1, &n4);
    tick();
    tick();
    tick();
    CHECK(!strstr(log_text(), "env 4 opened"), "a suspended environment was used:\n%s", strstr(g_log_text, "env 3 opened"));
    resume_thread(L, e4.T, 0);
    tick();
    CHECK(in_order(log_text(), "env 4 opened\r\nrunning lua_ext/a_first.lua", NULL), "the environment after its thread went on:\n%s", strstr(g_log_text, "env 3 opened"));
    script_line("events = 1");
    tick();
    resume_thread(L, e4.T, 1);
    script_line("1+1");
    script_line("/envs");
    script_line("/reload");
    tick();
    resume_thread(L, e4.T, 0);
    script_line("1+1");
    script_line("/envs");
    tick();
    CHECK(in_order(strstr(log_text(), "env 4 opened"), "> events = 1\r\n> 1+1\r\nthat environment is busy (suspended), try again\r\n> /envs\r\n  env 2: \r\n  env 3: \r\n* env 4: \r\n"
                                                         "> /reload\r\nthat environment is busy (suspended), try again\r\n> 1+1\r\n2\r\n> /envs\r\n  env 2: \r\n  env 3: \r\n* env 4: events \r\n", NULL),
          "lines typed while the environment's thread is suspended (nothing may run in it), and after:\n%s", strstr(g_log_text, "env 4 opened"));

    // Globals that raise an error when they are not there (a script's __index), and then no tostring either: looking
    // one up must not end the game (an error outside pcall makes Lua call exit); the environment opens all the same.
    game.loadbuffer(L, CODE("setmetatable(_G, {__index = function(t, k) error('no global ' .. k) end})"), "=t");
    CHECK(game.pcall(L, 0, 0, 0) == 0, "the test's strict globals");
    environment_make(L, &e5);
    chain(&n2, &n1, &n5);
    tick();
    tick();
    static const char *const typed4[] = {"nosuch_global", "/envs", "rawset(_G, 'tostring', nil)", "'text'", "ext_print('a', 1)"};
    for (int i = 0; i < 5; i++) script_line(typed4[i]);
    tick();
    CHECK(in_order(log_text(), "env 4 closed\r\n", "env 5 opened\r\nrunning lua_ext/a_first.lua\r\nhello\t2\tnil\r\n", "> nosuch_global\r\nerror: ", "no global nosuch_global\r\n> /envs\r\n  env 2: \r\n  env 3: \r\n* env 5: \r\n"
                                           "> rawset(_G, 'tostring', nil)\r\n(tostring failed)\r\n> 'text'\r\n(tostring failed)\r\n> ext_print('a', 1)\r\n(tostring failed)\t(tostring failed)\r\n", NULL),
          "globals that raise errors:\n%s", strstr(g_log_text, "env 4 closed"));

    environment_make(L, &e2);   // an environment that never left the chain, with another thread: the old one is gone, a new one opens
    tick();
    tick();
    CHECK(in_order(strstr(log_text(), "env 5 opened"), "env 2 closed\r\n", "env 6 opened\r\n", NULL), "an environment whose thread was replaced:\n%s", strstr(g_log_text, "env 5 opened"));

    // ---- the log: a second start adds to it; past 8 MB the next start begins it again, also while this start has it open
    CHECK(child(argv[1], "start", 0) == 41, "a second start of the extender");
    CHECK(in_order(log_text(), "S2GLEV from the first start\r\n---- 20", "env 5 opened", "\r\n---- 20", " process ", NULL), "the log after a second start:\n%.300s", g_log_text);
    memset(big, 'x', sizeof big);
    put_file("lua_ext.log", big, sizeof big);
    CHECK(child(argv[1], "start", 0) == 41, "a start with a log past 8 MB");
    CHECK(!strncmp(log_text(), "---- 20", 7) && !strchr(g_log_text, 'x'), "a log past 8 MB was not started afresh: %.60s", g_log_text);
    script_line("'after'");
    tick();
    CHECK(in_order(log_text(), "---- 20", " ----\r\n> 'after'\r\n", NULL), "this start's lines after the log was started afresh:\n%.300s", g_log_text);

    chain(NULL, NULL, NULL);
    g.close(L);
    return t_done("script, in its own process");
}

// ---- Lua 5.1.5 (lua.org), the reference: its core and the libraries opened above
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wempty-body"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#undef LoadString   // windows.h's name for LoadStringA; lundump.c has a function of its own by that name
#include "../../../external/lua-5.1.5/src/lapi.c"
#include "../../../external/lua-5.1.5/src/lcode.c"
#include "../../../external/lua-5.1.5/src/ldebug.c"
#include "../../../external/lua-5.1.5/src/ldo.c"
#include "../../../external/lua-5.1.5/src/ldump.c"
#include "../../../external/lua-5.1.5/src/lfunc.c"
#include "../../../external/lua-5.1.5/src/lgc.c"
#include "../../../external/lua-5.1.5/src/llex.c"
#include "../../../external/lua-5.1.5/src/lmem.c"
#include "../../../external/lua-5.1.5/src/lobject.c"
#include "../../../external/lua-5.1.5/src/lopcodes.c"
#include "../../../external/lua-5.1.5/src/lparser.c"
#include "../../../external/lua-5.1.5/src/lstate.c"
#include "../../../external/lua-5.1.5/src/lstring.c"
#include "../../../external/lua-5.1.5/src/ltable.c"
#include "../../../external/lua-5.1.5/src/ltm.c"
#include "../../../external/lua-5.1.5/src/lundump.c"
#include "../../../external/lua-5.1.5/src/lvm.c"
#include "../../../external/lua-5.1.5/src/lzio.c"
#include "../../../external/lua-5.1.5/src/lauxlib.c"
#include "../../../external/lua-5.1.5/src/lbaselib.c"
#include "../../../external/lua-5.1.5/src/lstrlib.c"
#include "../../../external/lua-5.1.5/src/ltablib.c"
#include "../../../external/lua-5.1.5/src/lmathlib.c"
#include "../../../external/lua-5.1.5/src/ldblib.c"
