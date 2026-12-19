// Culling: small parts of far-away soldiers (belts, quivers, gauntlets, bridles) are not drawn once they would be only
// a few pixels tall; helmets, heads and hair have a smaller threshold of their own, parts 1 m or more across are always
// drawn. The game culls per model, never per part, so with many small parts the draw items of far ranks are the
// largest cost of a battle frame.
//
// In the game: WARSCAPE::RIGID_SCENE_NODE_V2::add_instance (reached only through its vtable) picks a model's detail
// level and calls every part's own add_instance in two loops: the level's parts, then the next level's while it fades
// in. A part's add_instance may return without drawing, and the second loop itself leaves parts out (its filter), so a
// part left out here is a case the function already has. Each loop's instruction pair that loads the part now jumps to
// a stub, which either goes on or jumps to the loop's own "next part" block, where the game reloads every register it
// uses (build/cull/live.py: after either way out nothing of eax, ecx, edx, the flags, xmm0-7 or the x87 stack is read
// before it is written, in all three builds). What the rule reads, all from the function's stack frame, the parameters
// and the part:
//   frame +0x38  the RIGID_PARAMS in effect (loop 1; loop 2 writes floats over that slot, so it is taken from ebx there,
//                which holds the same pointer through loop 2): +0x1C the pose (0: not an animated model), +0xA8 a distance
//                given by the caller, or the "none" value the function itself compares it with (FLT_MAX)
//   frame +0x40  the node: +0xA58 its detail scale (camera field of view / the node's default one, 1.0 without)
//   frame +0x278 the squared distance from the camera to the model, as the function measured it for its detail pick
//   part  +0x18  1: its box is set; +0x1C the box, min xyz then max xyz in metres (the game's own getter reads the same)
// A given distance is the caller's choice of detail level, not where the model is (the game draws soldiers with 500 for
// its own purposes, notes/cull.md); Rome II 2.4.1 culled on such numbers up to 250 m. So parts are only left out on a
// distance the function measured itself.
//@ add_instance 0x14DA460 0x4D     the whole function in two stretches (frame, registers and loops as described above),
//@ add_inst_end 0x14DA4B3 0x1277   without the 6 bytes between them: cmp ecx,[edx+314h], a TLS offset (+4 in the beta)
//@ part_box     0x1440050 0x16     the mesh's box getter: cmp byte [this+18h],0 ... lea eax,[this+1Ch]
#include "base.h"
#include "cull.sites.h"

volatile LONG g_partcull_on;       // the loader's culling_choose: [tuning] culling=, the F8 panel (off until it decides)
float g_partcull_px = 22.0f;       // the threshold of the choice (16 light, 22 normal, 28 strong)
#define HEAD_PX 9.0f               // the most without pop-in in game (Attila): above it a bare head shows where a helmet was
// The thresholds' unit as they were tuned in game: a part 1 m across, 1 m away, at the default field of view = 2607
// (2160 / (2 tan 22.5 deg)). The same at every screen resolution, so the look does not change with the screen.
#define PX_AT_1M 2607.0f

// counters for the F8 panel, one cache line a thread (the part loops may run on several threads at once)
enum { SLOTS = 64 };
struct counts { unsigned parts, skipped, forced, pad[13]; };
static struct counts *g_counts;
static volatile LONG g_threads;
static __thread struct counts *t_counts;
static uint32_t g_none;            // the function's "no distance given" value, as bits

__attribute__((noinline)) static struct counts *my_counts(void) {   // a thread's first part
    // slots go round: with more than 64 threads alive two share one, and its counts may miss steps
    return t_counts = &g_counts[(unsigned)(InterlockedIncrement(&g_threads) - 1) % SLOTS];
}

void partcull_counts(unsigned *parts, unsigned *skipped) {
    *parts = *skipped = 0;
    for (int i = 0; g_counts && i < SLOTS; i++) *parts += g_counts[i].parts, *skipped += g_counts[i].skipped;
}
// parts of animated models that came with a distance of the caller's choosing, which are left alone
unsigned partcull_forced(void) {
    unsigned n = 0;
    for (int i = 0; g_counts && i < SLOTS; i++) n += g_counts[i].forced;
    return n;
}

// 1: this part is not drawn. frame: the game function's stack pointer as it is between its calls.
__attribute__((regparm(3), used)) static int cull_skip(const uint8_t *part, const uint8_t *frame, const uint8_t *params) {
    struct counts *c = t_counts ? t_counts : my_counts();
    c->parts++;
    if (!g_partcull_on) return 0;
    if (!*(const uint32_t *)(params + 0x1C)) return 0;   // no pose: a prop, a building
    if (*(const uint32_t *)(params + 0xA8) != g_none) return c->forced++, 0;
    if (!part[0x18]) return 0;
    const float *b = (const float *)(part + 0x1C);
    float dx = b[3] - b[0], dy = b[4] - b[1], dz = b[5] - b[2], across2 = dx * dx + dy * dy + dz * dz;
    if (!(across2 < 1.0f)) return 0;   // spears, bodies, horses shape the silhouette (and wind-moved trees are "animated" too)
    // helmets, faces, hair, beards: a box centred over the body at head height (the rule as it was tuned in game)
    float cx = (b[0] + b[3]) * 0.5f, cy = (b[1] + b[4]) * 0.5f, cz = (b[2] + b[5]) * 0.5f;
    int head = __builtin_fabsf(cx) < 0.25f && __builtin_fabsf(cz) < 0.3f && cy > 1.4f && cy < 2.1f;
    // on screen: across * PX_AT_1M / (scale * distance), the distance the game's own detail pick uses
    float t = (head ? HEAD_PX : g_partcull_px) * *(const float *)(*(const uint8_t *const *)(frame + 0x40) + 0xA58) * (1.0f / PX_AT_1M);
    if (!(across2 < t * t * *(const float *)(frame + 0x278))) return 0;
    c->skipped++;
    return 1;
}

// Entered with edx = the level, ecx = the part's index (loop 1), eax = the level's part array, ecx = the index (loop 2),
// as the replaced instructions found them; nothing is pushed on the frame at either.
void *g_cull_back1, *g_cull_next1, *g_cull_back2, *g_cull_next2;
__attribute__((naked)) static void cull_stub1(void) {
    __asm__("movl 0x24(%edx), %eax\n movl (%eax,%ecx,4), %esi\n movl %esi, %eax\n movl 0x38(%esp), %ecx\n movl %esp, %edx\n call _cull_skip\n"
            "testl %eax, %eax\n jnz 1f\n jmp *_g_cull_back1\n"
            "1: jmp *_g_cull_next1\n");
}
__attribute__((naked)) static void cull_stub2(void) {
    __asm__("movl (%eax,%ecx,4), %esi\n movl %esi, %eax\n movl %ebx, %ecx\n movl %esp, %edx\n call _cull_skip\n testl %eax, %eax\n jnz 1f\n"
            "movl 0x24(%esp), %ecx\n movl 0x74(%esp), %edx\n jmp *_g_cull_back2\n"   // the loop's index and filter mask, as they were
            "1: jmp *_g_cull_next2\n");
}

int cull_install(void) {
    uint8_t *f = site(&S_add_instance), *end = site(&S_add_inst_end);
    if (!f || !end || end != f + 0x53 || !site(&S_part_box)) return 0;   // site() has said why (two stretches of one function)
    g_counts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, SLOTS * sizeof *g_counts);
    if (!g_counts) return say("unit detail cull: no memory - not installed"), 0;
    g_none = **(uint32_t **)(f + 0xEC);   // ucomiss xmm0, [none] at +0xE9
    g_cull_back1 = f + 0x436, g_cull_next1 = f + 0xA24;
    g_cull_back2 = f + 0xA6A, g_cull_next2 = f + 0x113E;
    // replaced: mov eax,[edx+24h]; mov esi,[eax+ecx*4] (6 bytes) and mov edx,[esp+74h]; mov esi,[eax+ecx*4] (7 bytes):
    // no relative operand, no relocation, no jump into them (live.py)
    jump(f + 0x430, cull_stub1, 6);
    jump(f + 0xA63, cull_stub2, 7);
    say("unit detail cull on: small parts of far-away soldiers are not drawn (helmets and heads are kept longer)");
    return 1;
}
