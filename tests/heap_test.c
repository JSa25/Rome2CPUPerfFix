// heap.c on the real game DLL: the game's own allocator code is run (as the game runs it) before and after the part goes
// in: operator new (from just after its static-init check, which needs the game's TLS slot), its realloc for blocks over
// 80 bytes, and dlfree, which 265 places of the game call directly. Blocks keep their contents and never overlap,
// across threads, sizes on both sides of 16 KB and reallocs between the two heaps; the game's dlmalloc stays byte for
// byte apart from dlfree's first 8 bytes; memory comes back on trim; "the game's dlmalloc was used" follows its magic.
// usage: heap_test <empire.retail.dll>
#include "t.h"
#include "../src/heap.h"
#include "../src/heap.sites.h"

static void *(__cdecl *g_new)(size_t n, unsigned kind);   // operator new, entered at the site with its frame built
static void(__cdecl *g_free)(void *p);                    // dlfree, as its 265 callers call it
static void *(__cdecl *g_realloc)(void *self, void *p, size_t old, size_t n);   // the game's realloc; self is not read

static void *A(size_t n) { return g_new(n, 0); }
static void F(void *p) { g_free(p); }
static void *R(void *p, size_t old, size_t n) { return g_realloc(NULL, p, old, n); }   // old and n over 80: the dlrealloc path

static unsigned rnd(unsigned *s) { *s = *s * 1664525u + 1013904223u; return *s >> 8; }
static size_t pick(unsigned *s) {   // mostly small, some around the 2 KB cache and the 16 KB limit, a few large
    unsigned r = rnd(s) % 100;
    return r < 70 ? rnd(s) % 257 : r < 85 ? 1900 + rnd(s) % 300 : r < 95 ? 16000 + rnd(s) % 800 : r < 99 ? 20000 + rnd(s) % 200000 : 0;
}
static void fill(unsigned char *p, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) p[i] = (unsigned char)(seed + i * 7); }
static size_t wrong(const unsigned char *p, size_t n, unsigned seed) {
    for (size_t i = 0; i < n; i++) if (p[i] != (unsigned char)(seed + i * 7)) return i + 1;
    return 0;
}

// Blocks handed from thread to thread through shared slots, so frees come from other threads than the mallocs.
enum { THREADS = 8, LIVE = 512, SHARED = 256 };
typedef struct { unsigned char *p; size_t n; unsigned seed; } Block;
static Block *volatile g_shared[SHARED];
static volatile LONG g_errors;
static int g_rounds;

static void drop(Block *b) {
    if (wrong(b->p, b->n, b->seed)) InterlockedIncrement(&g_errors);
    F(b->p);
    HeapFree(GetProcessHeap(), 0, b);
}
static DWORD WINAPI worker(LPVOID arg) {
    unsigned s = (unsigned)(uintptr_t)arg * 2654435761u + 1;
    Block *live[LIVE] = {0};
    for (int i = 0; i < g_rounds; i++) {
        Block **slot = &live[rnd(&s) % LIVE], *b = *slot;
        unsigned op = rnd(&s) % 10;
        if (b && op < 2 && b->n > 80) {   // realloc: the kept part must survive, whichever heap the block moves to
            size_t n = 81 + pick(&s), keep = n < b->n ? n : b->n;
            unsigned char *q = R(b->p, b->n, n);
            if (!q || ((uintptr_t)q & 7) || wrong(q, keep, b->seed)) InterlockedIncrement(&g_errors);
            if (q) b->p = q, b->n = n, fill(q, n, b->seed);
        } else if (b && op < 4) {   // to another thread
            *slot = InterlockedExchangePointer((void *volatile *)&g_shared[rnd(&s) % SHARED], b);
        } else {
            if (b) drop(b);
            *slot = b = HeapAlloc(GetProcessHeap(), 0, sizeof *b);
            b->n = pick(&s), b->seed = rnd(&s), b->p = A(b->n);
            if (!b->p || ((uintptr_t)b->p & 7)) InterlockedIncrement(&g_errors);
            else fill(b->p, b->n, b->seed);
        }
    }
    for (int i = 0; i < LIVE; i++) if (live[i]) drop(live[i]);
    heap_thread_exit();   // what DllMain does when a thread ends
    return 0;
}
// The allocator alone: new / free of the game's common sizes, nothing written to the blocks.
static DWORD WINAPI speed(LPVOID arg) {
    unsigned s = (unsigned)(uintptr_t)arg * 2654435761u + 1;
    void *live[64] = {0};
    for (int i = 0; i < g_rounds; i++) {
        void **slot = &live[rnd(&s) % 64];
        if (*slot) F(*slot);
        *slot = A(rnd(&s) % 10 ? 16 + rnd(&s) % 240 : 256 + rnd(&s) % 3840);
    }
    for (int i = 0; i < 64; i++) F(live[i]);
    heap_thread_exit();
    return 0;
}
static double run(LPTHREAD_START_ROUTINE work, int threads, int rounds) {
    HANDLE h[THREADS];
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    g_rounds = rounds;
    QueryPerformanceCounter(&a);
    for (int i = 0; i < threads; i++) h[i] = CreateThread(NULL, 0, work, (LPVOID)(uintptr_t)(i + 1), 0, NULL);
    WaitForMultipleObjects((DWORD)threads, h, TRUE, INFINITE);
    QueryPerformanceCounter(&b);
    for (int i = 0; i < threads; i++) CloseHandle(h[i]);
    for (int i = 0; i < SHARED; i++) {
        Block *x = InterlockedExchangePointer((void *volatile *)&g_shared[i], NULL);
        if (x) drop(x);
    }
    return (double)(b.QuadPart - a.QuadPart) * 1000 / (double)f.QuadPart;
}

// The game's dlmalloc shows a message box when it finds no memory, then stops at an int3: never a window here.
static int WINAPI no_box(HWND w, const char *text, const char *title, UINT type) {
    (void)w, (void)type;
    printf("FAIL: the game's dlmalloc found no memory and wanted to show \"%s\": %s\n", title, text);
    ExitProcess(5);
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    CHECK(import_hook("MessageBoxA", (void *)no_box) && import_hook("MessageBoxW", (void *)no_box), "the game imports no MessageBoxA / W");
    uint8_t *alloc = site(&S_heap_alloc), *free_ = site(&S_heap_free), *realloc_ = site(&S_heap_realloc), *verify = site(&S_heap_verify),
            *trim = site(&S_heap_trim);
    CHECK(alloc && free_ && realloc_ && verify && trim, "the heap's sites are not the known code");
    if (t_failed) return t_done("heap");
    // operator new from the site on: its frame is sub esp,18h; push ebx; push esi; push edi (the head before the site,
    // the same in all three builds). The kind's tag table entry is set as the game's static init sets it (to an object
    // whose first byte is the tag the game writes into its page map for each block).
    static uint8_t tag_object[4];
    uint32_t *tags;
    memcpy(&tags, alloc + 0xC, 4);
    CHECK(alloc[-0x22] == 0x64 && !memcmp(alloc - 0x1C, "\x83\xEC\x18", 3) && alloc[-0x13] == 0x53 && alloc[-0xA] == 0x56 && alloc[-9] == 0x57,
          "operator new's head is not the known one");
    tags[0] = (uint32_t)(uintptr_t)tag_object;
    uint8_t code[11] = {0x83, 0xEC, 0x18, 0x53, 0x56, 0x57, 0xE9};
    uint8_t *s = stub(NULL, sizeof code);
    int32_t d = (int32_t)(alloc - (s + 11));
    memcpy(code + 7, &d, 4);
    memcpy(s, code, sizeof code);
    g_new = (void *)s, g_free = (void *)free_, g_realloc = (void *)(realloc_ - 0x115);
    CHECK(g_realloc && !memcmp(realloc_ - 0x115, "\x53\x8B\x5C\x24\x10\x57\x8B\x7C\x24\x18", 10), "the game's realloc head is not the known one");
    if (t_failed) return t_done("heap");

    // the game's dlmalloc: from its first function to its last (Steam +0x12A930 .. +0x12D343, the same size in all builds)
    uint8_t *dl = trim - 0x1FE0;
    enum { DL_LEN = 0x2A13 };
    static uint8_t before[DL_LEN];
    memcpy(before, dl, sizeof before);
    CHECK(heap_game_started() == 0, "the game's dlmalloc counts as used before its first call");

    // the game's own heap first: the same work the fix is then given, for the times
    run(worker, THREADS, 200000);
    double game1 = run(speed, 1, 1000000), game8 = run(speed, THREADS, 1000000);
    CHECK(g_errors == 0, "%ld blocks went wrong on the game's own heap: the test itself is wrong", g_errors);
    CHECK(heap_game_started() == 1, "the game's dlmalloc has been used, but does not count as used");

    CHECK(heap_install() == 1, "heap_install");
    unsigned off = (unsigned)(free_ - dl);
    CHECK(memcmp(before, dl, off) == 0 && memcmp(before + off + 8, dl + off + 8, DL_LEN - off - 8) == 0,
          "the game's dlmalloc code was changed outside dlfree's first 8 bytes");
    uint8_t *at[4] = {alloc + 0x10, realloc_ + 0x2C, verify + 0x64, free_};
    for (int i = 0; i < 4; i++) {
        HMODULE m = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, call_target(at[i]), &m);
        CHECK((at[i][0] == 0xE8 || (i == 3 && at[i][0] == 0xE9)) && m == GetModuleHandleA(NULL), "way in %d does not go to the fix", i);
    }
    CHECK(call_target(verify + 0x64) == (void *)heap_trim, "the game's trim does not go to heap_trim");

    run(worker, THREADS, 200000);
    CHECK(g_errors == 0, "%ld blocks lost their contents, overlapped or were misaligned", g_errors);
    double fix1 = run(speed, 1, 1000000), fix8 = run(speed, THREADS, 1000000);
    printf("1,000,000 new / free pairs a thread: game's heap %.0f ms (1 thread), %.0f ms (8 threads); with the fix %.0f ms, %.0f ms\n", game1, game8, fix1,
           fix8);
    CHECK(fix8 * 2 < game8, "8 threads are not twice as fast as on the game's one-lock heap");

    // single cases
    unsigned char *p = A(0), *q = A(0);
    CHECK(p && q && p != q, "new(0) gives a block of its own");
    F(p), F(q), F(NULL);
    p = A(100);
    fill(p, 100, 5);
    p = R(p, 100, 40000);   // from a pool to the game's heap
    CHECK(p && !wrong(p, 100, 5), "a block growing past 16 KB keeps its contents");
    fill(p, 40000, 6);
    p = R(p, 40000, 90);    // stays on the game's heap
    CHECK(p && !wrong(p, 90, 6), "a large block shrinking keeps its contents");
    q = R(p, 90, 0xFFFFFFF0u);
    CHECK(!q && !wrong(p, 90, 6), "an impossible realloc fails and leaves the block");
    F(p);
    p = A(5000);
    fill(p, 5000, 7);
    p = R(p, 5000, 200);    // a pool block shrinking stays in the pools
    CHECK(p && !wrong(p, 200, 7), "a pool block shrinking keeps its contents");
    F(p);

    // the thread's last error is the game's: untouched by new and free, also the first ones on a new thread
    SetLastError(1234);
    p = A(64), F(p), p = A(5000), F(p), p = A(100000), F(p);
    CHECK(GetLastError() == 1234, "new / free changed the thread's last error to %lu", GetLastError());

    // a write into a freed block (use-after-free in the game) must not make the cache hand out a block twice
    void **a = A(48), **b = A(48);
    F(a);                              // a is now the head of this thread's list for its size
    a[0] = b;                          // the stale write: a's link now names a live block
    void *c = A(48), *e = A(48);       // c is a again; e must not be b
    CHECK(c == (void *)a && e != (void *)b, "a block was handed out while still in use");
    if (e == (void *)b) return t_done("heap");   // b is out twice: freeing it twice would make its list a loop
    F(b), F(c), F(e);

    // large blocks are really freed, and trim gives the pools' free pieces back
    size_t free0, free1, largest;
    address_space(&free0, &largest);
    for (int round = 0; round < 3; round++) {
        static void *big[200], *small[20000];
        for (int i = 0; i < 200; i++) big[i] = A(1 << 20);
        for (int i = 0; i < 20000; i++) small[i] = A(1000);
        for (int i = 0; i < 200; i++) F(big[i]);
        for (int i = 0; i < 20000; i++) F(small[i]);
    }
    heap_trim();
    address_space(&free1, &largest);
    printf("address space free: %u MB before, %u MB after 3 rounds of 200 MB + 20 MB and a trim\n", (unsigned)(free0 >> 20), (unsigned)(free1 >> 20));
    CHECK(free1 + (32u << 20) > free0, "memory did not come back: %u MB less free", (unsigned)((free0 - free1) >> 20));
    heap_thread_exit();
    return t_done("heap");
}
