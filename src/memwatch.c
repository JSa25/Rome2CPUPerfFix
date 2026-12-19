// The address-space watch. The 32-bit game runs out of address space with big mods and does not check for it: a pack
// file's view that could not be mapped is read at address 0 (in Attila a player's game crashed so, leaving a battle;
// Rome II reads its views the same way, notes/memwatch.md). A file map or a VirtualAlloc of the game that fails is
// logged with the address space left, and a thread writes a line each time the largest free block of address space
// falls under 512 / 256 / 128 / 64 MB, so a crash log shows how close the game was. Nothing is tried again: Rome II has
// no allocator fix whose spare memory a retry could use.
//
// In the game (all three builds): MapViewOfFile and MapViewOfFileEx are used in two functions, FUN_10107610 and
// FUN_1010aca0, which map a stretch of a pack file: a reserve-only VirtualAlloc probe for a free address
// (MEM_RESERVE | MEM_TOP_DOWN), MapViewOfFileEx there, and where that gives nothing, MapViewOfFile. Every other use of
// VirtualAlloc commits. None passes an address.
#include "base.h"

static LPVOID(WINAPI *real_map)(HANDLE, DWORD, DWORD, DWORD, SIZE_T);
static LPVOID(WINAPI *real_alloc)(LPVOID, SIZE_T, DWORD, DWORD);
static volatile LONG g_map_lines = 40, g_alloc_lines = 20;   // a failing loop must not fill the log

static LPVOID WINAPI my_map(HANDLE h, DWORD access, DWORD hi, DWORD lo, SIZE_T n) {
    LPVOID p = real_map(h, access, hi, lo, n);
    if (p) return p;
    DWORD err = GetLastError();
    size_t all, big;
    if (InterlockedDecrement(&g_map_lines) >= 0) {
        address_space(&all, &big);
        say("memory: game file map (MapViewOfFile) of %lu KB FAILED (error %lu; address space %u MB free, largest free block %u MB)", (DWORD)(n >> 10), err,
            (unsigned)(all >> 20), (unsigned)(big >> 20));
    }
    SetLastError(err);
    return p;
}

static LPVOID WINAPI my_alloc(LPVOID a, SIZE_T n, DWORD type, DWORD protect) {
    LPVOID p = real_alloc(a, n, type, protect);
    if (p || !(type & MEM_COMMIT)) return p;   // reserve only: the map's address probe, whose failure the map that follows shows
    DWORD err = GetLastError();
    size_t all, big;
    if (InterlockedDecrement(&g_alloc_lines) >= 0) {
        address_space(&all, &big);
        say("memory: game VirtualAlloc of %lu KB FAILED (error %lu; address space %u MB free, largest free block %u MB)", (DWORD)(n >> 10), err, (unsigned)(all >> 20),
            (unsigned)(big >> 20));
    }
    SetLastError(err);
    return p;
}

// One walk of the address space every 5 s, at the lowest priority (Attila's measurement: 3 ms with 10,000 regions,
// 14 ms with 40,000; nothing a frame notices).
static DWORD WINAPI low_water(LPVOID arg) {
    (void)arg;
    static const unsigned marks[4] = {512, 256, 128, 64};
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (unsigned next = 0, mb; next < 4;) {
        size_t all, big;
        Sleep(5000);
        address_space(&all, &big);
        if ((mb = (unsigned)(big >> 20)) >= marks[next]) continue;
        while (next < 4 && mb < marks[next]) next++;   // the marks passed at once: one line
        say("memory: address space getting low - largest free block %u MB, %u MB free in all%s", mb, (unsigned)(all >> 20),
            mb < 128 ? " (the game may crash when it next loads something big)" : "");
    }
    return 0;
}

// 1: both imports watched, 2: one of them, 0: none. Called only with [mod] crash_logging on.
int memwatch_install(void) {
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    size_t all, big;
    void *was;
    int n = 0;
    real_map = (void *)GetProcAddress(k, "MapViewOfFile");   // before the hooks go in: another thread may call at once
    real_alloc = (void *)GetProcAddress(k, "VirtualAlloc");
    if ((was = import_hook("MapViewOfFile", my_map))) real_map = was, n++;
    if ((was = import_hook("VirtualAlloc", my_alloc))) real_alloc = was, n++;
    HANDLE t = CreateThread(NULL, 64 << 10, low_water, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);   // a small stack: address space is what the game lacks
    if (t) CloseHandle(t);
    address_space(&all, &big);
    say("memory watch: %d of 2 game imports watched (file maps, VirtualAlloc); address space now %u MB free, largest free block %u MB", n, (unsigned)(all >> 20),
        (unsigned)(big >> 20));
    return n == 2 ? 1 : n ? 2 : 0;
}
