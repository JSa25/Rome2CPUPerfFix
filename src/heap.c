// The game's memory allocator, opt-in (heapfix_on.txt): blocks over 80 bytes go to one dlmalloc heap behind one lock.
// With this part, blocks up to 16 KB come from 8 dlmalloc pools, each with its own lock, with a small per-thread cache
// in front; larger blocks stay on the game's own heap, which gives their address space back.
//
// In the game: its dlmalloc is entered from outside at four places only (every rel32 call / jmp / jcc and every
// relocated pointer of .text checked, all three builds): one call of dlmalloc (in the game's operator new), one of
// dlrealloc (in its realloc for blocks over 80 bytes), one of dlmalloc_trim ("Verifying heaps..."), and dlfree, which
// the game calls directly from 265 places (224 in the beta). The three single calls are pointed at the functions below;
// dlfree gets a detour at its start. The game's dlmalloc is otherwise not touched and is called as it is.
//@ heap_alloc   0x0FF842 0x15   operator new after its static-init check: push n; ebx = tag table[kind]; call dlmalloc at +0x10
//@ heap_realloc 0x106E75 0x31   realloc, new size over 80: push n ... push p; call dlrealloc at +0x2C
//@ heap_verify  0x11AEF0 0x8C   "Verifying heaps...": call dlmalloc_trim at +0x64
//@ heap_free    0x12C930 0x64D  dlfree, whole: detour over sub esp,1Ch; push esi; mov esi,[esp+24h] (8 bytes, no relative operand, no jump into them)
//@ heap_trim    0x12C910 0x1A   dlmalloc_trim: cmp dword ptr [mparams.magic],0 (operand at +2); jne; call init_mparams; push gm; call sys_trim
#include "base.h"
#include "heap.h"
#include "heap.sites.h"

// ---- the pools: dlmalloc 2.8.6 (Doug Lea, public domain) as mspaces, set up like Attila's (64 KB pieces =
// dwAllocationGranularity, mmap threshold 256 KB) and unlike the game's heap in two measured ways (there)
#define ONLY_MSPACES 1
#define MSPACES 1
#define FOOTERS 1                // a block knows its pool: it can be freed from any thread
#define HAVE_MORECORE 0
#define DEFAULT_GRANULARITY ((size_t)64U << 10)
#define DEFAULT_MMAP_THRESHOLD ((size_t)256U << 10)   // never reached: only blocks up to 16 KB come here
// giving memory back on frees took 1-4 ms a call in Attila (stutter), so the pools trim by themselves only at 64 MB and
// never scan for unused pieces; the game's own trim still does both (heap_trim)
#define DEFAULT_TRIM_THRESHOLD ((size_t)64U << 20)
#define MAX_RELEASE_CHECK_RATE MAX_SIZE_T
#define DLMALLOC_EXPORT static   // only what is called here stays in the DLL
// a pool's own bookkeeping found broken (a block written past its end, freed twice): the crash log records it as heap
// corruption (no C library abort() in this DLL)
#define ABORT RaiseException(0xC0000374, EXCEPTION_NONCONTINUABLE, 0, NULL)
#define NO_MALLINFO 1
#define NO_MALLOC_STATS 1
#define MALLOC_FAILURE_ACTION
// The lock, one word: a spin lock that gives the core away every 2048 spins (Attila: the lowest average on 2 to 32 CPUs)
#define USE_LOCKS 2
#define MLOCK_T LONG
static int spin(volatile LONG *w) {
    for (unsigned n = 0; *w || InterlockedExchange(w, 1);) {
        __builtin_ia32_pause();
        if ((++n & 2047) == 0) SleepEx(0, FALSE);
    }
    return 0;
}
#define INITIAL_LOCK(l) (*(l) = 0)
#define DESTROY_LOCK(l) (0)
#define ACQUIRE_LOCK(l) spin(l)
#define RELEASE_LOCK(l) InterlockedExchange((l), 0)
#define TRY_LOCK(l) (InterlockedExchange((l), 1) == 0)
static MLOCK_T malloc_global_mutex;
static void *pool_map(size_t n);
static int pool_unmap(void *a, size_t n);
#define MMAP(n) pool_map(n)
#define DIRECT_MMAP(n) pool_map(n)
#define MUNMAP(a, n) pool_unmap(a, n)
#undef FORCEINLINE   // windows.h makes it extern inline, which dlmalloc's static functions cannot be
#define FORCEINLINE __inline__ __attribute__((always_inline))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wexpansion-to-defined"
#pragma GCC diagnostic ignored "-Wnull-pointer-arithmetic"
#include "dlmalloc/malloc-2.8.6.c"
#pragma GCC diagnostic pop

// Which 64 KB of the address space are the pools' (Windows hands memory out in 64 KB units): a free tells a pool block
// from one of the game's heap with one byte read and no lock. Allocated when the part goes in (it is opt-in).
static volatile uint8_t *g_ours;
static void mark(void *a, size_t n, uint8_t v) {
    for (uintptr_t i = (uintptr_t)a >> 16, end = ((uintptr_t)a + n - 1) >> 16; i <= end; i++) g_ours[i] = v;
}
static void *pool_map(size_t n) {
    void *p = VirtualAlloc(NULL, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) return MFAIL;
    mark(p, n, 1);
    return p;
}
static int pool_unmap(void *a, size_t n) {   // the range can span several VirtualAllocs: each is released whole
    mark(a, n, 0);
    for (char *p = a; n;) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery(p, &m, sizeof m) || m.BaseAddress != p || m.AllocationBase != p || m.State != MEM_COMMIT || m.RegionSize > n ||
            !VirtualFree(p, 0, MEM_RELEASE))
            return -1;
        p += m.RegionSize;
        n -= m.RegionSize;
    }
    return 0;
}

// ---- a thread's cache: its freed blocks of up to 2 KB, by usable size in 16-byte steps, so the common free / malloc
// pair takes no lock. At most 32 a size and 256 KB in all a thread (address space is what a cache costs).
enum { POOLS = 8, SMALL = 16384, CACHED = 2048, CLASSES = CACHED / 16 + 1, PER_CLASS = 32, CACHE_BYTES = 256 << 10 };
struct cache { mspace pool; unsigned bytes; void *bin[CLASSES]; uint8_t n[CLASSES]; };
static mspace g_pool[POOLS];
static volatile LONG g_threads;
static __thread struct cache *t_cache;

static struct cache *cache(void) {
    if (t_cache || !g_pool[0]) return t_cache;
    DWORD err = GetLastError();   // the game's malloc and free must leave the thread's last error as the game left it
    if ((t_cache = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *t_cache)))
        t_cache->pool = g_pool[(unsigned)InterlockedIncrement(&g_threads) % POOLS];
    SetLastError(err);
    return t_cache;
}

// A cached block's link to the next is in its first 4 bytes, and once more XOR a per-session value in the next 4: a
// game write after its free (a use-after-free) breaks the pair, and the list ends there instead of handing out garbage.
static uintptr_t g_key = 0x9E3779B9u;
static void link_to(void *p, void *next) { ((void **)p)[0] = next, ((uintptr_t *)p)[1] = (uintptr_t)next ^ g_key; }
static void *next_of(const void *p) {
    void *n = ((void *const *)p)[0];
    return ((uintptr_t)n ^ g_key) == ((const uintptr_t *)p)[1] && n && !((uintptr_t)n & 7) && g_ours[(uintptr_t)n >> 16] ? n : NULL;
}

static void *pool_alloc(size_t n) {
    struct cache *c = cache();
    if (!c) return mspace_malloc(g_pool[0], n);
    if (n > CACHED) return mspace_malloc(c->pool, n);
    unsigned k = n ? (unsigned)(n + 15) >> 4 : 1;   // class k: blocks with at least k * 16 usable bytes
    void *p = c->bin[k];
    if (!p) return mspace_malloc(c->pool, (size_t)k << 4);
    void *next = next_of(p);
    c->bin[k] = next;
    c->bytes -= (unsigned)mspace_usable_size(p);
    if (--c->n[k] && !next) {   // the list was cut: its other blocks are lost and no longer count
        unsigned lost = c->n[k] * (k << 4);
        c->bytes = c->bytes > lost ? c->bytes - lost : 0;
        c->n[k] = 0;
    }
    return p;
}

static void pool_free(void *p) {
    size_t u = mspace_usable_size(p);
    unsigned k = (unsigned)(u >> 4);
    struct cache *c = k && k < CLASSES ? cache() : NULL;
    if (c && c->n[k] < PER_CLASS && c->bytes + u <= CACHE_BYTES) {
        link_to(p, c->bin[k]);
        c->bin[k] = p;
        c->n[k]++;
        c->bytes += (unsigned)u;
    } else
        mspace_free(g_pool[0], p);   // FOOTERS: it goes to the block's own pool, whichever is named
}

static void cache_empty(struct cache *c) {
    for (unsigned k = 0; k < CLASSES; k++) {
        for (void *p = c->bin[k], *next; p; p = next) {
            next = next_of(p);
            mspace_free(g_pool[0], p);
        }
        c->bin[k] = NULL;
        c->n[k] = 0;
    }
    c->bytes = 0;
}

void heap_thread_exit(void) {   // DLL_THREAD_DETACH: the thread's cached blocks go back to their pools
    if (!t_cache) return;
    cache_empty(t_cache);
    HeapFree(GetProcessHeap(), 0, t_cache);
    t_cache = NULL;
}

// ---- the game's four ways in
static void *(__cdecl *game_malloc)(size_t);
static void(__cdecl *game_free)(void *);   // dlfree's first 8 bytes, then the rest of it
static void *(__cdecl *game_realloc)(void *, size_t);
static void(__cdecl *game_trim)(void);    // the game's copy takes no argument (pad 0 is compiled in)

static void failed(const char *what, size_t n) {
    static LONG lines = 20;
    size_t all, largest;
    if (InterlockedDecrement(&lines) < 0) return;
    address_space(&all, &largest);
    say("%s of %u bytes FAILED (address space: %u MB free, largest free block %u MB)", what, (unsigned)n, (unsigned)(all >> 20),
        (unsigned)(largest >> 20));
}

static void *__cdecl my_malloc(size_t n) {
    void *p = n <= SMALL ? pool_alloc(n) : NULL;
    if (!p && !(p = game_malloc(n))) failed("malloc", n);   // also when the pools are out of address space
    return p;
}

static void __cdecl my_free(void *p) {
    if (g_ours[(uintptr_t)p >> 16]) pool_free(p);
    else if (p) game_free(p);
}

static void *__cdecl my_realloc(void *p, size_t n) {
    void *q;
    if (!p) return my_malloc(n);
    if (!g_ours[(uintptr_t)p >> 16]) {   // a block of the game's heap stays there, also when it shrinks
        if (!(q = game_realloc(p, n))) failed("realloc", n);
        return q;
    }
    if (n <= SMALL && (q = mspace_realloc(g_pool[0], p, n))) return q;
    if (!(q = game_malloc(n))) return failed("realloc", n), NULL;   // as realloc: the old block stays valid
    size_t old = mspace_usable_size(p);
    memcpy(q, p, old < n ? old : n);
    pool_free(p);
    return q;
}

// The game's trim ("Verifying heaps...", and the memory watch after a failed file map): its own heap, then this
// thread's cache and every pool's free pieces. With the part off: nothing (2.4.1 trimmed nothing either).
void __cdecl heap_trim(void) {
    if (!game_trim) return;
    game_trim();
    if (t_cache) cache_empty(t_cache);
    for (int i = 0; i < POOLS; i++) mspace_trim(g_pool[i], 0);
}

int heap_game_started(void) {
    uint8_t *trim = site(&S_heap_trim);
    return trim && **(volatile uint32_t **)(trim + 2) != 0;   // mparams.magic: set by init_mparams, at dlmalloc's first use
}

int heap_install(void) {
    uint8_t *alloc = site(&S_heap_alloc), *free_ = site(&S_heap_free), *realloc_ = site(&S_heap_realloc), *verify = site(&S_heap_verify);
    if (!alloc || !free_ || !realloc_ || !verify) return 0;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    g_key ^= (uintptr_t)t.QuadPart * 2654435761u ^ (uintptr_t)(t.QuadPart >> 32) ^ GetCurrentProcessId();
    mspace made[POOLS];
    if (!(g_ours = VirtualAlloc(NULL, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)))
        return say("the memory pools could not be set up - the game keeps its own heap"), 0;
    for (int i = 0; i < POOLS; i++)
        if (!(made[i] = create_mspace(0, 1))) return say("the memory pools could not be set up - the game keeps its own heap"), 0;
    game_malloc = call_target(alloc + 0x10), game_realloc = call_target(realloc_ + 0x2C), game_trim = call_target(verify + 0x64);
    if (!(game_free = detour(free_, my_free, 8))) return say("the memory pools could not be set up - the game keeps its own heap"), 0;
    memcpy(g_pool, made, sizeof made);   // the pools exist from here; the detour above sends only game blocks on until then
    // free (above) and realloc first: they take blocks of either heap, so the game's code is consistent after every one
    // of these writes
    call_to(realloc_ + 0x2C, my_realloc);
    call_to(verify + 0x64, heap_trim);
    call_to(alloc + 0x10, my_malloc);
    say("memory allocator (heapfix_on.txt): blocks up to 16 KB come from 8 pools (grown in 64 KB pieces like the game's heap, "
        "nothing reserved up front); larger blocks stay on the game's heap");
    return 1;
}
