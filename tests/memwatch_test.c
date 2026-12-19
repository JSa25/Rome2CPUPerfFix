// memwatch.c on the real game DLL: the game's own pack-file map function (FUN_10107610) and its own VirtualAlloc
// wrapper (FUN_11011bb0) run through the hooked imports. Maps that work are untouched and silent; a map that fails for
// lack of address space gives the game the same nothing and error as before, with one line; the map's address probe
// stays quiet; a failed commit is logged with Windows' error kept; the line caps hold; the low-water thread logs each
// mark once, within its 5 s. usage: memwatch_test <empire.retail.dll>
#include "t.h"
#include <winioctl.h>

int memwatch_install(void);

// What the game's map function fills in: the view and the first byte asked for. It takes the mapping handle from its
// object's +0xC, allocates the pair with the game's malloc and stores the pair's address in *out.
typedef struct { uint8_t *view, *data; } Pair;
typedef struct { DWORD x[3]; HANDLE mapping; } MapObj;
static void(__thiscall *g_map)(MapObj *self, Pair **out, DWORD offset_low, DWORD offset_high, DWORD bytes);
static void *(__cdecl *g_valloc)(void *unused, SIZE_T bytes);   // VirtualAlloc(NULL, bytes, MEM_COMMIT | MEM_RESERVE | MEM_TOP_DOWN, PAGE_READWRITE)
// The game's malloc needs its thread-local state, which a DLL mapped without its start-up code does not have: the map
// function's one call of it (at +0x8) goes here in this test.
static void *__cdecl pair_alloc(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }

// ---- the log, read back
static wchar_t g_path[MAX_PATH];
static const char *text(void) {
    static char b[1 << 16];
    HANDLE f = CreateFileW(g_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD n = 0;
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, b, sizeof b - 1, &n, NULL), CloseHandle(f);
    b[n] = 0;
    return b;
}
static int count(const char *what) {
    int n = 0;
    for (const char *s = text(); (s = strstr(s, what)) != NULL; s++) n++;
    return n;
}
static const char *last_line(void) {
    const char *t = text(), *e = t + strlen(t);
    while (e > t && (e[-1] == '\n' || e[-1] == '\r')) e--;
    while (e > t && e[-1] != '\n') e--;
    return e;
}

// ---- address space taken away
enum { MB = 1 << 20, VIEW = 256 * MB };
static void *g_held[64];
static int g_holding;
static size_t largest(void) {
    size_t all, big;
    address_space(&all, &big);
    return big;
}
// Every free block of that size or more is cut down to 4 MB less than it, from its start: the largest free block is
// then just under the size asked for, wherever Windows would have put a reservation of its own choice.
static void hold_down_to(size_t bytes) {
    for (;;) {
        MEMORY_BASIC_INFORMATION m, big = {0};
        for (uint8_t *a = (uint8_t *)0x10000; VirtualQuery(a, &m, sizeof m) == sizeof m; a = (uint8_t *)m.BaseAddress + m.RegionSize) {
            if (m.State == MEM_FREE && m.RegionSize > big.RegionSize) big = m;
            if ((uint8_t *)m.BaseAddress + m.RegionSize < a) break;
        }
        uintptr_t start = ((uintptr_t)big.BaseAddress + 0xFFFF) & ~(uintptr_t)0xFFFF, end = (uintptr_t)big.BaseAddress + big.RegionSize;
        if (big.RegionSize < bytes || g_holding == 64 || !(g_held[g_holding] = VirtualAlloc((void *)start, end - start - (bytes - 4 * MB), MEM_RESERVE, PAGE_NOACCESS))) return;
        g_holding++;
    }
}
static void let_go(void) {
    while (g_holding) VirtualFree(g_held[--g_holding], 0, MEM_RELEASE);
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    // the two game functions, the same code in the three builds (tools: Steam / beta / GOG)
    static const unsigned map_at[NBUILDS] = {0x107610, 0x1028D0, 0x107610}, valloc_at[NBUILDS] = {0x1011BB0, 0xFED2B0, 0x1011BB0};
    uint8_t *map = g_game + map_at[g_build], *valloc = g_game + valloc_at[g_build];
    CHECK(!memcmp(map, "\x83\xEC\x18\x56\x6A\x08\x8B\xF1\xE8", 9) && !memcmp(map + 0x117, "\xC2\x10\x00", 3) &&
              !memcmp(valloc, "\x6A\x04\x68\x00\x30\x10\x00\xFF\x74\x24\x10\x6A\x00\xFF\x15", 15) && valloc[0x13] == 0xC3,
          "the game's map function and VirtualAlloc wrapper are not where they were");
    if (t_failed) return t_done("memwatch");
    call_to(map + 8, (void *)pair_alloc);
    g_map = (void *)map, g_valloc = (void *)valloc;

    wchar_t file[MAX_PATH];
    GetTempPathW(MAX_PATH, g_path);
    _snwprintf(g_path + wcslen(g_path), 48, L"enginefix32_memwatch_%lu.log", GetCurrentProcessId());
    _snwprintf(file, MAX_PATH, L"%ls.pack", g_path);
    g_log = CreateFileW(g_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    // a 256 MB file of nothing (sparse: no disk space), mapped as the game maps its packs
    HANDLE f = CreateFileW(file, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    DWORD got;
    CHECK(f != INVALID_HANDLE_VALUE && DeviceIoControl(f, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &got, NULL) && SetFilePointer(f, VIEW, NULL, FILE_BEGIN) == VIEW && SetEndOfFile(f),
          "the sparse test file could not be made (%lu)", GetLastError());
    MapObj obj = {.mapping = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL)};
    CHECK(obj.mapping != NULL, "CreateFileMapping (%lu)", GetLastError());
    if (t_failed) return t_done("memwatch");

    // ---- maps that work, before and after the hooks go in: the game gets the same view, data pointer and size
    static const struct { DWORD offset, bytes; } ok[] = {{0, 65536}, {0x12345, 0x54321}, {0x00FFFFFF, 1}, {0x01000000, 16 * MB}, {0x0ABC0001, 0x3FFFF}, {VIEW - 4096, 4096}};
    enum { OK = sizeof ok / sizeof *ok };
    struct { size_t before, size; DWORD first; } was[OK];
    Pair *p;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < OK; i++) {
            MEMORY_BASIC_INFORMATION m = {0};
            p = NULL;
            g_map(&obj, &p, ok[i].offset, 0, ok[i].bytes);
            CHECK(p && p->view && p->data, "map %d was not made (%lu)", i, GetLastError());
            if (!p || !p->view) continue;
            VirtualQuery(p->view, &m, sizeof m);
            if (!pass) was[i].before = (size_t)(p->data - p->view), was[i].size = m.RegionSize, was[i].first = p->data[0];
            else CHECK(was[i].before == (size_t)(p->data - p->view) && was[i].size == m.RegionSize && was[i].first == p->data[0], "map %d differs with the hooks in", i);
            CHECK((size_t)(p->data - p->view) == (ok[i].offset & 0xFFFF) && m.RegionSize >= ok[i].bytes + (ok[i].offset & 0xFFFF), "map %d: data %u bytes into a view of %u", i,
                  (unsigned)(p->data - p->view), (unsigned)m.RegionSize);
            UnmapViewOfFile(p->view);
        }
        if (!pass) {
            CHECK(memwatch_install() == 1, "memwatch_install");
            CHECK(count("] memory watch: 2 of 2 game imports watched (file maps, VirtualAlloc); address space now ") == 1 && strstr(text(), " MB free, largest free block ") &&
                      count("\r\n") == 1, "the install line: %s", text());
        }
    }
    CHECK(count("\r\n") == 1, "maps that work wrote lines: %s", text());

    // ---- no block of 256 MB is free: the game gets a pair of nothing and Windows' error, as without the watch, and one line
    hold_down_to(VIEW);
    CHECK(largest() < VIEW, "the address space could not be filled");
    for (int i = 0; i < 2; i++) {
        p = NULL;
        SetLastError(0);
        g_map(&obj, &p, i ? 0 : 0x12345, 0, i ? VIEW : VIEW - 0x12345);
        DWORD err = GetLastError();
        CHECK(p && !p->view && !p->data && err == ERROR_NOT_ENOUGH_MEMORY, "a map that fails: pair %p, view %p, error %lu", (void *)p, p ? (void *)p->view : NULL, err);
        CHECK(strstr(last_line(), i ? "] memory: game file map (MapViewOfFile) of 262144 KB FAILED (error 8; address space "
                                    : "] memory: game file map (MapViewOfFile) of 262080 KB FAILED (error 8; address space ") &&
                  strstr(last_line(), " MB free, largest free block ") && strstr(last_line(), " MB)\r\n") && !strstr(last_line(), "tried again"),
              "the line of a failed map: %s", last_line());
    }
    // both began with the game's address probe (a reserve-only VirtualAlloc) failing: no line for that
    CHECK(count("game VirtualAlloc") == 0 && count("\r\n") == 3, "the address probe was logged: %s", text());
    let_go();

    // ---- the game's own VirtualAlloc wrapper: a failure is logged and the error stays
    void *block = g_valloc(NULL, 65536);
    CHECK(block != NULL && count("game VirtualAlloc") == 0, "a VirtualAlloc that works");
    VirtualFree(block, 0, MEM_RELEASE);
    SetLastError(0);
    block = g_valloc(NULL, 0x7FF00000);   // more than this process has
    DWORD err = GetLastError();
    char want[80];
    _snprintf(want, sizeof want, "] memory: game VirtualAlloc of 2096128 KB FAILED (error %lu; address space ", err);
    CHECK(!block && err == ERROR_NOT_ENOUGH_MEMORY && strstr(last_line(), want) && strstr(last_line(), " MB free, largest free block ") && strstr(last_line(), " MB)\r\n"),
          "a VirtualAlloc that fails (error %lu): %s", err, last_line());
    // ---- a failing loop does not fill the log: 40 file-map lines, 20 VirtualAlloc lines
    obj.mapping = NULL;
    for (int i = 0; i < 45; i++) g_map(&obj, &p, 0, 0, 65536), g_valloc(NULL, 0x7FF00000);
    CHECK(count("game file map") == 40 && count("game VirtualAlloc") == 20, "%d file-map lines (40 at most), %d VirtualAlloc lines (20 at most)", count("game file map"),
          count("game VirtualAlloc"));

    // ---- the low-water thread: under 512 MB one line; then under 256 and 128 at once one line, with the warning; then
    // under 64; each within its 5 s walk
    static const struct { size_t below; const char *end; } marks[] = {{512 * MB, " MB free in all\r\n"}, {100 * MB, " MB free in all (the game may crash when it next loads something big)\r\n"},
                                                                       {60 * MB, " MB free in all (the game may crash when it next loads something big)\r\n"}};
    CHECK(count("getting low") == 0, "a low-water line while the largest free block is %u MB", (unsigned)(largest() >> 20));
    for (int i = 0; i < 3 && !t_failed; i++) {
        hold_down_to(marks[i].below);
        DWORD t0 = GetTickCount(), waited = 0;
        unsigned mb = (unsigned)(largest() >> 20);
        while (count("getting low") <= i && (waited = GetTickCount() - t0) < 7000) Sleep(50);
        _snprintf(want, sizeof want, "] memory: address space getting low - largest free block %u MB, ", mb);
        CHECK(count("getting low") == i + 1 && waited <= 5500 && strstr(last_line(), want) && strstr(last_line(), marks[i].end), "mark %d (largest free block %u MB): %d lines after %lu ms: %s",
              i, mb, count("getting low"), waited, last_line());
    }
    Sleep(5600);   // one more walk: no line twice, and none for a mark passed together with another
    CHECK(count("getting low") == 3, "%d low-water lines for three falls", count("getting low"));
    let_go();
    CloseHandle(f), CloseHandle(g_log);
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    return t_done("memwatch");
}
