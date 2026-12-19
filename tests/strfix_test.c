// strfix.c on the real game DLL: the game's own string equality, compare, assign and pair search (copies of their code
// taken before the fix goes in, or the game's code itself where the fix only redirects calls to it) against the fix's
// versions, reached the way the game reaches them, on many random strings: shared prefixes, bytes of 0x80 and above,
// lengths around 16, strings that end where memory ends (a read past one is a crash). Results, every byte written, the
// allocator's arguments, the order the keys are destroyed in and the EAX / ECX / EDX equality returns with must be the
// same. Then the speed.
// usage: strfix_test <empire.retail.dll>
#include "t.h"
#include "../src/strfix.sites.h"
#include <stdlib.h>

int strfix_install(void);
typedef struct { unsigned len, cap; char *p; } str;
typedef char(__cdecl *eq_fn)(const str *, const str *);
typedef int(__thiscall *cmp_fn)(const str *, const str *);
typedef void(__thiscall *as_fn)(str *, const char *, const char *);
typedef const char *(__cdecl *pf_fn)(const char *, const char *, str, str);
typedef char(__cdecl *wrap_fn)(const str *, const str *);

static unsigned g_seed = 7;
static unsigned R(unsigned n) { g_seed ^= g_seed << 13, g_seed ^= g_seed >> 17, g_seed ^= g_seed << 5; return g_seed % n; }

// the allocator: hands out the block the test chose, and notes what it was asked
static char *g_next;
static unsigned g_size, g_zero;
static char *__cdecl t_alloc(unsigned size, unsigned zero) { g_size = size, g_zero = zero; return g_next; }
// the string destructor: notes which strings, in which order
static char *g_freed[4];
static int g_nfree;
static void __thiscall t_free(str *s) { if (g_nfree < 4) g_freed[g_nfree] = s->p; g_nfree++; }

static uint8_t *copy_of(const uint8_t *f, unsigned n) {   // the game's code, run from elsewhere (its rel32 calls fixed by the caller)
    uint8_t *c = stub(f, n);
    CHECK(c != NULL, "no memory for a copy");
    return c;
}
static void aim(uint8_t *copy, const uint8_t *game, unsigned at, const void *to) {   // the copy's call at +at now goes to `to`
    CHECK(copy[at] == 0xE8 && game[at] == 0xE8, "no call at +0x%X", at);
    int32_t d = (int32_t)((const uint8_t *)to - (copy + at + 5));
    memcpy(copy + at + 1, &d, 4);
}

static char *g_end1, *g_end2;   // the last byte before memory that cannot be read
static void fill(char *b, unsigned n, int high) { for (unsigned i = 0; i < n; i++) b[i] = (char)(high ? R(256) : 'a' + R(3)); }

// cdecl (fn, a, b): calls fn(a, b) and keeps the EAX, ECX and EDX it returns with in g_regs
unsigned g_regs[3] __asm__("strfix_t_regs");
__attribute__((naked)) static void regs_of(void) {
    __asm__("pushl 12(%esp)\n\tpushl 12(%esp)\n\tcall *12(%esp)\n\taddl $8, %esp\n\t"
            "movl %eax, strfix_t_regs\n\tmovl %ecx, strfix_t_regs+4\n\tmovl %edx, strfix_t_regs+8\n\tret");
}
typedef void(__cdecl *regs_fn)(eq_fn, const str *, const str *);

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *eq = site(&S_str_equal), *as = site(&S_str_assign), *cmp = site(&S_str_compare), *pf = site(&S_pair_find), *alloc = site(&S_game_alloc);
    uint8_t *less = site(&S_cmp_less), *greater = site(&S_cmp_greater);
    uint8_t *calls[8] = {less, greater, site(&S_cmp_1), site(&S_cmp_2), site(&S_cmp_3), site(&S_cmp_4), site(&S_pair_call_1), site(&S_pair_call_2)};
    static const uint8_t at[8] = {8, 8, 0x09, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F};
    CHECK(eq && as && cmp && pf && alloc && site(&S_str_assign2), "the game's string functions are not the known code");
    for (int i = 0; i < 8; i++) CHECK(calls[i] && call_target(calls[i] + at[i]) == (i < 6 ? cmp : pf), "call %d is not the known code", i);
    if (t_failed) return t_done("strfix");

    // the game's originals: equality has no call; assign calls the allocator; the pair search calls equality twice and
    // the destructor twice. Compare is not changed by the fix: the game's own is the original.
    uint8_t *free_ = call_target(pf + 0x42);
    eq_fn o_eq = (eq_fn)copy_of(eq, 0x35);
    uint8_t *c = copy_of(as, 0x6F);
    aim(c, as, 0x20, t_alloc);
    as_fn o_as = (as_fn)c;
    c = copy_of(pf, 0x55);
    aim(c, pf, 0x19, o_eq), aim(c, pf, 0x2B, o_eq), aim(c, pf, 0x42, t_free), aim(c, pf, 0x4B, t_free);
    pf_fn o_pf = (pf_fn)c;
    cmp_fn o_cmp = (cmp_fn)cmp;

    CHECK(strfix_install() == 1, "strfix_install");
    jump(alloc, t_alloc, 6), jump(free_, t_free, 10);   // after the install: its hashes see the game's code
    eq_fn m_eq = (eq_fn)eq;
    as_fn m_as = (as_fn)as;
    cmp_fn m_cmp = (cmp_fn)call_target(less + 8);
    pf_fn m_pf = (pf_fn)call_target(calls[6] + 0x0F);
    CHECK(eq[0] == 0xE9 && as[0] == 0xE9 && !memcmp(cmp, o_cmp, 0xA4), "equality and assign are not replaced, or compare is changed");
    for (int i = 0; i < 8; i++) CHECK(call_target(calls[i] + at[i]) == (i < 6 ? (void *)m_cmp : (void *)m_pf) && (void *)m_cmp != (void *)o_cmp, "call %d does not go to the fix", i);
    if (t_failed) return t_done("strfix");

    // two strings that end where readable memory ends
    uint8_t *pages = VirtualAlloc(NULL, 4 << 12, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD old;
    VirtualProtect(pages + 4096, 4096, PAGE_NOACCESS, &old), VirtualProtect(pages + 3 * 4096, 4096, PAGE_NOACCESS, &old);
    g_end1 = (char *)pages + 4096, g_end2 = (char *)pages + 3 * 4096;
    static char A[400], B[400];
    char *arena1 = malloc(1024), *arena2 = malloc(1024);
    long n_eq = 0;
    for (int it = 0; it < 400000 && t_failed < 5; it++) {
        unsigned n1 = R(5) ? R(40) : R(300), n2 = R(3) ? n1 : R(5) ? R(40) : R(300);
        int high = R(2);
        fill(A, n1, high);
        memcpy(B, A, n2 < n1 ? n2 : n1);   // a shared prefix
        if (n2 > n1) fill(B + n1, n2 - n1, high);
        if (R(2) && n2) B[R(n2)] = (char)R(256);   // and maybe one difference
        str a = {n1, n1, A}, b = {n2, n2, B};
        if (R(4) == 0) a.p = memcpy(g_end1 - n1, A, n1), b.p = memcpy(g_end2 - n2, B, n2);
        if (R(50) == 0) b = a;   // the same bytes
        unsigned r1[3];
        ((regs_fn)regs_of)(o_eq, &a, &b), memcpy(r1, g_regs, 12);
        ((regs_fn)regs_of)(m_eq, &a, &b);
        char e1 = (char)r1[0], e2 = (char)g_regs[0];
        CHECK(!memcmp(r1, g_regs, 12), "lengths %u, %u: equality returns with EAX ECX EDX %08X %08X %08X / %08X %08X %08X", n1, n2, r1[0], r1[1], r1[2], g_regs[0], g_regs[1], g_regs[2]);
        int c1 = o_cmp(&a, &b), c2 = m_cmp(&a, &b);
        char l1 = c1 < 0, l2 = ((wrap_fn)less)(&a, &b), g1 = c1 > 0, g2 = ((wrap_fn)greater)(&a, &b);   // the game's wrappers, now with ours
        CHECK(!!e1 == !!e2 && c1 == c2 && l1 == l2 && g1 == g2, "lengths %u, %u: equal %d / %d, compare %d / %d, less %d / %d, greater %d / %d", n1, n2, e1, e2, c1, c2, l1, l2, g1, g2);
        // assign: the callers set the length first; the bytes copied are to - from, which may be fewer, or none
        unsigned len = R(8) ? n1 : 0, k = R(8) ? len : len ? R(len) : 0, off = R(8);
        const char *from = a.p, *to = R(30) ? from + k : from - 1 - R(3);
        str s1 = {len, 77, NULL}, s2 = {len, 77, NULL};
        memset(arena1, 0x5A, 1024), memset(arena2, 0x5A, 1024);
        unsigned size1, size2, zero1, zero2;
        g_next = arena1 + off, g_size = g_zero = 99, o_as(&s1, from, to), size1 = g_size, zero1 = g_zero;
        g_next = arena2 + off, g_size = g_zero = 99, m_as(&s2, from, to), size2 = g_size, zero2 = g_zero;
        int same_place = len ? s1.p - arena1 == s2.p - arena2 && ((char **)s1.p)[-1] == arena1 + off && ((char **)s2.p)[-1] == arena2 + off : s1.p == s2.p;
        if (len && same_place) ((char **)s1.p)[-1] = ((char **)s2.p)[-1] = NULL;   // the one stored value that differs: each its own block
        CHECK(s1.len == s2.len && s1.cap == s2.cap && size1 == size2 && zero1 == zero2 && same_place && !memcmp(arena1, arena2, 1024),
              "assign of %u bytes (length %u, offset %u): capacity %u / %u, allocator asked %u / %u", k, len, off, s1.cap, s2.cap, size1, size2);
        n_eq++;
    }
    printf("%ld random string pairs: equality, compare (also through the game's < and > wrappers) and assign the same as the game's\n", n_eq);

    // the pair search: the same entry found, the keys destroyed in the same order
    static char names[64][24];
    for (int i = 0; i < 64; i++) { unsigned n = 1 + R(20); fill(names[i], n, R(2)); names[i][n] = 0; }
    static char tab[400 * 28];
    long n_pf = 0;
    for (int it = 0; it < 20000 && t_failed < 5; it++) {
        unsigned n = R(400);
        for (unsigned i = 0; i < n; i++) {
            const char *x = names[R(R(2) ? 8 : 64)], *y = names[R(R(2) ? 8 : 64)];
            *(str *)(tab + i * 28) = (str){R(40) ? (unsigned)strlen(x) : 0, 0, (char *)x};
            *(str *)(tab + i * 28 + 12) = (str){(unsigned)strlen(y), 0, (char *)y};
        }
        const char *x = names[R(R(2) ? 8 : 64)], *y = names[R(R(2) ? 8 : 64)];
        char kx[24], ky[24];   // keys in their own buffers, and sometimes the very bytes of an entry
        strcpy(kx, x), strcpy(ky, y);
        str k1 = {R(40) ? (unsigned)strlen(x) : 0, 0, R(4) ? kx : (char *)x}, k2 = {(unsigned)strlen(y), 0, R(4) ? ky : (char *)y};
        g_nfree = 0;
        const char *r1 = o_pf(tab, tab + n * 28, k1, k2);
        int ok1 = g_nfree == 2 && g_freed[0] == k2.p && g_freed[1] == k1.p;
        g_nfree = 0;
        const char *r2 = m_pf(tab, tab + n * 28, k1, k2);
        CHECK(ok1 && g_nfree == 2 && g_freed[0] == k2.p && g_freed[1] == k1.p && r1 == r2, "pair search over %u entries: entry %d / %d, %d keys destroyed",
              n, (int)(r1 - tab) / 28, (int)(r2 - tab) / 28, g_nfree);
        n_pf++;
    }
    printf("%ld pair searches: the same entry found, the keys destroyed in the same order\n", n_pf);

    // speed: 60-byte paths that differ near the end, as asset names do; the pair search over 300 entries, key near the end
    static char P[64], Q[64];
    memcpy(P, "variantmeshes/_variantmodels/man/accessories/longsword_a.vmd", 60);
    memcpy(Q, P, 60), Q[57] = 'b';
    str p = {60, 60, P}, q = {60, 60, Q};
    LARGE_INTEGER f, t0, t1, t2;
    QueryPerformanceFrequency(&f);
    volatile int sink = 0;
    double game_ms, fix_ms;
#define TIME(what, n, game, fix)                                                                                                  \
    QueryPerformanceCounter(&t0);                                                                                                 \
    for (int i = 0; i < n; i++) sink += (int)(intptr_t)(game);                                                                    \
    QueryPerformanceCounter(&t1);                                                                                                 \
    for (int i = 0; i < n; i++) sink += (int)(intptr_t)(fix);                                                                     \
    QueryPerformanceCounter(&t2);                                                                                                 \
    game_ms = (double)(t1.QuadPart - t0.QuadPart) * 1e3 / (double)f.QuadPart, fix_ms = (double)(t2.QuadPart - t1.QuadPart) * 1e3 / (double)f.QuadPart; \
    printf("%s: the game's %.0f ms, the fix's %.0f ms\n", what, game_ms, fix_ms);
    TIME("equality, 2M x 60 bytes", 2000000, o_eq(&p, &q), m_eq(&p, &q));
    CHECK(fix_ms * 2 < game_ms, "equality is not twice as fast");
    TIME("compare, 2M x 60 bytes", 2000000, o_cmp(&p, &q), m_cmp(&p, &q));
    CHECK(fix_ms * 2 < game_ms, "compare is not twice as fast");
    for (unsigned i = 0; i < 300; i++) {
        *(str *)(tab + i * 28) = (str){(unsigned)strlen(names[i % 64]), 0, names[i % 64]};
        *(str *)(tab + i * 28 + 12) = (str){(unsigned)strlen(names[(i / 64) % 8]), 0, names[(i / 64) % 8]};
    }
    str k1 = *(str *)(tab + 290 * 28), k2 = *(str *)(tab + 290 * 28 + 12);
    TIME("pair search, 20k x 300 entries", 20000, o_pf(tab, tab + 300 * 28, k1, k2), m_pf(tab, tab + 300 * 28, k1, k2));
    CHECK(fix_ms * 2 < game_ms, "the pair search is not twice as fast");
    static char big[400];
    str sb = {400, 0, NULL};
    TIME("assign, 200k x 400 bytes", 200000, (g_next = arena1, o_as(&sb, big, big + 400), 0), (g_next = arena1, m_as(&sb, big, big + 400), 0));
    (void)sink;
    return t_done("strfix");
}
