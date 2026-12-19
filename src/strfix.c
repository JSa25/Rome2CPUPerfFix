// Faster loading: four of the game's string helpers, hot while it loads (self time on the main thread in a normal-mod
// load: equality 7.8 %, compare 3.9 %, assign 3.3 %; the pair search 5.5 % in a DEI load), walk their strings one byte
// at a time. Here they compare 16 bytes at a time and copy with memcpy, with the same results; no byte outside a string
// is read.
//
// In the game (all three builds, read from the code; notes/strfix.md has the whole list). Its string is
// {unsigned length, unsigned capacity, char *bytes}; the bytes are compared as signed chars.
//@ str_equal   0x0F41F0 0x35   cdecl char (const str *a, const str *b): lengths equal, then every byte. 3,145 calls: replaced whole
//@ str_assign  0x0F0380 0x20   thiscall (const char *from, const char *to): capacity = length; length 0: the shared empty string;
//                              else allocator(length + 9, 0), bytes at the next 4-byte boundary past raw + 7 with raw stored just
//                              before them, to - from bytes copied (none when from > to), the terminator byte at [length].
//                              62 calls: replaced whole. In two pieces around its call of the allocator, which is checked by
//                              where it goes: the beta's allocator differs past these first instructions (a thread-data offset)
//@ str_assign2 0x0F03A5 0x4A
//@ game_alloc  0x0FF820 0x1A   cdecl char *(unsigned size, unsigned zero): the game's allocator, its first instructions
//@ str_compare 0x0F9AC0 0xA4   thiscall int (const str *b): the first differing byte, a's minus b's; else -1 / 0 / 1 by length.
//                              Left as it is: its six calls go to ours instead
//@ cmp_less    0x0F4930 0x11   cdecl (a, b): compare(a, b) < 0, the call at +8
//@ cmp_greater 0x0F4970 0x13   cdecl (a, b): compare(a, b) > 0, the call at +8
//@ cmp_1       0x68278A 0x0E   compare calls with their arguments, the call at the end
//@ cmp_2       0x7927EF 0x14
//@ cmp_3       0x79282E 0x14
//@ cmp_4       0x79286A 0x14
//@ pair_find   0x7E61B0 0x55   cdecl (first, last, str k1, str k2): the first 28-byte entry {str a, str b, flag} with b == k2 and
//                              a == k1, else last; then k2 and k1 are destroyed (the callee owns them). Left as it is: its two calls
//                              go to ours
//@ pair_call_1 0x7F193C 0x14   its calls, with the last argument set-up, the call at the end
//@ pair_call_2 0x7F19CB 0x14
// After the return no caller reads an XMM register or a flag before writing it, nor ECX / EDX of compare, assign or the
// pair search; equality's callers get ECX and EDX as the game leaves them (notes/strfix.md: every call followed, all builds).
#include "base.h"
#include "strfix.sites.h"
#include <emmintrin.h>

typedef struct { unsigned len, cap; char *p; } str;

static char *(__cdecl *g_alloc)(unsigned size, unsigned zero);   // these three read from str_assign's own code
static char *g_empty;
static const char *g_term;
static void(__thiscall *g_free)(str *s);                         // from pair_find's code: the string destructor

// Where x and y differ first (n: nowhere). From 16 bytes on, the last 16 are compared over the ones before them: no byte
// past n is read, and the bytes compared twice were equal the first time.
static unsigned diff16(const char *x, const char *y) {   // a bit for each of the 16 bytes that differ
    return (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)x), _mm_loadu_si128((const __m128i *)y))) ^ 0xFFFF;
}
static unsigned first_diff(const char *x, const char *y, unsigned n) {
    unsigned i = 0, a, b, m;
    for (; i + 16 <= n; i += 16)
        if ((m = diff16(x + i, y + i))) return i + (unsigned)__builtin_ctz(m);
    if (i && i < n) return (m = diff16(x + n - 16, y + n - 16)) ? n - 16 + (unsigned)__builtin_ctz(m) : n;
    for (; i + 4 <= n; i += 4)
        if (memcpy(&a, x + i, 4), memcpy(&b, y + i, 4), a != b) return i + (unsigned)__builtin_ctz(a ^ b) / 8;
    while (i < n && x[i] == y[i]) i++;
    return i;
}
static int same(const str *a, const str *b) { return a->len == b->len && (a->p == b->p || first_diff(a->p, b->p, a->len) == a->len); }

// Equality leaves EAX, ECX and EDX exactly as the game's code does (a few of its 3,145 callers push ECX as a stack slot;
// notes/strfix.md): the answer in AL, the rest of each register worked out from where the game's loop would stop.
static void __cdecl eq_regs(unsigned r[3], const str *a, const str *b) __asm__("strfix_eq_regs") __attribute__((used));
static void __cdecl eq_regs(unsigned r[3], const str *a, const str *b) {
    unsigned n = a->len;
    if (n != b->len || !n) {
        r[0] = ((n != b->len ? (unsigned)(uintptr_t)a : (unsigned)(uintptr_t)a->p) & ~0xFFu) | (n == b->len), r[1] = n, r[2] = (unsigned)(uintptr_t)b;
        return;
    }
    unsigned i = a->p == b->p ? n : first_diff(a->p, b->p, n);
    r[0] = ((unsigned)(uintptr_t)(a->p + i) & ~0xFFu) | (i == n);
    r[1] = (n & ~0xFFu) | (uint8_t)a->p[i < n ? i : n - 1];
    r[2] = (unsigned)((uintptr_t)b->p - (uintptr_t)a->p);
}
__attribute__((naked)) static void my_equal(void) {   // cdecl char (const str *a, const str *b)
    __asm__("subl $12, %esp\n\t"   // r[3]
            "pushl 20(%esp)\n\t"   // b
            "pushl 20(%esp)\n\t"   // a
            "leal 8(%esp), %eax\n\t"
            "pushl %eax\n\t"
            "call strfix_eq_regs\n\t"
            "addl $12, %esp\n\t"
            "popl %eax\n\t"
            "popl %ecx\n\t"
            "popl %edx\n\t"
            "ret");
}

static int __thiscall my_compare(const str *a, const str *b) {
    unsigned m = a->len < b->len ? a->len : b->len, i = a->p == b->p ? m : first_diff(a->p, b->p, m);
    if (i < m) return (signed char)a->p[i] - (signed char)b->p[i];
    return a->len < b->len ? -1 : a->len > b->len;
}

static void __thiscall my_assign(str *s, const char *from, const char *to) {
    unsigned n = s->len;
    s->cap = n;
    if (!n) return (void)(s->p = g_empty);
    char *raw = g_alloc(n + 9, 0), *p = (char *)(((uintptr_t)raw + 8) & ~(uintptr_t)3);
    ((char **)p)[-1] = raw;
    s->p = p;
    if (to > from) memcpy(p, from, (size_t)(to - from));   // a new block: never the source
    p[s->len] = *g_term;
}

static const char *__cdecl my_pair_find(const char *e, const char *last, str k1, str k2) {
    while (e != last && !(same((const str *)(e + 12), &k2) && same(&k1, (const str *)e))) e += 28;
    g_free(&k2);
    g_free(&k1);
    return e;
}

int strfix_install(void) {
    uint8_t *eq = site(&S_str_equal), *as = site(&S_str_assign), *pf = site(&S_pair_find), *alloc = site(&S_game_alloc);
    uint8_t *calls[8] = {site(&S_cmp_less), site(&S_cmp_greater), site(&S_cmp_1), site(&S_cmp_2), site(&S_cmp_3), site(&S_cmp_4),
                         site(&S_pair_call_1), site(&S_pair_call_2)};
    static const uint8_t at[8] = {8, 8, 0x09, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F};   // where the call is in each stretch
    int ok = eq && as && site(&S_str_assign2) == as + 0x25 && as[0x20] == 0xE8 && alloc && call_target(as + 0x20) == alloc && pf && site(&S_str_compare);
    for (int i = 0; i < 8; i++) ok = ok && calls[i];
    if (!ok) return say("string functions: the game's code is not the known one - string fix not installed"), 0;   // all or none
    g_empty = *(char **)(as + 0x0F), g_alloc = (void *)alloc, g_term = *(const char **)(as + 0x61);
    g_free = call_target(pf + 0x42);
    jump(eq, my_equal, 8);    // mov eax,[esp+4]; mov edx,[esp+8]
    jump(as, my_assign, 5);   // push esi; mov esi,ecx; mov eax,[esi]
    for (int i = 0; i < 8; i++) call_to(calls[i] + at[i], i < 6 ? (void *)my_compare : (void *)my_pair_find);
    say("string fix installed: equality, compare, assign and pair search use 16-byte compares / memcpy");
    return 1;
}
