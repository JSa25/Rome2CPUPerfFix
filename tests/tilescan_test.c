// tilescan.c on the real game DLL: the game's whole scan function runs on the same inputs with its own loops and with
// ours; counters and list must be identical (both layouts, layers 0 and out of range, cells out of range, counters near
// saturation, pitch wider than the rows, empty buffers). The readback call becomes a stub that hands out test buffers
// and both tails jump to the epilogue (the GPU bookkeeping is left out); everything else is the game's code.
// usage: tilescan_test <empire.retail.dll> [bench]
#include "t.h"
#include "../src/tilescan.sites.h"
#include <stdlib.h>

int tilescan_install(void);

typedef struct { uint16_t *counts; uint32_t width, height, unused; } Layer;
typedef struct { Layer *layers; uint32_t nlayers, cap, size; uint16_t **data; } Grid;
typedef struct { Grid g; Layer l[4]; } World;

static uint32_t *g_buf, g_cols, g_rows, g_pitch;
static uint32_t *__thiscall readback(void *self, uint32_t *cols, uint32_t *rows, uint32_t *pitch, uint32_t arg) {
    (void)self, (void)arg;
    *cols = g_cols, *rows = g_rows, *pitch = g_pitch;
    return g_buf;
}

static uint32_t rnd(void) { static uint32_t s = 12345; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
static uint32_t entry(int b, int maxxy) {
    uint32_t layer = rnd() % 16 == 0 ? rnd() % 6 : 1 + rnd() % 4, x = rnd() % maxxy, y = rnd() % maxxy, b1 = y & 0xFF, b0, b2;
    if (b) b0 = (x >> 8 & 0xF) | (y >> 8 & 0xF) << 4, b2 = x & 0xFF;
    else b2 = (x >> 8 & 0xF) | (y >> 8 & 0xF) << 4, b0 = x & 0xFF;
    return layer << 24 | b2 << 16 | b1 << 8 | b0;
}
static void world(World *w, const World *from) {
    for (int i = 0; i < 4; i++) {
        const Layer *s = from ? &from->l[i] : NULL;
        w->l[i].width = s ? s->width : 1 + rnd() % 300;
        w->l[i].height = s ? s->height : 1 + rnd() % 300;
        size_t n = (size_t)w->l[i].width * w->l[i].height;
        w->l[i].counts = malloc(n * 2);
        for (size_t k = 0; k < n; k++) {
            uint32_t r = rnd() % 10;
            w->l[i].counts[k] = s ? s->counts[k] : r < 6 ? 0 : r < 8 ? rnd() % 100 : 0xFFFC + rnd() % 4;
        }
    }
    w->g = (Grid){w->l, from ? from->g.nlayers : 1 + rnd() % 4, 1 << 20, 0, malloc(sizeof(uint16_t *) << 20)};
}
static void unworld(World *w) {
    for (int i = 0; i < 4; i++) free(w->l[i].counts);
    free(w->g.data);
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *f = site(&S_tile_scan), orig[2][8], ours[2][8];
    CHECK(f != NULL, "the scan function is not the known code");
    if (t_failed) return t_done("tilescan");
    memcpy(orig[0], f + 0x45, 8), memcpy(orig[1], f + 0x178, 8);
    CHECK(tilescan_install() == 1, "tilescan_install");
    memcpy(ours[0], f + 0x45, 8), memcpy(ours[1], f + 0x178, 8);
    CHECK(ours[0][0] == 0xE9 && ours[1][0] == 0xE9, "the loops were not replaced");
    call_to(f + 0x34, readback), call_to(f + 0x167, readback);   // the readback in layouts A and B
    jump(f + 0x11B, f + 0x295, 6), jump(f + 0x25B, f + 0x295, 6);   // the tails: to the epilogue
    void(__thiscall *scan)(Grid *, void *, uint32_t) = (void *)f;
    #define USE(k) (poke(f + 0x45, (k)[0], 8), poke(f + 0x178, (k)[1], 8))

    uint8_t src[0x40] = {0};   // the readback object: byte +4 picks the layout (not 0: A)
    long pushes = 0, entries = 0;
    for (int t = 0; t < 3000; t++) {
        int b = t & 1, maxxy = rnd() % 4 == 0 ? 4096 : 320, left = 0, palette = rnd() % 3 == 0;   // palette: few cells, many repeats
        src[4] = !b;
        g_cols = t % 50 == 0 ? 0 : rnd() % 400;
        g_rows = t % 70 == 0 ? 0 : rnd() % 40;
        g_pitch = g_cols + rnd() % 16;
        g_buf = malloc((size_t)g_pitch * g_rows * 4 + 4);
        uint32_t e = 0, pal[8];
        for (int i = 0; i < 8; i++) pal[i] = entry(b, maxxy);
        for (uint32_t i = 0; i < g_pitch * g_rows; i++) {
            if (left-- <= 0) e = rnd() % 8 == 0 ? 0 : palette ? pal[rnd() % 8] : entry(b, maxxy), left = rnd() % 40;
            g_buf[i] = e;
        }
        World x, y;
        world(&x, NULL);
        world(&y, &x);
        USE(orig);
        scan(&x.g, src, 0);
        USE(ours);
        scan(&y.g, src, 0);
        int same = x.g.size == y.g.size;
        for (int i = 0; i < 4; i++) same &= !memcmp(x.l[i].counts, y.l[i].counts, (size_t)x.l[i].width * x.l[i].height * 2);
        for (uint32_t i = 0; same && i < x.g.size; i++) {   // the same cells in the same order
            int lx = -1, ly = -1;
            for (int k = 0; k < 4; k++) {
                if (x.g.data[i] >= x.l[k].counts && x.g.data[i] < x.l[k].counts + x.l[k].width * x.l[k].height) lx = k;
                if (y.g.data[i] >= y.l[k].counts && y.g.data[i] < y.l[k].counts + y.l[k].width * y.l[k].height) ly = k;
            }
            same = lx >= 0 && lx == ly && x.g.data[i] - x.l[lx].counts == y.g.data[i] - y.l[ly].counts;
        }
        CHECK(same, "scan %d (layout %c, %ux%u, pitch %u): not what the game's loop gives (list %u, game's %u)", t, b ? 'B' : 'A', g_cols, g_rows, g_pitch,
              y.g.size, x.g.size);
        pushes += x.g.size, entries += (long)g_cols * g_rows;
        unworld(&x), unworld(&y), free(g_buf);
        if (t_failed) break;
    }
    printf("3000 scans as the game's loops give them (%ld entries, %ld list appends, both layouts)\n", entries, pushes);

    if (argc > 2) {   // bench: 960x540 entries (the game's buffer), runs of 16 (typical: 20-30 measured in game) and of 1
        for (int runs = 16; runs; runs = runs == 16 ? 1 : 0) {
            g_cols = g_pitch = 960, g_rows = 540, src[4] = 1;
            g_buf = malloc(960 * 540 * 4);
            for (uint32_t i = 0; i < 960 * 540; i++) g_buf[i] = 1u << 24 | ((i / 960) / 4 & 0xFF) << 8 | ((i % 960) / runs & 0xFF);
            World w;
            world(&w, NULL);
            w.g.nlayers = 1, w.l[0].width = w.l[0].height = 256;
            free(w.l[0].counts), w.l[0].counts = calloc(256 * 256, 2);
            double us[2];
            for (int v = 0; v < 2; v++) {
                if (v) USE(ours); else USE(orig);
                LARGE_INTEGER q, t0, t1;
                QueryPerformanceFrequency(&q), QueryPerformanceCounter(&t0);
                for (int k = 0; k < 200; k++) w.g.size = 0, scan(&w.g, src, 0);
                QueryPerformanceCounter(&t1);
                us[v] = (double)(t1.QuadPart - t0.QuadPart) * 1e6 / (double)q.QuadPart / 200;
            }
            printf("960x540, runs of %2d: the game's loop %.0f us a frame, ours %.0f us\n", runs, us[0], us[1]);
            unworld(&w), free(g_buf);
        }
    }
    return t_done("tilescan");
}
