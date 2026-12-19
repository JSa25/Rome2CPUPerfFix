// Two render-list sorts, and the soldiers' draw lists of a battle sorted on several threads.
//
// The game sorts each list of draw items with std::sort, comparing through the pointers: an item's two 32-bit keys are
// read again for every comparison, and every comparison is a branch the CPU cannot predict. Here the keys are read once
// (the reads prefetched 32 items ahead) and the list is radix-sorted on them: ascending by key, items with equal keys in
// the order they came in. That is the order every release of this fix has given (the game's own sort is not stable:
// among equal keys it leaves whatever its swaps happened to leave).
// Rome II has no list job (Attila has one): the main thread walks the mesh nodes itself and, in the first node, merges,
// sorts and hands on 15 lists of every soldier mesh. With 8 logical processors or more those lists are merged first and
// sorted by that thread and up to three threads of ours, before the game's loop goes over them.
//
// In the game: both sorts are std::sort over item pointers, cdecl (first, last, ideal, pred), ascending by the unsigned
// 64-bit key at +0x68 (draw list: +0x6C compared first, then +0x68) / +0x40 (+0x44, then +0x40); pred is not used for
// the order. Their calls are pointed at the functions below; the game's sort functions stay as they are.
//@ draw_sort 0x14A8370 0x276   keys +0x6C, +0x68
//@ list_sort 0x14A7930 0x276   keys +0x44, +0x40
// The soldier meshes' vtable +0x138, thiscall (mesh, pass): list = mesh + 0x244 + pass * 0x54; merge(list) at +0x18;
// n = [list+8]; if n: draw sort([list+0xC], +n, n, pass) at +0x3D (its only caller); push_back each onto the master list
// [mesh+0x214] + 0x4C; return n.
//@ soldier 0x1543690 0x9F
// The list sort's four callers (vtable entries of other mesh kinds: merge, sort, return n), the call at +0x2E / +0x2A.
//@ list_a 0x1543520 0x3D
//@ list_b 0x15435A0 0x3D
//@ list_c 0x15C5180 0x3E
//@ list_d 0x15C51C0 0x3D
// In the main thread's node walk (+0x1503A00, a virtual function), the first node's block: node = this + 0xAC; mesh
// sort(meshes [node+0xC], + [node+8], n, x) at +0x48, cdecl; then for pass 0..14, for each mesh in that order: vtable
// +0xE8 (a getter), vtable +0x138 (pass). merge, thiscall (list): if byte [list+0x4C] == 1, the per-thread vectors go
// into the list's own (count +8, pointers +0xC), once. Named in two pieces around its call of the game's array new
// (+0x5F), which in the beta build reads another slot of the thread's data block: the rest is the same code in all three.
//@ block 0x1503ABE 0xD9
//@ merge 0x147EFE0 0x5F
//@ merge_rest 0x147F044 0xB4
#include "base.h"
#include "sort.sites.h"

enum { DRAW_KEY = 0x68, LIST_KEY = 0x40, BY_HAND = 32 };
struct kp { uint64_t key; void *item; };
static __thread struct kp *t_copy;   // this thread's room for two copies of a list (and one pair more); sort_thread_exit frees it
static __thread unsigned t_room;     // items a copy

static struct kp *room(unsigned n) {
    if (n > t_room) {
        DWORD err = GetLastError();   // the game's sort leaves it alone
        unsigned want = n + n / 2;
        if (t_copy) HeapFree(GetProcessHeap(), 0, t_copy);
        t_copy = n < 1u << 26 ? HeapAlloc(GetProcessHeap(), 0, (want * 2 + 1) * sizeof *t_copy) : NULL;
        t_room = t_copy ? want : 0;
        SetLastError(err);
    }
    return n <= t_room ? (struct kp *)(((uintptr_t)t_copy + 15) & ~(uintptr_t)15) : NULL;   // on 16 bytes: no pair lies across two cache lines
}

static inline uint64_t key_of(const void *item, unsigned at) {   // the low word first: compared as (high, low), as the game does
    uint64_t k;
    memcpy(&k, (const char *)item + at, 8);
    return k;
}
#define BYTE(pair, d) (((const uint8_t *)&(pair).key)[d])   // byte d of the key, 0 the lowest

// Insertion sort in place: faster for short lists; a long one only comes here when there is no memory. Kept out of
// line: inlined, it cost the long lists' loops 3 % in Attila (the compiler then runs short of registers there).
static __attribute__((noinline)) void by_hand(void **first, unsigned n, unsigned at) {
    for (unsigned i = 1; i < n; i++) {
        void *v = first[i];
        uint64_t k = key_of(v, at);
        unsigned j = i;
        for (; j && key_of(first[j - 1], at) > k; j--) first[j] = first[j - 1];
        first[j] = v;
    }
}

// Ascending by the key at item + at, equal keys in the order they came in.
static void sort_keys(void **first, void **last, unsigned at) {
    unsigned n = (unsigned)(last - first);
    struct kp *a = n > BY_HAND ? room(n) : NULL;
    if (!a) {
        by_hand(first, n, at);
        return;
    }
    struct kp *b = a + n;
    uint64_t any = 0, all = ~0ull;   // OR and AND of the keys
    for (unsigned i = 0; i < n; i++) {
        if (i + 32 < n) __builtin_prefetch((const char *)first[i + 32] + at);
        a[i].key = key_of(first[i], at), a[i].item = first[i];
        any |= a[i].key, all &= a[i].key;
    }
    // One pass a key byte, the lowest first, each keeping the order of the one before. A byte that is the same in every
    // key is skipped, and the table is only cleared and summed over lo..hi (every key's byte lies between the AND's and
    // the OR's).
    unsigned h[256];
    for (unsigned d = 0; d < 8; d++) {
        unsigned lo = (uint8_t)(all >> (8 * d)), hi = (uint8_t)(any >> (8 * d)), sum = 0;
        if (lo == hi) continue;
        memset(h + lo, 0, (hi - lo + 1) * sizeof *h);
        for (unsigned i = 0; i < n; i++) h[BYTE(a[i], d)]++;
        for (unsigned v = lo; v <= hi; v++) {
            unsigned c = h[v];
            h[v] = sum, sum += c;
        }
        for (unsigned i = 0; i < n; i++) b[h[BYTE(a[i], d)]++] = a[i];
        struct kp *t = a;
        a = b, b = t;
    }
    for (unsigned i = 0; i < n; i++) first[i] = a[i].item;
}

// The first node's lists sorted below, in the order the game's loop meets them; t_next: the next one it will meet.
struct task { void **first; unsigned n; };
static __thread struct task *t_task;
static __thread unsigned t_tasks, t_count, t_next;   // room, lists sorted, lists met

void sort_thread_exit(void) {   // DLL_THREAD_DETACH
    if (t_copy) HeapFree(GetProcessHeap(), 0, t_copy);
    if (t_task) HeapFree(GetProcessHeap(), 0, t_task);
    t_copy = NULL, t_room = 0, t_task = NULL, t_tasks = t_count = 0;
}

static void __cdecl draw_sort(void **first, void **last, int ideal, void *pred) {
    (void)ideal, (void)pred;
    unsigned n = (unsigned)(last - first);
    if (n > 1 && t_next < t_count) {
        if (t_task[t_next].first == first && t_task[t_next].n == n) {   // that list, as it was sorted: nothing to do
            t_next++;
            return;
        }
        t_count = 0;   // another list (one that changed since): from here on every list is sorted again, as before
    }
    sort_keys(first, last, DRAW_KEY);
}
static void __cdecl list_sort(void **first, void **last, int ideal, void *pred) {
    (void)ideal, (void)pred;
    sort_keys(first, last, LIST_KEY);
}

// Every call of a sort, pointed at `to`, or none: each caller must be the known code and its call lead to the known sort.
static int redirect(struct site *sort, struct site *const *caller, const uint8_t *at, int n, void *to, const char *name) {
    uint8_t *fn = site(sort), *call[4];
    if (!fn) return 0;
    for (int i = 0; i < n; i++) {
        if (!(call[i] = site(caller[i]))) return 0;
        if (call_target(call[i] += at[i]) != fn) return say("%s: a call does not lead to the known sort - not replaced", name), 0;
    }
    for (int i = 0; i < n; i++) call_to(call[i], to);
    say("%s replaced (key extraction + radix sort)", name);
    return 1;
}

// 1: both sorts; 2: one of them (each is right alone); 0: none
static int g_draw_in;
int sort_install(void) {
    static struct site *const draw[] = {&S_soldier}, *const list[] = {&S_list_a, &S_list_b, &S_list_c, &S_list_d};
    static const uint8_t draw_at[] = {0x3D}, list_at[] = {0x2E, 0x2E, 0x2A, 0x2E};
    g_draw_in = redirect(&S_draw_sort, draw, draw_at, 1, draw_sort, "draw-list sort");
    int n = g_draw_in + redirect(&S_list_sort, list, list_at, 4, list_sort, "render-list sort (+0x44/+0x40)");
    return n == 2 ? 1 : n ? 2 : 0;
}

// ---- the soldiers' draw lists on several threads. After the game's mesh sort of the first node, if every mesh in it is
// a soldier mesh, this thread merges every list (the game's own merge, on the thread that would have called it), then
// it and the helpers sort them; then the game's loop runs as it is: its merges find nothing to do, and its sort calls
// meet the lists in the order they were sorted here and return at once (draw_sort). A list after merge and sort depends
// on that list alone, so nothing else changes. The helpers run sort_keys and nothing else: no game code, no allocator of
// the game, nothing shared but the list they hold.
enum { PASSES = 15, LISTS = 0x244, LIST_SIZE = 0x54, MIN_ITEMS = 8192 };   // fewer items than that in the node: not worth waking anyone
static struct task *volatile g_task;   // the lists being handed out: the t_task of the thread that holds g_busy
static volatile LONG g_next, g_open, g_left, g_looking, g_busy;
static HANDLE g_wake;
static int g_helpers, g_running;
static void(__thiscall *g_merge)(void *list);
static void(__cdecl *g_mesh_sort)(void **first, void **last, int ideal, void *pred);
static void *g_soldier;

// A list is taken with a compare-and-swap on the next index, so a thread that read an old index can only take one
// that is still free; and no thread is in here when the next node's lists are handed out (g_looking), so none checks
// an index against one node's count and takes it in the next.
static void take_lists(void) {
    for (LONG i; (i = g_next) < g_open;)
        if (InterlockedCompareExchange(&g_next, i + 1, i) == i) {
            struct task t = g_task[i];
            sort_keys(t.first, t.first + t.n, DRAW_KEY);
            InterlockedDecrement(&g_left);
        }
}

static DWORD WINAPI helper(LPVOID unused) {
    (void)unused;
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        InterlockedIncrement(&g_looking);
        take_lists();
        InterlockedDecrement(&g_looking);
    }
}

// t_count = the lists of this node, merged and sorted. Left at 0 (the game's loop does it all, as before): another kind
// of mesh in the node, a small node, another node has the helpers, no memory.
static void sort_lists(uint8_t **mesh, unsigned meshes) {
    for (unsigned m = 0; m < meshes; m++)
        if ((*(void ***)mesh[m])[0x138 / 4] != g_soldier) return;
    if (!meshes || InterlockedCompareExchange(&g_busy, 1, 0)) return;
    DWORD err = GetLastError();
    while (g_looking) YieldProcessor();   // a helper that woke late is still looking at the last node's numbers
    if (meshes * PASSES > t_tasks) {
        if (t_task) HeapFree(GetProcessHeap(), 0, t_task);
        t_tasks = (t_task = HeapAlloc(GetProcessHeap(), 0, meshes * PASSES * 2 * sizeof *t_task)) ? meshes * PASSES * 2 : 0;
    }
    unsigned lists = 0, items = 0;
    for (unsigned pass = 0; t_tasks && pass < PASSES; pass++)   // the game's loop order: pass by pass, mesh by mesh
        for (unsigned m = 0; m < meshes; m++) {
            uint8_t *list = mesh[m] + LISTS + pass * LIST_SIZE;
            g_merge(list);
            unsigned n = *(unsigned *)(list + 8);
            items += n;
            if (n > 1) t_task[lists++] = (struct task){*(void ***)(list + 0xC), n};
        }
    if (lists > 1 && items >= MIN_ITEMS) {
        if (!g_wake) g_wake = CreateSemaphoreW(NULL, 0, 64, NULL);
        while (g_wake && g_running < g_helpers) {
            // 256 KB of address space each, not the exe's default stack: the 32-bit game has none to spare
            HANDLE h = CreateThread(NULL, 256 << 10, helper, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
            if (!h) break;
            // the main thread waits for a helper that holds a list: one step above normal, so it is not parked in the
            // middle of one when every core is busy
            SetThreadPriority(h, THREAD_PRIORITY_ABOVE_NORMAL);
            CloseHandle(h);
            g_running++;
        }
        if (g_running) {
            g_task = t_task, g_next = 0, g_left = (LONG)lists;
            InterlockedExchange(&g_open, (LONG)lists);
            ReleaseSemaphore(g_wake, g_running, NULL);
            take_lists();
            for (unsigned spin = 0; g_left; spin++)   // a helper is finishing the list it took
                if (spin < 4000) YieldProcessor(); else SwitchToThread();
            InterlockedExchange(&g_open, 0);
            t_count = lists;
        }
    }
    SetLastError(err);
    InterlockedExchange(&g_busy, 0);
}

static void __cdecl mesh_sort(void **first, void **last, int ideal, void *pred) {
    g_mesh_sort(first, last, ideal, pred);
    t_count = t_next = 0;
    sort_lists((uint8_t **)first, (unsigned)(last - first));
}

// Needs the draw-list sort above (sort_install first).
int parsort_install(void) {
    static const char what[] = "soldier draw lists on several threads";
    if (!g_draw_in) return say("%s: not installed (it needs the draw-list sort)", what), 0;
    uint8_t *block = site(&S_block), *soldier = site(&S_soldier), *merge = site(&S_merge), *rest = site(&S_merge_rest);
    if (!block || !soldier || !merge || !rest) return 0;
    if (call_target(soldier + 0x18) != merge || rest != merge + 0x64) return say("%s: the soldier meshes' list function does not call the known merge - not installed", what), 0;
    SYSTEM_INFO si;
    GetSystemInfo(&si);   // the game's own threads keep theirs: one helper from 8 logical processors, three from 16
    g_helpers = si.dwNumberOfProcessors >= 16 ? 3 : si.dwNumberOfProcessors >= 12 ? 2 : si.dwNumberOfProcessors >= 8;
    if (!g_helpers) return say("%s: left out (fewer than 8 logical processors)", what), 0;
    g_soldier = soldier, g_merge = (void *)merge, g_mesh_sort = call_target(block + 0x48);
    call_to(block + 0x48, mesh_sort);
    say("soldier draw lists sorted on %d threads (the main thread + %d helpers)", g_helpers + 1, g_helpers);
    return 1;
}
