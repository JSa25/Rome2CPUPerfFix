// round.c on the real game DLL. The test finds the rounding blocks with a matcher of its own, lets the fix rewrite the
// mapped game code (after planting jumps as other fixes do), and then runs every block's bytes, the game's against
// what the fix left there: on 752 edge values with all registers, xmm0-7, the x87 / SSE state and the whole stack frame
// compared; one block of each of the six kinds on every float there is (round down: the fog of war's, round up: the
// campaign terrain height's); the fog-of-war function itself before and after. Then the guard: which threads make it put the game's bytes back, and that it never writes under a thread.
// usage: round_test <empire.retail.dll>     (needs a CPU with SSE4.1)
#include "t.h"
#include "../src/round.sites.h"
#include <cpuid.h>
#include <math.h>
#include <stdlib.h>
#include <tlhelp32.h>
#include <xmmintrin.h>

int round_install(void);
void round_watch(void);

static void (*g_check)(void);   // frame.c's part: the test is the main loop
void each_frame(void (*f)(void)) { g_check = f; }

// ---- the blocks, by a matcher of the test's own: a byte pattern with holes, then the holes must agree
struct tb { uint32_t rva; int len, mode, frnd, a, c, t, r, campaign, skip; };
static struct tb g_tb[4096];
static int g_ntb;
static const short P_FISTP[36] = {0x50, 0xD9, 0x44, 0x24, -1, 0x9B, 0xD9, 0x7C, 0x24, -1, 0x8B, 0x44, 0x24, -1, 0x0D, 0x00, -1, 0x00, 0x00, 0x89, 0x44, 0x24, -1,
                                  0xD9, 0x6C, 0x24, -1, 0xDB, 0x5C, 0x24, -1, 0xD9, 0x6C, 0x24, -1, 0x58};
static const short P_FRND[38] = {0x50, 0xD9, 0x44, 0x24, -1, 0x9B, 0xD9, 0x7C, 0x24, -1, 0x8B, 0x44, 0x24, -1, 0x0D, 0x00, -1, 0x00, 0x00, 0x89, 0x44, 0x24, -1,
                                 0xD9, 0x6C, 0x24, -1, 0xD9, 0xFC, 0xD9, 0x5C, 0x24, -1, 0xD9, 0x6C, 0x24, -1, 0x58};
static int fits(const uint8_t *p, const short *pat, int n) {
    for (int i = 0; i < n; i++) if (pat[i] >= 0 && p[i] != pat[i]) return 0;
    return 1;
}
static void find_blocks(const uint8_t *text, uint32_t size, uint32_t rva0) {
    for (uint32_t i = 0; i + 38 <= size; i++) {
        int frnd = fits(text + i, P_FRND, 38);
        if (!frnd && !fits(text + i, P_FISTP, 36)) continue;
        const uint8_t *p = text + i;
        int len = frnd ? 38 : 36, m = p[16];
        if (p[13] != p[9] || p[26] != p[22] || p[len - 2] != p[9] || (m != 4 && m != 8 && m != 12)) continue;
        struct tb *b = &g_tb[g_ntb++];
        *b = (struct tb){.rva = rva0 + i, .len = len, .mode = m >> 2, .frnd = frnd, .a = p[4], .c = p[9], .t = p[22], .r = p[len - 6]};
        i += (uint32_t)len - 1;
    }
}
static int needs_state(const struct tb *b) { return b->frnd || b->mode != 3; }

// ---- running a block: the full picture
struct io {
    uint32_t gpr[7];          // eax ecx edx ebx ebp esi edi on entry
    uint8_t xmm[8][16], frame[0x100];
    uint32_t ogpr[7];
    uint8_t oxmm[8][16], oframe[0x100];
    uint32_t env[7], mxcsr, esp;   // fnstenv after the block: control, status, tag words ...
};
static struct io g_io __attribute__((aligned(16)));
static uint8_t *g_code, *g_cp;

static uint8_t *hx(uint8_t *p, const char *hex) {
    for (unsigned v; sscanf(hex, "%2x", &v) == 1; hex += hex[2] ? 3 : 2) *p++ = (uint8_t)v;
    return p;
}
static uint8_t *ad(uint8_t *p, const void *a) { memcpy(p, &a, 4); return p + 4; }
static uint8_t *by(uint8_t *p, const uint8_t *b, int n) { memcpy(p, b, (size_t)n); return p + n; }

// void f(void): the block with g_io's registers, xmm0-7 and frame around it; everything it leaves goes back into g_io
static void (*full(const uint8_t *block, int len))(void) {
    static const uint8_t reg[7] = {0, 0x0D, 0x15, 0x1D, 0x2D, 0x35, 0x3D};
    uint8_t *p = g_cp, *start = p;
    p = ad(hx(p, "60 9C 89 25"), &g_io.esp);                      // pushad; pushfd; mov [save],esp
    p = ad(hx(p, "81 EC 00 01 00 00 FC BE"), g_io.frame);          // sub esp,100h; cld; mov esi,frame
    p = hx(p, "8B FC B9 40 00 00 00 F3 A5");                       // mov edi,esp; mov ecx,40h; rep movsd
    for (int i = 0; i < 8; i++) p = hx(p, "0F 10"), *p++ = (uint8_t)(0x05 + 8 * i), p = ad(p, g_io.xmm[i]);
    p = hx(p, "DB E2");                                            // fnclex
    p = ad(hx(p, "A1"), &g_io.gpr[0]);
    for (int i = 1; i < 7; i++) p = hx(p, "8B"), *p++ = reg[i], p = ad(p, &g_io.gpr[i]);
    p = by(p, block, len);
    p = ad(hx(p, "A3"), &g_io.ogpr[0]);
    for (int i = 1; i < 7; i++) p = hx(p, "89"), *p++ = reg[i], p = ad(p, &g_io.ogpr[i]);
    for (int i = 0; i < 8; i++) p = hx(p, "0F 11"), *p++ = (uint8_t)(0x05 + 8 * i), p = ad(p, g_io.oxmm[i]);
    p = ad(hx(p, "D9 35"), g_io.env);                              // fnstenv (masks everything) ...
    p = ad(hx(p, "D9 2D"), g_io.env);                              // ... fldcw: the control word back
    p = ad(hx(p, "0F AE 1D"), &g_io.mxcsr);                        // stmxcsr
    p = ad(hx(p, "8B F4 BF"), g_io.oframe);                        // mov esi,esp; mov edi,oframe
    p = hx(p, "B9 40 00 00 00 F3 A5 8B 25");                       // mov ecx,40h; rep movsd; mov esp,[save]
    p = hx(ad(p, &g_io.esp), "9D 61 C3");                          // popfd; popad; ret
    g_cp = p;
    return (void (*)(void))(void *)start;
}
static void run(void (*f)(void), unsigned cw, unsigned mxcsr) {   // in the given x87 / SSE state
    unsigned short old, now = (unsigned short)cw;
    unsigned old_mxcsr = _mm_getcsr();
    __asm__("fnstcw %0" : "=m"(old));
    __asm__("fldcw %0" : : "m"(now));
    _mm_setcsr(mxcsr);
    f();
    _mm_setcsr(old_mxcsr);
    __asm__("fldcw %0" : : "m"(old));
}
// What differs between the game's run (o) and the fix's (g_io), as text; NULL when nothing does. Not compared: the
// status flags (dead after every block: analyze.py flags), for the round down / up forms the block's two scratch
// slots and which exception flags were raised where (x87 status word against MXCSR).
static const char *differs(const struct io *o, const struct tb *b) {
    if (memcmp(o->ogpr, g_io.ogpr, sizeof o->ogpr)) return "a register";
    if (memcmp(o->oxmm, g_io.oxmm, sizeof o->oxmm)) return "an xmm register";
    if (memcmp(o->oframe + b->r - 4, g_io.oframe + b->r - 4, 4)) return "the result";
    for (int i = 0; i < 0x100; i++) {
        int scratch = needs_state(b) && ((i >= b->c - 4 && i < b->c - 2) || (i >= b->t - 4 && i < b->t));
        if (!scratch && o->oframe[i] != g_io.oframe[i]) return "the stack frame";
    }
    if ((o->env[0] ^ g_io.env[0]) & 0xFFFF) return "the x87 control word";
    if ((o->env[2] ^ g_io.env[2]) & 0xFFFF) return "the x87 tag word";
    if ((o->env[1] ^ g_io.env[1]) & (needs_state(b) ? 0x3800 : 0xFFFF)) return "the x87 status word";
    if ((o->mxcsr ^ g_io.mxcsr) & (needs_state(b) ? 0xFFC0 : 0xFFFF)) return "MXCSR";
    return NULL;
}

// ---- running a block: lean loops for every float and for the times
// int sweep(first, count, *bad): both blocks on count inputs from first on; 1 and the input at the first other result
static void *sweep_code(const struct tb *b, const uint8_t *game, const uint8_t *fix) {
    uint8_t *p = g_cp, *start = p, in = (uint8_t)(b->a - 4), out = (uint8_t)(b->r - 4);
    p = hx(p, "53 56 57 8B 4C 24 10 8B 74 24 14 81 EC 00 01 00 00");   // push ebx, esi, edi; ecx = first; esi = count; sub esp,100h
    uint8_t *loop = p;
    p = hx(p, "89 4C 24"), *p++ = in;                                   // mov [A],ecx
    p = by(p, game, b->len);
    p = hx(p, "8B 54 24"), *p++ = out;                                  // mov edx,[R]
    p = hx(p, "89 4C 24"), *p++ = in;
    p = by(p, fix, b->len);
    p = hx(p, "3B 54 24"), *p++ = out;                                  // cmp edx,[R]
    p = hx(p, "75 0C 41 4E 0F 85");                                     // jne bad; inc ecx; dec esi; jnz loop
    int32_t rel = (int32_t)(loop - (p + 4));
    p = by(p, (const uint8_t *)&rel, 4);
    p = hx(p, "33 C0 EB 0E 8B 84 24 18 01 00 00 89 08 B8 01 00 00 00");  // xor eax,eax; jmp out; bad: eax = [3rd arg]; [eax] = ecx; eax = 1
    p = hx(p, "81 C4 00 01 00 00 5F 5E 5B C3");
    g_cp = p;
    return start;
}
// void spin(first, count): one block (or none) count times
static void *time_code(const struct tb *b, const uint8_t *block) {
    uint8_t *p = g_cp = (uint8_t *)(((uintptr_t)g_cp + 63) & ~(uintptr_t)63), *start = p;
    p = hx(p, "56 8B 4C 24 08 8B 74 24 0C 81 EC 00 01 00 00");
    uint8_t *loop = p;
    p = hx(p, "89 4C 24"), *p++ = (uint8_t)(b->a - 4);
    if (block) p = by(p, block, b->len);
    p = hx(p, "41 4E 0F 85");
    int32_t rel = (int32_t)(loop - (p + 4));
    p = by(p, (const uint8_t *)&rel, 4);
    p = hx(p, "81 C4 00 01 00 00 5E C3");
    g_cp = p;
    return start;
}
static double ms_now(void) {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}
static double ns_each(void *code) {
    void(__cdecl *f)(uint32_t, uint32_t) = code;
    double best = 1e30;
    for (int rep = 0; rep < 5; rep++) {
        double t0 = ms_now();
        f(0x3F800000, 20000000);   // floats from 1.0 up
        double t = ms_now() - t0;
        if (t < best) best = t;
    }
    return best * 1e6 / 20000000;
}
struct part { int(__cdecl *f)(uint32_t, uint32_t, uint32_t *); uint32_t first, bad; int failed; };
static DWORD WINAPI sweep_part(LPVOID arg) {
    struct part *q = arg;
    q->failed = q->f(q->first, 0x20000000, &q->bad);
    return 0;
}

// ---- threads for the guard
static unsigned rnd(unsigned *s) { *s = *s * 1664525u + 1013904223u; return *s >> 8; }
static void spin_us(unsigned us) {
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    do QueryPerformanceCounter(&b); while ((b.QuadPart - a.QuadPart) * 1000000 < f.QuadPart * us);
}
static void set_state(unsigned cw_or, unsigned mxcsr_or) {
    unsigned short cw;
    __asm__("fnstcw %0" : "=m"(cw));
    cw |= (unsigned short)cw_or;
    __asm__("fldcw %0" : : "m"(cw));
    _mm_setcsr(_mm_getcsr() | mxcsr_or);
}
static volatile LONG g_stop, g_ready, g_windows;
static DWORD WINAPI keeps_daz(LPVOID unused) {   // a game thread (started in this exe) with DAZ on and the x87 word as it was
    (void)unused;
    set_state(0, 0x40);
    g_ready = 1;
    while (!g_stop) Sleep(1);
    return 0;
}
static DWORD WINAPI flickers(LPVOID unused) {   // the truncate mode for 1.5 ms, then 20 ms and more without: what a game thread inside a
    (void)unused;                               // block the fix left alone looks like, only longer. Top priority: nothing holds it in the state.
    unsigned short cw, bad;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    __asm__("fnstcw %0" : "=m"(cw));
    bad = cw | 0xC00;
    while (!g_stop) {
        __asm__("fldcw %0" : : "m"(bad));
        spin_us(1500);
        __asm__("fldcw %0" : : "m"(cw));
        InterlockedIncrement(&g_windows);
        Sleep(20);
    }
    return 0;
}
static void foreign_body(void) {   // runs on a thread whose start address is kernel32's Sleep: not one of the game's
    set_state(0xC00, 0x40);
    g_ready = 1;
    for (;;) Sleep(1000);
}
static int threads_now(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = {.dwSize = sizeof te};
    int n = 0;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) n += te.th32OwnerProcessID == GetCurrentProcessId();
    CloseHandle(snap);
    return n;
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    unsigned ra, rb, rc = 0, rd;
    __get_cpuid(1, &ra, &rb, &rc, &rd);
    CHECK((rc & 1) && (rc >> 19 & 1), "this test needs a CPU with SSE3 and SSE4.1");
    const IMAGE_NT_HEADERS32 *nt = (const void *)(g_game + ((const IMAGE_DOS_HEADER *)g_game)->e_lfanew);
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    uint32_t tsize = sec->Misc.VirtualSize, trva = sec->VirtualAddress;
    uint8_t *text = g_game + trva, *seen = malloc(tsize), *mark = calloc(tsize, 1);
    CHECK(memcmp(sec->Name, ".text", 6) == 0 && seen && mark, ".text");
    if (t_failed) return t_done("round");
    g_code = g_cp = VirtualAlloc(NULL, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);

    // the blocks: 1,200 (Steam, GOG) or 1,217 (beta), the campaign map's three among them
    find_blocks(text, tsize, trva);
    int kinds[2][4] = {{0}}, ncamp = 0;
    struct site *camp[2] = {&S_round_fog, &S_round_height};
    for (int i = 0; i < g_ntb; i++) {
        struct tb *b = &g_tb[i];
        kinds[b->frnd][b->mode]++;
        for (int k = 0; k < 2; k++)
            if (b->rva - camp[k]->rva[g_build] < camp[k]->len) b->campaign = k + 1, ncamp++;
        memset(mark + b->rva - trva, 1, (size_t)b->len);
    }
    printf("%d blocks: fistp down %d up %d truncate %d, frndint down %d up %d truncate %d; %d on the campaign map\n", g_ntb, kinds[0][1], kinds[0][2],
           kinds[0][3], kinds[1][1], kinds[1][2], kinds[1][3], ncamp);
    int beta = g_build == 1;   // the beta: 19 more round-down blocks and 2 fewer round-up ones
    CHECK(g_ntb == (beta ? 1217 : 1200) && kinds[0][1] == (beta ? 672 : 653) && kinds[0][2] == (beta ? 296 : 298) && kinds[0][3] == 184 &&
              kinds[1][1] == 46 && kinds[1][2] == 8 && kinds[1][3] == 11 && ncamp == 3, "not the blocks this game version has");
    if (t_failed) return t_done("round");

    // the fog-of-war function as the game has it: thiscall (two masks, x, y), ret 8; the site starts 0x28 into it
    uint8_t *fog = g_game + S_round_fog.rva[g_build] - 0x28;
    CHECK(memcmp(fog, "\xF3\x0F\x10\x44\x24\x04\x83\xEC\x0C", 9) == 0, "the fog-of-war function does not start where expected");
    unsigned(__thiscall *fog_fn)(unsigned *self, float x, float y) = (void *)fog;
    enum { FOG = 300 };
    static float fx[FOG];
    static unsigned fog_before[FOG * FOG], masks[2] = {0xA5C3F00F, 0x0FF0C35A};
    unsigned seed = 7;
    for (int i = 0; i < FOG; i++)   // the cells' edges, their float neighbours, then anything from -0.1 to 1.15
        fx[i] = i < 20 ? (float)(i - 4) * 0.125f : i < 40 ? nextafterf((float)(i - 24) * 0.125f, 9.0f) : (float)(rnd(&seed) % 100000) / 80000.0f - 0.1f;
    for (int i = 0; i < FOG * FOG; i++) fog_before[i] = fog_fn(masks, fx[i / FOG], fx[i % FOG]);

    // what other fixes do before this one runs: a jump written just before a block, just after one, and into one
    int planted[3] = {-1, -1, -1};
    for (int i = 50, k = 0; i < g_ntb - 1 && k < 3; i++) {
        struct tb *b = &g_tb[i];
        if (b->campaign || b->rva - (b[-1].rva + (uint32_t)b[-1].len) < 16 || b[1].rva - (b->rva + (uint32_t)b->len) < 16) continue;
        jump(g_game + (k == 0 ? b->rva - 5 : k == 1 ? b->rva + (uint32_t)b->len : b->rva + 10), g_code, 5);
        b->skip = k == 2;
        planted[k++] = i;
        i += 100;
    }
    CHECK(planted[2] >= 0, "no blocks to plant jumps at");
    memcpy(seen, text, tsize);   // the code as the fix finds it

    // the fix
    int threads = threads_now();
    double t0 = ms_now();
    int r = round_install();
    double t1 = ms_now();
    CHECK(r == 1, "round_install %d", r);
    CHECK(threads_now() == threads + 1 && g_check, "no watcher thread or no per-frame check");
    int wrong = 0, kept = 0;
    for (uint32_t i = 0; i < tsize; i++) wrong += text[i] != seen[i] && !mark[i];
    for (int i = 0; i < g_ntb; i++) {
        int same = memcmp(text + g_tb[i].rva - trva, seen + g_tb[i].rva - trva, (size_t)g_tb[i].len) == 0;
        wrong += same != g_tb[i].skip;
        kept += same;
    }
    CHECK(wrong == 0 && kept == 1, "the fix changed bytes outside the blocks, left a block, or rewrote the one a jump was planted in (%d wrong, %d kept)",
          wrong, kept);
    if (t_failed) return t_done("round");
    uint8_t *fixed = malloc(tsize);   // the code as the fix left it: the block runs below come after the guard has put bytes back
    memcpy(fixed, text, tsize);
    double t3 = ms_now();
    for (int i = 0; i < g_ntb; i++) poke(g_game + g_tb[i].rva, g_game + g_tb[i].rva, (unsigned)g_tb[i].len);
    printf("install (the scan of %.1f MB, %d blocks written under one protection change) %.2f ms; poke() once a block would take %.2f ms\n",
           tsize / 1048576.0, g_ntb - 1, t1 - t0, ms_now() - t3);

    int first_of[2][4] = {{0}};   // the first block of each kind (index + 1)
    for (int i = g_ntb - 1; i >= 0; i--)
        if (!g_tb[i].skip) first_of[g_tb[i].frnd][g_tb[i].mode] = i + 1;
    for (int i = g_ntb - 1; i >= 0; i--)   // the campaign map's blocks stand for their kinds: they go through every float below
        if (g_tb[i].campaign) first_of[0][g_tb[i].mode] = i + 1;

    // the game's own function, in place
    int fog_wrong = 0;
    for (int i = 0; i < FOG * FOG; i++) fog_wrong += fog_before[i] != fog_fn(masks, fx[i / FOG], fx[i % FOG]);
    CHECK(fog_wrong == 0, "the fog-of-war function gives %d other results of %d", fog_wrong, FOG * FOG);

    // ---- the guard. First, before the block runs: those run the game's own blocks in tight loops, and the fix's watcher thread
    // (a look every 10 s) would take such a thread for one that keeps the mode. No thread of the game sits in a block like that.
#define STILL_FAST(b) (memcmp(text + (b)->rva - trva, seen + (b)->rva - trva, (size_t)(b)->len) != 0)
    struct tb *down = &g_tb[first_of[0][1] - 1], *trunc = &g_tb[first_of[0][3] - 1];
    g_check();
    CHECK(STILL_FAST(down), "a frame in the default state put blocks back");
    // a thread that is not the game's (started at kernel32's Sleep) with DAZ and the truncate mode: not looked at
    HANDLE foreign = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(void *)Sleep, (LPVOID)(uintptr_t)INFINITE, CREATE_SUSPENDED, NULL);
    CONTEXT fc = {.ContextFlags = CONTEXT_CONTROL};
    CHECK(foreign && GetThreadContext(foreign, &fc), "foreign thread");
    fc.Eip = (DWORD)(uintptr_t)foreign_body;
    CHECK(SetThreadContext(foreign, &fc) && ResumeThread(foreign) == 1, "foreign thread start");
    for (int i = 0; i < 2000 && !g_ready; i++) Sleep(1);
    CHECK(g_ready, "the foreign thread did not run");
    round_watch();
    g_check();
    CHECK(STILL_FAST(down), "a thread that is not the game's had the blocks put back");
    // a game thread that shows the truncate mode for 1.5 ms at a time: seen now and then, never believed
    HANDLE flick = CreateThread(NULL, 0, flickers, NULL, 0, NULL);
    double t5 = ms_now();
    int passes = 0;
    for (; passes < 300 || g_windows < 40; passes++) round_watch();
    g_stop = 1;
    WaitForSingleObject(flick, INFINITE);
    g_check();
    printf("a game thread in the truncate mode for 1.5 ms of every 20 ms and more (%ld times): %d looks by the watcher in %.0f ms, never taken for its state\n",
           (long)g_windows, passes, ms_now() - t5);
    CHECK(STILL_FAST(down), "a thread that shows another state for a moment had the blocks put back");
    // a thread standing in a block (jmp $ at its first byte): this thread's own state changes, but nothing is written under it
    poke(g_game + down->rva, "\xEB\xFE", 2);
    HANDLE parked = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(void *)(g_game + down->rva), NULL, 0, NULL);
    Sleep(100);
    unsigned short cw, up;
    __asm__("fnstcw %0" : "=m"(cw));
    up = cw | 0x800;
    __asm__("fldcw %0" : : "m"(up));
    g_check();
    __asm__("fldcw %0" : : "m"(cw));
    CHECK(text[down->rva - trva] == 0xEB && STILL_FAST(&g_tb[first_of[0][2] - 1]), "blocks were put back while a thread stood in one");
    g_check();   // the state is the default again: nothing to do
    // a game thread that keeps DAZ (x87 word untouched): the watcher says so once, the next frame without a thread in a block puts the game's bytes back
    g_stop = g_ready = 0;
    HANDLE daz = CreateThread(NULL, 0, keeps_daz, NULL, 0, NULL);
    for (int i = 0; i < 2000 && !g_ready; i++) Sleep(1);
    round_watch();
    g_check();
    CHECK(text[down->rva - trva] == 0xEB && STILL_FAST(&g_tb[first_of[0][2] - 1]), "blocks were put back while a thread stood in one (watcher's flag)");
    TerminateThread(parked, 0);
    WaitForSingleObject(parked, INFINITE);
    g_check();
    wrong = 0;
    for (int i = 0; i < g_ntb; i++) wrong += STILL_FAST(&g_tb[i]) != (!needs_state(&g_tb[i]) && !g_tb[i].skip);
    for (uint32_t i = 0; i < tsize; i++) wrong += text[i] != seen[i] && !mark[i];
    CHECK(wrong == 0 && STILL_FAST(trunc),
          "after a game thread kept DAZ: %d blocks are not as they should be (round down / up: the game's bytes; truncating: still rewritten)", wrong);
    g_stop = 1;
    WaitForSingleObject(daz, INFINITE);
    TerminateThread(foreign, 0);
    if (t_failed) return t_done("round");

    // every block on the edge values: both signs of 0, denormals, .5 cases, whole numbers and their neighbours, the int and float limits, inf, NaNs
    static uint32_t edge[1024];
    int ne = 0;
    static const float base[] = {0.0f, 1e-45f, 1e-40f, 1.1754942e-38f, 1.1754944e-38f, 1e-10f, 0.25f, 0.4999999f, 0.5f, 0.5000001f, 0.75f, 1.0f, 1.5f, 2.5f,
                                 7.999f, 8.0f, 100.5f, 8388607.0f, 8388607.5f, 8388608.0f, 16777215.0f, 16777216.0f, 2147483520.0f, 2147483648.0f, 2147483904.0f, 4294967296.0f,
                                 9.223372e18f, 1e20f, 3.4028235e38f, INFINITY};
    for (unsigned k = 0; k < sizeof base / sizeof base[0]; k++)
        for (int sign = 0; sign < 2; sign++) {
            float v[3] = {sign ? -base[k] : base[k]};
            v[1] = nextafterf(v[0], INFINITY), v[2] = nextafterf(v[0], -INFINITY);
            memcpy(edge + ne, v, 12), ne += 3;
        }
    for (int k = -70; k <= 70; k++) {
        float v[4] = {(float)k, (float)k + 0.5f, nextafterf((float)k, 1e9f), nextafterf((float)k, -1e9f)};
        memcpy(edge + ne, v, 16), ne += 4;
    }
    static const uint32_t nans[] = {0x7F800001, 0x7FBFFFFF, 0x7FC00000, 0x7FC12345, 0xFF800001, 0xFFC00000, 0xFFC12345, 0xFFFFFFFF};
    memcpy(edge + ne, nans, sizeof nans), ne += (int)(sizeof nans / 4);
    long runs = 0;
    for (int i = 0; i < g_ntb && t_failed < 5; i++) {
        struct tb *b = &g_tb[i];
        if (b->skip) continue;
        g_cp = g_code + 0x1000;
        void (*game)(void) = full(seen + b->rva - trva, b->len), (*fix)(void) = full(fixed + b->rva - trva, b->len);
        struct io in, o;
        for (unsigned k = 0; k < sizeof in.gpr + sizeof in.xmm + sizeof in.frame; k++) ((uint8_t *)&in)[k] = (uint8_t)rnd(&seed);
        // default state for all; for the first block of each kind also the other x87 precisions and SSE rounding modes
        // (must not matter), and for the truncating blocks every x87 rounding mode and DAZ (must not matter either)
        static const unsigned states[][2] = {{0x027F, 0x1F80}, {0x007F, 0x1F80}, {0x037F, 0x1F80}, {0x027F, 0x7F80}, {0x027F, 0xDF80},
                                             {0x067F, 0x1F80}, {0x0A7F, 0x1F80}, {0x0E7F, 0x1FC0}, {0x0A7F, 0xFFC0}};
        int nstates = first_of[b->frnd][b->mode] == i + 1 ? needs_state(b) ? 5 : 9 : 1;
        for (int s = 0; s < nstates && t_failed < 5; s++)
            for (int k = 0; k < ne; k++, runs++) {
                memcpy(&g_io, &in, sizeof in.gpr + sizeof in.xmm + sizeof in.frame);
                memcpy(g_io.frame + b->a - 4, &edge[k], 4);
                run(game, states[s][0], states[s][1]);
                o = g_io;
                memcpy(&g_io, &in, sizeof in.gpr + sizeof in.xmm + sizeof in.frame);
                memcpy(g_io.frame + b->a - 4, &edge[k], 4);
                run(fix, states[s][0], states[s][1]);
                const char *d = differs(&o, b);
                CHECK(!d, "block +0x%X (mode %d, frndint %d), input %08X, x87 %04X, MXCSR %04X: %s differs (result %08X, the game's %08X)", b->rva, b->mode,
                      b->frnd, edge[k], states[s][0], states[s][1], d, *(uint32_t *)(g_io.oframe + b->r - 4), *(uint32_t *)(o.oframe + b->r - 4));
                if (d) break;
            }
    }
    printf("%d blocks x %d edge values (+ other FPU / SSE states for one block of each kind) = %ld runs: result, registers, xmm0-7, frame and "
           "x87 / SSE state the same\n", g_ntb - 1, ne, runs);
    // the two states the round down / up forms are not right in, as the harness sees them: why the guard is there
    {
        struct tb *b = &g_tb[first_of[0][1] - 1];
        g_cp = g_code + 0x1000;
        void (*game)(void) = full(seen + b->rva - trva, b->len), (*fix)(void) = full(fixed + b->rva - trva, b->len);
        static const struct { unsigned cw, mxcsr, in; const char *what; } off[2] = {{0x027F, 0x1FC0, 0x80000001, "DAZ on, a tiny negative value"},
                                                                                    {0x0A7F, 0x1F80, 0xBF000000, "x87 mode up, -0.5"}};
        for (int k = 0; k < 2; k++) {
            int32_t r[2];
            for (int j = 0; j < 2; j++) {
                memset(&g_io, 0, sizeof g_io);
                memcpy(g_io.frame + b->a - 4, &off[k].in, 4);
                run(j ? fix : game, off[k].cw, off[k].mxcsr);
                memcpy(&r[j], g_io.oframe + b->r - 4, 4);
            }
            printf("outside the guarded state (%s): the game's round-down block gives %d, the rewritten one %d\n", off[k].what, (int)r[0], (int)r[1]);
            CHECK(r[0] != r[1], "the harness does not see a state the rewritten block is wrong in");
        }
    }
    if (t_failed) return t_done("round");

    // one block of each kind: the time of a pass, and every float there is
    printf("ns a block (loop of 20 M, the loop's own time taken off), the game's -> rewritten:");
    for (int frnd = 0; frnd < 2; frnd++)
        for (int mode = 1; mode <= 3; mode++) {
            struct tb *b = &g_tb[first_of[frnd][mode] - 1];
            double none = ns_each(time_code(b, NULL)), game = ns_each(time_code(b, seen + b->rva - trva)), fix = ns_each(time_code(b, fixed + b->rva - trva));
            printf("  %s %s %.2f -> %.2f", frnd ? "frndint" : "fistp", mode == 1 ? "down" : mode == 2 ? "up" : "truncate", game - none, fix - none);
        }
    printf("\n");
    double t4 = ms_now();
    for (int frnd = 0; frnd < 2; frnd++)
        for (int mode = 1; mode <= 3; mode++) {
            struct tb *b = &g_tb[first_of[frnd][mode] - 1];
            struct part part[8];
            HANDLE h[8];
            void *code = sweep_code(b, seen + b->rva - trva, fixed + b->rva - trva);
            for (int k = 0; k < 8; k++) {
                part[k] = (struct part){.f = code, .first = (uint32_t)k << 29};
                h[k] = CreateThread(NULL, 0, sweep_part, &part[k], 0, NULL);
            }
            WaitForMultipleObjects(8, h, TRUE, INFINITE);
            for (int k = 0; k < 8; k++) {
                CloseHandle(h[k]);
                CHECK(!part[k].failed, "%s mode %d: input %08X gives another result than the game's block", frnd ? "frndint" : "fistp", mode, part[k].bad);
            }
        }
    printf("every float (2^32 bit patterns) through one block of each of the 6 kinds, the game's and the rewritten: same results (%.1f s)\n",
           (ms_now() - t4) / 1000);
    return t_done("round");
}
