// Faster tile feedback scan. Every frame, on campaign map and in battle, the main thread reads back a screen-sized GPU
// buffer of 32-bit tile requests and, entry by entry, adds one (saturating at 0xFFFE) to that tile's 16-bit counter,
// appending the counter's address to a list when it goes from 0 to 1: a third of the main thread's game code on the map.
// Neighbouring entries nearly always ask for the same tile, so each run of identical entries is counted once here: the
// same counters, the same list in the same order. Measured in game (2026-10-22): +17 % fps on the map, +10 % in battle.
//
// In the game (FUN_11594020, thiscall: ecx = the grid, 2 stack arguments, ret 8; one caller, FUN_115e7220): after the
// readback (FUN_11594810) it runs one of two per-entry loops, layout A (+45h, x = (b2 & 0Fh) << 8 | b0,
// y = (b2 & F0h) << 4 | b1) or B (+178h, x = (b0 & 0Fh) << 8 | b2, y = (b0 & F0h) << 4 | b1), layer = b3, then a tail
// (+117h / +257h) that needs only esi (the grid) and esp. The first 8 bytes of each loop (two movs) become a jump to a
// stub that runs scan() and goes on at the tail. Grid: +0 layers (16 bytes each: +0 counters, +4 width, +8 height),
// +4 layer count, +8 the list (cap, size, data) that the game's push_back (thiscall, 1 argument: &value) appends to.
//@ tile_scan 0x1594020 0x2A2   the whole scan function: the frame layout and both loops' set-up are relied on
#include "base.h"
#include "tilescan.sites.h"

typedef struct { uint16_t *counts; uint32_t width, height, unused; } Layer;
typedef struct { Layer *layers; uint32_t nlayers; uint32_t list[3]; } Grid;
static void(__thiscall *g_push)(void *list, uint16_t **value);
void *g_tilescan_tail[2];   // where the stubs go on: the tails of loops A and B

// `run` hits of one entry, as the game's loop does them one by one
static void hit(Grid *g, uint32_t v, uint32_t run, int b) {
    uint32_t layer = v >> 24, b0 = v & 0xFF, b1 = v >> 8 & 0xFF, b2 = v >> 16 & 0xFF;
    if (layer - 1 >= g->nlayers) return;   // layer 0 too
    uint32_t x = b ? (b0 & 0xF) << 8 | b2 : (b2 & 0xF) << 8 | b0, y = (b ? b0 & 0xF0 : b2 & 0xF0) << 4 | b1;
    Layer *l = &g->layers[layer - 1];
    if (x >= l->width || y >= l->height) return;
    uint16_t *c = &l->counts[y * l->width + x];
    uint32_t old = *c;
    *c = (uint16_t)(old >= 0xFFFE || run >= 0xFFFE - old ? 0xFFFE : old + run);   // each hit: min(c + 1, 0xFFFE); 0xFFFF drops too
    if (!old) g_push(&g->list, &c);   // only the first hit of a counter at 0 makes it 1
}

// frame: esp at the loop: +10h columns (A) / rows left (B), +14h the buffer, +18h rows left (A) / columns (B),
// +1Ch pitch in entries, +28h rows (the game's loop copies it to its counter there)
__attribute__((used)) static void scan(Grid *g, const uint32_t *frame, int b) {
    const uint8_t *row = (const uint8_t *)(uintptr_t)frame[0x14 / 4];
    uint32_t cols = frame[(b ? 0x18 : 0x10) / 4], rows = frame[0x28 / 4], pitch = frame[0x1C / 4] * 4, prev = 0, run = 0;   // prev 0: layer 0
    for (uint32_t r = 0; r < rows; r++, row += pitch)
        for (const uint32_t *p = (const uint32_t *)row, *end = p + cols; p < end; p++) {
            if (*p == prev) { run++; continue; }
            if (prev) hit(g, prev, run, b);
            prev = *p, run = 1;
        }
    if (prev) hit(g, prev, run, b);
}

// esi = the grid; edi, ebp, ebx and the flags are free here (the loop sets them before use, the tail reloads ebx)
__attribute__((naked)) static void loop_a(void) {
    __asm__("movl %esp, %eax\n pushl $0\n pushl %eax\n pushl %esi\n call _scan\n addl $12, %esp\n jmp *_g_tilescan_tail\n");
}
__attribute__((naked)) static void loop_b(void) {
    __asm__("movl %esp, %eax\n pushl $1\n pushl %eax\n pushl %esi\n call _scan\n addl $12, %esp\n jmp *_g_tilescan_tail+4\n");
}

int tilescan_install(void) {
    uint8_t *f = site(&S_tile_scan);
    if (!f) return 0;   // site() has said why
    g_push = call_target(f + 0xE8);
    g_tilescan_tail[0] = f + 0x117, g_tilescan_tail[1] = f + 0x257;
    jump(f + 0x45, loop_a, 8);    // mov edx,[esp+28h]; mov [esp+18h],edx
    jump(f + 0x178, loop_b, 8);   // mov edx,[esp+28h]; mov [esp+10h],edx
    say("tile feedback scan replaced (run-length counting)");
    return 1;
}
