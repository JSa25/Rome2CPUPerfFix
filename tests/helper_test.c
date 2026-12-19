// helper.c on real software devices (WARP: Windows' own, no graphics card is used) against a stand-in helper in a second
// process: this exe started as "<exe> bridge <pid> ..." speaks the helper's side of the contract as dlss/proof/helper64.c
// and present12.cpp do (the named objects, the block, its SR and present threads with their fence waits and signals, a
// flip swap chain on the window it is given) and records every hand-over as it saw it (pixels read at the fence that
// makes them valid); its "upscaling" writes a known picture into srout<n % 2>. This side drives the game's part as
// src/addon.c will: start, menu / scene / upscaled frames, sharpening, the after-effects image, the mask and hole fill,
// settings, live switches, lost fences, a killed / dying / frozen helper, the device gone and a new one, the fallback swap
// chain past hooked DXGI; and Rome II's own: a depth it cannot read (upscaled with zero vectors), the latency cap, a start
// without a context. It checks the block after every step, the pictures against CPU models of the shaders, D3D's whole
// pipeline state around every call, the log lines, and that no handle or D3D object stays behind. (The Attila rewrite's
// test, extended; the stand-in follows Rome II's dlss/proof sources = helper-v1, whose protocol is helper-v2's.)
// build: t helper src/helper.c -ld3d11 -ldxgi -ldxguid   (no -ld3d12: helper.c and the stand-in load it themselves)
#define COBJMACROS
#include "t.h"
#include "../src/addon.h"
#include "../src/fgb_proto.h"
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <math.h>
#include <stdlib.h>
#include "../src/helper.bc.h"

enum { W = 320, H = 192, RW = 212, RH = 128, NREC = 1024 };
#define FMT DXGI_FORMAT_R8G8B8A8_UNORM

// ---- what both sides compute
static uint32_t rgba(unsigned r, unsigned g, unsigned b) { return (r & 255) | (g & 255) << 8 | (b & 255) << 16 | 0xFF000000u; }
static uint32_t px_out(uint32_t n, unsigned x, unsigned y) { return rgba(x * 7 + y * 3 + n * 11, x * x + y + n, x ^ y ^ n); }   // the stand-in's "SR output"
static uint32_t px_scene(uint32_t n, unsigned x, unsigned y) { return rgba(x + n, y * 2 + n, (x * y) >> 3); }
static uint32_t px_post(uint32_t n, unsigned x, unsigned y) { return rgba(255 - x, n, y); }
static uint32_t px_ui(uint32_t n) { return rgba(n * 3, 0x55, 0xAA); }
// a frame's record as the stand-in saw it, in a test-only mapping Local\fgbtest_<game pid>
struct rec {
    uint32_t sr, presented, lost;
    float jx, jy, vp0, pvp0;
    uint32_t rw, rh, reset, hud_post, fg, vsync_off, limit, preset;
    uint32_t hud_sr, depth_sr, mvec_sr, final_p, hud_p;
};
struct tblock { struct rec r[NREC]; };

// ======== the stand-in helper ========
static FgbShared *sh;
static struct tblock *tb;
static HANDLE s_log, s_wake, s_wake2, s_game;
static char s_mode[256];
static ID3D12Device *d12;
static ID3D12CommandQueue *q_sr, *q_pr;
static ID3D12Fence *f_game, *f_sr, *f_done, *f_own[2];
static ID3D12Resource *br[6], *rb[2], *up;
static ID3D12CommandAllocator *ca[2];
static ID3D12GraphicsCommandList *cl[2];
static HANDLE s_ev[2];
static UINT64 s_own[2];
static IDXGISwapChain1 *s_sc;
static volatile uint32_t s_started, s_quit;
static uint32_t s_n0;
static uint8_t *s_up;

static void SL(const char *fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(b, sizeof b - 2, fmt, a);
    va_end(a);
    if (n < 0) n = 0;
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    DWORD w;
    WriteFile(s_log, b, n, &w, NULL);
}
static int mode(const char *word) {   // the value after "word=", 1 for a bare word, -1 when absent
    const char *p = strstr(s_mode, word);
    if (!p) return -1;
    p += strlen(word);
    return *p == '=' ? atoi(p + 1) : 1;
}
static void gpu_done(int k, ID3D12CommandQueue *q) {   // wait until q has run what was submitted
    ID3D12CommandQueue_Signal(q, f_own[k], ++s_own[k]);
    ID3D12Fence_SetEventOnCompletion(f_own[k], s_own[k], s_ev[k]);
    WaitForSingleObject(s_ev[k], 5000);
}
static void copy_px(ID3D12GraphicsCommandList *l, ID3D12Resource *dst, unsigned slot, ID3D12Resource *t, DXGI_FORMAT f) {   // pixel (0,0) of t
    D3D12_TEXTURE_COPY_LOCATION s = {t, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}};
    D3D12_TEXTURE_COPY_LOCATION d = {dst, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = {slot * 512, {f, 1, 1, 1, 256}}}};
    D3D12_BOX b = {0, 0, 0, 1, 1, 1};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &d, 0, 0, 0, &s, &b);
}
static uint32_t rb_px(int k, unsigned slot) {
    uint32_t *p = NULL, v = 0;
    D3D12_RANGE r = {slot * 512, slot * 512 + 4};
    if (SUCCEEDED(ID3D12Resource_Map(rb[k], 0, &r, (void **)&p))) v = *(uint32_t *)((uint8_t *)p + slot * 512), ID3D12Resource_Unmap(rb[k], 0, NULL);
    return v;
}

static DWORD WINAPI s_present(void *arg) {   // helper64.c bridge_present_thread + present12.cpp present_core (bridge)
    (void)arg;
    for (uint32_t n = s_n0;; n++) {
        uint32_t f;
        for (int i = 0; __atomic_load_n(&s_started, __ATOMIC_ACQUIRE) <= n || (f = __atomic_load_n(&sh->frames, __ATOMIC_ACQUIRE)) <= n || f == FGB_QUIT; i++) {
            if (s_quit) return 0;
            if (i < 2000) YieldProcessor(); else WaitForSingleObject(s_wake2, 1);
        }
        struct rec *r = &tb->r[n % NREC];
        // read where the helper reads them (H:761: as it starts presenting frame n)
        r->reset = sh->reset, r->hud_post = sh->hud_post >> n % 32 & 1, r->fg = sh->fg_frames, r->vsync_off = sh->vsync_off;
        r->limit = sh->frame_limit_us, r->preset = sh->sr_preset;
        if (mode("error") == (int)n) { sh->error = 1; s_quit = 1; SL("error at frame %u", n); return 4; }
        int fast = mode("fast") > 0;
        ID3D12CommandQueue_Wait(q_pr, f_game, 2ull * n + 2);
        if (!fast) {
            ID3D12CommandAllocator_Reset(ca[1]);
            ID3D12GraphicsCommandList_Reset(cl[1], ca[1], NULL);
            copy_px(cl[1], rb[1], 0, br[0], FMT), copy_px(cl[1], rb[1], 1, br[1], FMT);
            ID3D12GraphicsCommandList_Close(cl[1]);
            ID3D12CommandQueue_ExecuteCommandLists(q_pr, 1, (ID3D12CommandList **)&cl[1]);
        }
        ID3D12CommandQueue_Signal(q_pr, f_done, n + 1);
        if (!fast) IDXGISwapChain1_Present(s_sc, 0, 0), gpu_done(1, q_pr), r->final_p = rb_px(1, 0), r->hud_p = rb_px(1, 1);
        if (mode("slow") > 0) Sleep(mode("slow"));
        r->presented = 1;
        sh->shown += sh->fg_frames + 1;
        __atomic_store_n(&sh->done, n + 1, __ATOMIC_RELEASE);
    }
}

static int stand(void) {
    int argc;
    wchar_t **a = CommandLineToArgvW(GetCommandLineW(), &argc), lp[MAX_PATH], nm[12][64];
    if (!a || argc < 5) return 1;
    int append = argc > 5 && !wcscmp(a[5], L"append");
    _snwprintf(lp, MAX_PATH, L"%ls\\fgbridge_helper.log", a[4]);
    s_log = CreateFileW(lp, append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, append ? OPEN_ALWAYS : CREATE_ALWAYS, 0, NULL);
    GetEnvironmentVariableA("FGB_STAND", s_mode, sizeof s_mode);
    SL("command line: %ls", GetCommandLineW());
    SL("argc %d, mode \"%s\"", argc, s_mode);
    DWORD pid = wcstoul(a[2], NULL, 10);
    static const wchar_t *const what[12] = {L"map", L"wake", L"fence", L"fsr", L"fdone", L"final", L"hudless", L"depth", L"mvec", L"srout0", L"srout1", L"react"};
    for (int i = 0; i < 12; i++) _snwprintf(nm[i], 64, L"Local\\fgb_%lu_%ls", (unsigned long)pid, what[i]);
    wchar_t w2[72], tn[64];
    _snwprintf(w2, 72, L"%ls2", nm[1]);
    _snwprintf(tn, 64, L"Local\\fgbtest_%lu", (unsigned long)pid);
    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, nm[0]), tmap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, tn);
    s_wake = OpenEventW(SYNCHRONIZE, FALSE, nm[1]);
    s_wake2 = OpenEventW(SYNCHRONIZE, FALSE, w2);
    s_game = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!map || !s_wake || !s_wake2 || !s_game || !tmap) { SL("cannot open the game's shared objects (%lu)", GetLastError()); return 2; }
    sh = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(FgbShared));
    tb = MapViewOfFile(tmap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(struct tblock));
    if (!sh || !tb || sh->proto != FGB_PROTO) { SL("protocol mismatch"); return 2; }
    if (mode("exit2") > 0) return 2;
    if (mode("initerr") > 0) { sh->error = 1; Sleep(2000); return 3; }
    // init as p12_bridge_init: the device on the game's adapter, fences and textures by name, the swap chain on hwnd
    HMODULE m = LoadLibraryExW(L"d3d12.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    PFN_D3D12_CREATE_DEVICE create = m ? (PFN_D3D12_CREATE_DEVICE)(void *)GetProcAddress(m, "D3D12CreateDevice") : NULL;
    IDXGIFactory4 *fac = NULL;
    IDXGIAdapter1 *ad = NULL;
    LUID luid = {sh->luid_lo, sh->luid_hi};
    HANDLE h;
    int ok = create && SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&fac)) &&
             SUCCEEDED(IDXGIFactory4_EnumAdapterByLuid(fac, luid, &IID_IDXGIAdapter1, (void **)&ad)) &&
             SUCCEEDED(create((IUnknown *)ad, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d12));
    ID3D12Fence **fs[3] = {&f_game, &f_sr, &f_done};
    for (int i = 0; ok && i < 3; i++) {
        ok = SUCCEEDED(ID3D12Device_OpenSharedHandleByName(d12, nm[2 + i], GENERIC_ALL, &h)) && SUCCEEDED(ID3D12Device_OpenSharedHandle(d12, h, &IID_ID3D12Fence, (void **)fs[i]));
        if (ok) CloseHandle(h);
    }
    for (int i = 0; ok && i < 6; i++) {
        ok = SUCCEEDED(ID3D12Device_OpenSharedHandleByName(d12, nm[5 + i], GENERIC_ALL, &h)) && SUCCEEDED(ID3D12Device_OpenSharedHandle(d12, h, &IID_ID3D12Resource, (void **)&br[i]));
        if (ok) CloseHandle(h);
    }
    int react = 0;
    if (ok && SUCCEEDED(ID3D12Device_OpenSharedHandleByName(d12, nm[11], GENERIC_ALL, &h))) react = 1, CloseHandle(h);
    D3D12_COMMAND_QUEUE_DESC qd = {D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
    D3D12_HEAP_PROPERTIES hr_ = {D3D12_HEAP_TYPE_READBACK, 0, 0, 1, 1}, hu = {D3D12_HEAP_TYPE_UPLOAD, 0, 0, 1, 1};
    D3D12_RESOURCE_DESC bd = {D3D12_RESOURCE_DIMENSION_BUFFER, 0, 4096, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, 0},
                        ud = {D3D12_RESOURCE_DIMENSION_BUFFER, 0, W * 4 * H, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, 0};
    ok = ok && SUCCEEDED(ID3D12Device_CreateCommandQueue(d12, &qd, &IID_ID3D12CommandQueue, (void **)&q_sr)) &&
         SUCCEEDED(ID3D12Device_CreateCommandQueue(d12, &qd, &IID_ID3D12CommandQueue, (void **)&q_pr)) &&
         SUCCEEDED(ID3D12Device_CreateCommittedResource(d12, &hu, 0, &ud, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&up)) &&
         SUCCEEDED(ID3D12Resource_Map(up, 0, NULL, (void **)&s_up));
    for (int k = 0; ok && k < 2; k++)
        ok = SUCCEEDED(ID3D12Device_CreateCommittedResource(d12, &hr_, 0, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&rb[k])) &&
             SUCCEEDED(ID3D12Device_CreateCommandAllocator(d12, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&ca[k])) &&
             SUCCEEDED(ID3D12Device_CreateCommandList(d12, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, ca[k], NULL, &IID_ID3D12GraphicsCommandList, (void **)&cl[k])) &&
             SUCCEEDED(ID3D12GraphicsCommandList_Close(cl[k])) &&
             SUCCEEDED(ID3D12Device_CreateFence(d12, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f_own[k])) && (s_ev[k] = CreateEventW(NULL, FALSE, FALSE, NULL));
    if (ok && mode("fast") < 0) {
        DXGI_SWAP_CHAIN_DESC1 sd = {sh->width, sh->height, FMT, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_UNSPECIFIED, 0};
        HRESULT hr = IDXGIFactory4_CreateSwapChainForHwnd(fac, (IUnknown *)q_pr, (HWND)(uintptr_t)sh->hwnd, &sd, NULL, NULL, &s_sc);
        SL("swap chain on the window 0x%08lx", (unsigned long)hr);
        ok = SUCCEEDED(hr);
    }
    if (!ok) { sh->error = 1; SL("init failed"); return 3; }
    sh->fg_max = mode("fgmax") >= 0 ? (uint32_t)mode("fgmax") : 3;
    s_n0 = s_started = sh->done;
    sh->driver_vsync = 1;
    if (!CreateThread(NULL, 0, s_present, NULL, 0, NULL)) { sh->error = 1; return 3; }
    int be = mode("backend") >= 0 ? mode("backend") : sh->tech == 2 ? 2 : 1;
    if (mode("nocaps") < 0) sh->helper_caps = FGB_CAP_PRESET | FGB_CAP_HUD_POST | FGB_CAP_VSYNC | FGB_CAP_RESTART | FGB_CAP_FSR, sh->sr_backend = sh->fg_backend = be;
    SL("start w=%u h=%u format=%u hwnd=%u luid=%u:%d tech=%u fg=%u test_limit=%u limit=%u sr=%u rw=%u rh=%u preset=%u vsync_off=%u done=%u frames=%u fences=%llu,%llu,%llu react=%d",
       sh->width, sh->height, sh->format, sh->hwnd, sh->luid_lo, sh->luid_hi, sh->tech, sh->fg_frames, sh->fg_test_limit, sh->frame_limit_us, sh->sr_on,
       sh->render_w, sh->render_h, sh->sr_preset, sh->vsync_off, sh->done, sh->frames, (unsigned long long)ID3D12Fence_GetCompletedValue(f_game),
       (unsigned long long)ID3D12Fence_GetCompletedValue(f_sr), (unsigned long long)ID3D12Fence_GetCompletedValue(f_done), react);
    __atomic_store_n(&sh->helper_ok, 1, __ATOMIC_RELEASE);
    for (uint32_t n = s_n0;; n++) {   // helper64.c bridge_main's SR thread + p12_bridge_frame
        uint32_t f, s = 0;
        for (int i = 0;; i++) {
            f = __atomic_load_n(&sh->frames, __ATOMIC_ACQUIRE);
            if (f == FGB_QUIT || s_quit || WaitForSingleObject(s_game, 0) == WAIT_OBJECT_0) goto end;
            if (f > n || (s = __atomic_load_n(&sh->sr_frames, __ATOMIC_ACQUIRE) > n)) break;
            if (i < 2000) YieldProcessor(); else WaitForSingleObject(s_wake, 1);
        }
        struct rec *r = &tb->r[n % NREC];
        if (mode("die") == (int)n) ExitProcess(5);
        if (mode("freeze") == (int)n) for (SL("frozen at frame %u", n);;) Sleep(100);
        if (mode("lose") == (int)n) {
            // the present thread may still be on an earlier frame (this thread leads by one): what it reads after the
            // device is gone is nothing, so those frames are lost too (seen under a full build's load at frame lose - 1)
            for (uint32_t k = __atomic_load_n(&sh->done, __ATOMIC_ACQUIRE); k < n; k++) tb->r[k % NREC].lost = 1;
            ID3D12Device5 *d5 = NULL;
            if (SUCCEEDED(ID3D12Device_QueryInterface(d12, &IID_ID3D12Device5, (void **)&d5))) ID3D12Device5_RemoveDevice(d5), SL("device removed at frame %u", n);
        }
        r->lost = mode("lose") >= 0 && (int)n >= mode("lose");
        r->rw = sh->render_w, r->rh = sh->render_h, r->vp0 = sh->vp[0], r->pvp0 = sh->prev_vp[0];
        if (s) {
            r->jx = sh->jitter_x, r->jy = sh->jitter_y;
            __atomic_store_n(&sh->sr_done, n + 1, __ATOMIC_RELEASE);
            ID3D12CommandQueue_Wait(q_sr, f_game, 2ull * n + 1);
            if (n >= 2) ID3D12CommandQueue_Wait(q_sr, f_done, n - 1);
            if (mode("fast") < 0) {
                for (unsigned y = 0; y < sh->height; y++)
                    for (unsigned x = 0; x < sh->width; x++) ((uint32_t *)s_up)[y * W + x] = px_out(n, x, y);
                ID3D12CommandAllocator_Reset(ca[0]);
                ID3D12GraphicsCommandList_Reset(cl[0], ca[0], NULL);
                copy_px(cl[0], rb[0], 0, br[1], FMT), copy_px(cl[0], rb[0], 1, br[2], DXGI_FORMAT_R32_FLOAT), copy_px(cl[0], rb[0], 2, br[3], DXGI_FORMAT_R16G16_FLOAT);
                D3D12_TEXTURE_COPY_LOCATION dst = {br[4 + n % 2], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}};
                D3D12_TEXTURE_COPY_LOCATION src = {up, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = {0, {FMT, sh->width, sh->height, 1, W * 4}}}};
                ID3D12GraphicsCommandList_CopyTextureRegion(cl[0], &dst, 0, 0, 0, &src, NULL);
                ID3D12GraphicsCommandList_Close(cl[0]);
                if (mode("srdelay") > 0) Sleep(mode("srdelay"));   // a game side that does not wait on the GPU takes an old output now
                ID3D12CommandQueue_ExecuteCommandLists(q_sr, 1, (ID3D12CommandList **)&cl[0]);
            }
            ID3D12CommandQueue_Signal(q_sr, f_sr, n + 1);
            if (mode("fast") < 0) gpu_done(0, q_sr), r->hud_sr = rb_px(0, 0), r->depth_sr = rb_px(0, 1), r->mvec_sr = rb_px(0, 2);
        }
        r->sr = s;
        __atomic_store_n(&s_started, n + 1, __ATOMIC_RELEASE);
    }
end:
    s_quit = 1;
    SL("end at %u frames, done %u", sh->frames, sh->done);
    return 0;   // ends with its swap chain still made, as a helper that is ended does (the next one then needs a new window)
}

// ======== the game's side ========
static ID3D11Device *D;
static ID3D11DeviceContext *C;
static ID3D11Texture2D *BB, *DEPTH, *DSRC, *HDR, *OBJ, *DEPTH32;   // DEPTH32: a depth the bridge cannot read
static ID3D11Fence *HOLD11;   // the test's: the game's GPU waits on it, another thread signals it 40 ms later
static ID3D12Fence *HOLD12;
static UINT64 g_hold;
static DWORD WINAPI let_go(void *v) { Sleep(40); ID3D12Fence_Signal(HOLD12, (UINT64)(uintptr_t)v); return 0; }
static void hold(void) {
    ID3D11DeviceContext4 *c4 = NULL;
    ID3D11DeviceContext_QueryInterface(C, &IID_ID3D11DeviceContext4, (void **)&c4);
    ID3D11DeviceContext4_Wait(c4, HOLD11, ++g_hold);
    ID3D11DeviceContext4_Release(c4);
    CloseHandle(CreateThread(NULL, 0, let_go, (void *)(uintptr_t)g_hold, 0, NULL));
}
static ID3D11DepthStencilView *DSV;
static HWND WND;
static wchar_t RUN[MAX_PATH], EXE[MAX_PATH], EXE_NOAMD[MAX_PATH], DIR_NOAMD[MAX_PATH], GAMELOG[MAX_PATH], STANDLOG[MAX_PATH];
static FgbShared *SH;
static HANDLE SHMAP, TMAP;
static int g_sr_on, g_vsync_off, g_preset;   // the settings as this side gave them
static unsigned g_limit, g_fg = 1;
static float g_sharp;
static struct tblock *TB;
static float VP[16], PVP[16];
static int g_have_prev;
static uint32_t DZ[W * H];   // the depth buffer's 24-bit values (stencil 0x5A above)
static DWORD H0;
static ULONG R0;
static int g_hudpost_ok = 1, g_amd = 1, g_reset_next, g_session_frames, g_pace = 1;
static uint32_t g_n0;
static struct exp { uint32_t used, sr, reset, hud_post, hud_p, hud_near, final_p, hud_sr, fg, vsync_off, limit, preset; float jx, jy; } EXP[NREC];

static ULONG refs(void *o) { IUnknown_AddRef((IUnknown *)o); return IUnknown_Release((IUnknown *)o); }
// ---- what stays behind. Windows' own objects come and go with D3D's and DXGI's work (unnamed sections and events, ALPC
// ports, thread-pool threads: they changed by -6..+10 between two identical checks), so what the bridge makes is counted
// where it can be told apart: every name of the contract gone, the process and job handles by kind, the device's
// references (each D3D object holds one, build/helper/refc.c); and over five starts and five restarts the process's whole
// handle count must not grow by one a cycle.
static int kind_count(const wchar_t *kind) {
    static LONG(NTAPI *query)(HANDLE, int, void *, ULONG, ULONG *);
    if (!query) query = (LONG(NTAPI *)(HANDLE, int, void *, ULONG, ULONG *))(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject");
    int n = 0;
    DWORD fl;
    for (uintptr_t v = 4; v < 0x20000; v += 4) {
        union { struct { USHORT len, max; wchar_t *buf; } s; uint8_t raw[1024]; } t;
        if (GetHandleInformation((HANDLE)v, &fl) && query((HANDLE)v, 2, &t, sizeof t, NULL) >= 0 && t.s.len == wcslen(kind) * 2 && !wcsncmp(t.s.buf, kind, t.s.len / 2)) n++;
    }
    return n;
}
static ID3D12Device *TD12;   // the test's own, to look the fences' and textures' names up
static int names_left(void) {
    static const wchar_t *const what[13] = {L"map", L"wake", L"wake2", L"fence", L"fsr", L"fdone", L"final", L"hudless", L"depth", L"mvec", L"srout0", L"srout1", L"react"};
    int left = 0;
    for (int i = 0; i < 13; i++) {
        wchar_t n[64];
        HANDLE h = NULL;
        _snwprintf(n, 64, L"Local\\fgb_%lu_%ls", (unsigned long)GetCurrentProcessId(), what[i]);
        if (i == 0) h = OpenFileMappingW(FILE_MAP_READ, FALSE, n);
        else if (i < 3) h = OpenEventW(SYNCHRONIZE, FALSE, n);
        else if (TD12 && FAILED(ID3D12Device_OpenSharedHandleByName(TD12, n, GENERIC_ALL, &h))) h = NULL;
        if (h) CloseHandle(h), left++, printf("  still there: %ls\n", n);
    }
    return left;
}
static void gpu_idle(void) {   // D3D destroys a released object once the GPU has passed the work that used it
    D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *q = NULL;
    BOOL done = FALSE;
    ID3D11Device_CreateQuery(D, &qd, &q);
    ID3D11DeviceContext_End(C, (ID3D11Asynchronous *)q);
    for (int i = 0; i < 500 && ID3D11DeviceContext_GetData(C, (ID3D11Asynchronous *)q, &done, sizeof done, 0) != S_OK; i++) Sleep(2);
    ID3D11Query_Release(q);
}
static DWORD handles(void) {   // the least of a few looks, the GPU idle
    DWORD n = ~0u, k;
    gpu_idle();
    for (int i = 0; i < 5; i++) GetProcessHandleCount(GetCurrentProcess(), &k), n = k < n ? k : n, Sleep(40);
    return n;
}
static int P0, J0;
static void pump(void) { MSG m; while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m); }

// the game log: say() writes to GAMELOG; checks read it from a mark
static char g_logbuf[1 << 20];
static long g_mark;
static const char *log_text(void) {
    HANDLE f = CreateFileW(GAMELOG, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD got = 0;
    g_logbuf[0] = 0;
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, g_logbuf, sizeof g_logbuf - 1, &got, NULL), CloseHandle(f);
    g_logbuf[got] = 0;
    return g_logbuf;
}
static void mark(void) { g_mark = (long)strlen(log_text()); }
static int logged(const char *s) { return strstr(log_text() + g_mark, s) != NULL; }
static int stand_logged(const char *s) {
    static char b[1 << 18];
    HANDLE f = CreateFileW(STANDLOG, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD got = 0;
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, b, sizeof b - 1, &got, NULL), CloseHandle(f);
    b[got] = 0;
    return strstr(b, s) != NULL;
}

// ---- reading textures back
static void readback(ID3D11Resource *t, void *out, UINT bpp) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D *s = NULL;
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)t, &d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
    ID3D11Device_CreateTexture2D(D, &d, NULL, &s);
    ID3D11DeviceContext_CopyResource(C, (ID3D11Resource *)s, t);
    if (SUCCEEDED(ID3D11DeviceContext_Map(C, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m))) {
        for (UINT y = 0; y < d.Height; y++) memcpy((uint8_t *)out + y * d.Width * bpp, (uint8_t *)m.pData + y * m.RowPitch, d.Width * bpp);
        ID3D11DeviceContext_Unmap(C, (ID3D11Resource *)s, 0);
    }
    ID3D11Texture2D_Release(s);
}
static ID3D11Resource *shared(const wchar_t *what) {   // one of the bridge's textures, opened by its name on the game's device
    wchar_t n[64];
    ID3D11Device1 *d1 = NULL;
    ID3D11Resource *r = NULL;
    _snwprintf(n, 64, L"Local\\fgb_%lu_%ls", (unsigned long)GetCurrentProcessId(), what);
    if (SUCCEEDED(ID3D11Device_QueryInterface(D, &IID_ID3D11Device1, (void **)&d1)))
        ID3D11Device1_OpenSharedResourceByName(d1, n, DXGI_SHARED_RESOURCE_READ, &IID_ID3D11Resource, (void **)&r), ID3D11Device1_Release(d1);
    return r;
}
static void read_shared(const wchar_t *what, void *out, UINT bpp) {
    ID3D11Resource *r = shared(what);
    CHECK(r, "shared texture %ls not opened", what);
    if (r) readback(r, out, bpp), ID3D11Resource_Release(r);
}
static float half(uint16_t h) {
    unsigned e = h >> 10 & 31, m = h & 1023;
    float v = e ? ldexpf((float)(m | 1024), (int)e - 25) : ldexpf((float)m, -24);
    return h & 0x8000 ? -v : v;
}
static uint16_t to_half(float f) {   // round to nearest, normal range only (the test's values)
    if (f == 0) return 0;
    uint16_t s = f < 0 ? 0x8000 : 0;
    int e;
    float m = frexpf(fabsf(f), &e);   // f = m * 2^e, m in [0.5, 1)
    unsigned q = (unsigned)lrintf(m * 2048);
    if (q == 2048) q = 1024, e++;
    return s | (uint16_t)((e + 14) << 10) | (q & 1023);
}
static void put(ID3D11Texture2D *t, const void *data, UINT pitch) { ID3D11DeviceContext_UpdateSubresource(C, (ID3D11Resource *)t, 0, NULL, data, pitch, 0); }

// ---- D3D's whole pipeline state, set at random from a pool and read back
static ID3D11Texture2D *P_TEX[6];
static ID3D11ShaderResourceView *P_SRV[6];
static ID3D11RenderTargetView *P_RTV[6];
static ID3D11UnorderedAccessView *P_UAV[6];
static ID3D11Buffer *P_CB[3], *P_VB;
static ID3D11SamplerState *P_SAMP[2];
static ID3D11BlendState *P_BS[2];
static ID3D11DepthStencilState *P_DS[2];
static ID3D11RasterizerState *P_RS[2];
static ID3D11VertexShader *P_VS;
static ID3D11PixelShader *P_PS;
static ID3D11ComputeShader *P_CS;
static uint32_t g_seed = 12345;
static uint32_t rnd(uint32_t n) { g_seed ^= g_seed << 13, g_seed ^= g_seed >> 17, g_seed ^= g_seed << 5; return g_seed % n; }
#define PICK(arr) (rnd(2) ? NULL : arr[rnd(sizeof arr / sizeof *arr)])
static void random_state(int dsv) {
    ID3D11DeviceContext *c = C;
    ID3D11Buffer *cb[4];
    ID3D11ShaderResourceView *srv[4];
    ID3D11SamplerState *sm[2];
    ID3D11UnorderedAccessView *uav[4];
    UINT keep[4] = {~0u, ~0u, ~0u, ~0u};
    int t = (int)rnd(6);   // one texture each for RTV, OM UAV, CS UAV; views from the others (one may be in two roles: D3D settles it)
    for (int i = 0; i < 4; i++) cb[i] = PICK(P_CB), srv[i] = PICK(P_SRV), uav[i] = rnd(3) ? NULL : P_UAV[(t + 1 + i) % 6];
    for (int i = 0; i < 2; i++) sm[i] = PICK(P_SAMP);
    ID3D11DeviceContext_VSSetShader(c, rnd(2) ? P_VS : NULL, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 4, cb);
    ID3D11DeviceContext_VSSetShaderResources(c, 0, 4, srv);
    for (int i = 0; i < 4; i++) cb[i] = PICK(P_CB), srv[i] = PICK(P_SRV);
    ID3D11DeviceContext_PSSetShader(c, rnd(2) ? P_PS : NULL, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 4, cb);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 4, srv);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 2, sm);
    for (int i = 0; i < 4; i++) cb[i] = PICK(P_CB), srv[i] = PICK(P_SRV);
    ID3D11DeviceContext_CSSetShader(c, rnd(2) ? P_CS : NULL, NULL, 0);
    ID3D11DeviceContext_CSSetConstantBuffers(c, 0, 4, cb);
    ID3D11DeviceContext_CSSetShaderResources(c, 0, 4, srv);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 4, uav, keep);
    ID3D11DeviceContext_CSSetSamplers(c, 0, 2, sm);
    ID3D11RenderTargetView *rt[2] = {rnd(4) ? P_RTV[t] : NULL, rnd(2) ? P_RTV[(t + 3) % 6] : NULL};
    ID3D11UnorderedAccessView *ou = rnd(2) ? P_UAV[(t + 5) % 6] : NULL;
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(c, 2, rt, dsv ? DSV : NULL, 2, 1, &ou, keep);
    float bf[4] = {(float)rnd(5) / 4, 0.5f, 0, 1};
    ID3D11DeviceContext_OMSetBlendState(c, PICK(P_BS), bf, rnd(2) ? 0xFFFFFFFF : 0x0F0F);
    ID3D11DeviceContext_OMSetDepthStencilState(c, PICK(P_DS), rnd(256));
    ID3D11DeviceContext_RSSetState(c, PICK(P_RS));
    D3D11_VIEWPORT vp[16];
    D3D11_RECT sc[16];
    UINT nv = 1 + rnd(16);
    for (UINT i = 0; i < nv; i++) {
        vp[i] = (D3D11_VIEWPORT){(float)rnd(50) - 0.25f, (float)rnd(30), (float)(10 + rnd(300)), (float)(10 + rnd(180)), 0, 1};
        sc[i] = (D3D11_RECT){(LONG)rnd(10), (LONG)rnd(10), (LONG)(20 + rnd(300)), (LONG)(20 + rnd(170))};
    }
    ID3D11DeviceContext_RSSetViewports(c, nv, vp);
    ID3D11DeviceContext_RSSetScissorRects(c, 1 + rnd(16), sc);
    ID3D11Buffer *vb[2] = {rnd(2) ? P_VB : NULL, P_VB};
    UINT st[2] = {16, 32}, of[2] = {0, 16};
    ID3D11DeviceContext_IASetVertexBuffers(c, 0, 2, vb, st, of);
    ID3D11DeviceContext_IASetIndexBuffer(c, rnd(2) ? P_VB : NULL, DXGI_FORMAT_R16_UINT, 4);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, rnd(2) ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
}
struct snap {
    void *p[80];
    D3D11_VIEWPORT vp[16];
    D3D11_RECT sc[16];
    UINT nvp, nsc, mask, ref, st[2], of[2], ibo;
    DXGI_FORMAT ibf;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    float bf[4];
};
static void snap(struct snap *s) {
    ID3D11DeviceContext *c = C;
    memset(s, 0, sizeof *s);
    void **p = s->p;
    ID3D11DeviceContext_IAGetInputLayout(c, (ID3D11InputLayout **)p++);
    ID3D11DeviceContext_IAGetVertexBuffers(c, 0, 2, (ID3D11Buffer **)p, s->st, s->of), p += 2;
    ID3D11DeviceContext_IAGetIndexBuffer(c, (ID3D11Buffer **)p++, &s->ibf, &s->ibo);
    ID3D11DeviceContext_IAGetPrimitiveTopology(c, &s->topo);
    ID3D11DeviceContext_VSGetShader(c, (ID3D11VertexShader **)p++, NULL, NULL);
    ID3D11DeviceContext_VSGetConstantBuffers(c, 0, 4, (ID3D11Buffer **)p), p += 4;
    ID3D11DeviceContext_VSGetShaderResources(c, 0, 4, (ID3D11ShaderResourceView **)p), p += 4;
    ID3D11DeviceContext_PSGetShader(c, (ID3D11PixelShader **)p++, NULL, NULL);
    ID3D11DeviceContext_PSGetConstantBuffers(c, 0, 4, (ID3D11Buffer **)p), p += 4;
    ID3D11DeviceContext_PSGetShaderResources(c, 0, 4, (ID3D11ShaderResourceView **)p), p += 4;
    ID3D11DeviceContext_PSGetSamplers(c, 0, 2, (ID3D11SamplerState **)p), p += 2;
    ID3D11DeviceContext_GSGetShader(c, (ID3D11GeometryShader **)p++, NULL, NULL);
    ID3D11DeviceContext_HSGetShader(c, (ID3D11HullShader **)p++, NULL, NULL);
    ID3D11DeviceContext_DSGetShader(c, (ID3D11DomainShader **)p++, NULL, NULL);
    ID3D11DeviceContext_CSGetShader(c, (ID3D11ComputeShader **)p++, NULL, NULL);
    ID3D11DeviceContext_CSGetConstantBuffers(c, 0, 4, (ID3D11Buffer **)p), p += 4;
    ID3D11DeviceContext_CSGetShaderResources(c, 0, 4, (ID3D11ShaderResourceView **)p), p += 4;
    ID3D11DeviceContext_CSGetUnorderedAccessViews(c, 0, 4, (ID3D11UnorderedAccessView **)p), p += 4;
    ID3D11DeviceContext_CSGetSamplers(c, 0, 2, (ID3D11SamplerState **)p), p += 2;
    ID3D11DeviceContext_OMGetRenderTargetsAndUnorderedAccessViews(c, 8, (ID3D11RenderTargetView **)p, (ID3D11DepthStencilView **)(p + 8), 0, 8, (ID3D11UnorderedAccessView **)(p + 9)), p += 17;
    ID3D11DeviceContext_OMGetBlendState(c, (ID3D11BlendState **)p++, s->bf, &s->mask);
    ID3D11DeviceContext_OMGetDepthStencilState(c, (ID3D11DepthStencilState **)p++, &s->ref);
    ID3D11DeviceContext_RSGetState(c, (ID3D11RasterizerState **)p++);
    s->nvp = 16, s->nsc = 16;
    ID3D11DeviceContext_RSGetViewports(c, &s->nvp, s->vp);
    ID3D11DeviceContext_RSGetScissorRects(c, &s->nsc, s->sc);
    for (void **q = s->p; q < p; q++)
        if (*q) IUnknown_Release((IUnknown *)*q);   // only the addresses are compared
}
static struct snap g_before;
static void before(int dsv) { random_state(dsv); snap(&g_before); }
static void after(const char *what) {
    struct snap s;
    snap(&s);
    CHECK(!memcmp(&s, &g_before, sizeof s), "%s changed D3D's state (pointers %s, viewports %s)", what, memcmp(s.p, g_before.p, sizeof s.p) ? "differ" : "same",
          memcmp(s.vp, g_before.vp, sizeof s.vp) || s.nvp != g_before.nvp ? "differ" : "same");
}

// ---- camera and the CPU models of the shaders
static void make_vp(uint32_t n, float *m) {   // row-major, clip = M x [x y z 1]: perspective x a turn about y x a move
    double f = 1 / tan(0.5), a = (double)W / H, zn = 0.5, zf = 400, ang = 0.01 * n, c = cos(ang), s = sin(ang);
    double cx = 0.3 * n, cy = 2, cz = -10 - 0.1 * n;
    double P[16] = {f / a, 0, 0, 0, 0, f, 0, 0, 0, 0, zf / (zf - zn), -zn * zf / (zf - zn), 0, 0, 1, 0};
    double R[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
    double T[16] = {1, 0, 0, -cx, 0, 1, 0, -cy, 0, 0, 1, -cz, 0, 0, 0, 1}, PR[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            PR[i * 4 + j] = 0;
            for (int k = 0; k < 4; k++) PR[i * 4 + j] += P[i * 4 + k] * R[k * 4 + j];
        }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double t = 0;
            for (int k = 0; k < 4; k++) t += PR[i * 4 + k] * T[k * 4 + j];
            m[i * 4 + j] = (float)t;
        }
}
static void inv4(const double *m, double *o) {   // adjugate / determinant
    double a[16];
    a[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    a[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    a[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    a[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    a[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    a[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    a[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    a[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    a[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    a[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    a[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    a[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    a[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    a[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    a[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    a[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    double det = m[0] * a[0] + m[1] * a[4] + m[2] * a[8] + m[3] * a[12];
    for (int i = 0; i < 16; i++) o[i] = a[i] / det;
}
static float depth_of(unsigned x, unsigned y) { return (float)((double)DZ[y * W + x] / 16777215.0); }
// the vectors shader (helper_gen.c mv) on the CPU: camera vectors of the render rectangle
static void model_mv(const float *vp, const float *pvp, float jx, float jy, unsigned rw, unsigned rh, float *mv, float *d32) {
    double v[16], iv[16], rp[16];
    for (int i = 0; i < 16; i++) v[i] = vp[i];
    inv4(v, iv);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double t = 0;
            for (int k = 0; k < 4; k++) t += pvp[i * 4 + k] * iv[k * 4 + j];
            rp[i * 4 + j] = (float)t;
        }
    for (unsigned y = 0; y < rh; y++)
        for (unsigned x = 0; x < rw; x++) {
            unsigned sx = jx < 0 && x == rw - 1 && x ? x - 1 : x, sy = jy < 0 && y == rh - 1 && y ? y - 1 : y;
            double z = depth_of(sx, sy), cx = x + 0.5 - jx, cy = y + 0.5 - jy, nx = cx / rw * 2 - 1, ny = 1 - cy / rh * 2, p[4];
            for (int k = 0; k < 4; k++) p[k] = rp[k * 4] * nx + rp[k * 4 + 1] * ny + rp[k * 4 + 2] * z + rp[k * 4 + 3];
            d32[y * W + x] = (float)z;
            mv[(y * W + x) * 2] = (float)((p[0] / p[3] * 0.5 + 0.5) * rw - cx);
            mv[(y * W + x) * 2 + 1] = (float)((0.5 - p[1] / p[3] * 0.5) * rh - cy);
        }
}
static int close_to(float a, float b, float tol) { return fabsf(a - b) <= tol * (1 + fabsf(b)); }
// RCAS (helper_gen.c sharp) on the CPU, one channel set of pixel (x, y) of the picture px_out(n)
static uint32_t model_rcas(uint32_t n, int x, int y, float con) {
    float c[5][3];
    int at[5][2] = {{x, y - 1}, {x - 1, y}, {x + 1, y}, {x, y + 1}, {x, y}};
    for (int i = 0; i < 5; i++) {
        int px = at[i][0] < 0 ? 0 : at[i][0] > W - 1 ? W - 1 : at[i][0], py = at[i][1] < 0 ? 0 : at[i][1] > H - 1 ? H - 1 : at[i][1];
        uint32_t v = px_out(n, px, py);
        for (int k = 0; k < 3; k++) c[i][k] = (float)(v >> 8 * k & 255) / 255.0f;
    }
    float lobe = -1e30f, out[3];
    for (int k = 0; k < 3; k++) {
        float mn = fminf(fminf(c[0][k], c[1][k]), fminf(c[2][k], c[3][k])), mx = fmaxf(fmaxf(c[0][k], c[1][k]), fmaxf(c[2][k], c[3][k]));
        float hmin = fminf(mn, c[4][k]) / (4 * mx + 1e-6f), hmax = (1 - fmaxf(mx, c[4][k])) / (4 * mn - 4 - 1e-6f);
        lobe = fmaxf(lobe, fmaxf(-hmin, hmax));
    }
    lobe = fmaxf(-0.1875f, fminf(lobe, 0)) * con;
    for (int k = 0; k < 3; k++) out[k] = (lobe * (c[0][k] + c[1][k] + c[2][k] + c[3][k]) + c[4][k]) / (4 * lobe + 1);
    return rgba((unsigned)lrintf(fminf(fmaxf(out[0], 0), 1) * 255), (unsigned)lrintf(fminf(fmaxf(out[1], 0), 1) * 255), (unsigned)lrintf(fminf(fmaxf(out[2], 0), 1) * 255));
}
static int near8(uint32_t a, uint32_t b) {
    for (int k = 0; k < 32; k += 8)
        if (abs((int)(a >> k & 255) - (int)(b >> k & 255)) > 1) return 0;
    return 1;
}
// the HDR scene before (a) and after (b) the effects, as halves; and the mask shader (helper_gen.c react) on the CPU
static float hdr_a(unsigned x, unsigned y, int k) { return 0.25f + 0.125f * (float)((x + 2 * y + k) % 8); }
static float hdr_b(unsigned x, unsigned y, int k) { return x > 60 && x < 120 && y > 30 && y < 90 ? hdr_a(x, y, k) + 0.5f * (float)((x + k) % 4) : hdr_a(x, y, k); }
static float model_react(unsigned x, unsigned y) {
    float a[3], b[3], d = 0, l = 0;
    for (int k = 0; k < 3; k++) a[k] = half(to_half(hdr_a(x, y, k))), b[k] = half(to_half(hdr_b(x, y, k))), d = fmaxf(d, fabsf(b[k] - a[k])), l = fmaxf(l, fmaxf(a[k], b[k]));
    return fminf(0.9f, fminf(fmaxf(d / (l + 0.05f), 0), 1));
}
// the hole fill (helper_gen.c fill) on the CPU: cam = the camera's vectors, obj = after the pass, dep = d32; returns the new vectors and marks the mask
static void model_fill(const float *cam, const float *obj, const float *dep, unsigned rw, unsigned rh, float *out, float *mask, float unitk) {
    static const int dir[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, -1}, {1, -1}, {-1, 1}}, ring[6] = {1, 2, 3, 4, 8, 12};
#define OWN_(q) (fabsf(obj[(q) * 2] - cam[(q) * 2]) > 0.05f || fabsf(obj[(q) * 2 + 1] - cam[(q) * 2 + 1]) > 0.05f)
    memcpy(out, obj, sizeof(float) * 2 * W * H);
    for (unsigned y = 0; y < rh; y++)
        for (unsigned x = 0; x < rw; x++) {
            unsigned p = y * W + x;
            if (OWN_(p)) { if (unitk > 0) mask[p] = fmaxf(mask[p], unitk); continue; }
            float zp = 1 - dep[p];
            if (zp <= 0) continue;
            for (int r = 0; r < 6; r++) {
                float best = 0.03f, v0 = 0, v1 = 0;
                for (int k = 0; k < 8; k++) {
                    int qx = (int)x + dir[k][0] * ring[r], qy = (int)y + dir[k][1] * ring[r];
                    if (qx < 0 || qy < 0 || qx >= (int)rw || qy >= (int)rh || !OWN_((unsigned)(qy * W + qx))) continue;
                    float e = fabsf((1 - dep[qy * W + qx]) / zp - 1);
                    if (e < best) best = e, v0 = obj[(qy * W + qx) * 2], v1 = obj[(qy * W + qx) * 2 + 1];
                }
                if (best < 0.03f) {
                    out[p * 2] = v0, out[p * 2 + 1] = v1;
                    if (unitk > 0) mask[p] = fmaxf(mask[p], unitk);
                    break;
                }
            }
        }
#undef OWN_
}

// ---- the test's motion pass (fgb_set_motion): its vectors as the bridge made them, then "units" moving on their own
static float g_cam_mv[W * H * 2];
static int g_pass_on, g_pass_ran;
static int test_pass(ID3D11Resource *depth, float jx, float jy) {
    (void)depth, (void)jx, (void)jy;
    if (!g_pass_on) return 0;
    static uint32_t raw[W * H];
    readback((ID3D11Resource *)fgb_mv_texture(), raw, 4);
    for (int i = 0; i < W * H; i++) g_cam_mv[i * 2] = half((uint16_t)raw[i]), g_cam_mv[i * 2 + 1] = half((uint16_t)(raw[i] >> 16));
    fgb_fill_begin();
    D3D11_BOX b = {40, 20, 0, 72, 52, 1};
    ID3D11DeviceContext_CopySubresourceRegion(C, (ID3D11Resource *)fgb_mv_texture(), 0, 40, 20, 0, (ID3D11Resource *)OBJ, 0, &b);
    g_pass_ran++;
    return 1;
}

// ---- a session and a frame as src/addon.c drives them
static void env(const char *mode) { SetEnvironmentVariableA("FGB_STAND", mode); }
static int start_in(const wchar_t *exe, const char *mode, unsigned fg) {
    env(mode);
    if (WND) DestroyWindow(WND);
    WND = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, W, H, NULL, NULL, NULL, NULL);   // never shown: nothing appears on the desktop
    memset(TB, 0, sizeof *TB), memset(EXP, 0, sizeof EXP);
    mark();
    int ok = fgb_start(D, C, WND, W, H, FMT, exe, RUN, RUN, fg);
    wchar_t n[64];
    _snwprintf(n, 64, L"Local\\fgb_%lu_map", (unsigned long)GetCurrentProcessId());
    if (ok && (SHMAP = OpenFileMappingW(FILE_MAP_READ, FALSE, n))) SH = MapViewOfFile(SHMAP, FILE_MAP_READ, 0, 0, sizeof(FgbShared));
    g_have_prev = 0, g_reset_next = 0, g_session_frames = 0, g_n0 = fgb_frames(), g_fg = SH ? SH->fg_frames : 0;
    return ok;
}
static int start(const char *mode, unsigned fg) { return start_in(EXE, mode, fg); }
static void unmap(void) {
    if (SH) UnmapViewOfFile(SH), SH = NULL;
    if (SHMAP) CloseHandle(SHMAP), SHMAP = NULL;
}
static void baseline(const char *what) {
    pump();
    gpu_idle();
    CHECK(!names_left(), "%s: a name of the contract is still there", what);
    CHECK(kind_count(L"Process") == P0 && kind_count(L"Job") == J0, "%s: %d process, %d job handles, %d and %d before", what, kind_count(L"Process"),
          kind_count(L"Job"), P0, J0);
    CHECK(refs(D) == R0, "%s: the device has %lu references, %lu before", what, refs(D), R0);
    CHECK(!fgb_active(), "%s: still active", what);
}
// the stand-in's records against what this side handed over (frames up to `last`, not counting the last one, which may
// have been handed over and not shown when the helper was told to quit)
static void check_records(const char *what, uint32_t from, uint32_t to) {
    int bad = 0;
    for (uint32_t n = from; n + 1 < to; n++) {
        struct rec *r = &TB->r[n % NREC];
        struct exp *e = &EXP[n % NREC];
        if (!e->used || r->lost) continue;
        // settings are single slots the helper reads when it gets to a frame: compared where they stood for three frames
        int settled = !memcmp(&e->fg, &EXP[(n - 1) % NREC].fg, 4 * sizeof(uint32_t)) && !memcmp(&e->fg, &EXP[(n + 1) % NREC].fg, 4 * sizeof(uint32_t));
        // so is reset: a quick menu frame after a scene frame can write its reset before the helper read the scene frame's
        // (the contract's one-frame lead, bridge_spec_b 9): compared where the next frame's is the same
        int reset_ok = r->reset == e->reset || EXP[(n + 1) % NREC].reset != e->reset;
        int ok = r->presented && r->sr == e->sr && reset_ok && r->hud_post == e->hud_post && r->final_p == e->final_p &&
                 (e->hud_near ? near8(r->hud_p, e->hud_p) : r->hud_p == e->hud_p) &&
                 (!settled || (r->fg == e->fg && r->vsync_off == e->vsync_off && r->limit == e->limit && r->preset == e->preset)) &&
                 (!e->sr || (r->jx == e->jx && r->jy == e->jy && r->hud_sr == e->hud_sr && r->depth_sr != 0));
        if (!ok && bad++ < 5)
            printf("  %s frame %u: presented %u sr %u/%u reset %u/%u hud_post %u/%u final %08x/%08x hud %08x/%08x fg %u/%u vsync_off %u/%u limit %u/%u preset %u/%u jitter %g,%g/%g,%g hud_sr %08x/%08x\n",
                   what, n, r->presented, r->sr, e->sr, r->reset, e->reset, r->hud_post, e->hud_post, r->final_p, e->final_p, r->hud_p, e->hud_p, r->fg, e->fg,
                   r->vsync_off, e->vsync_off, r->limit, e->limit, r->preset, e->preset, r->jx, r->jy, e->jx, e->jy, r->hud_sr, e->hud_sr);
    }
    CHECK(!bad, "%s: %d frames not as handed over (stand-in's records)", what, bad);
}

static float halton(unsigned i, unsigned b) {
    float f = 1, r = 0;
    for (; i; i /= b) { f /= b; r += f * (i % b); }
    return r;
}
enum { F_SCENE = 1, F_POST = 2, F_REACT = 4, F_MOTION = 8, F_CHECK = 16, F_NOVEC = 32 };
static void frame(unsigned fl) {
    static uint32_t bb[W * H];
    uint32_t n = fgb_frames();
    int active = fgb_active(), sr = g_sr_on && active, scene = fl & F_SCENE;
    unsigned rw = sr ? RW : W, rh = sr ? RH : H;
    float jx, jy;
    struct exp *e = &EXP[n % NREC];
    pump();
    fgb_jitter(&jx, &jy);
    if (sr) {
        unsigned ph = (unsigned)(8.0f * ((float)W / RW) * ((float)H / RH) + 0.5f), i = n % ph + 1;
        CHECK(jx == halton(i, 2) - 0.5f && jy == halton(i, 3) - 0.5f, "frame %u: jitter %g, %g", n, jx, jy);
    } else CHECK(jx == 0 && jy == 0, "frame %u: jitter %g, %g without SR", n, jx, jy);
    memset(e, 0, sizeof *e);
    e->used = active, e->sr = sr && scene, e->jx = jx, e->jy = jy, e->fg = g_fg, e->vsync_off = g_vsync_off, e->limit = g_limit, e->preset = g_preset;
    e->reset = !scene || g_reset_next;
    g_reset_next = 0;
    e->final_p = px_ui(n);
    e->hud_p = px_ui(n);
    if (scene) {
        for (unsigned y = 0; y < H; y++)
            for (unsigned x = 0; x < W; x++) bb[y * W + x] = px_scene(n, x, y);
        if (sr) bb[(RH - 1) * W + RW - 1] = bb[3 * W + RW - 1] = bb[(RH - 1) * W + 5] = 0xFF00FF00;   // the undrawn edge of a jittered render
        put(BB, bb, W * 4);
        ID3D11DeviceContext_CopyResource(C, (ID3D11Resource *)DEPTH, (ID3D11Resource *)DSRC);
        make_vp(n, VP);
        e->hud_sr = bb[0], e->hud_p = bb[0];
        if ((fl & F_REACT) && active) {
            static uint16_t hd[W * H * 4];
            for (unsigned i = 0; i < W * H; i++)
                for (int k = 0; k < 4; k++) hd[i * 4 + k] = to_half(k < 3 ? hdr_a(i % W, i / W, k) : 1);
            put(HDR, hd, W * 8);
            before(1), fgb_react_begin((ID3D11Resource *)HDR), after("fgb_react_begin");
            for (unsigned i = 0; i < W * H; i++)
                for (int k = 0; k < 4; k++) hd[i * 4 + k] = to_half(k < 3 ? hdr_b(i % W, i / W, k) : 1);
            put(HDR, hd, W * 8);
            before(1), fgb_react_end(), after("fgb_react_end");
        }
        g_pass_on = (fl & F_MOTION) != 0, g_pass_ran = 0;
        before(1), fgb_hudless((ID3D11Resource *)BB, (ID3D11Resource *)((fl & F_NOVEC) ? DEPTH32 : DEPTH), VP), after("fgb_hudless");
        if (active && (fl & F_NOVEC)) {   // Rome II: no vectors, the upscaling goes on, the depth target is not written
            static uint32_t raw[W * H], dep[W * H], got[W * H];
            int bad_v = 0, bad_dep = 0, bad = 0;
            readback((ID3D11Resource *)fgb_mv_texture(), raw, 4);
            readback((ID3D11Resource *)DEPTH, dep, 4);
            for (unsigned i = 0; i < W * H; i++) bad_v += raw[i] != 0, bad_dep += dep[i] != (DZ[i] | 0x5Au << 24);
            if (sr) {
                readback((ID3D11Resource *)BB, got, 4);
                for (unsigned y = 0; y < H; y++)
                    for (unsigned x = 0; x < W; x++) bad += g_sharp > 0 ? !near8(got[y * W + x], model_rcas(n, x, y, g_sharp)) : got[y * W + x] != px_out(n, x, y);
            }
            CHECK(!bad_v && !bad_dep && !bad, "frame %u without a readable depth: %d vectors not 0, %d depth pixels written, %d back buffer pixels not the helper's", n,
                  bad_v, bad_dep, bad);
        }
        if (active && SH) {
            CHECK(!memcmp((const void *)SH->vp, VP, 64) && !memcmp((const void *)SH->prev_vp, g_have_prev ? PVP : VP, 64), "frame %u: vp / prev_vp in the block", n);
            CHECK(!sr || (SH->sr_frames == n + 1 && SH->jitter_x == jx && SH->jitter_y == jy && SH->frames == n), "frame %u: SR hand-over in the block", n);
        }
        if (active && (fl & F_CHECK)) {
            static float mv[W * H * 2], d32[W * H], gmv[W * H * 2], gd[W * H], fill[W * H * 2], mask[W * H];
            static uint32_t raw[W * H];
            static uint8_t rct[W * H];
            int amd = g_amd, react = (fl & F_REACT) && amd;
            model_mv(VP, g_have_prev ? PVP : VP, sr ? jx : 0, sr ? jy : 0, rw, rh, mv, d32);
            read_shared(L"depth", gd, 4);
            readback((ID3D11Resource *)fgb_mv_texture(), raw, 4);
            for (int i = 0; i < W * H; i++) gmv[i * 2] = half((uint16_t)raw[i]), gmv[i * 2 + 1] = half((uint16_t)(raw[i] >> 16));
            int bad_d = 0, bad_v = 0, bad_f = 0, bad_m = 0;
            const float *cam = (fl & F_MOTION) ? g_cam_mv : gmv;
            for (unsigned y = 0; y < rh; y++)
                for (unsigned x = 0; x < rw; x++) {
                    unsigned p = y * W + x;
                    bad_d += fabsf(gd[p] - d32[p]) > 2e-7f;
                    bad_v += !close_to(cam[p * 2], mv[p * 2], 2e-3f) || !close_to(cam[p * 2 + 1], mv[p * 2 + 1], 2e-3f);
                }
            CHECK(!bad_d && !bad_v, "frame %u: depth %d, camera vectors %d of %u pixels not as the CPU model", n, bad_d, bad_v, rw * rh);
            for (unsigned i = 0; i < W * H; i++) mask[i] = 0;
            if (react)
                for (unsigned y = 0; y < rh; y++)
                    for (unsigned x = 0; x < rw; x++) mask[y * W + x] = model_react(x, y);
            if (fl & F_MOTION) {
                CHECK(g_pass_ran == 1, "frame %u: the motion pass ran %d times", n, g_pass_ran);
                static float obj[W * H * 2];
                memcpy(obj, g_cam_mv, sizeof obj);
                for (unsigned y = 20; y < 52; y++)
                    for (unsigned x = 40; x < 72; x++) obj[(y * W + x) * 2] = half(to_half(5)), obj[(y * W + x) * 2 + 1] = half(to_half(-3));
                if (amd) model_fill(g_cam_mv, obj, gd, rw, rh, fill, mask, 0.5f);
                else memcpy(fill, obj, sizeof fill);
                for (unsigned y = 0; y < rh; y++)
                    for (unsigned x = 0; x < rw; x++) bad_f += gmv[(y * W + x) * 2] != fill[(y * W + x) * 2] || gmv[(y * W + x) * 2 + 1] != fill[(y * W + x) * 2 + 1];
                CHECK(!bad_f, "frame %u: %d of %u vectors not as the hole fill's CPU model", n, bad_f, rw * rh);
            }
            if (amd) {
                read_shared(L"react", rct, 1);
                for (unsigned y = 0; y < rh; y++)
                    for (unsigned x = 0; x < rw; x++) bad_m += abs((int)rct[y * W + x] - (int)lrintf(mask[y * W + x] * 255)) > 1;
                CHECK(!bad_m, "frame %u: %d of %u mask pixels not as the CPU model", n, bad_m, rw * rh);
            }
            if (!(sr && g_sharp > 0)) {   // the HUD-less copy (sharpening uses hudless for its output afterwards)
                static uint32_t hud[W * H];
                int bad_h = 0;
                read_shared(L"hudless", hud, 4);
                for (unsigned y = 0; y < rh; y++)
                    for (unsigned x = 0; x < rw; x++) {
                        unsigned sx = sr && jx < 0 && x == rw - 1 && x ? x - 1 : x, sy = sr && jy < 0 && y == rh - 1 && y ? y - 1 : y;
                        bad_h += hud[y * W + x] != bb[sy * W + sx];
                    }
                CHECK(!bad_h, "frame %u: %d of %u HUD-less pixels not the scene's (jitter %g, %g)", n, bad_h, rw * rh, jx, jy);
            }
        }
        if (active && sr && (fl & F_CHECK)) {   // the upscaled picture in the back buffer, the depth back at full size
            static uint32_t got[W * H], dep[W * H];
            int bad = 0, bad_dep = 0;
            readback((ID3D11Resource *)BB, got, 4);
            for (unsigned y = 0; y < H; y++)
                for (unsigned x = 0; x < W; x++) bad += g_sharp > 0 ? !near8(got[y * W + x], model_rcas(n, x, y, g_sharp)) : got[y * W + x] != px_out(n, x, y);
            CHECK(!bad, "frame %u: %d of %u back buffer pixels not the helper's output%s", n, bad, W * H, g_sharp > 0 ? " sharpened" : "");
            readback((ID3D11Resource *)DEPTH, dep, 4);
            for (unsigned y = 0; y < H; y++)
                for (unsigned x = 0; x < W; x++) {
                    uint32_t want = DZ[(unsigned)((y + 0.5f) * RH / H) * W + (unsigned)((x + 0.5f) * RW / W)];
                    bad_dep += abs((int)(dep[y * W + x] & 0xFFFFFF) - (int)want) > 1 || dep[y * W + x] >> 24 != 0x5A;
                }
            CHECK(!bad_dep, "frame %u: %d of %u depth pixels not upscaled (or stencil changed)", n, bad_dep, W * H);
        }
        if (active && sr && g_sharp > 0) e->hud_p = model_rcas(n, 0, 0, g_sharp), e->hud_near = 1;   // hudless holds the sharpened output
        if (fl & F_POST) {   // ReShade's effects on the upscaled picture, then the after-effects image for frame generation
            for (unsigned y = 0; y < H; y++)
                for (unsigned x = 0; x < W; x++) bb[y * W + x] = px_post(n, x, y);
            put(BB, bb, W * 4);
            before(1), fgb_hud_post((ID3D11Resource *)BB), after("fgb_hud_post");
            if (g_hudpost_ok) e->hud_post = 1, e->hud_p = px_post(n, 0, 0), e->hud_near = 0;
        }
        memcpy(PVP, VP, 64);
        g_have_prev = 1;
    } else g_have_prev = 0;
    uint32_t ui = px_ui(n);
    D3D11_BOX one = {0, 0, 0, 1, 1, 1};
    ID3D11DeviceContext_UpdateSubresource(C, (ID3D11Resource *)BB, 0, &one, &ui, 4, 0);
    if (!scene) e->hud_p = ui;
    int at_present = fgb_active();
    before(rnd(2)), fgb_present((ID3D11Resource *)BB), after("fgb_present");
    if (at_present && SH && fgb_active()) {
        CHECK(SH->frames == n + 1 && SH->reset == e->reset && (SH->hud_post >> n % 32 & 1) == e->hud_post, "frame %u: block after Present: frames %u reset %u hud_post %u",
              n, SH->frames, SH->reset, SH->hud_post >> n % 32 & 1);
        CHECK(!g_pace || SH->done >= n, "frame %u: Present left with the helper %u frames behind", n, n - SH->done);
    }
    CHECK(fgb_frames() == n + (at_present ? 1u : 0u), "frame %u: counter %u", n, fgb_frames());
    g_session_frames++;
}

static void stop(const char *what) {
    uint32_t to = fgb_frames();
    fgb_stop();
    check_records(what, g_n0, to);
    unmap();
    CHECK(stand_logged("end at"), "%s: the stand-in did not end orderly", what);
}

// ---- the test's GPU sees its own work through once the helper's fences are released (a wait left would hang it)
static int gpu_free(void) {
    ID3D11Device5 *d5 = NULL;
    ID3D11DeviceContext4 *c4 = NULL;
    ID3D11Fence *f = NULL;
    int ok = 0;
    if (SUCCEEDED(ID3D11Device_QueryInterface(D, &IID_ID3D11Device5, (void **)&d5)) && SUCCEEDED(ID3D11DeviceContext_QueryInterface(C, &IID_ID3D11DeviceContext4, (void **)&c4)) &&
        SUCCEEDED(ID3D11Device5_CreateFence(d5, 0, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence, (void **)&f))) {
        ID3D11DeviceContext4_Signal(c4, f, 1);
        ID3D11DeviceContext_Flush(C);
        for (int i = 0; i < 200 && ID3D11Fence_GetCompletedValue(f) < 1; i++) Sleep(10);
        ok = ID3D11Fence_GetCompletedValue(f) >= 1;
    }
    if (f) ID3D11Fence_Release(f);
    if (c4) ID3D11DeviceContext4_Release(c4);
    if (d5) ID3D11Device5_Release(d5);
    return ok;
}

// ---- DXGI hooked by "another mod": the factory's table entry, and a jump over the function's start
static int g_fake_calls, g_fake_presents;
static HRESULT STDMETHODCALLTYPE fake_present(IDXGISwapChain *sc, UINT sync, UINT flags) {
    (void)sc, (void)sync, (void)flags;
    g_fake_presents++;
    return E_FAIL;
}
static HRESULT STDMETHODCALLTYPE fake_create(IDXGIFactory *f, IUnknown *d, DXGI_SWAP_CHAIN_DESC *s, IDXGISwapChain **o) {
    (void)f, (void)d, (void)s, (void)o;
    g_fake_calls++;
    return E_FAIL;
}
static void write_code(void *at, const void *b, unsigned n) {
    DWORD old;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, b, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
}
// the adapter's description as an NVIDIA RTX card's (the test's only way onto that branch on WARP)
static HRESULT(STDMETHODCALLTYPE *g_real_desc)(IDXGIAdapter *, DXGI_ADAPTER_DESC *);
static HRESULT STDMETHODCALLTYPE nv_desc(IDXGIAdapter *a, DXGI_ADAPTER_DESC *d) {
    HRESULT hr = g_real_desc(a, d);
    d->VendorId = 0x10DE;
    wcscpy(d->Description, L"NVIDIA GeForce RTX 4090");
    return hr;
}

static ID3D11Device *make_device(ID3D11DeviceContext **c) {
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    ID3D11Device *d = NULL;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, &fl, 1, D3D11_SDK_VERSION, &d, NULL, c);
    CHECK(SUCCEEDED(hr), "no WARP device (0x%08lx)", (unsigned long)hr);
    return d;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "bridge")) return stand();
    t_game(argc, argv);   // the game file is not used: this part runs no game code (it is the add-on's own)
    SetProcessAffinityMask(GetCurrentProcess(), 0xFF);   // WARP draws on as many threads as it finds processors
    // the stand-in: this exe as <run>\helper64.exe beside AMD's loader name (WARP is not NVIDIA's), and once without it
    wchar_t self[MAX_PATH], p[MAX_PATH];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    GetFullPathNameW(L"build\\helper\\run", MAX_PATH, RUN, NULL);
    GetFullPathNameW(L"build\\helper\\run_noamd", MAX_PATH, DIR_NOAMD, NULL);
    CreateDirectoryW(L"build\\helper", NULL), CreateDirectoryW(RUN, NULL), CreateDirectoryW(DIR_NOAMD, NULL);
    _snwprintf(EXE, MAX_PATH, L"%ls\\helper64.exe", RUN);
    _snwprintf(EXE_NOAMD, MAX_PATH, L"%ls\\helper64.exe", DIR_NOAMD);
    _snwprintf(STANDLOG, MAX_PATH, L"%ls\\fgbridge_helper.log", RUN);
    CHECK(CopyFileW(self, EXE, FALSE) && CopyFileW(self, EXE_NOAMD, FALSE), "the stand-in not copied (%lu)", GetLastError());
    _snwprintf(p, MAX_PATH, L"%ls\\amd_fidelityfx_loader_dx12.dll", RUN);
    CloseHandle(CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    _snwprintf(p, MAX_PATH, L"%ls\\amd_fidelityfx_loader_dx12.dll", DIR_NOAMD);
    DeleteFileW(p);
    GetFullPathNameW(L"build\\helper\\game.log", MAX_PATH, GAMELOG, NULL);
    g_log = CreateFileW(GAMELOG, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    CloseHandle(g_log);
    g_log = CreateFileW(GAMELOG, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    wchar_t tn[64];
    _snwprintf(tn, 64, L"Local\\fgbtest_%lu", (unsigned long)GetCurrentProcessId());
    TMAP = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(struct tblock), tn);
    TB = MapViewOfFile(TMAP, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(struct tblock));
    CHECK(TB != NULL, "no test block");

    // ---- the game's device and the test's resources
    D = make_device(&C);
    if (!D) return t_done("helper");
    D3D11_TEXTURE2D_DESC td = {W, H, 1, 1, FMT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Device_CreateTexture2D(D, &td, NULL, &BB);
    td.Format = DXGI_FORMAT_R24G8_TYPELESS, td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Device_CreateTexture2D(D, &td, NULL, &DEPTH);
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    ID3D11Device_CreateTexture2D(D, &td, NULL, &DEPTH32);
    td.Format = DXGI_FORMAT_R24G8_TYPELESS;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    for (unsigned y = 0; y < H; y++)   // 16 x 16 blocks of depth, (1 - d) 1.3 times apart, and the far plane
        for (unsigned x = 0; x < W; x++) {
            unsigned k = ((x >> 4) * 7 + (y >> 4) * 13) % 11;
            double d = k == 10 ? 1.0 : 1 - 0.02 * pow(1.3, k);
            DZ[y * W + x] = (uint32_t)(d * 16777215 + 0.5) | 0x5Au << 24;
        }
    D3D11_SUBRESOURCE_DATA sd = {DZ, W * 4, 0};
    ID3D11Device_CreateTexture2D(D, &td, &sd, &DSRC);
    for (int i = 0; i < W * H; i++) DZ[i] &= 0xFFFFFF;
    D3D11_DEPTH_STENCIL_VIEW_DESC dvd = {DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_DSV_DIMENSION_TEXTURE2D, 0, {.Texture2D = {0}}};
    ID3D11Device_CreateDepthStencilView(D, (ID3D11Resource *)DEPTH, &dvd, &DSV);
    {
        static uint32_t got[W * H];
        ID3D11DeviceContext_CopyResource(C, (ID3D11Resource *)DEPTH, (ID3D11Resource *)DSRC);
        readback((ID3D11Resource *)DEPTH, got, 4);
        CHECK((got[100] & 0xFFFFFF) == DZ[100] && got[100] >> 24 == 0x5A && (got[W * H - 1] & 0xFFFFFF) == DZ[W * H - 1], "the test's depth is not in the depth buffer");
    }
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    ID3D11Device_CreateTexture2D(D, &td, NULL, &HDR);
    td.Format = DXGI_FORMAT_R16G16_FLOAT;
    static uint32_t objv[W * H];
    for (int i = 0; i < W * H; i++) objv[i] = to_half(5) | (uint32_t)to_half(-3) << 16;
    sd.pSysMem = objv;
    ID3D11Device_CreateTexture2D(D, &td, &sd, &OBJ);
    td.Format = FMT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;
    for (int i = 0; i < 6; i++) {
        ID3D11Device_CreateTexture2D(D, &td, NULL, &P_TEX[i]);
        ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)P_TEX[i], NULL, &P_SRV[i]);
        ID3D11Device_CreateRenderTargetView(D, (ID3D11Resource *)P_TEX[i], NULL, &P_RTV[i]);
        ID3D11Device_CreateUnorderedAccessView(D, (ID3D11Resource *)P_TEX[i], NULL, &P_UAV[i]);
    }
    D3D11_BUFFER_DESC cbd = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}, vbd = {256, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    for (int i = 0; i < 3; i++) ID3D11Device_CreateBuffer(D, &cbd, NULL, &P_CB[i]);
    ID3D11Device_CreateBuffer(D, &vbd, NULL, &P_VB);
    D3D11_SAMPLER_DESC smd = {D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, {0}, 0, 1000};
    for (int i = 0; i < 2; i++) smd.MaxLOD = 100 + i, ID3D11Device_CreateSamplerState(D, &smd, &P_SAMP[i]);
    D3D11_BLEND_DESC bld = {0};
    for (int i = 0; i < 2; i++)
        bld.RenderTarget[0].RenderTargetWriteMask = (UINT8)(i ? 15 : 7), bld.RenderTarget[0].SrcBlend = bld.RenderTarget[0].DestBlend = D3D11_BLEND_ONE,
        bld.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD, bld.RenderTarget[0].SrcBlendAlpha = bld.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE,
        bld.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD, ID3D11Device_CreateBlendState(D, &bld, &P_BS[i]);
    D3D11_DEPTH_STENCIL_DESC dsd = {TRUE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_LESS, TRUE, 0xFF, 0xFF, {1, 1, 1, 8}, {1, 1, 1, 8}};
    for (int i = 0; i < 2; i++) dsd.DepthFunc = i ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_GREATER, ID3D11Device_CreateDepthStencilState(D, &dsd, &P_DS[i]);
    D3D11_RASTERIZER_DESC rsd = {D3D11_FILL_SOLID, D3D11_CULL_BACK, FALSE, 0, 0, 0, TRUE, TRUE, FALSE, FALSE};
    for (int i = 0; i < 2; i++) rsd.CullMode = i ? D3D11_CULL_FRONT : D3D11_CULL_BACK, ID3D11Device_CreateRasterizerState(D, &rsd, &P_RS[i]);
    ID3D11Device_CreateVertexShader(D, hb_up_vs, sizeof hb_up_vs, NULL, &P_VS);
    ID3D11Device_CreatePixelShader(D, hb_up_ps, sizeof hb_up_ps, NULL, &P_PS);
    ID3D11Device_CreateComputeShader(D, hb_react, sizeof hb_react, NULL, &P_CS);
    fgb_set_motion(test_pass);
    {
        IDXGIDevice *xd = NULL;
        IDXGIAdapter *ad = NULL;
        HMODULE m = LoadLibraryExW(L"d3d12.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        PFN_D3D12_CREATE_DEVICE create = m ? (PFN_D3D12_CREATE_DEVICE)(void *)GetProcAddress(m, "D3D12CreateDevice") : NULL;
        ID3D11Device_QueryInterface(D, &IID_IDXGIDevice, (void **)&xd), IDXGIDevice_GetAdapter(xd, &ad);
        CHECK(create && SUCCEEDED(create((IUnknown *)ad, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&TD12)), "the test's D3D12 device");
        IDXGIAdapter_Release(ad), IDXGIDevice_Release(xd);
    }

    // ---- 1. warm-up: a session as any (D3D12 and WARP's threads come up once), then the counts everything must return to
    CHECK(start("", 1), "warm-up start");
    frame(0), frame(F_SCENE), frame(F_SCENE), frame(0);
    stop("warm-up");
    pump();
    H0 = handles(), R0 = refs(D), P0 = kind_count(L"Process"), J0 = kind_count(L"Job");
    printf("baseline: %lu handles, %lu device references\n", H0, R0);

    // ---- 2. the main session (AMD path: WARP is not NVIDIA's; AMD's loader lies beside the helper)
    CHECK(start("fgmax=1,srdelay=5,slow=2", 3), "start");   // the helper late with its output and its Presents: a game side that does not wait shows it
    CHECK(logged("not NVIDIA (vendor 0x1414) - AMD FSR for upscaling and frame generation") && logged("frame generation 4x asked, this GPU allows 2x at most") &&
          logged("helper ready after") && logged("frame bridge on: 320x192 format 28, frame generation 2x (this GPU allows 2x)") &&
          logged("upscaling AMD FSR, frame generation AMD FSR"), "start log lines");
    {
        char want[512];
        LUID l = {0};
        IDXGIDevice *xd = NULL;
        IDXGIAdapter *ad = NULL;
        DXGI_ADAPTER_DESC d;
        ID3D11Device_QueryInterface(D, &IID_IDXGIDevice, (void **)&xd), IDXGIDevice_GetAdapter(xd, &ad), IDXGIAdapter_GetDesc(ad, &d), l = d.AdapterLuid;
        IDXGIAdapter_Release(ad), IDXGIDevice_Release(xd);
        _snprintf(want, sizeof want, "start w=320 h=192 format=28 hwnd=%u luid=%lu:%ld tech=2 fg=3 test_limit=0 limit=0 sr=0 rw=320 rh=192 preset=0 vsync_off=0 done=0 frames=0 fences=0,0,0 react=1",
                  (unsigned)(uintptr_t)WND, l.LowPart, l.HighPart);
        CHECK(stand_logged(want), "the stand-in's view at its start: want \"%s\"", want);
        char cmd[3 * MAX_PATH];
        _snprintf(cmd, sizeof cmd, "command line: \"%ls\" bridge %lu \"%ls\" \"%ls\"", EXE, GetCurrentProcessId(), RUN, RUN);
        CHECK(stand_logged(cmd), "the helper's command line: want %s", cmd);
        CHECK(SH && SH->proto == FGB_PROTO && SH->width == W && SH->height == H && SH->format == FMT && SH->hwnd == (uint32_t)(uintptr_t)WND && SH->helper_ok &&
                  !SH->error && SH->fg_max == 1 && SH->fg_frames == 1 && SH->tech == 2 && SH->fg_test_limit == 0 && SH->helper_caps == 31 && SH->done == 0 &&
                  SH->frames == 0 && SH->sr_backend == 2 && SH->fg_backend == 2 && SH->driver_vsync == 1,
              "the block after the start");
        CHECK(fgb_fg_max() == 1 && fgb_sr_backend() == 2 && fgb_fg_backend() == 2 && fgb_helper_has_presets() && fgb_helper_has_vsync() && fgb_driver_vsync() == 1 &&
                  fgb_can_restart() && !fgb_fences_lost() && fgb_render_w() == W && fgb_render_h() == H && fgb_d3d12_ok(D), "answers after the start");
    }
    frame(0), frame(0);
    frame(F_SCENE | F_CHECK), frame(F_SCENE | F_CHECK | F_REACT), frame(F_SCENE | F_CHECK | F_REACT | F_MOTION), frame(0), frame(F_SCENE | F_CHECK | F_MOTION);
    fgb_set_sr(1, RW, RH), g_sr_on = 1;
    if (!SH) return t_done("helper");
    CHECK(SH->sr_on == 1 && SH->render_w == RW && SH->render_h == RH && fgb_render_w() == RW, "SR in the block");
    for (int i = 0; i < 6; i++) frame(F_SCENE | F_CHECK | (i & 1 ? F_REACT | F_MOTION : 0));
    // a depth it cannot read (here R32, in a player's game MSAA), between readable ones: logged once, upscaled all the same
    mark();
    frame(F_SCENE | F_NOVEC | F_REACT), frame(F_SCENE | F_CHECK | F_MOTION), frame(F_SCENE | F_NOVEC | F_MOTION), frame(F_SCENE | F_CHECK);
    {
        const char *l = log_text() + g_mark, *k = "frame bridge: depth format 39 with 1 samples not supported - no motion vectors";
        int lines = 0;
        for (; (l = strstr(l, k)); l++) lines++;
        CHECK(lines == 1 && fgb_depth_failed(), "a depth it cannot read: logged %d times", lines);
    }
    fgb_set_sharpness(0.66f), g_sharp = 0.66f;
    for (int i = 0; i < 3; i++) frame(F_SCENE | F_CHECK | (i == 1 ? F_POST : 0));
    frame(0), frame(F_SCENE | F_CHECK | F_MOTION | F_REACT | F_POST);
    fgb_set_preset(11), g_preset = 11, fgb_set_vsync(0), g_vsync_off = 1, fgb_set_frame_limit(8333), g_limit = 8333, fgb_set_fg(5), g_fg = 1;
    CHECK(SH->sr_preset == 11 && SH->vsync_off == 1 && SH->frame_limit_us == 8333 && SH->fg_frames == 1, "settings in the block");
    frame(F_SCENE | F_CHECK), frame(F_SCENE);
    // a live switch (F11): the stand-in replaced, from the frame the old one stopped at, on fresh fences and a fresh window
    {
        uint32_t f = fgb_frames();
        mark();
        env("fgmax=3");
        CHECK(fgb_restart(2) == 1, "restart");
        char want[160];
        _snprintf(want, sizeof want, "done=%u frames=%u fences=%llu,%u,%u", f, f, 2ull * f, f, f);
        CHECK(stand_logged(want) && stand_logged(" append"), "the new stand-in's start: want \"%s\" and an appended log", want);
        HWND sw = (HWND)(uintptr_t)SH->hwnd;
        CHECK(sw != WND && GetParent(sw) == WND && SH->helper_ok && SH->fg_max == 3 && SH->fg_frames == 1, "the block after the switch");
        CHECK(logged("switched - upscaling AMD FSR, frame generation AMD FSR (frame generation up to 4x)"), "the switch's log line");
        g_reset_next = 1;
        fgb_set_fg(2), g_fg = 2;
        for (int i = 0; i < 4; i++) frame(F_SCENE | F_CHECK | F_REACT);
        // lost fences (the helper's device removed): found, and a new helper again
        char lose[32];
        _snprintf(lose, sizeof lose, "lose=%u", fgb_frames() + 2);
        env(lose);
        CHECK(fgb_restart(2) == 1, "restart with a helper that loses its device");
        g_reset_next = 1;
        int lost = 0;
        for (int i = 0; i < 8 && !lost; i++) frame(F_SCENE), lost = fgb_fences_lost();
        CHECK(lost, "lost fences not seen");
        env("");
        CHECK(fgb_restart(2) == 1 && !fgb_fences_lost(), "restart after the loss");
        g_reset_next = 1;
        for (int i = 0; i < 4; i++) frame(F_SCENE | F_CHECK);
    }
    CHECK(fgb_shown() > 0 && fgb_shown() == SH->shown, "frames shown %u", fgb_shown());
    mark();
    stop("main");
    CHECK(logged("2 of 2 helper fences released"), "fences released at the stop");
    baseline("main session");
    CHECK(gpu_free(), "the game's GPU is blocked after the stop");

    // ---- 3. an NVIDIA card (by the adapter's description) and its answers; tech 0 on another card; no AMD loader
    {
        IDXGIDevice *xd = NULL;
        IDXGIAdapter *ad = NULL;
        ID3D11Device_QueryInterface(D, &IID_IDXGIDevice, (void **)&xd), IDXGIDevice_GetAdapter(xd, &ad);
        void **slot = (void **)ad->lpVtbl + 8, *nv = (void *)nv_desc;   // IDXGIAdapter::GetDesc
        g_real_desc = *slot;
        write_code(slot, &nv, 4);
        int c[2];
        g_sr_on = 0, fgb_set_sr(0, 0, 0), g_sharp = 0, fgb_set_sharpness(0), g_amd = 0, fgb_set_tech(1);
        CHECK(start_in(EXE_NOAMD, "", 1), "NVIDIA start");
        fgb_gpu_caps(&c[0], &c[1]);
        CHECK(SH && SH->tech == 1 && fgb_sr_backend() == 1 && c[0] && c[1] && !wcscmp(fgb_gpu_name(), L"NVIDIA GeForce RTX 4090") && !logged("not NVIDIA"),
              "NVIDIA: tech %u, backend %u, caps %d %d", SH ? SH->tech : 99, fgb_sr_backend(), c[0], c[1]);
        CHECK(stand_logged("limit=8333 sr=0 rw=320 rh=192 preset=11 vsync_off=1"), "settings given before the start not in the block at the start");
        fgb_set_sr(1, RW, RH), g_sr_on = 1;
        frame(F_SCENE | F_CHECK | F_REACT | F_MOTION), frame(F_SCENE | F_CHECK | F_MOTION), frame(0);
        stop("nvidia");
        write_code(slot, (void *)&g_real_desc, 4);
        IDXGIAdapter_Release(ad), IDXGIDevice_Release(xd);
        g_amd = 1;
        baseline("NVIDIA session");
        fgb_set_tech(0);
        CHECK(!start("", 1) && logged("not NVIDIA (vendor 0x1414) - off, the game renders as usual"), "tech 0 on a card that is not NVIDIA's");
        baseline("tech 0");
        fgb_set_tech(1);
        CHECK(!start_in(EXE_NOAMD, "", 1) && logged("- off, the game renders as usual"), "no AMD loader beside the helper");
        baseline("no AMD loader");
    }

    // ---- 4. starts that fail: a name taken, a helper that stops, one that reports an error; nothing stays behind
    {
        wchar_t n[64];
        _snwprintf(n, 64, L"Local\\fgb_%lu_wake2", (unsigned long)GetCurrentProcessId());
        HANDLE ev = CreateEventW(NULL, FALSE, FALSE, n);
        CHECK(!start("", 1) && logged("a shared object with the bridge's name already exists - off"), "a name taken");
        CloseHandle(ev);
        baseline("a name taken");
        CHECK(!start("exit2", 1) && logged("it stopped after") && logged("(exit code 2) - off"), "a helper that stops at its start");
        baseline("exit 2");
        CHECK(!start("initerr", 1) && logged("it reported an error after"), "a helper that reports an error at its start");
        baseline("error at start");
    }

    // ---- 5. the helper killed (a crash), dying while the game waits for its output, frozen there, frozen before a Present
    g_pace = 0;
    {
        CHECK(start("", 1), "start (kill)");
        frame(F_SCENE), frame(F_SCENE);
        HANDLE pr = NULL, ts = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);   // the stand-in: this process's child
        PROCESSENTRY32W pe = {.dwSize = sizeof pe};
        for (BOOL more = Process32FirstW(ts, &pe); more && !pr; more = Process32NextW(ts, &pe))
            if (pe.th32ParentProcessID == GetCurrentProcessId() && !_wcsicmp(pe.szExeFile, L"helper64.exe")) pr = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
        CloseHandle(ts);
        CHECK(pr != NULL, "the stand-in's process not found");
        if (pr) TerminateProcess(pr, 9), WaitForSingleObject(pr, 5000), CloseHandle(pr);
        CHECK(!fgb_active(), "a killed helper still counts as running");
        DWORD t0 = GetTickCount();
        frame(F_SCENE);
        CHECK(GetTickCount() - t0 < 1000, "a frame after the helper died took %lu ms", GetTickCount() - t0);
        mark();
        fgb_stop(), unmap();
        CHECK(logged("2 of 2 helper fences released"), "fences released after a kill");
        baseline("killed helper");
        CHECK(gpu_free(), "the GPU is blocked after a killed helper");

        g_sr_on = 1, fgb_set_sr(1, RW, RH);
        CHECK(start("die=3", 1), "start (die)");
        frame(F_SCENE), frame(F_SCENE), frame(F_SCENE), frame(F_SCENE);
        CHECK(logged("no DLSS output from the helper for frame 3") && logged("helper gone) - bridge off") && !fgb_active(), "a helper dying at the SR hand-over");
        fgb_stop(), unmap();
        baseline("helper died");
        CHECK(gpu_free(), "the GPU is blocked after a helper died");

        CHECK(start("freeze=2", 1), "start (freeze at SR)");
        t0 = GetTickCount();
        frame(F_SCENE), frame(F_SCENE), frame(F_SCENE);
        DWORD ms = GetTickCount() - t0;
        CHECK(logged("no DLSS output from the helper for frame 2") && logged("helper running) - bridge off") && !fgb_active() && ms >= 2900 && ms < 6000,
              "a helper frozen at the SR hand-over (%lu ms)", ms);
        fgb_stop(), unmap();
        baseline("helper frozen at SR");
        CHECK(gpu_free(), "the GPU is blocked after a frozen helper");

        g_sr_on = 0, fgb_set_sr(0, 0, 0);
        CHECK(start("freeze=2", 1), "start (freeze, watchdog)");
        t0 = GetTickCount();
        for (int i = 0; i < 40 && fgb_active(); i++) frame(F_SCENE);
        ms = GetTickCount() - t0;
        CHECK(!fgb_active() && logged("the helper has finished nothing for 3 s") && logged("main thread at ") && logged("2 of 2 helper fences released") && ms < 8000,
              "the watchdog (%lu ms)", ms);
        fgb_stop(), unmap();
        baseline("watchdog");
        CHECK(gpu_free(), "the GPU is blocked after the watchdog");
    }

    // ---- 5b. the latency cap (Rome II): the game's GPU held at the end of a frame, a helper that reports frames done once
    // it has queued them ("fast"): Present n is left only once the GPU has finished frame n - 1
    g_pace = 1;
    {
        ID3D11Device5 *d5 = NULL;
        HANDLE h = NULL;
        CHECK(SUCCEEDED(ID3D11Device_QueryInterface(D, &IID_ID3D11Device5, (void **)&d5)) &&
                  SUCCEEDED(ID3D11Device5_CreateFence(d5, 0, D3D11_FENCE_FLAG_SHARED, &IID_ID3D11Fence, (void **)&HOLD11)) &&
                  SUCCEEDED(ID3D11Fence_CreateSharedHandle(HOLD11, NULL, GENERIC_ALL, NULL, &h)) && SUCCEEDED(ID3D12Device_OpenSharedHandle(TD12, h, &IID_ID3D12Fence, (void **)&HOLD12)),
              "the test's fence");
        if (h) CloseHandle(h), h = NULL;
        if (d5) ID3D11Device5_Release(d5);
        CHECK(start("fast", 1), "start (latency cap)");
        wchar_t fn[64];
        ID3D12Fence *game = NULL;
        _snwprintf(fn, 64, L"Local\\fgb_%lu_fence", (unsigned long)GetCurrentProcessId());
        CHECK(SUCCEEDED(ID3D12Device_OpenSharedHandleByName(TD12, fn, GENERIC_ALL, &h)) && SUCCEEDED(ID3D12Device_OpenSharedHandle(TD12, h, &IID_ID3D12Fence, (void **)&game)),
              "the bridge's fence not opened");
        if (h) CloseHandle(h);
        // two back buffers: a frame that wrote the one still in use would wait for the GPU itself (WARP)
        for (int i = 0; i < 8 && game; i++) {
            uint32_t n = fgb_frames();
            hold(), fgb_present((ID3D11Resource *)P_TEX[0]);
            DWORD t0 = GetTickCount();
            fgb_present((ID3D11Resource *)P_TEX[1]);
            UINT64 v = ID3D12Fence_GetCompletedValue(game);
            CHECK(v >= 2ull * n + 2 && GetTickCount() - t0 < 100, "frame %u: Present left after %lu ms with the game's GPU on frame %llu", n + 1, GetTickCount() - t0, v / 2);
        }
        if (game) ID3D12Fence_Release(game);
        fgb_stop(), unmap();
        gpu_idle();
        if (HOLD12) ID3D12Fence_Release(HOLD12), HOLD12 = NULL;
        if (HOLD11) ID3D11Fence_Release(HOLD11), HOLD11 = NULL;
        baseline("latency cap");
    }

    // ---- 6. the device goes (a settings change) and a new one comes: everything let go, then a session on the new one
    {
        ID3D11DeviceContext *keep = C;
        C = NULL;   // the renderer's context field still empty at the swap chain (Attila 7.7's crash): the device's own is taken
        CHECK(start("", 1), "start (device gone) without a context");
        C = keep;
        frame(F_SCENE | F_CHECK), frame(F_SCENE);
        fgb_release_gpu(), unmap();
        baseline("device gone");
        ID3D11DeviceContext *c2 = NULL;
        ID3D11Device *d2 = make_device(&c2), *d1 = D;
        ID3D11DeviceContext *c1 = C;
        ULONG r2 = refs(d2);
        D = d2, C = c2;
        CHECK(start("", 1), "start on the new device");
        D = d1, C = c1;   // the frames themselves use the first device's textures: only start and stop on the new one
        fgb_stop(), unmap();
        CHECK(refs(d2) == r2, "the new device has %lu references after the stop, %lu before", refs(d2), r2);
        ID3D11DeviceContext_Release(c2), ID3D11Device_Release(d2);
        baseline("second device");
    }

    // ---- 7. the fallback: frames through a swap chain of this file's on a child window, past hooked DXGI
    {
        IDXGIDevice *xd = NULL;
        IDXGIAdapter *ad = NULL;
        IDXGIFactory *fac = NULL;
        ID3D11Device_QueryInterface(D, &IID_IDXGIDevice, (void **)&xd), IDXGIDevice_GetAdapter(xd, &ad), IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory, (void **)&fac);
        void **slot = (void **)fac->lpVtbl + 10, *real = *slot, *fake = (void *)fake_create;
        uint8_t *fn = real, saved[8], jmp[5] = {0xE9};
        memcpy(saved, fn, 8);
        int32_t rel = (int32_t)((uint8_t *)fake_create - (fn + 5));
        memcpy(jmp + 1, &rel, 4);
        write_code(slot, &fake, 4);   // another mod's function in the table
        write_code(fn, jmp, 5);       // and a jump over DXGI's own start
        static uint32_t pic[W * H], got[W * H];
        for (int i = 0; i < W * H; i++) pic[i] = px_scene(77, i % W, i / W);
        put(BB, pic, W * 4);
        mark();
        before(1);
        IDXGISwapChain *sc = fgb_fallback_frame((ID3D11Resource *)BB);
        after("fgb_fallback_frame");
        HWND fw = fgb_fallback_window();
        CHECK(sc && sc == fgb_fallback_sc() && g_fake_calls == 0 && fw && GetParent(fw) == WND, "the fallback swap chain (%p, hooks entered %d)", (void *)sc, g_fake_calls);
        CHECK(logged("through the mod's own swapchain (320x192)"), "the fallback's log line");
        if (sc) {
            ID3D11Resource *b = NULL;
            IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Resource, (void **)&b);
            readback(b, got, 4);
            ID3D11Resource_Release(b);
            CHECK(!memcmp(got, pic, sizeof pic), "the fallback's buffer is not the frame");
            HRESULT hr = fgb_fallback_present(0);
            CHECK(SUCCEEDED(hr), "the fallback's Present 0x%08lx", (unsigned long)hr);
            // another mod's Present in the swap chain's table, then (after a Present) a jump over DXGI's own: neither entered
            void **pslot = (void **)sc->lpVtbl + 8, *preal = *pslot, *pfake = (void *)fake_present;
            uint8_t *pfn = preal, psaved[5], pjmp[5] = {0xE9};
            int32_t prel = (int32_t)((uint8_t *)fake_present - (pfn + 5));
            memcpy(psaved, pfn, 5), memcpy(pjmp + 1, &prel, 4);
            write_code(pslot, &pfake, 4);
            hr = fgb_fallback_present(0);
            CHECK(SUCCEEDED(hr) && g_fake_presents == 0, "the fallback's Present through the hook in the table (0x%08lx, %d)", (unsigned long)hr, g_fake_presents);
            CHECK(IDXGISwapChain_Present(sc, 0, 0) == E_FAIL && g_fake_presents == 1, "the stand-in Present hook is not in the way");
            write_code(pfn, pjmp, 5);
            hr = fgb_fallback_present(1);
            CHECK(SUCCEEDED(hr) && g_fake_presents == 1, "the fallback's Present through a jump put over DXGI's later (0x%08lx, %d)", (unsigned long)hr, g_fake_presents);
            write_code(pfn, psaved, 5), write_code(pslot, &preal, 4);
        }
        CHECK(fgb_fallback_frame((ID3D11Resource *)BB) == sc, "the same swap chain the next frame");
        // a jump that cannot be gone past: the hooked function is called (and here fails), logged; again 120 frames later
        uint8_t more[8] = {0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90};
        memcpy(more + 1, &rel, 4);
        write_code(fn, more, 8);
        fgb_fallback_close();
        CHECK(!IsWindow(fw) && !fgb_fallback_sc() && fgb_fallback_present(0) == DXGI_ERROR_INVALID_CALL, "closed: window and swap chain gone");
        mark();
        CHECK(!fgb_fallback_frame((ID3D11Resource *)BB) && g_fake_calls == 2 && logged("cannot go past") && logged("failed (0x80004005), retrying"),
              "a jump that cannot be gone past (%d hook calls)", g_fake_calls);
        for (int i = 0; i < 119; i++) fgb_fallback_frame((ID3D11Resource *)BB);
        CHECK(g_fake_calls == 2, "retried before 120 frames");
        write_code(fn, saved, 8);
        CHECK(fgb_fallback_frame((ID3D11Resource *)BB) && g_fake_calls == 2, "the 120th frame after: made");
        write_code(slot, &real, 4);
        // another size, and frames from another device: made again
        ID3D11Texture2D *bb2 = NULL;
        td.Width = 256, td.Height = 128, td.Format = FMT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        ID3D11Device_CreateTexture2D(D, &td, NULL, &bb2);
        IDXGISwapChain *sc2 = fgb_fallback_frame((ID3D11Resource *)bb2);
        DXGI_SWAP_CHAIN_DESC scd;
        CHECK(sc2 && SUCCEEDED(IDXGISwapChain_GetDesc(sc2, &scd)) && scd.BufferDesc.Width == 256, "a new size: a new swap chain");
        ID3D11Texture2D_Release(bb2);
        ID3D11DeviceContext *c2 = NULL;
        ID3D11Device *d2 = make_device(&c2);
        ULONG r2 = refs(d2);
        td.Width = W, td.Height = H;
        ID3D11Device_CreateTexture2D(d2, &td, NULL, &bb2);
        mark();
        CHECK(fgb_fallback_frame((ID3D11Resource *)bb2) && logged("another D3D11 device now"), "frames from another device");
        ID3D11Texture2D_Release(bb2);
        fgb_release_gpu();   // the device goes: the fallback lets go of it too
        CHECK(refs(d2) == r2 && !fgb_fallback_sc() && !fgb_fallback_window(), "the fallback still holds the other device (%lu, %lu)", refs(d2), r2);
        ID3D11DeviceContext_Release(c2), ID3D11Device_Release(d2);
        IDXGIFactory_Release(fac), IDXGIAdapter_Release(ad), IDXGIDevice_Release(xd);
        baseline("fallback");
    }
    // ---- 8. five starts and stops, five restarts: the process's handles do not grow with them
    {
        enum { N = 8 };
        DWORD h1 = handles(), hs[N];
        for (int i = 0; i < N; i++) {
            CHECK(start("", 1), "cycle start %d", i);
            frame(F_SCENE), frame(0);
            fgb_stop(), unmap();
            hs[i] = handles();
        }
        DWORD h2 = handles();
        CHECK(h2 < h1 + N, "%d starts and stops: %lu handles, %lu before", N, h2, h1);
        printf("handles after each start and stop:");
        for (int i = 0; i < N; i++) printf(" %lu", hs[i]);
        CHECK(start("", 1) && fgb_restart(2) == 1, "cycle restart");
        g_reset_next = 1;
        frame(F_SCENE), frame(0);
        DWORD h3 = handles();
        for (int i = 0; i < N; i++) {
            CHECK(fgb_restart(2) == 1, "restart %d", i);
            g_reset_next = 1;
            frame(F_SCENE), frame(0);
            hs[i] = handles();
        }
        DWORD h4 = handles();
        CHECK(h4 < h3 + N, "%d restarts: %lu handles, %lu before", N, h4, h3);
        printf("\nhandles after each restart:");
        for (int i = 0; i < N; i++) printf(" %lu", hs[i]);
        printf("\n");
        fgb_stop(), unmap();
        baseline("cycles");
        printf("handles: %lu at the baseline, %lu / %lu around the starts, %lu / %lu around the restarts, %lu at the end\n", H0, h1, h2, h3, h4, handles());
    }
    printf("---- game log\n%s", log_text());
    return t_done("helper");
}
