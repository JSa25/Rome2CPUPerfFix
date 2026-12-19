// soundguard.c on the real game DLL: the game's own four mixing functions (the ones that hold the five calls) are run on
// real buffers before and after the guard goes in and must write the same bytes; then with a missing buffer (data 0),
// which closes the game without the guard, they must come back and finish as they do after a mix. The guard itself is
// compared with the game's mix function on 20,000 random calls, and the game's mix function stays byte for byte.
// usage: soundguard_test <empire.retail.dll>
#include "t.h"
#include "../src/soundguard.sites.h"

int soundguard_install(void);

// the sound engine's buffer as the four functions read it: data +0, channel count in the low byte of +4 (bit 15: the
// last channel is the low-frequency one), frames a channel +0xC, frames filled +0xE (written by callers 1 and 3 / 4)
typedef struct { float *data; uint32_t cfg, state; uint16_t max, valid; } Buf;
typedef void(__cdecl *Mix)(const float *src, float *dst, float gain, float step, unsigned frames);
static void(__thiscall *g_same)(void *self, Buf *in, Buf *out, float g0, float g1, float **vols, int other_format);       // call 1 (and 3 / 4)
static void(__stdcall *g_plain)(const float *src, float *dst, float g0, float g1, unsigned frames);                         // call 2
static void(__cdecl *g_matrix)(Buf *in, Buf *out, float *pair, float *v0, float *v1, float scale, unsigned frames);         // calls 3 and 4
static void(__cdecl *g_spread)(const float *src, Buf *out, unsigned channels, float *pair, float *v0, float *v1, float scale, unsigned frames);   // call 5

enum { CH = 6, FRAMES = 1024, N = CH * FRAMES + 16, CASES = 8 };
static float g_in[N], g_v0[64], g_v1[64];
static float g_out[N] __attribute__((aligned(16)));   // the game adds into the destination with aligned reads (its buffers are 16-byte aligned)
static unsigned rnd(unsigned *s) { *s = *s * 1664525u + 1013904223u; return *s >> 8; }
static float frand(unsigned *s) { return (float)(rnd(s) % 20001) / 10000.0f - 1.0f; }

// One run of the game's four functions on the same buffers; out_data NULL: the mixer that has no buffer.
static void run(int c, float *in_data, float *out_data, unsigned out_max, Buf *out) {
    unsigned s = 77u + (unsigned)c * 7919u, frames = c & 1 ? 512 : FRAMES;
    for (int i = 0; i < N; i++) g_in[i] = frand(&s), g_out[i] = frand(&s);
    for (int i = 0; i < 64; i++) g_v0[i] = frand(&s), g_v1[i] = frand(&s);
    float pair[2] = {frand(&s), frand(&s)}, *vols[3] = {NULL, g_v1, g_v0};
    struct { uint16_t frames; float per_frame; } mixer = {(uint16_t)frames, 1.0f / (float)frames};
    Buf in = {in_data, CH | 0x8000 | 0x3F000, 0, FRAMES, (uint16_t)frames};
    *out = (Buf){out_data, in.cfg, 0, (uint16_t)out_max, 0};
    switch (c % 4) {
    case 0: g_same(&mixer, &in, out, pair[0], pair[1], vols, 0); break;        // call 1, once a channel
    case 1: g_same(&mixer, &in, out, pair[0], pair[1], vols, 1); break;        // the same function's other branch: calls 3 and 4
    case 2: g_matrix(&in, out, pair, g_v0, g_v1, 1.0f / (float)frames, frames);
            g_plain(in_data, out_data, pair[0], pair[1], frames); break;       // calls 3, 4, then 2
    default: g_spread(in_data, out, CH, pair, g_v0, g_v1, 1.0f / (float)frames, frames); break;   // call 5
    }
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    struct site *sites[5] = {&S_sound_call1, &S_sound_call2, &S_sound_call3, &S_sound_call4, &S_sound_call5};
    static const uint8_t call_at[5] = {0x11, 0xD, 8, 0xE, 7};
    uint8_t *fn = site(&S_sound_mix), *at[5];
    for (int i = 0; i < 5; i++) CHECK((at[i] = site(sites[i])) != NULL, "call %d is not the known code", i + 1);
    CHECK(fn != NULL, "the mix function is not the known code");
    if (t_failed) return t_done("soundguard");
    for (int i = 0; i < 5; i++) CHECK(at[i][call_at[i]] == 0xE8 && call_target(at[i] + call_at[i]) == fn, "call %d does not go to the mix function", i + 1);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    CHECK((uintptr_t)si.lpMinimumApplicationAddress >= 0x10000, "Windows hands out memory below 64 KB here (%p)", si.lpMinimumApplicationAddress);

    // the four functions' starts: the same distance in front of their calls in all three builds
    g_same = (void *)(at[0] - 0x94), g_plain = (void *)(at[1] - 0x2B), g_matrix = (void *)(at[2] - 0xDB), g_spread = (void *)(at[4] - 0x6F);
    static uint8_t before[0x124];
    static float want[CASES][N];
    memcpy(before, fn, sizeof before);
    Buf out;
    for (int c = 0; c < CASES; c++) {
        run(c, g_in, g_out, FRAMES, &out);
        memcpy(want[c], g_out, sizeof g_out);
    }

    // what the guard says goes to a pipe, to count it
    HANDLE rd, wr, console = g_log;
    CreatePipe(&rd, &wr, NULL, 1 << 16);
    g_log = wr;
    CHECK(soundguard_install() == 1, "soundguard_install");
    CHECK(memcmp(before, fn, sizeof before) == 0, "the game's mix function was changed");
    Mix guard = call_target(at[0] + call_at[0]), game = (Mix)(void *)fn;
    HMODULE m = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (void *)guard, &m);
    CHECK(m == GetModuleHandleA(NULL), "call 1 does not go to the fix");
    for (int i = 1; i < 5; i++) CHECK(at[i][call_at[i]] == 0xE8 && call_target(at[i] + call_at[i]) == (void *)guard, "call %d does not go to the fix", i + 1);

    // real buffers: the game's functions write what they wrote before, through all five calls
    for (int c = 0; c < CASES; c++) {
        run(c, g_in, g_out, FRAMES, &out);
        CHECK(memcmp(want[c], g_out, sizeof g_out) == 0, "case %d: the mixed sound differs from the game's own", c);
        int changed = 0;
        for (int i = 0; i < CH * FRAMES; i++) changed += g_out[i] != g_in[i];
        CHECK(changed > 1000, "case %d mixed nothing: the test itself is wrong", c);
    }
    // the guard against the game's function: random buffers, lengths, places, gains of every bit pattern
    static float src[2100], a[2100] __attribute__((aligned(16))), b[2100] __attribute__((aligned(16)));
    unsigned s = 5;
    int differ = 0;
    for (int i = 0; i < 20000 && !differ; i++) {
        unsigned frames = rnd(&s) % 2049, off = rnd(&s) % 8, kind = rnd(&s) % 8;
        union { uint32_t u; float f; } gain = {rnd(&s) << 8 ^ rnd(&s)}, step = {rnd(&s) << 8 ^ rnd(&s)};
        if (kind < 5) gain.f = frand(&s), step.f = kind < 2 ? 0 : frand(&s) / 1024;
        if (kind == 0 && i % 5 == 0) gain.f = 0;   // both 0: the game's function returns at once
        for (int k = 0; k < 2100; k++) src[k] = frand(&s), a[k] = b[k] = frand(&s);
        guard(src + off, a + (off & 4), gain.f, step.f, frames);
        game(src + off, b + (off & 4), gain.f, step.f, frames);
        differ = memcmp(a, b, sizeof a) != 0;
        CHECK(!differ, "random call %d (frames %u, gain %08X, step %08X): not what the game's function writes", i, frames, gain.u, step.u);
    }

    // the mixer without a buffer: data 0 with 0 frames (its set-up found no memory) or with its frames (destroyed), so
    // channel n's destination is n * frames * 4; and the same as a source. Without the guard each of these faults.
    DWORD n = 0;
    CHECK(PeekNamedPipe(rd, NULL, 0, NULL, &n, NULL) && n > 0, "nothing logged when the guard went in");
    char text[4096];
    ReadFile(rd, text, sizeof text - 1, &n, NULL);
    for (int c = 0; c < CASES; c++) {
        run(c, g_in, NULL, c & 2 ? FRAMES : 0, &out);
        if (c % 4 < 2) CHECK(out.valid == (c & 1 ? 512 : FRAMES), "case %d: the game's function did not finish after the skipped mix", c);
        run(c, NULL, g_out, FRAMES, &out);
    }
    guard(src, (float *)0xFFE0, 1.0f, 0.0f, 8);   // 2048 frames, channel 8 is 0x10000: the last address below it
    guard((const float *)1, a, 0.5f, 0.1f, 8);
    n = 0;
    PeekNamedPipe(rd, NULL, 0, NULL, &n, NULL);
    if (n) ReadFile(rd, text, n < sizeof text - 1 ? n : sizeof text - 1, &n, NULL);
    text[n] = 0;
    g_log = console;
    const char *line = strstr(text, "sound: a sound had no buffer");
    CHECK(line && !strstr(line + 1, "sound: a sound had no buffer"), "the first skipped sound is not logged exactly once:\n%s", text);

    // the cost of the extra step: 8 frames a call, so the call itself counts
    LARGE_INTEGER f, t0, t1, t2;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 4000000; i++) game(src, a, 0.5f, 0.0f, 8);
    QueryPerformanceCounter(&t1);
    for (int i = 0; i < 4000000; i++) guard(src, a, 0.5f, 0.0f, 8);
    QueryPerformanceCounter(&t2);
    printf("one 8-frame mix: the game's function %.1f ns, through the guard %.1f ns\n", (double)(t1.QuadPart - t0.QuadPart) * 250.0 / (double)f.QuadPart,
           (double)(t2.QuadPart - t1.QuadPart) * 250.0 / (double)f.QuadPart);
    return t_done("soundguard");
}
