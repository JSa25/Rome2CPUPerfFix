// sort.c on the real game DLL.
// 1. The two sorts, through the game's own calling functions (the soldier meshes' list function for the draw sort, the
//    list sort's four callers in turn), on many lists: with the fix a list must come out ascending by key with equal
//    keys in the order they came in, item for item (the test works that order out itself); the game's own sort, run
//    before the fix goes in, must give the same keys in the same places and the same items.
// 2. The soldiers' lists of one node, through the game's one-node function (+0x14ADAC0: the same loop as the first
//    node's block in +0x1503A00, which the fix hooks and which cannot run here; its mesh sort call is pointed where the
//    fix points the block's) with the game's mesh sort, list functions, merge and push_back, on built scenes (a node,
//    meshes, 15 lists a mesh in per-thread vectors, master lists). Reference: the same with the sort calls pointed at
//    the test's own stable sort. With the fix, on one thread and with the helper threads, every list, master list and
//    total must be that, item for item; and the game's own sorts must leave the same keys and items. Two probes prove
//    that a list sorted ahead is not sorted again in the game's loop, and that a list changed since is.
// Objects are the game's layout as its code reads it (see notes/sort.md). Only the game's array new / delete are pointed
// at the test's memory: a helper thread that allocated through the game would stop the test.
// With -DOLD_FIX (build/sort/old.sh) Rome II 2.4.1's src/sortfix.c is compiled in, read-only, and must give the test's
// order too, lists and node scenes: so old and new agree item for item.
// usage: sort_test <empire.retail.dll>     (it runs itself twice more, with one sort's code changed: "only one fits")
#include "t.h"
#include "../src/sort.sites.h"
#include <stdlib.h>
#include <tlhelp32.h>
#ifdef OLD_FIX
#include "../../../src/sortfix.c"   // its draw_sort and list_sort
#endif

int sort_install(void);
int parsort_install(void);
void sort_thread_exit(void);

// the one-node function, thiscall (unused, node), ret 4: written by tools/sites.py from "//@ node 0x14ADAC0 0xE1"
static struct site S_node = {{0x14ADAC0, 0x14872C0, 0x14AD8C0}, {0x34A64B01, 0xEBE84AAE, 0xDB7E8BBA}, 0xE1, "node", 0};
typedef unsigned(__thiscall *caller_fn)(void *obj, unsigned pass);   // merge, sort (and hand on), return the count
typedef void(__thiscall *node_fn)(void *unused, void *node);
typedef void(__cdecl *sort_fn)(void **first, void **last, int ideal, void *pred);

static __thread unsigned t_rs;
static unsigned rnd(unsigned n) { t_rs = t_rs * 1103515245u + 12345u; return (t_rs >> 8) % n; }
static uint64_t key64(const void *item, unsigned at) { uint64_t k; memcpy(&k, (const uint8_t *)item + at, 8); return k; }

// ---- the order the fix must give: ascending by key, equal keys as they came in
struct numbered { uint64_t key; unsigned place; void *item; };
static __thread struct numbered *t_numbered;
static int by_key_then_place(const void *a, const void *b) {
    const struct numbered *x = a, *y = b;
    return x->key != y->key ? (x->key > y->key ? 1 : -1) : (x->place > y->place) - (x->place < y->place);
}
static int by_address(const void *a, const void *b) { return (*(void *const *)a > *(void *const *)b) - (*(void *const *)a < *(void *const *)b); }
static void stable(void **list, unsigned n, unsigned at) {
    for (unsigned i = 0; i < n; i++) t_numbered[i] = (struct numbered){key64(list[i], at), i, list[i]};
    qsort(t_numbered, n, sizeof *t_numbered, by_key_then_place);
    for (unsigned i = 0; i < n; i++) list[i] = t_numbered[i].item;
}
static void __cdecl ref_draw(void **first, void **last, int ideal, void *pred) { (void)ideal, (void)pred; stable(first, (unsigned)(last - first), 0x68); }
static void __cdecl ref_list(void **first, void **last, int ideal, void *pred) { (void)ideal, (void)pred; stable(first, (unsigned)(last - first), 0x40); }

// ---- the calls: 0 the soldier meshes' list function (draw sort), 1..4 the list sort's callers
static uint8_t *g_call_fn[5];
static const uint8_t g_call_at[5] = {0x3D, 0x2E, 0x2E, 0x2A, 0x2E};
static const unsigned g_list_at[5] = {0x244, 0x214, 0x100, 0x104, 0x118}, g_pass[5] = {0, 0, 0, 5, 0};
static void point_sorts(void *draw, void *list) {
    for (int i = 0; i < 5; i++) call_to(g_call_fn[i] + g_call_at[i], i ? list : draw);
}

// ---- 1. the sorts
enum { ITEM = 0x80, MAXN = 30000, SIZES = 24, PATTERNS = 14, RANDOM = 300 };
static uint8_t *g_items;     // MAXN items: its number at +0, keys at +0x68 / +0x6C and +0x40 / +0x44
static void **g_list, **g_want, **g_in, **g_master;
static const unsigned g_size[SIZES] = {0, 1, 2, 3, 31, 32, 33, 34, 40, 41, 42, 43, 47, 48, 49, 63, 64, 65, 100, 257, 1000, 4097, 12000, MAXN};
static const unsigned g_at[2] = {0x68, 0x40};

// list `id` of n items for the sort with its keys at `at`: keys by pattern, the items in a shuffled order
static void make(unsigned id, unsigned n, unsigned pattern, unsigned at) {
    t_rs = id * 2654435761u + 99;
    for (unsigned i = 0; i < n; i++) {
        uint64_t r = (uint64_t)rnd(1 << 16) << 48 | (uint64_t)rnd(1 << 16) << 32 | (uint64_t)rnd(1 << 16) << 16 | rnd(1 << 16), k;
        switch (pattern) {
        case 0: k = r; break;                                                      // 64 random bits
        case 1: k = 5; break;                                                      // all equal
        case 2: k = r % 2; break;                                                  // 2, 3, 7, 50, 600 different keys
        case 3: k = r % 3 << 32; break;
        case 4: k = r % 7 * 0x100000001ull; break;
        case 5: k = r % 50; break;
        case 6: k = (r % 2 << 51 | 7ull << 39) + 100 + (r >> 8) % 300; break;        // a few ids and a 16-bit number
        case 7: k = i; break;                                                      // rising, falling, with and without equal keys
        case 8: k = n - i; break;
        case 9: k = i / 5; break;
        case 10: k = (n - i) / 9; break;
        case 11: k = i < n / 2 ? i : n - i; break;                                 // up and down again
        case 12: k = (uint64_t)(0x7FFFFFFEu + r % 4) << 32 | (0x7FFFFFFEu + (r >> 8) % 4); break;   // around the sign bit of both words
        default: k = r % 5 << 56 | r % 3 << 24 | (i % 16 * 3 + (r % 5 == 0)); break;   // a sawtooth; the top, a middle and the low byte differ
        }
        memcpy(g_items + i * ITEM + at, &k, 8);
        g_list[i] = g_items + i * ITEM;
    }
    if (pattern < 7 || pattern > 11)
        for (unsigned i = n; i > 1; i--) { unsigned j = rnd(i); void *t = g_list[i - 1]; g_list[i - 1] = g_list[j]; g_list[j] = t; }
}
// One list (already merged) through call c: the list sort's callers take one in turn. Returns what the call returned.
static unsigned through(int c, void **items, unsigned n) {
    static uint8_t obj[0x300], owner[0x60];
    memset(obj, 0, sizeof obj), memset(owner, 0, sizeof owner);
    uint8_t *l = obj + g_list_at[c];   // pass 0 (list_c takes only pass 5, and its one list)
    *(unsigned *)(l + 4) = *(unsigned *)(l + 8) = n, *(void ***)(l + 0xC) = items;
    if (!c) *(uint8_t **)(obj + 0x214) = owner;   // the soldier mesh's owner: master list at +0x4C
    *(unsigned *)(owner + 0x4C) = MAXN, *(void ***)(owner + 0x54) = g_master;
    unsigned r = ((caller_fn)(void *)g_call_fn[c])(obj, g_pass[c]);
    if (!c && (*(unsigned *)(owner + 0x50) != n || memcmp(g_master, items, n * sizeof *items))) r = ~0u;   // handed on as sorted
    return r;
}
// Every list through the game's calling functions for sort w (they call the game's sort before the fix goes in, ours
// after). exact: item for item the stable order; else the same key in every place and the same items. Returns the lists that fail.
static int lists_wrong(int w, int exact) {
    int bad = 0;
    unsigned at = g_at[w];
    for (unsigned k = 0; k < SIZES * PATTERNS + RANDOM; k++) {
        unsigned n = k < SIZES * PATTERNS ? g_size[k / PATTERNS] : (t_rs = k, rnd(4) ? 33 + rnd(700) : rnd(6000)), wrong = 0;
        make(k, n, k % PATTERNS, at);
        memcpy(g_want, g_list, n * sizeof *g_list), memcpy(g_in, g_list, n * sizeof *g_list);
        stable(g_want, n, at);
        wrong = through(w ? 1 + k % 4 : 0, g_list, n) != n;
        if (exact) wrong |= memcmp(g_list, g_want, n * sizeof *g_list) != 0;
        else {
            for (unsigned i = 0; i < n; i++) wrong |= key64(g_list[i], at) != key64(g_want[i], at);
            memcpy(g_want, g_list, n * sizeof *g_list);
            qsort(g_want, n, sizeof *g_want, by_address), qsort(g_in, n, sizeof *g_in, by_address);
            wrong |= memcmp(g_want, g_in, n * sizeof *g_in) != 0;
        }
        if (wrong && !bad++) printf("  sort %d, list %u (%u items, pattern %u): %s\n", w, k, n, k % PATTERNS, exact ? "not the stable order" : "other keys or items than the stable order");
    }
    return bad;
}
static double now_ns(void) {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e9 / (double)f.QuadPart;
}
static double sort_ns(int w, unsigned n) {   // an item; a new list every time (one sorted again and again is learned by the branch predictor)
    unsigned reps = 600000 / n;
    double sum = 0;
    for (unsigned r = 0; r < reps; r++) {
        make(5000 + r, n, 6, g_at[w]);
        double t0 = now_ns();
        through(w ? 2 : 0, g_list, n);
        sum += now_ns() - t0;
    }
    return sum / reps / n;
}

// ---- 2. the node: memory (one arena a thread, emptied for each scene) and scenes
enum { ARENA = 160 << 20, THREADS = 4, PASSES = 15, SOLDIER_LISTS = 0x244, OTHER_LISTS = 0x214, LIST = 0x54 };
static __thread uint8_t *t_arena;
static __thread unsigned t_used;
static void *take(unsigned n) {
    n = (n + 15) & ~15u;
    if (!t_arena || t_used + n > ARENA) { printf("FAIL: the game allocated on a thread without an arena, or %u bytes too many\n", n); ExitProcess(5); }
    void *p = t_arena + t_used;
    t_used += n;
    return memset(p, 0, n);
}
static void *__cdecl game_new(unsigned bytes, int flag) { (void)flag; return take(bytes ? bytes : 1); }   // +0x100FF820 (bytes, 0)
static void __cdecl game_delete(void *p) { (void)p; }

enum { SOLDIERS, OTHER, MIXED };
struct scene { uint8_t *node, **mesh, **owner; unsigned meshes, owners; };
static void *g_vt_soldier[0x150 / 4], *g_vt_other[0x150 / 4];
static int g_probe;   // 1: a list sorted ahead is changed in place in the game's loop; 2: and an earlier list of it gets one item more
static volatile int g_in_loop, g_probed;
static uint8_t *g_probe_list[2];
static void **g_probe_was;   // probe 2: the pass-10 list's pointer array before it changed, and its count
static unsigned g_probe_n;
static void probe(const struct scene *s);
static int __thiscall mesh_key(uint8_t *mesh) {   // vtable +0xE8: what the game's mesh sort compares (the loop calls it too)
    if (g_probe && g_in_loop && !g_probed) g_probed = 1, probe((const struct scene *)*(void **)(mesh + 0x18));
    return *(int *)(mesh + 0x10);
}

// one of the engine's lists at l: n pointers spread over the threads' vectors (sometimes a few already in the list's
// own vector), marked as needing a merge
static void fill_list(uint8_t *l, void **src, unsigned n) {
    uint8_t *tv = take(THREADS * 12);
    *(unsigned *)(l + 0x34) = THREADS, *(uint8_t **)(l + 0x38) = tv;
    *(unsigned **)(l + 0x44) = take((THREADS + 1) * 4);   // the merge writes each thread's offset here
    unsigned own = n > 4 && rnd(8) == 0 ? rnd(n / 2) : 0;
    if (own) {
        void **d = take(own * 4);
        memcpy(d, src, own * 4);
        *(unsigned *)(l + 4) = *(unsigned *)(l + 8) = own, *(void ***)(l + 0xC) = d;
    }
    for (unsigned t = 0, at = own, left = n - own; t < THREADS; t++) {
        unsigned c = t == THREADS - 1 ? left : rnd(left + 1);
        void **d = take(c * 4 + 4);
        memcpy(d, src + at, c * 4);
        *(unsigned *)(tv + t * 12) = *(unsigned *)(tv + t * 12 + 4) = c, *(void ***)(tv + t * 12 + 8) = d;
        at += c, left -= c;
    }
    l[0x4C] = n != own || rnd(2);
}
static uint8_t *list_of(uint8_t *mesh, unsigned pass) { return mesh + (*(void ***)mesh == g_vt_soldier ? SOLDIER_LISTS : OTHER_LISTS) + pass * LIST; }
static void build(struct scene *s, unsigned seed, int kind, unsigned meshes, unsigned items, unsigned big) {
    t_used = 0, t_rs = seed * 2654435761u + 1;
    uint8_t *pool = take(items * ITEM + 16);
    for (unsigned i = 0; i < items; i++) {
        uint8_t *it = pool + i * ITEM;
        *(unsigned *)it = i;
        *(unsigned *)(it + 0x68) = rnd(4) ? rnd(300) : rnd(0xFFFFFF);   // many equal keys
        *(unsigned *)(it + 0x6C) = rnd(3);
        *(unsigned *)(it + 0x40) = rnd(50);
        *(unsigned *)(it + 0x44) = rnd(2);
    }
    s->meshes = meshes, s->owners = meshes / 3 + 1;
    s->mesh = take(meshes * 4 + 4), s->owner = take(s->owners * 4);
    for (unsigned i = 0; i < s->owners; i++) s->owner[i] = take(0x60);
    void **scratch = take((big + 300) * 4);
    for (unsigned i = 0; i < meshes; i++) {
        uint8_t *m = take(0x740);
        int soldier = kind == SOLDIERS || (kind == MIXED && i != meshes / 2);
        *(void ***)m = soldier ? g_vt_soldier : g_vt_other;
        *(unsigned *)(m + 0x14) = i;
        *(const struct scene **)(m + 0x18) = s;   // for the probe (the game's code does not read +0x18 of a mesh here)
        if (soldier) *(uint8_t **)(m + 0x214) = s->owner[rnd(s->owners)];
        for (unsigned p = 0; p < PASSES; p++) {
            unsigned r = rnd(100), n = r < 40 ? 0 : r < 50 ? 1 : r < 60 ? 2 + rnd(31) : r < 97 ? 33 + rnd(260) : big ? rnd(big) : 5;
            if (!items) n = 0;
            for (unsigned k = 0; k < n; k++) scratch[k] = pool + rnd(items) * ITEM;
            fill_list(list_of(m, p), scratch, n);
        }
        s->mesh[i] = m;
    }
    // a different sort key for every mesh, in a shuffled order
    for (unsigned i = meshes; i > 1; i--) { unsigned j = rnd(i); uint8_t *t = s->mesh[i - 1]; s->mesh[i - 1] = s->mesh[j]; s->mesh[j] = t; }
    for (unsigned i = 0; i < meshes; i++) *(int *)(s->mesh[i] + 0x10) = (int)(i * 7 + 3);
    for (unsigned i = meshes; i > 1; i--) { unsigned j = rnd(i); uint8_t *t = s->mesh[i - 1]; s->mesh[i - 1] = s->mesh[j]; s->mesh[j] = t; }
    // the node, already merged (its merge, +0x11561A80, is another function and not the fix's business)
    s->node = take(0x100);
    void **nm = take(meshes * 4 + 4);
    memcpy(nm, s->mesh, meshes * 4);
    *(unsigned *)(s->node + 4) = *(unsigned *)(s->node + 8) = meshes, *(void ***)(s->node + 0xC) = nm;
    for (unsigned p = 0; p < PASSES; p++) *(unsigned *)(s->node + 0x58 + p * 4) = *(unsigned *)(s->node + 0x94 + p * 4) = 0xDDDDDDDD;
}
// Everything the node leaves behind. seq: the items in their order, by number. keys: the keys in their order and which
// items a list holds, whatever their order (what the game's own sorts and a stable one have in common).
struct left { uint64_t seq, keys; };
static void mix(uint64_t *h, unsigned v) { *h = (*h ^ v) * 0x100000001B3ull; }
static void items_into(struct left *r, unsigned c, unsigned **d, unsigned at) {   // at: the key the list is sorted by
    unsigned which = 0;
    mix(&r->seq, c), mix(&r->keys, c);
    for (unsigned k = 0; k < c; k++) mix(&r->seq, *d[k]), mix(&r->keys, d[k][at / 4]), mix(&r->keys, d[k][at / 4 + 1]), which += *d[k] * 2654435761u + 1;
    mix(&r->keys, which);
}
static struct left result(const struct scene *s) {
    struct left r = {0xCBF29CE484222325ull, 0xCBF29CE484222325ull};
    unsigned nm = *(unsigned *)(s->node + 8);
    uint8_t **order = *(uint8_t ***)(s->node + 0xC);
    for (int both = 0; both < 2; both++) {
        uint64_t *h = both ? &r.keys : &r.seq;
        mix(h, nm);
        for (unsigned i = 0; i < nm; i++) mix(h, *(unsigned *)(order[i] + 0x14));
        for (unsigned p = 0; p < PASSES; p++) mix(h, *(unsigned *)(s->node + 0x58 + p * 4)), mix(h, *(unsigned *)(s->node + 0x94 + p * 4));
        for (unsigned i = 0; i < s->meshes; i++)
            for (unsigned p = 0; p < PASSES; p++) {
                uint8_t *l = list_of(s->mesh[i], p);
                mix(h, l[0x4C]);
                for (unsigned t = 1; t <= THREADS; t++) mix(h, (*(unsigned **)(l + 0x44))[t]);
            }
    }
    for (unsigned i = 0; i < s->meshes; i++)
        for (unsigned p = 0; p < PASSES; p++) {
            uint8_t *l = list_of(s->mesh[i], p);
            items_into(&r, *(unsigned *)(l + 8), *(unsigned ***)(l + 0xC), *(void ***)s->mesh[i] == g_vt_soldier ? 0x68 : 0x40);
        }
    for (unsigned i = 0; i < s->owners; i++) items_into(&r, *(unsigned *)(s->owner[i] + 0x50), *(unsigned ***)(s->owner[i] + 0x54), 0x68);
    return r;
}

enum { SCENES = 60 };
static node_fn g_node;
static struct left g_stable[SCENES], g_games[SCENES];
static volatile LONG g_bad;
static void run(struct scene *s) {
    g_in_loop = g_probed = 0;
    g_node(NULL, s->node);
}
static struct left run_scene(unsigned seed) {
    struct scene s;
    int kind = seed % 10 == 7 ? OTHER : seed % 10 == 8 ? MIXED : SOLDIERS;
    unsigned meshes = seed % 12 == 0 ? 1 : seed % 12 == 1 ? 2 : 3 + seed * 7 % 120;
    if (seed == SCENES - 1) build(&s, seed, SOLDIERS, 8, 30000, 20000);   // the last scene: long lists
    else build(&s, seed, kind, meshes, seed % 15 == 2 ? 0 : 500 + seed * 131 % 9000, seed % 6 == 3 ? 4000 : 0);
    run(&s);
    return result(&s);
}
// scenes that are not, item for item, what the node leaves with a stable sort (and, in keys and items, the game's own)
static int scene_wrong(unsigned seed) {
    struct left r = run_scene(seed);
    return r.seq != g_stable[seed].seq || r.keys != g_games[seed].keys;
}
static int scenes_wrong(void) {
    int bad = 0;
    for (unsigned seed = 0; seed < SCENES; seed++) bad += scene_wrong(seed);
    return bad;
}
static DWORD WINAPI second_node(LPVOID unused) {   // more soldier nodes on another thread while the first thread runs its own
    (void)unused;
    t_arena = VirtualAlloc(NULL, ARENA, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    t_numbered = VirtualAlloc(NULL, MAXN * sizeof *t_numbered, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (int r = 0; r < 3; r++) InterlockedExchangeAdd(&g_bad, scenes_wrong());
    sort_thread_exit();
    return 0;
}
static double node_ms(void) {   // a node of 600 meshes: the median of 15
    double v[15];
    for (int r = 0; r < 15; r++) {
        struct scene s;
        build(&s, 1000 + (unsigned)r, SOLDIERS, 600, 30000, 0);
        double t0 = now_ns();
        run(&s);
        v[r] = (now_ns() - t0) / 1e6;
    }
    for (int i = 1; i < 15; i++) for (int j = i; j && v[j - 1] > v[j]; j--) { double t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
    return v[7];
}

// The probes: at the loop's first call of a mesh's key, every list is merged and sorted ahead. Two neighbours of a later
// list (pass 14) are swapped in place: its sort call then still matches what was sorted, and must leave it so. With
// probe 2 an earlier list of that mesh (pass 10) gets one more item to merge: its sort call no longer matches, and from
// there on every list is sorted again, the swapped one too.
static int ascending(const uint8_t *l) {
    unsigned n = *(unsigned *)(l + 8);
    void **d = *(void ***)(l + 0xC);
    for (unsigned i = 1; i < n; i++) if (key64(d[i - 1], 0x68) > key64(d[i], 0x68)) return 0;
    return 1;
}
static void probe(const struct scene *s) {
    g_probe_list[0] = g_probe_list[1] = NULL;
    for (unsigned i = 0; i < s->meshes && !g_probe_list[0]; i++) {
        uint8_t *late = list_of(s->mesh[i], 14), *early = list_of(s->mesh[i], 10);
        unsigned n = *(unsigned *)(late + 8);
        void **d = *(void ***)(late + 0xC);
        unsigned m = *(unsigned *)(early + 8);
        void **e = *(void ***)(early + 0xC);
        if (late[0x4C] || early[0x4C] || !ascending(late)) continue;   // not merged and sorted ahead
        if (m < 2 || key64(e[0], 0x68) == key64(e[m - 1], 0x68)) continue;   // probe 2 wants keys that differ there
        for (unsigned k = 1; k < n; k++)
            if (key64(d[k - 1], 0x68) < key64(d[k], 0x68)) {
                void *t = d[k - 1];
                d[k - 1] = d[k], d[k] = t;
                g_probe_list[0] = late;
                break;
            }
        if (g_probe_list[0] && g_probe == 2) {
            uint8_t *tv = *(uint8_t **)(early + 0x38);
            void **one = take(4);
            g_probe_was = *(void ***)(early + 0xC), g_probe_n = *(unsigned *)(early + 8);
            one[0] = g_probe_was[0];
            *(unsigned *)tv = *(unsigned *)(tv + 4) = 1, *(void ***)(tv + 8) = one, early[0x4C] = 1;
            g_probe_list[1] = early;
        }
    }
}
static sort_fn g_fix_mesh_sort;
static void __cdecl loop_mark(void **first, void **last, int ideal, void *pred) {   // the fix's mesh sort call, then the loop
    g_fix_mesh_sort(first, last, ideal, pred);
    g_in_loop = 1;
}
static int probe_wrong(int which) {
    struct scene s;
    build(&s, 77, SOLDIERS, 60, 20000, 0);
    unsigned before = 0;
    g_probe = which;
    run(&s);
    g_probe = 0;
    if (!g_probe_list[0]) return printf("  probe %d: no list to change\n", which), 1;
    if (which == 2) before = *(unsigned *)(g_probe_list[1] + 8);
    int late_sorted = ascending(g_probe_list[0]);
    if (which == 1) return late_sorted ? printf("  probe 1: a list sorted ahead was sorted again in the loop\n"), 1 : 0;
    if (!late_sorted || !ascending(g_probe_list[1]) || before < 3) return printf("  probe 2: after a changed list the loop's lists are not sorted again\n"), 1;
    // after the node, the changed list's old pointer array (still in memory) as another list with the old count, its
    // items reversed: that is a sort, not the task the list once was
    uint8_t list[0x54] = {0};
    for (unsigned i = 0; i < g_probe_n / 2; i++) { void *t = g_probe_was[i]; g_probe_was[i] = g_probe_was[g_probe_n - 1 - i], g_probe_was[g_probe_n - 1 - i] = t; }
    *(unsigned *)(list + 8) = g_probe_n, *(void ***)(list + 0xC) = g_probe_was;
    through(0, g_probe_was, g_probe_n);
    return ascending(list) ? 0 : (printf("  probe 2: a sort call after the node was taken for a list sorted before it\n"), 1);
}

static int our_threads(void) {   // threads that started in this program's code: the helpers do, Windows' own pool threads do not
    typedef LONG(WINAPI *query_fn)(HANDLE, int, void *, ULONG, ULONG *);
    query_fn query = (query_fn)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = {.dwSize = sizeof te};
    int n = 0;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        HANDLE h = te.th32OwnerProcessID == GetCurrentProcessId() ? OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID) : NULL;
        void *start = NULL;
        HMODULE m = NULL;
        if (h && query(h, 9, &start, sizeof start, NULL) >= 0 &&   // 9: ThreadQuerySetWin32StartAddress
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, start, &m) && m == GetModuleHandleA(NULL))
            n++;
        if (h) CloseHandle(h);
    }
    CloseHandle(snap);
    return n;
}
static int ours(const void *at) {   // the call at `at` goes into this program
    HMODULE m = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, call_target(at), &m);
    return *(const uint8_t *)at == 0xE8 && m == GetModuleHandleA(NULL);
}

// "only one of the two sorts fits": one sort's code is changed before the fix looks at it
static int partial(const char *which) {
    int draw = which[0] == 'd';
    uint8_t *fn = site(draw ? &S_draw_sort : &S_list_sort), x;
    for (int i = 0; i < 5; i++) g_call_fn[i] = site(i ? (i == 1 ? &S_list_a : i == 2 ? &S_list_b : i == 3 ? &S_list_c : &S_list_d) : &S_soldier);
    CHECK(fn && g_call_fn[0] && g_call_fn[1] && g_call_fn[2] && g_call_fn[3] && g_call_fn[4], "the sorts are not the known code");
    if (t_failed) return 1;
    S_draw_sort.known = S_list_sort.known = 0;   // looked at again: with the changed byte
    x = fn[0x200] ^ 0xFF, poke(fn + 0x200, &x, 1);
    CHECK(sort_install() == 2, "sort_install with one sort changed");
    for (int i = 0; i < 5; i++) CHECK(ours(g_call_fn[i] + g_call_at[i]) == (draw == (i > 0)), "call %d: the wrong calls were redirected", i);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    CHECK(parsort_install() == (!draw && si.dwNumberOfProcessors >= 8), "the parallel part goes in with the draw-list sort only");
    return t_failed != 0;
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    if (argc > 2) return partial(argv[2]);
    uint8_t *ds = site(&S_draw_sort), *ls = site(&S_list_sort), *block = site(&S_block), *merge = site(&S_merge), *node = site(&S_node);
    for (int i = 0; i < 5; i++) g_call_fn[i] = site(i ? (i == 1 ? &S_list_a : i == 2 ? &S_list_b : i == 3 ? &S_list_c : &S_list_d) : &S_soldier);
    CHECK(ds && ls && block && merge && site(&S_merge_rest) && node && g_call_fn[0] && g_call_fn[1] && g_call_fn[2] && g_call_fn[3] && g_call_fn[4],
          "the sorts, the block or the one-node function are not the known code");
    if (t_failed) return t_done("sort");
    CHECK(call_target(node + 0x43) == call_target(block + 0x48), "the one-node function and the block call different mesh sorts");
    g_node = (node_fn)(void *)node;
    g_items = VirtualAlloc(NULL, MAXN * ITEM, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_list = VirtualAlloc(NULL, 4 * MAXN * sizeof *g_list, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_want = g_list + MAXN, g_in = g_want + MAXN, g_master = g_in + MAXN;
    t_numbered = VirtualAlloc(NULL, MAXN * sizeof *t_numbered, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    t_arena = VirtualAlloc(NULL, ARENA, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (unsigned i = 0; i < MAXN; i++) *(unsigned *)(g_items + i * ITEM) = i;
    // the game's array new and delete, as merge calls them (push_back uses the same two), need the game's heap: ours
    jump(call_target(merge + 0x5F), game_new, 5);
    jump(call_target(merge + 0x85), game_delete, 5);
    g_vt_soldier[0xE8 / 4] = g_vt_other[0xE8 / 4] = (void *)mesh_key;
    g_vt_soldier[0x138 / 4] = g_call_fn[0], g_vt_other[0x138 / 4] = g_call_fn[1];   // the other kind: lists at +0x214, the list sort, no master list
    void *game_sort[2] = {call_target(g_call_fn[0] + 0x3D), call_target(g_call_fn[1] + 0x2E)};

    // ---- the game's own sorts and node: the keys and the items the fix must give too
    for (int w = 0; w < 2; w++) CHECK(lists_wrong(w, 0) == 0, "the game's own sort %d and the test's stable order do not have the same keys and items", w);
    for (unsigned seed = 0; seed < SCENES; seed++) g_games[seed] = run_scene(seed);
    double game_ns[2][3], game_node = node_ms();
    for (int w = 0; w < 2; w++) game_ns[w][0] = sort_ns(w, 160), game_ns[w][1] = sort_ns(w, 4000), game_ns[w][2] = sort_ns(w, 20000);
    // ---- the node with a stable sort (the test's own, in place of the game's): what the fix must give item for item
    point_sorts(ref_draw, ref_list);
    for (unsigned seed = 0; seed < SCENES; seed++) g_stable[seed] = run_scene(seed);
    CHECK(scenes_wrong() == 0, "the node gives two results for one scene, or a stable sort changes more than the order of equal keys: the test is wrong");
    {   // the reference is a merged, sorted, handed-on scene at all
        struct scene s;
        build(&s, 5, SOLDIERS, 40, 3000, 0);
        run(&s);
        unsigned lists = 0, handed = 0, master = 0, sorted = 1;
        for (unsigned i = 0; i < s.meshes; i++)
            for (unsigned p = 0; p < PASSES; p++) {
                uint8_t *l = list_of(s.mesh[i], p);
                lists += *(unsigned *)(l + 8) > 1, handed += *(unsigned *)(l + 8), sorted &= ascending(l) && !l[0x4C];
            }
        for (unsigned i = 0; i < s.owners; i++) master += *(unsigned *)(s.owner[i] + 0x50);
        CHECK(sorted && lists > 100 && handed == master && *(unsigned *)(s.node + 0x94 + (PASSES - 1) * 4) == handed, "the node on a built scene: %u lists, %u / %u items", lists, handed, master);
    }
#ifdef OLD_FIX
    // ---- Rome II 2.4.1's two sorts in the game's calls: the same order, item for item, lists and node scenes
    point_sorts(draw_sort, list_sort);
    for (int w = 0; w < 2; w++) CHECK(lists_wrong(w, 1) == 0, "the OLD fix's sort %d does not give the stable order", w);
    CHECK(scenes_wrong() == 0, "the node with the OLD fix's sorts does not leave what it leaves with a stable sort");
    double old_node = node_ms(), old_ns[2][3];
    for (int w = 0; w < 2; w++) old_ns[w][0] = sort_ns(w, 160), old_ns[w][1] = sort_ns(w, 4000), old_ns[w][2] = sort_ns(w, 20000);
    printf("Rome II 2.4.1 (src/sortfix.c): %d lists a sort and %d node scenes in the test's stable order, item for item\n", SIZES * PATTERNS + RANDOM, SCENES);
#endif
    point_sorts(game_sort[0], game_sort[1]);   // as the game was

    // ---- the sorts replaced
    static uint8_t code[2][0x276];
    memcpy(code[0], ds, 0x276), memcpy(code[1], ls, 0x276);
    CHECK(parsort_install() == 0, "the parallel part went in without the draw-list sort");
    SetLastError(77);
    CHECK(sort_install() == 1, "sort_install");
    for (int i = 0; i < 5; i++) CHECK(ours(g_call_fn[i] + g_call_at[i]), "sort call %d is not the fix's", i);
    CHECK(!ours(block + 0x48), "the block's mesh sort call is the fix's without the parallel part");
    CHECK(!memcmp(code[0], ds, 0x276) && !memcmp(code[1], ls, 0x276), "the game's sort functions were changed");
    for (int w = 0; w < 2; w++) {
        int bad = lists_wrong(w, 1);
        CHECK(bad == 0, "sort %d: %d lists are not in the stable order", w, bad);
    }
    CHECK(GetLastError() == 77, "a sort changed the thread's last error");
    CHECK(scenes_wrong() == 0, "the node with the sorts replaced does not leave what it leaves with a stable sort");
    printf("%d lists a sort (0..%d items, %d key patterns) and %d node scenes: ascending, equal keys as they came in, item for item; the game's own: the same keys and items\n",
           SIZES * PATTERNS + RANDOM, MAXN, PATTERNS, SCENES);
    double fix_node = node_ms(), par_node = 0;
    for (int w = 0; w < 2; w++) {
        printf("sort %d, ns an item, lists of 160 / 4000 / 20000 (a new list every time): game %.1f / %.1f / %.1f", w, game_ns[w][0], game_ns[w][1], game_ns[w][2]);
#ifdef OLD_FIX
        printf(", 2.4.1 %.1f / %.1f / %.1f", old_ns[w][0], old_ns[w][1], old_ns[w][2]);
#endif
        printf(", fix %.1f / %.1f / %.1f\n", sort_ns(w, 160), sort_ns(w, 4000), sort_ns(w, 20000));
    }

    // ---- the lists on several threads
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int helpers = si.dwNumberOfProcessors >= 16 ? 3 : si.dwNumberOfProcessors >= 12 ? 2 : si.dwNumberOfProcessors >= 8, threads = our_threads();
    CHECK(parsort_install() == (helpers > 0), "parsort_install on %lu logical processors", si.dwNumberOfProcessors);
    if (helpers) {
        CHECK(ours(block + 0x48), "the block's mesh sort call is not the fix's");
        g_fix_mesh_sort = call_target(block + 0x48);
        call_to(node + 0x43, loop_mark);   // the one-node function's mesh sort call: where the fix points the block's
        for (int r = 0; r < 4; r++) CHECK(scenes_wrong() == 0, "round %d: the node with its lists sorted on several threads does not leave what it leaves with a stable sort", r);
        CHECK(our_threads() == threads + helpers, "%d helper threads expected, %d more threads found", helpers, our_threads() - threads);
        CHECK(probe_wrong(1) == 0 && probe_wrong(2) == 0, "the probes");
        // many small nodes in a row: a helper that wakes late meets the next node's lists
        int bad = 0;
        for (unsigned r = 0; r < 3000; r++) bad += scene_wrong(20 + r % 5);
        CHECK(bad == 0, "%d of 3000 nodes in a row went wrong", bad);
        // eight long lists among short ones: a helper is still sorting the one it took when this thread is done with its
        // own, so a node that did not wait for its helpers hands on an unsorted list
        for (unsigned r = 0; r < 100; r++) bad += scene_wrong(SCENES - 1);
        CHECK(bad == 0, "%d of 100 nodes of long lists went wrong", bad);
        // two soldier nodes at once: one has the helpers, the other is done as the game does it
        HANDLE t = CreateThread(NULL, 0, second_node, NULL, 0, NULL);
        for (int r = 0; r < 3; r++) bad += scenes_wrong();
        WaitForSingleObject(t, INFINITE);
        CHECK(bad == 0 && g_bad == 0, "two nodes at once: %d + %ld scenes went wrong", bad, g_bad);
        par_node = node_ms();
    } else
        printf("fewer than 8 logical processors: the parallel part stays out, as it must; not tested here\n");
    printf("a node of 600 meshes (median of 15): the game %.2f ms", game_node);
#ifdef OLD_FIX
    printf(", 2.4.1's sorts %.2f ms", old_node);
#endif
    printf(", the sorts replaced %.2f ms, with %d helper threads %.2f ms\n", fix_node, helpers, par_node);
    // a sort on this thread after its nodes is a sort again
    CHECK(lists_wrong(0, 1) == 0, "after the nodes the draw-list sort no longer sorts");
    sort_thread_exit();

    // ---- only one of the two sorts fits: this test again, with one sort's code changed
    for (int w = 0; w < 2; w++) {
        char exe[MAX_PATH], cmd[3 * MAX_PATH];
        STARTUPINFOA su = {.cb = sizeof su};
        PROCESS_INFORMATION pi;
        DWORD code2 = 99;
        GetModuleFileNameA(NULL, exe, MAX_PATH);
        _snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" %s", exe, argv[1], w ? "list" : "draw");
        if (CreateProcessA(exe, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &su, &pi)) {
            WaitForSingleObject(pi.hProcess, 60000);
            GetExitCodeProcess(pi.hProcess, &code2);
            CloseHandle(pi.hProcess), CloseHandle(pi.hThread);
        }
        CHECK(code2 == 0, "with the %s sort's code changed: exit code %lu", w ? "list" : "draw", code2);
    }
    return t_done("sort");
}
