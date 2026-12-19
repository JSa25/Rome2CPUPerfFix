// frame.c on the real game DLL: the main loop's call now passes through the stub into the game's own FPU-state function;
// frames are counted, the checks run in order, and the stub leaves the FPU / SSE state exactly as the game's function
// alone leaves it, whatever a check does. With fps_on.txt: fps_log.csv gets its lines.
// usage: frame_test <empire.retail.dll>
#include "t.h"
#include "../src/frame.sites.h"
#include <xmmintrin.h>

int frame_install(void);

static int g_order[4], g_calls;
static void first(void) { g_order[g_calls++ & 3] = 1; }
static void second(void) {
    g_order[g_calls++ & 3] = 2;
    _mm_setcsr(_mm_getcsr() ^ 0x8040);   // a check that leaves the SSE state changed, and the x87 control word too
    unsigned short cw = 0x1C7F;          // with the infinity bit, which the game's function does not set or clear
    __asm__("fldcw %0" : : "m"(cw));
}

typedef void(__cdecl *fp_fn)(int);
static void state(unsigned *csr, unsigned short *cw) { *csr = _mm_getcsr(); __asm__("fnstcw %0" : "=m"(*cw)); }
static void set_state(unsigned csr, unsigned short cw) { _mm_setcsr(csr); __asm__("fldcw %0" : : "m"(cw)); }

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *at = site(&S_frame_call);
    CHECK(at != NULL, "the frame call is not the known code");
    if (t_failed) return t_done("frame");
    fp_fn game_fn = call_target(at + 0x2C);

    GetTempPathW(MAX_PATH, g_dir);
    _snwprintf(g_dir + wcslen(g_dir), 40, L"enginefix32_frame_test_%lu", GetCurrentProcessId());
    CreateDirectoryW(g_dir, NULL);
    wchar_t flag[MAX_PATH], csv[MAX_PATH];
    _snwprintf(flag, MAX_PATH, L"%ls\\fps_on.txt", g_dir);
    _snwprintf(csv, MAX_PATH, L"%ls\\fps_log.csv", g_dir);
    CloseHandle(CreateFileW(flag, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));

    each_frame(first);
    each_frame(second);
    CHECK(frame_install() == 1, "frame_install");
    fp_fn stub = call_target(at + 0x2C);
    CHECK(stub != game_fn && at[0x2C] == 0xE8 && at[0x2A] == 0x6A && at[0x2B] == 0, "the call was not redirected");

    // the main loop's call, through the stub; then the game's function alone from the same state: the same state after
    unsigned csr0, csr1, csr2;
    unsigned short cw0, cw1, cw2;
    state(&csr0, &cw0);
    DWORD t0 = GetTickCount();
    stub(0);
    state(&csr1, &cw1);
    set_state(csr0, cw0);
    game_fn(0);
    state(&csr2, &cw2);
    set_state(csr0, cw0);
    CHECK(g_frames == 1 && g_calls == 2 && g_order[0] == 1 && g_order[1] == 2, "one frame: counted %ld, %d checks", g_frames, g_calls);
    CHECK(csr1 == csr2 && cw1 == cw2, "the stub let a check change the SSE / FPU state (mxcsr %08X, game alone %08X; cw %04X, game alone %04X)", csr1, csr2, cw1, cw2);
    CHECK(g_steady_since - t0 < 1000 && g_frame_tick - t0 < 1000, "the first frame after a pause is not noted");

    // 1.6 s of frames about 4 ms apart, then the recording is stopped
    DWORD since = g_steady_since;
    int frames = 1;
    for (DWORD start = GetTickCount(); GetTickCount() - start < 1600; frames++) {
        Sleep(4);
        stub(0);
    }
    set_state(csr0, cw0);
    CHECK(g_frames == frames && g_steady_since == since, "%d frames: counted %ld; steady since moved: %d", frames, g_frames, g_steady_since != since);
    DeleteFileW(flag);
    char text[4096] = "";
    for (int tries = 0; tries < 40 && !strstr(text, "# summary"); tries++) {
        Sleep(100);
        HANDLE f = CreateFileW(csv, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        DWORD n = 0;
        if (f != INVALID_HANDLE_VALUE) ReadFile(f, text, sizeof text - 1, &n, NULL), CloseHandle(f);
        text[n] = 0;
    }
    const char *data = strstr(text, "second,fps,one_percent_low_fps,worst_frame_ms\n"), *sum = strstr(text, "# summary: ");
    unsigned sec = 0, fps = 0, low = 0, worst = 0, n = 0, d[8];
    CHECK(strncmp(text, "# recording 20", 14) == 0 && data && sum, "fps_log.csv:\n%s", text);
    if (data && sum) {
        CHECK(sscanf(data + 46, "%u,%u.%u,%u.%u,%u.%u", &sec, &fps, &d[0], &low, &d[1], &worst, &d[2]) == 7 && sec == 1 && fps >= 50 && fps <= 260 &&
                  low >= 20 && low <= fps && worst >= 3 && worst < 60, "the first second's line: %.40s", data + 46);
        CHECK(sscanf(sum, "# summary: %u frames in %u.%u s, average %u.%u fps, 1%% low %u.%u fps, worst frame %u.%u ms", &n, &d[0], &d[1], &fps, &d[2], &low,
                     &d[3], &worst, &d[4]) == 9 && n > 80 && n < (unsigned)frames && d[0] <= 2 && fps >= 50 && fps <= 260 && low >= 20 && low <= fps &&
                  worst >= 3 && worst < 60, "the summary: %s", sum);
    }
    DeleteFileW(csv);
    RemoveDirectoryW(g_dir);
    return t_done("frame");
}
