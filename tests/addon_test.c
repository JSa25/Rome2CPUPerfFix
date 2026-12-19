// addon.c on the real game DLL with a real (software, WARP) D3D11 device. Everything the add-on hooks is reached the way
// the game reaches it: the game's own swap-chain method makes the swap chain, the game's own context methods set
// targets, depth state, viewports, samplers and constant buffers (the camera block through the game's own constant-buffer
// upload, lock and unlock, or its update method), the game's present, draw, fullscreen and shutdown methods through its
// own function tables; shaders through the add-on's stub in the game's shader factory, with the factory's stack as the
// game has it. Stand-ins, said where they are: the body of the transparent-effects stage (behind the add-on's hook of its
// call), the DXGI factory and swap chain (fakes that record what they get: nothing real ever goes fullscreen), the panel,
// the motion pass and ReShade (stubs that record what this file hands them). helper.c is the real one, compiled in below:
// its setters and answers run as they are; in the scenario its start, frame steps and answers that need a running helper
// are simulated (a real helper64.exe is never started: NVIDIA's Streamline may go online). The start-failed case runs the
// real fgb_start on WARP (not NVIDIA, no AMD files: it refuses before any process).
// usage: addon_test <empire.retail.dll>            (runs the settings cases as child processes: addon_test <dll> case <n>)
#define fgb_start real_fgb_start
#define fgb_stop real_fgb_stop
#define fgb_release_gpu real_fgb_release_gpu
#define fgb_active real_fgb_active
#define fgb_can_restart real_fgb_can_restart
#define fgb_restart real_fgb_restart
#define fgb_fences_lost real_fgb_fences_lost
#define fgb_set_tech real_fgb_set_tech
#define fgb_set_sr real_fgb_set_sr
#define fgb_set_fg real_fgb_set_fg
#define fgb_set_preset real_fgb_set_preset
#define fgb_set_sharpness real_fgb_set_sharpness
#define fgb_set_vsync real_fgb_set_vsync
#define fgb_set_frame_limit real_fgb_set_frame_limit
#define fgb_set_motion real_fgb_set_motion
#define fgb_fg_max real_fgb_fg_max
#define fgb_sr_backend real_fgb_sr_backend
#define fgb_fg_backend real_fgb_fg_backend
#define fgb_frames real_fgb_frames
#define fgb_shown real_fgb_shown
#define fgb_render_w real_fgb_render_w
#define fgb_render_h real_fgb_render_h
#define fgb_helper_has_presets real_fgb_helper_has_presets
#define fgb_helper_has_vsync real_fgb_helper_has_vsync
#define fgb_driver_vsync real_fgb_driver_vsync
#define fgb_depth_failed real_fgb_depth_failed
#define fgb_gpu_caps real_fgb_gpu_caps
#define fgb_gpu_name real_fgb_gpu_name
#define fgb_d3d12_ok real_fgb_d3d12_ok
#define fgb_jitter real_fgb_jitter
#define fgb_react_begin real_fgb_react_begin
#define fgb_react_end real_fgb_react_end
#define fgb_make_vectors real_fgb_make_vectors
#define fgb_mv_texture real_fgb_mv_texture
#define fgb_fill_begin real_fgb_fill_begin
#define fgb_fill_end real_fgb_fill_end
#define fgb_hudless real_fgb_hudless
#define fgb_hud_post real_fgb_hud_post
#define fgb_present real_fgb_present
#define fgb_fallback_frame real_fgb_fallback_frame
#define fgb_fallback_present real_fgb_fallback_present
#define fgb_fallback_sc real_fgb_fallback_sc
#define fgb_fallback_window real_fgb_fallback_window
#define fgb_fallback_close real_fgb_fallback_close
#include "../src/helper.c"   // the real helper.c, its fgb_* named real_fgb_* here
#undef fgb_start
#undef fgb_stop
#undef fgb_release_gpu
#undef fgb_active
#undef fgb_can_restart
#undef fgb_restart
#undef fgb_fences_lost
#undef fgb_set_tech
#undef fgb_set_sr
#undef fgb_set_fg
#undef fgb_set_preset
#undef fgb_set_sharpness
#undef fgb_set_vsync
#undef fgb_set_frame_limit
#undef fgb_set_motion
#undef fgb_fg_max
#undef fgb_sr_backend
#undef fgb_fg_backend
#undef fgb_frames
#undef fgb_shown
#undef fgb_render_w
#undef fgb_render_h
#undef fgb_helper_has_presets
#undef fgb_helper_has_vsync
#undef fgb_driver_vsync
#undef fgb_depth_failed
#undef fgb_gpu_caps
#undef fgb_gpu_name
#undef fgb_d3d12_ok
#undef fgb_jitter
#undef fgb_react_begin
#undef fgb_react_end
#undef fgb_make_vectors
#undef fgb_mv_texture
#undef fgb_fill_begin
#undef fgb_fill_end
#undef fgb_hudless
#undef fgb_hud_post
#undef fgb_present
#undef fgb_fallback_frame
#undef fgb_fallback_present
#undef fgb_fallback_sc
#undef fgb_fallback_window
#undef fgb_fallback_close
#include "t.h"
#include "../src/gfx.h"
#include "../src/panel.h"
#include "../src/fgb_motion_api.h"
#include "../src/gfx.sites.h"
#include "../src/addon.sites.h"
#include "../src/addon.bc.h"
#include <dxgi1_2.h>
#include <math.h>
#include <stdlib.h>

// ------------------------------------------------------------------------------------------- what the other files get
static int T_REAL;   // 1: every fgb_* is helper.c's own (the start-failed case)
static struct {
    int start, stop, release_gpu, hudless, hud_post, present, react_begin, react_end, make_vectors, fallback, fallback_close, restart;
    int fgm_init, fgm_release, fgm_frame_end, fgm_mapped, fgm_draw, fgm_layout, set_motion, enabled, rsl;
    ID3D11Device *dev; ID3D11DeviceContext *ctx; HWND wnd; UINT w, h, fg; wchar_t exe[MAX_PATH], sl[MAX_PATH], logs[MAX_PATH];
    int sr_on; UINT rw, rh; float sharp; unsigned tech, limit, preset, fg_set, restart_tech; int vsync;
    ID3D11Resource *hud_bb, *hud_depth, *hud_dsv_res, *react; float hud_vp[16], mv_vp[16];
    ID3D11Resource *present_bb, *mapped_res; D3D11_MAP mapped_type; UINT draw_n, draw_inst, draw_si; INT draw_bv;
    const void *layout; UINT layout_n; unsigned long long layout_hash;
} G;
static int s_start_ok = 1, s_active = 1, s_fences_lost, s_restart_ok = 1, s_depth_failed;
static unsigned s_fg_max = 1, s_sr_backend = 2;
static float s_jx, s_jy;
static IDXGISwapChain *s_fallback;
static ID3D11Texture2D *s_mv;
static ID3D11DeviceContext *T_CTX;
int fgb_start(ID3D11Device *dev, ID3D11DeviceContext *ctx, HWND w, UINT bw, UINT bh, DXGI_FORMAT f, const wchar_t *exe, const wchar_t *sl, const wchar_t *logs, unsigned fg) {
    G.start++, G.dev = dev, G.ctx = ctx, G.wnd = w, G.w = bw, G.h = bh, G.fg = fg;
    wcscpy(G.exe, exe), wcscpy(G.sl, sl), wcscpy(G.logs, logs);
    if (T_REAL) return real_fgb_start(dev, ctx, w, bw, bh, f, exe, sl, logs, fg);
    return s_start_ok;
}
void fgb_stop(void) { G.stop++, s_active = 0, real_fgb_stop(); }
void fgb_release_gpu(void) { G.release_gpu++, real_fgb_release_gpu(); }
int fgb_active(void) { return T_REAL ? real_fgb_active() : s_active; }
int fgb_can_restart(void) { return T_REAL ? real_fgb_can_restart() : 1; }
int fgb_restart(unsigned tech) { G.restart++, G.restart_tech = tech; return T_REAL ? real_fgb_restart(tech) : s_restart_ok; }
int fgb_fences_lost(void) { return T_REAL ? real_fgb_fences_lost() : s_fences_lost; }
void fgb_set_tech(unsigned tech) { G.tech = tech, real_fgb_set_tech(tech); }
void fgb_set_sr(int on, UINT rw, UINT rh) { G.sr_on = on, G.rw = rw, G.rh = rh, real_fgb_set_sr(on, rw, rh); }
void fgb_set_fg(unsigned n) { G.fg_set = n, real_fgb_set_fg(n); }
void fgb_set_preset(unsigned p) { G.preset = p, real_fgb_set_preset(p); }
void fgb_set_sharpness(float c) { G.sharp = c, real_fgb_set_sharpness(c); }
void fgb_set_vsync(int on) { G.vsync = on, real_fgb_set_vsync(on); }
void fgb_set_frame_limit(unsigned us) { G.limit = us, real_fgb_set_frame_limit(us); }
void fgb_set_motion(int (*pass)(ID3D11Resource *, float, float)) { G.set_motion += pass == fgm_pass, real_fgb_set_motion(pass); }
unsigned fgb_fg_max(void) { return T_REAL ? real_fgb_fg_max() : s_fg_max; }
unsigned fgb_sr_backend(void) { return T_REAL ? real_fgb_sr_backend() : s_sr_backend; }
unsigned fgb_fg_backend(void) { return T_REAL ? real_fgb_fg_backend() : 1; }
unsigned fgb_frames(void) { return T_REAL ? real_fgb_frames() : 7; }
unsigned fgb_shown(void) { return T_REAL ? real_fgb_shown() : 0; }
UINT fgb_render_w(void) { return real_fgb_render_w(); }
UINT fgb_render_h(void) { return real_fgb_render_h(); }
int fgb_helper_has_presets(void) { return T_REAL ? real_fgb_helper_has_presets() : 1; }
int fgb_helper_has_vsync(void) { return T_REAL ? real_fgb_helper_has_vsync() : 1; }
int fgb_driver_vsync(void) { return T_REAL ? real_fgb_driver_vsync() : 1; }
int fgb_depth_failed(void) { return T_REAL ? real_fgb_depth_failed() : s_depth_failed; }
void fgb_gpu_caps(int *a, int *b) { real_fgb_gpu_caps(a, b); }
const wchar_t *fgb_gpu_name(void) { return real_fgb_gpu_name(); }
int fgb_d3d12_ok(ID3D11Device *d) { return T_REAL ? real_fgb_d3d12_ok(d) : 1; }
void fgb_jitter(float *jx, float *jy) {
    if (T_REAL) real_fgb_jitter(jx, jy);
    else *jx = s_jx, *jy = s_jy;
}
void fgb_react_begin(ID3D11Resource *hdr) { G.react_begin++, G.react = hdr; }
void fgb_react_end(void) { G.react_end++; }
int fgb_make_vectors(ID3D11Resource *depth, const float vp[16]) { (void)depth; G.make_vectors++, memcpy(G.mv_vp, vp, sizeof G.mv_vp); return 1; }
ID3D11Texture2D *fgb_mv_texture(void) { return T_REAL ? real_fgb_mv_texture() : s_mv; }
void fgb_fill_begin(void) {}
void fgb_fill_end(UINT w, UINT h) { (void)w, (void)h; }
void fgb_hudless(ID3D11Resource *bb, ID3D11Resource *depth, const float vp[16]) {
    ID3D11DepthStencilView *d = NULL;
    G.hudless++, G.hud_bb = bb, G.hud_depth = depth, G.hud_dsv_res = NULL;
    memcpy(G.hud_vp, vp, sizeof G.hud_vp);
    ID3D11DeviceContext_OMGetRenderTargets(T_CTX, 0, NULL, &d);   // the depth bound at the HUD-less point (the helper restores into it)
    if (d) ID3D11DepthStencilView_GetResource(d, &G.hud_dsv_res), ID3D11Resource_Release(G.hud_dsv_res), ID3D11DepthStencilView_Release(d);
}
void fgb_hud_post(ID3D11Resource *bb) { (void)bb; G.hud_post++; }
void fgb_present(ID3D11Resource *bb) { G.present++, G.present_bb = bb; }
IDXGISwapChain *fgb_fallback_frame(ID3D11Resource *bb) { (void)bb; G.fallback++; return s_fallback; }
IDXGISwapChain *fgb_fallback_sc(void) { return s_fallback; }
HRESULT fgb_fallback_present(UINT sync) { return s_fallback ? s_fallback->lpVtbl->Present(s_fallback, sync, 0) : E_FAIL; }   // helper.c: DXGI's own Present
HWND fgb_fallback_window(void) { return NULL; }
void fgb_fallback_close(void) { G.fallback_close++, real_fgb_fallback_close(); }
// each stand-in has the real function's type (a stand-in that differs from addon.h would link and run wrongly)
#define SAME(f) _Static_assert(__builtin_types_compatible_p(__typeof__(&f), __typeof__(&real_##f)), #f)
SAME(fgb_start); SAME(fgb_stop); SAME(fgb_release_gpu); SAME(fgb_active); SAME(fgb_can_restart); SAME(fgb_restart); SAME(fgb_fences_lost);
SAME(fgb_set_tech); SAME(fgb_set_sr); SAME(fgb_set_fg); SAME(fgb_set_preset); SAME(fgb_set_sharpness); SAME(fgb_set_vsync); SAME(fgb_set_frame_limit);
SAME(fgb_set_motion); SAME(fgb_fg_max); SAME(fgb_sr_backend); SAME(fgb_fg_backend); SAME(fgb_frames); SAME(fgb_shown); SAME(fgb_render_w);
SAME(fgb_render_h); SAME(fgb_helper_has_presets); SAME(fgb_helper_has_vsync); SAME(fgb_driver_vsync); SAME(fgb_depth_failed); SAME(fgb_gpu_caps);
SAME(fgb_gpu_name); SAME(fgb_d3d12_ok); SAME(fgb_jitter); SAME(fgb_react_begin); SAME(fgb_react_end); SAME(fgb_make_vectors); SAME(fgb_mv_texture);
SAME(fgb_fill_begin); SAME(fgb_fill_end); SAME(fgb_hudless); SAME(fgb_hud_post); SAME(fgb_present); SAME(fgb_fallback_frame);
SAME(fgb_fallback_present); SAME(fgb_fallback_sc); SAME(fgb_fallback_window); SAME(fgb_fallback_close);

int g_fgm_in_pass;
int fgm_init(ID3D11Device *d, ID3D11DeviceContext *c, ID3D11Texture2D *v, UINT w, UINT h) { (void)d, (void)c, (void)v, (void)w, (void)h; G.fgm_init++; return 1; }
void fgm_release(void) { G.fgm_release++; }
void fgm_set_enabled(int on) { G.enabled = on; }
void fgm_layout_created(const void *l, const D3D11_INPUT_ELEMENT_DESC *e, UINT n, unsigned long long h) { (void)e; G.fgm_layout++, G.layout = l, G.layout_n = n, G.layout_hash = h; }
void fgm_mapped(ID3D11Resource *b, D3D11_MAP t, const D3D11_MAPPED_SUBRESOURCE *m) { (void)m; G.fgm_mapped++, G.mapped_res = b, G.mapped_type = t; }
void *__cdecl fgm_copy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
int fgm_copy_hooked(void) { return 0; }
void fgm_draw(ID3D11DeviceContext *c, UINT n, UINT inst, UINT si, INT bv, UINT sinst) { (void)c, (void)sinst; G.fgm_draw++, G.draw_n = n, G.draw_inst = inst, G.draw_si = si, G.draw_bv = bv; }
int fgm_pass(ID3D11Resource *d, float jx, float jy) { (void)d, (void)jx, (void)jy; return 0; }
void fgm_frame_end(void) { G.fgm_frame_end++; }
int rsl_attach(HMODULE a, HMODULE b, int (*c)(void *), const wchar_t *d) { (void)a, (void)b, (void)c, (void)d; G.rsl++; return 0; }
int rsl_effects(ID3D11DeviceContext *c, ID3D11Resource *b, ID3D11Resource *d) { (void)c, (void)b, (void)d; return 0; }
void rsl_camera(const float vp[16]) { (void)vp; }

static const struct panel_addon *P;
static struct panel_state PS;
static int PS_n, P_key;
static const wchar_t *P_note;
void panel_addon(const struct panel_addon *a) { P = a; }
void panel_state(const struct panel_state *s) { PS = *s, PS_n++; }
void panel_fps(double game, double shown) { (void)game, (void)shown; }
void panel_note(const wchar_t *t) { P_note = t; }
void panel_key(int vk, const wchar_t *name) { (void)name; P_key = vk; }

ID3D11Texture2D *__cdecl fgb_motion_vectors(FgbMotionInfo *info);   // the three exports (dinput8.def)
int __cdecl fgb_state(FgbState *s);
void *__cdecl fgb_d3d11_original(unsigned slot);
void addon_shader_stub(void);   // addon.c: what the shader factory's call now goes to

// --------------------------------------------------------------------------------------------- files and the log
static wchar_t ROOT[MAX_PATH];
static void wfile(const wchar_t *dir, const wchar_t *name, const char *text) {
    wchar_t p[MAX_PATH];
    DWORD w;
    _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, name);
    HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (text) WriteFile(f, text, (DWORD)strlen(text), &w, NULL);
    CloseHandle(f);
}
static int rfile(const wchar_t *dir, const wchar_t *name, char *out, DWORD cap) {
    wchar_t p[MAX_PATH];
    DWORD got = 0;
    _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, name);
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    memset(out, 0, cap);
    if (f == INVALID_HANDLE_VALUE) return 0;
    ReadFile(f, out, cap - 1, &got, NULL);
    CloseHandle(f);
    return 1;
}
static void case_dir(int n, wchar_t *dir, int helper) {   // <dir>\FrameBridge with an empty helper64.exe (never started) when helper is set
    wchar_t fb[MAX_PATH];
    _snwprintf(dir, MAX_PATH, L"%ls\\case%d", ROOT, n);
    CreateDirectoryW(dir, NULL);
    _snwprintf(fb, MAX_PATH, L"%ls\\FrameBridge", dir);
    CreateDirectoryW(fb, NULL);
    _snwprintf(fb, MAX_PATH, L"%ls\\FrameBridge\\helper64.exe", dir);
    DeleteFileW(fb);
    _snwprintf(fb, MAX_PATH, L"%ls\\FrameBridge\\settings.txt", dir);
    DeleteFileW(fb);
    _snwprintf(fb, MAX_PATH, L"%ls\\FrameBridge", dir);
    if (helper) wfile(fb, L"helper64.exe", "");
}
static char LOG[262144];
static HANDLE g_logfile;
static void log_to_file(void) {
    wchar_t p[MAX_PATH];
    _snwprintf(p, MAX_PATH, L"%ls\\log.txt", ROOT);
    g_logfile = g_log = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
}
static const char *log_now(void) {   // everything logged so far
    DWORD got = 0;
    SetFilePointer(g_logfile, 0, NULL, FILE_BEGIN);
    ReadFile(g_logfile, LOG, sizeof LOG - 1, &got, NULL);
    LOG[got] = 0;
    SetFilePointer(g_logfile, 0, NULL, FILE_END);
    return LOG;
}

// The exact file the add-on writes with every value at its default: the 2.4.1 add-on's text, order and defaults (its
// text-mode fprintf wrote CRLF line ends)
static const char DEFAULTS[] =
    "# DLSS add-on settings. The panel in game (F8, see panel_key) changes and saves them.\r\n"
    "# super_resolution: off, dlaa, quality, balanced, performance, ultra_performance\r\n"
    "# frame_generation: off, 2x, 3x, 4x (limited to what your GPU allows)\r\n"
    "# motion_vectors: per_object (Full: soldiers, horses, trees and plants, the default), camera_only (Fast: for weaker CPUs in very big battles)\r\n"
    "# frame_cap: off, auto, 60, 90, 120 (rendered frames; auto: the screen's refresh rate / the frames shown per\r\n"
    "#            rendered frame with frame generation on, e.g. 120 at 2x on a 240 Hz screen)\r\n"
    "# dlss_preset: default, j, k, l, m (NVIDIA's DLSS model; default: K for DLAA / Quality / Balanced, M for\r\n"
    "#              Performance, L for Ultra Performance)\r\n"
    "# sharpness: off, low, medium, high (sharpening of the upscaled picture; default medium)\r\n"
    "# vsync: on, off (on: frames are shown at the screen's refresh rate, no tearing; off: no cap, but they may tear)\r\n"
    "# fps_counter: off, top_left, top_right, bottom_left, bottom_right (rendered / shown frames per second)\r\n"
    "# technology: auto, dlss, mixed, fsr (auto: NVIDIA DLSS where your GPU has it, AMD FSR for the rest; mixed: DLSS upscaling + AMD FSR frame generation; fsr: AMD FSR for both)\r\n"
    "# panel_key: the key that opens this panel in game: f1 ... f12, insert, delete, home, end, pause, page_up (default f8)\r\n"
    "# addon: on, off (off: the add-on does nothing at all from the next game start; set on again to use it)\r\n"
    "super_resolution=quality\r\nframe_generation=2x\r\nmotion_vectors=per_object\r\nframe_cap=auto\r\ndlss_preset=default\r\nsharpness=low\r\n"
    "vsync=on\r\nfps_counter=off\r\npanel_key=f8\r\ntechnology=auto\r\naddon=on\r\nversion=3\r\n";

// ----------------------------------------------------------------------------------- fake DXGI objects (recording)
typedef struct FakeSC { IDXGISwapChain1Vtbl *lpVtbl; LONG ref; DXGI_SWAP_CHAIN_DESC desc; ID3D11Texture2D *bb; UINT presents, sync; int fs_calls, fs_last; } FakeSC;
static ULONG __stdcall sc_addref(IDXGISwapChain1 *s) { return (ULONG)InterlockedIncrement(&((FakeSC *)s)->ref); }
static ULONG __stdcall sc_release(IDXGISwapChain1 *s) { return (ULONG)InterlockedDecrement(&((FakeSC *)s)->ref); }
static HRESULT __stdcall sc_qi(IDXGISwapChain1 *s, REFIID r, void **o) {
    if (IsEqualGUID(r, &IID_IDXGISwapChain1) || IsEqualGUID(r, &IID_IDXGISwapChain) || IsEqualGUID(r, &IID_IUnknown)) return *o = s, sc_addref(s), S_OK;
    return *o = NULL, E_NOINTERFACE;
}
static HRESULT __stdcall sc_present(IDXGISwapChain1 *s, UINT sync, UINT flags) { (void)flags; ((FakeSC *)s)->presents++, ((FakeSC *)s)->sync = sync; return S_OK; }
static HRESULT __stdcall sc_getbuffer(IDXGISwapChain1 *s, UINT i, REFIID r, void **o) { (void)i; return ID3D11Texture2D_QueryInterface(((FakeSC *)s)->bb, r, o); }
static HRESULT __stdcall sc_setfs(IDXGISwapChain1 *s, BOOL fs, IDXGIOutput *t) { (void)t; ((FakeSC *)s)->fs_calls++, ((FakeSC *)s)->fs_last = fs; return S_OK; }
static HRESULT __stdcall sc_getfs(IDXGISwapChain1 *s, BOOL *fs, IDXGIOutput **t) { if (fs) *fs = ((FakeSC *)s)->fs_last; if (t) *t = NULL; return S_OK; }
static HRESULT __stdcall sc_getdesc(IDXGISwapChain1 *s, DXGI_SWAP_CHAIN_DESC *d) { *d = ((FakeSC *)s)->desc; return S_OK; }
static HRESULT __stdcall sc_gethwnd(IDXGISwapChain1 *s, HWND *h) { *h = ((FakeSC *)s)->desc.OutputWindow; return S_OK; }
static IDXGISwapChain1Vtbl SCV = {.QueryInterface = sc_qi, .AddRef = sc_addref, .Release = sc_release, .Present = sc_present, .GetBuffer = sc_getbuffer,
                                  .SetFullscreenState = sc_setfs, .GetFullscreenState = sc_getfs, .GetDesc = sc_getdesc, .GetHwnd = sc_gethwnd};
static ID3D11Device *DEV;
static ID3D11DeviceContext *CTX;
static ID3D11Texture2D *tex(UINT w, UINT h, DXGI_FORMAT f, UINT bind) {
    D3D11_TEXTURE2D_DESC d = {w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
    ID3D11Texture2D *t = NULL;
    ID3D11Device_CreateTexture2D(DEV, &d, NULL, &t);
    return t;
}
static FakeSC *fake_sc(const DXGI_SWAP_CHAIN_DESC *d) {
    FakeSC *s = calloc(1, sizeof *s);
    s->lpVtbl = &SCV, s->ref = 1, s->desc = *d;
    s->bb = tex(d->BufferDesc.Width, d->BufferDesc.Height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    return s;
}
typedef struct { IDXGIFactoryVtbl *lpVtbl; int calls; DXGI_SWAP_CHAIN_DESC got; FakeSC *made; } FakeFactory;
static HRESULT __stdcall f_create(IDXGIFactory *f, IUnknown *dev, DXGI_SWAP_CHAIN_DESC *d, IDXGISwapChain **out) {
    FakeFactory *ff = (FakeFactory *)f;
    (void)dev;
    ff->calls++, ff->got = *d, ff->made = fake_sc(d);
    *out = (IDXGISwapChain *)ff->made;
    return S_OK;
}
static IDXGIFactoryVtbl FV = {.CreateSwapChain = f_create};
static FakeFactory FF = {.lpVtbl = &FV};

// ------------------------------------------------------------------------------------- the game's objects (stand-ins)
// the renderer as gfx_test.c builds it: table +0, device +138h, swap chain +13Ch, context object +1D0h (its table, +4 the
// renderer, +8 D3D's context), factory +1620h, back buffer size +1880h, window +1BB8h, windowed +1BBCh, V-Sync +1BBDh
static uint8_t R[0x2000], ENGINE[0x72000];
static void *ENGINE_T[0x400];
static uint8_t *CO;
static void **CT, **RT;
static uintptr_t no(void) { return 0; }
enum { NRT = 8 };   // targets: 0 scene 320x180, 1 half, 2 64x64, 3 quarter, 4 the back buffer, 5 water overlay, 6 water reflection, 7 HDR copy
static uint8_t RT_OBJ[NRT][0x40], DS_OBJ[0x40], MS_OBJ[0x40], DSS_OBJ[0x40];   // the game's target, depth and depth-stencil objects: D3D view / state at +20h / +24h / +3Ch
typedef uintptr_t(__thiscall *set_rt_fn)(uint8_t *, UINT, void **, UINT, void **, void *);
static void set_rt(void *rt, void *ds) { void *a[1] = {rt}; ((set_rt_fn)CT[0x80 / 4])(CO, rt ? 1 : 0, a, 0, NULL, ds); }
static void set_ds(void *st) { ((uint8_t(__thiscall *)(uint8_t *, void *, uint8_t))CT[0x7C / 4])(CO, st, 0); }
static void set_vp(int x0, int y0, int x1, int y1) {   // the game's rectangle: left, top, right, bottom, then min / max depth as floats
    int r[6] = {x0, y0, x1, y1};
    float z[2] = {0, 1};
    memcpy(r + 4, z, 8);
    ((uint8_t(__thiscall *)(uint8_t *, const int *))CT[0x98 / 4])(CO, r);
}
static void get_vp(int *out6) { ((uint8_t(__thiscall *)(uint8_t *, int *))CT[0x9C / 4])(CO, out6); }
static D3D11_VIEWPORT d3d_vp(void) {
    UINT n = 1;
    D3D11_VIEWPORT v = {0};
    ID3D11DeviceContext_RSGetViewports(CTX, &n, &v);
    return v;
}
static void draw(UINT n) { ((void(__thiscall *)(uint8_t *, UINT, UINT))CT[0x84 / 4])(CO, n, 0); }
static void drawi(UINT n) { ((void(__thiscall *)(uint8_t *, UINT, UINT, INT, UINT))CT[0x88 / 4])(CO, n, 0, 0, 4); }
static void drawii(UINT n, UINT inst, UINT si, INT bv) { ((void(__thiscall *)(uint8_t *, UINT, UINT, UINT, INT, UINT))CT[0x8C / 4])(CO, n, inst, si, bv, 4); }
static uintptr_t present(void) { return ((uintptr_t(__thiscall *)(uint8_t *, uintptr_t, uintptr_t))RT[0x134 / 4])(R, 0, 0); }

// The camera constant buffer through the game's own upload (+148AFE0 via context slot 58h): the binding object at context
// +18h (+4 its cache: CB count +8, entries +0Ch, D3D array +18h; sampler count +24h, entries +28h, D3D array +34h); an
// entry {present, index} names a binding object B in the game's list (+20h its buffer object G, +24h its version); G: its
// table (+0Ch the lock of the class with its D3D buffer at +1Ch, +10h its unlock), +14h flags (+10h: 0 = upload), +1Ch the
// D3D buffer, +28h the CPU copy, +2Ch its size, +24h the version uploaded. The upload asks the renderer global for the
// context object (renderer slot 9Ch).
static uint8_t BIND[0x40], CB_ENT[16], SAMP_ENT[16], B_OBJ[0x40], G_OBJ[0x40], G_FLAGS[0x20], E_OBJ[2][0x410], S_OBJ[2][0x48], UPD_OBJ[0x40];
static void *G_VT[8], *CB_OUT[16], *SAMP_OUT[16], *BINDS[1];
static float BLOCK[144], BLOCK2[144];
static ID3D11Buffer *CAMBUF, *CAMBUF2;
static void bind_camera(void) {   // a new version of the block: the game uploads it, then binds it (its cache emptied first)
    (*(UINT *)(B_OBJ + 0x24))++;
    memset(CO + 0xE50, 0, 64);
    ((uint8_t(__thiscall *)(uint8_t *, uintptr_t, void **))CT[0x58 / 4])(CO, 1, BINDS);
}
static void update_camera(const float *block) {   // the game's update method (+14A0910) on an object whose D3D buffer is at +18h
    ((void(__thiscall *)(void *, void *, UINT, const D3D11_BOX *, const void *, UINT))site(&S_ad_update))(UPD_OBJ, CO, 0, NULL, block, 0);
}
static void bind_samplers(ID3D11SamplerState *a, ID3D11SamplerState *b) {
    *(void **)(S_OBJ[0] + 0x40) = a, *(void **)(S_OBJ[1] + 0x40) = b;
    memset(CO + 0x74, 0, 64);   // the game's cache: nothing bound yet
    ((uint8_t(__thiscall *)(uint8_t *, uintptr_t, uintptr_t))CT[0x54 / 4])(CO, 1, 0);
}
static void game_objects(void) {
    *(void **)(CO + 0x18) = BIND;
    *(UINT *)(BIND + 8) = 1, *(void **)(BIND + 0xC) = CB_ENT, *(void **)(BIND + 0x18) = CB_OUT;
    *(UINT *)(CB_ENT) = 1, *(UINT *)(CB_ENT + 4) = 0;
    BINDS[0] = B_OBJ, *(void **)(B_OBJ + 0x20) = G_OBJ, *(UINT *)(B_OBJ + 0x24) = 1;
    G_VT[0xC / 4] = site(&S_ad_locks), G_VT[0x10 / 4] = site(&S_ad_unlocks);   // the first lock and unlock: the class with its D3D buffer at +1Ch
    *(void ***)G_OBJ = G_VT, *(void **)(G_OBJ + 0x14) = G_FLAGS, *(void **)(G_OBJ + 0x1C) = CAMBUF, *(void **)(G_OBJ + 0x28) = BLOCK, *(UINT *)(G_OBJ + 0x2C) = 576;
    *(UINT *)(BIND + 0x24) = 2, *(void **)(BIND + 0x28) = SAMP_ENT, *(void **)(BIND + 0x34) = SAMP_OUT;
    for (int i = 0; i < 2; i++) ((void **)SAMP_ENT)[2 * i] = E_OBJ[i], *(UINT *)(E_OBJ[i] + 0x404) = 0, *(void **)(E_OBJ[i] + 0x40) = S_OBJ[i];
    *(void **)(UPD_OBJ + 0x18) = CAMBUF2;
}

// The camera block as the game's camera_VS_PS holds it: projection (float 20), view-projection (36), their inverses (68, 84)
static void mul(const float *m, const float v[4], float o[4]) {
    for (int i = 0; i < 4; i++) o[i] = m[4 * i] * v[0] + m[4 * i + 1] * v[1] + m[4 * i + 2] * v[2] + m[4 * i + 3] * v[3];
}
static void inv4(const float *m, float *o) {
    double a[4][8];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++) a[i][j] = j < 4 ? m[4 * i + j] : (j - 4 == i);
    for (int c = 0; c < 4; c++) {
        int p = c;
        for (int r = c + 1; r < 4; r++) if (fabs(a[r][c]) > fabs(a[p][c])) p = r;
        for (int j = 0; j < 8; j++) { double t = a[c][j]; a[c][j] = a[p][j]; a[p][j] = t; }
        double d = a[c][c];
        for (int j = 0; j < 8; j++) a[c][j] /= d;
        for (int r = 0; r < 4; r++)
            if (r != c) { double k = a[r][c]; for (int j = 0; j < 8; j++) a[r][j] -= k * a[c][j]; }
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) o[4 * i + j] = (float)a[i][j + 4];
}
static void make_block(float *b, UINT w, UINT h, float turn) {
    float fy = 1.0f / tanf(0.5f), fx = fy * h / w, n = 0.5f, fz = 500, ca = cosf(turn), sa = sinf(turn);
    float Pm[16] = {fx, 0, 0, 0, 0, fy, 0, 0, 0, 0, fz / (fz - n), -n * fz / (fz - n), 0, 0, 1, 0};
    float V[16] = {ca, 0, sa, 0.5f, 0, 1, 0, -1, -sa, 0, ca, 8, 0, 0, 0, 1}, VP[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) VP[4 * i + j] = Pm[4 * i] * V[j] + Pm[4 * i + 1] * V[4 + j] + Pm[4 * i + 2] * V[8 + j] + Pm[4 * i + 3] * V[12 + j];
    memset(b, 0, 576);
    memcpy(b + 20, Pm, sizeof Pm), memcpy(b + 36, VP, sizeof VP), inv4(Pm, b + 68), inv4(VP, b + 84);
}
static void read_back(ID3D11Resource *r, void *out, UINT bytes, UINT row) {   // a buffer's bytes, or a 2D texture's first `bytes` of row `row`, via a staging copy
    D3D11_RESOURCE_DIMENSION dim;
    ID3D11Resource *s = NULL;
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC d;
        ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &d);
        d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
        ID3D11Device_CreateBuffer(DEV, &d, NULL, (ID3D11Buffer **)&s);
    } else {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &d);
        d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
        ID3D11Device_CreateTexture2D(DEV, &d, NULL, (ID3D11Texture2D **)&s);
    }
    memset(out, 0, bytes);
    if (!s) return;
    ID3D11DeviceContext_CopyResource(CTX, s, r);
    if (SUCCEEDED(ID3D11DeviceContext_Map(CTX, s, 0, D3D11_MAP_READ, 0, &m))) memcpy(out, (const char *)m.pData + row * m.RowPitch, bytes), ID3D11DeviceContext_Unmap(CTX, s, 0);
    ID3D11Resource_Release(s);
}
// the patched block against the scene drawn at rw x rh at (jx, jy), in the corner (bottom: the bottom-left one): forward and back
static double cam_check(const float *src, const float *g, UINT w, UINT h, UINT rw, UINT rh, float jx, float jy, int bottom) {
    double worst = 0;
    for (int k = 0; k < 27; k++) {
        float p[4] = {(float)(k % 3 - 1) * 2.5f, (float)(k / 3 % 3 - 1) * 1.5f, (float)(k / 9 - 1) * 2.5f, 1}, c[4], c2[4], v[4];
        mul(src + 36, p, c);
        float sx = jx + (c[0] / c[3] + 1) / 2 * rw, sy = jy + (1 - c[1] / c[3]) / 2 * rh + (bottom ? h - rh : 0);
        mul(g + 36, p, c2);
        worst = fmax(worst, fmax(fabs((c2[0] / c2[3] + 1) / 2 * w - sx), fabs((1 - c2[1] / c2[3]) / 2 * h - sy)));
        float nd[4] = {sx / w * 2 - 1, 1 - sy / h * 2, c[2] / c[3], 1};
        mul(g + 84, nd, v);
        for (int i = 0; i < 3; i++) worst = fmax(worst, fabs(v[i] / v[3] - p[i]));
    }
    return worst;
}

// ------------------------------------------------------------------------------- shaders through the game's factory
// The factory (+1485160) pushes &out, 0, the length and the code, then `push edi (the device); call [esp+3Ch]` (the
// device's create method, its own second argument); the add-on's call replaces those 5 bytes. fac_call has the same stack
// at that point and calls where the factory's call now goes; *same is 1 when the stack is as the game's method leaves it.
HRESULT fac_call(void *to, ID3D11Device *dev, const void *bc, SIZE_T len, void **out, void *method, int *same);
__asm__(".text\n .globl _fac_call\n_fac_call:\n"
        " pushl %ebp\n movl %esp, %ebp\n pushl %edi\n pushl %ebx\n"
        " movl 12(%ebp), %edi\n"            // the device, where the factory has it
        " subl $0x40, %esp\n"
        " movl 28(%ebp), %eax\n movl %eax, 0x28(%esp)\n"   // the method, at [esp+3Ch] once the 4 arguments and edi are pushed
        " movl %esp, %ebx\n"
        " pushl 24(%ebp)\n pushl $0\n pushl 20(%ebp)\n pushl 16(%ebp)\n"
        " call *8(%ebp)\n"
        " xorl %ecx, %ecx\n cmpl %ebx, %esp\n sete %cl\n movl 32(%ebp), %edx\n movl %ecx, (%edx)\n"
        " movl %ebx, %esp\n addl $0x40, %esp\n popl %ebx\n popl %edi\n popl %ebp\n ret\n");
typedef HRESULT(WINAPI *Compile)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
static Compile g_compile;
static ID3DBlob *hlsl(const char *src, const char *target) {   // with its reflection (RDEF): the add-on reads the names there
    ID3DBlob *b = NULL, *e = NULL;
    if (FAILED(g_compile(src, strlen(src), "t", NULL, NULL, "main", target, 0, 0, &b, &e)))
        printf("FAIL: test shader: %s\n", e ? (const char *)ID3D10Blob_GetBufferPointer(e) : "?"), t_failed++;
    return b;
}
static void *made(const char *src, const char *target) {   // a shader the game makes, through the add-on's stub in its factory
    ID3DBlob *b = hlsl(src, target);
    void *out = NULL, **dv = *(void ***)DEV;
    int same = 0, ps = target[0] == 'p';
    if (!b) return NULL;
    uint8_t *at = site(&S_ad_shader) + 0x33;
    HRESULT hr = fac_call(call_target(at), DEV, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), &out,
                          dv[ps ? offsetof(ID3D11DeviceVtbl, CreatePixelShader) / 4 : offsetof(ID3D11DeviceVtbl, CreateVertexShader) / 4], &same);
    CHECK(at[0] == 0xE8 && call_target(at) == (void *)addon_shader_stub && hr == S_OK && out && same, "a shader through the factory's call: %08lX %p, stack %s",
          hr, out, same ? "kept" : "NOT as the game's");
    ID3D10Blob_Release(b);
    return out;
}
static const char *const SRC_PS_PLAIN = "float4 main(float4 p : SV_Position) : SV_Target { return p; }";
static const char *const SRC_PS_WATER =
    "Texture2D colour_overlay_texture : register(t3); Texture2D reflection_texture : register(t4); SamplerState s : register(s0);"
    "float4 main(float4 p : SV_Position) : SV_Target { return colour_overlay_texture.Sample(s, p.xy) + reflection_texture.Sample(s, p.xy); }";
static const char *const SRC_PS_TM =
    "cbuffer render_target_dims_buffer : register(b2) { float4 g_render_target_recip_size; }; Texture2D t : register(t0); SamplerState s : register(s0);"
    "float4 main(float4 p : SV_Position) : SV_Target { return t.Sample(s, p.xy * g_render_target_recip_size.xy); }";
static const char *const SRC_PS_CAM =
    "cbuffer camera_VS_PS : register(b3) { float4x4 m; }; float4 main(float4 p : SV_Position) : SV_Target { return mul(m, p); }";
static const char *const SRC_PS_PT =
    "cbuffer camera_VS_PS : register(b1) { float4x4 m; }; cbuffer page : register(b2) { float4 g_page_touch_constants; };"
    "Texture2D<float> d : register(t0); float4 main(float4 p : SV_Position) : SV_Target { return mul(m, p) * g_page_touch_constants * d.Load(int3(p.xy, 0)); }";
static const char *const SRC_PS_SSR =
    "cbuffer ssr : register(b1) { float4 screen_space_refl_params; }; Texture2D c : register(t0); Texture2D<float> d : register(t1);"
    "float4 main(float4 p : SV_Position) : SV_Target { return c.Load(int3(p.xy, 0)) * d.Load(int3(p.xy, 0)) * screen_space_refl_params; }";
static const char *const SRC_VS_OCEAN =
    "cbuffer ocean : register(b1) { float4 g_swell_uv_scale; }; float4 main(float4 p : POSITION) : SV_Position { return p * g_swell_uv_scale; }";
static void *PS_PLAIN, *PS_WATER, *PS_TM, *PS_CAM, *PS_PT, *PS_SSR, *VS_OCEAN;
static void bind_ps(void *ps) { *(void **)(CO + 0x1C) = ps; }   // what the game's pixel shader setter records (context +1Ch)

// ----------------------------------------------------------------------------- what D3D holds during a game's draw
// spies wrapped around the game's draw methods before the add-on: the add-on's wrapper runs first and calls on to them
struct snap { ID3D11Buffer *cb[4]; ID3D11Resource *srv[2]; UINT srv_w[2], srv_h[2]; D3D11_VIEWPORT vp; float probe; float cb2[4]; };
static struct snap SNAP;
static int SNAPS, PROBE;   // draws seen; PROBE: read t1 at (3, 3) (the depth crop), and b2's first floats
static void(__thiscall *n_draw)(uint8_t *, UINT, UINT);
static void(__thiscall *n_drawi)(uint8_t *, UINT, UINT, INT, UINT);
static void(__thiscall *n_drawii)(uint8_t *, UINT, UINT, UINT, INT, UINT);
static void take(void) {
    ID3D11ShaderResourceView *v[2];
    memset(&SNAP, 0, sizeof SNAP);
    SNAPS++;
    ID3D11DeviceContext_PSGetConstantBuffers(CTX, 0, 4, SNAP.cb);
    for (int i = 0; i < 4; i++)
        if (SNAP.cb[i]) ID3D11Buffer_Release(SNAP.cb[i]);   // compared only
    ID3D11DeviceContext_PSGetShaderResources(CTX, 0, 2, v);
    for (int i = 0; i < 2; i++)
        if (v[i]) {
            D3D11_TEXTURE2D_DESC d;
            ID3D11ShaderResourceView_GetResource(v[i], &SNAP.srv[i]);
            ID3D11Texture2D_GetDesc((ID3D11Texture2D *)SNAP.srv[i], &d);
            SNAP.srv_w[i] = d.Width, SNAP.srv_h[i] = d.Height;
            ID3D11Resource_Release(SNAP.srv[i]), ID3D11ShaderResourceView_Release(v[i]);
        }
    SNAP.vp = d3d_vp();
    if (PROBE && SNAP.srv[1]) {
        float row[4];
        read_back(SNAP.srv[1], row, sizeof row, 3);
        SNAP.probe = row[3];
    }
    if (PROBE && SNAP.cb[2]) read_back((ID3D11Resource *)SNAP.cb[2], SNAP.cb2, 16, 0);
}
static void __thiscall spy_draw(uint8_t *c, UINT n, UINT s) { take(), n_draw(c, n, s); }
static void __thiscall spy_drawi(uint8_t *c, UINT n, UINT s, INT b, UINT v) { take(), n_drawi(c, n, s, b, v); }
static void __thiscall spy_drawii(uint8_t *c, UINT n, UINT i, UINT s, INT b, UINT v) { take(), n_drawii(c, n, i, s, b, v); }

// the transparent-effects stage's body (the game's function its call goes to, behind the add-on's hook): a stand-in
static void (*g_fx_body)(void);
static uintptr_t __thiscall fx_body(void *self, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) {
    (void)self, (void)a, (void)b, (void)c, (void)d, (void)e, (void)f;
    if (g_fx_body) g_fx_body();
    return 1;
}
static void fx_stage(void (*body)(void)) {
    g_fx_body = body;
    ((uintptr_t(__thiscall *)(void *, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))call_target(site(&S_ad_fx) + 0x63))(R, 0, 0, 0, 0, 0, 0);
}

// ----------------------------------------------------------------------------------------------- the renderer set-up
static ID3D11RenderTargetView *RTV[NRT];
static ID3D11ShaderResourceView *SRV_OVL, *SRV_REFL, *SRV_HDR, *SRV_DEPTH;
static ID3D11DepthStencilView *DSV, *MS_DSV;
static ID3D11DepthStencilState *DSS;
static ID3D11Texture2D *RT_TEX[NRT], *DS_TEX, *MS_TEX;
static ID3D11SamplerState *ANISO, *CLAMP;
static HWND WND;
static const UINT RT_SIZE[NRT][2] = {{320, 180}, {160, 90}, {64, 64}, {80, 45}, {320, 180}, {320, 180}, {320, 180}, {320, 180}};
static int renderer(void) {   // 1: the game's renderer stand-in and a WARP device, as the game has them before its swap chain
    struct site *const all[] = {&S_gfx_e_present, &S_gfx_r_present, &S_gfx_r_table, &S_gfx_c_table, &S_ad_c_dtor, &S_ad_set_ds, &S_ad_locks, &S_ad_unlocks,
                                &S_ad_update, &S_ad_shader, &S_ad_layout, &S_ad_swapdesc, &S_ad_fx};
    for (unsigned i = 0; i < sizeof all / sizeof *all; i++) CHECK(site(all[i]), "%s is not the known code", all[i]->name);
    if (t_failed) return 0;
    uint8_t *e_present = site(&S_gfx_e_present), *r_present = site(&S_gfx_r_present);
    void ***engine_global = *(void ****)(r_present + 0x1A);
    uint8_t **renderer_global = *(uint8_t ***)(e_present + 0xA9);
    ENGINE_T[0x304 / 4] = (void *)no;
    *(void ***)ENGINE = ENGINE_T, *engine_global = (void **)ENGINE;
    RT = *(void ***)(site(&S_gfx_r_table) + 0xB), CT = *(void ***)(site(&S_gfx_c_table) + 0x42);
    CHECK(CT == *(void ***)(site(&S_ad_c_dtor) + 8), "the context object's table: the constructor's and the destructor's differ");
    CO = R + 0x1D0;
    *(void ***)R = RT, *(void ***)CO = CT, *(uint8_t **)(R + 0x1D4) = R, *(uint32_t *)(R + 0x1624) = 1;
    *renderer_global = R;
    CHECK(gfx_install() == 1, "gfx_install");
    // the game's switches the methods ask (off in a DLL whose start-up never ran): on, as in the game
    **(uint8_t **)(site(&S_ad_set_ds) + 2) = 1;
    uint8_t *dm = gfx_method(GFX_DRAW_INDEXED);
    **(uint8_t **)(dm + 2) = 1, **(uint8_t **)(dm + 0xE) = 1;

    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, NULL, 0, D3D11_SDK_VERSION, &DEV, &fl, &CTX);
    CHECK(hr == S_OK, "no software D3D11 device (%08lX)", hr);
    if (t_failed) return 0;
    T_CTX = CTX;
    WND = CreateWindowExW(0, L"STATIC", L"addon test", WS_POPUP, 0, 0, 320, 180, NULL, NULL, NULL, NULL);   // never shown
    // the context object's D3D context (+1D8h) stays empty until after the swap chain, as in the game (Attila 7.7 read it there: a crash)
    *(void **)(R + 0x138) = DEV, *(HWND *)(R + 0x1BB8) = WND, *(void **)(R + 0x1620) = &FF;
    *(UINT *)(R + 0x1880) = 320, *(UINT *)(R + 0x1884) = 180, R[0x1BBC] = 1, R[0x1BBD] = 1, *(int32_t *)(R + 0x1630) = -1;
    for (int i = 0; i < NRT; i++) {
        if (i == 4) continue;   // the back buffer's: made with the swap chain
        RT_TEX[i] = tex(RT_SIZE[i][0], RT_SIZE[i][1], DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        ID3D11Device_CreateRenderTargetView(DEV, (ID3D11Resource *)RT_TEX[i], NULL, &RTV[i]);
        *(void **)(RT_OBJ[i] + 0x20) = RTV[i];
    }
    ID3D11Device_CreateShaderResourceView(DEV, (ID3D11Resource *)RT_TEX[5], NULL, &SRV_OVL);
    ID3D11Device_CreateShaderResourceView(DEV, (ID3D11Resource *)RT_TEX[6], NULL, &SRV_REFL);
    ID3D11Device_CreateShaderResourceView(DEV, (ID3D11Resource *)RT_TEX[7], NULL, &SRV_HDR);
    DS_TEX = tex(320, 180, DXGI_FORMAT_R24G8_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
    D3D11_DEPTH_STENCIL_VIEW_DESC dd = {DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_DSV_DIMENSION_TEXTURE2D, 0, {{0}}};
    ID3D11Device_CreateDepthStencilView(DEV, (ID3D11Resource *)DS_TEX, &dd, &DSV);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {DXGI_FORMAT_R24_UNORM_X8_TYPELESS, D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = {0, 1}};
    ID3D11Device_CreateShaderResourceView(DEV, (ID3D11Resource *)DS_TEX, &sd, &SRV_DEPTH);
    *(void **)(DS_OBJ + 0x24) = DSV;
    D3D11_TEXTURE2D_DESC md = {320, 180, 1, 1, DXGI_FORMAT_D24_UNORM_S8_UINT, {4, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    ID3D11Device_CreateTexture2D(DEV, &md, NULL, &MS_TEX);
    dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
    if (MS_TEX) ID3D11Device_CreateDepthStencilView(DEV, (ID3D11Resource *)MS_TEX, &dd, &MS_DSV);
    *(void **)(MS_OBJ + 0x24) = MS_DSV;
    D3D11_DEPTH_STENCIL_DESC ssd = {TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_LESS, FALSE, 0, 0, {1, 1, 1, 8}, {1, 1, 1, 8}};
    ID3D11Device_CreateDepthStencilState(DEV, &ssd, &DSS);
    *(void **)(DSS_OBJ + 0x3C) = DSS;
    D3D11_SAMPLER_DESC smp = {D3D11_FILTER_ANISOTROPIC, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, 0.5f, 4,
                              D3D11_COMPARISON_NEVER, {0}, 0, D3D11_FLOAT32_MAX};
    ID3D11Device_CreateSamplerState(DEV, &smp, &ANISO);
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, smp.MipLODBias = 0;
    ID3D11Device_CreateSamplerState(DEV, &smp, &CLAMP);
    D3D11_BUFFER_DESC cbd = {576, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Device_CreateBuffer(DEV, &cbd, NULL, &CAMBUF);
    cbd.Usage = D3D11_USAGE_DEFAULT, cbd.CPUAccessFlags = 0;
    ID3D11Device_CreateBuffer(DEV, &cbd, NULL, &CAMBUF2);
    game_objects();
    return !t_failed;
}
static void make_swapchain(void) {   // the game's own swap-chain method for its main swap chain (+154h description, out +13Ch)
    ((uint8_t(__thiscall *)(uint8_t *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **))site(&S_ad_swapdesc))(R, (DXGI_SWAP_CHAIN_DESC *)(R + 0x154), (IDXGISwapChain **)(R + 0x13C));
}

// ------------------------------------------------------------------------------- settings.txt: one child process a case
static const char *const CASE_FILE[] = {
    NULL,                                                                              // 0: no helper64.exe
    "addon=off\r\nsuper_resolution=dlaa\r\n",                                          // 1: off at the file's start
    NULL,                                                                              // 2: off after 1.5 KB of help lines (built below)
    NULL,                                                                              // 3: no settings.txt
    "super_resolution=dlaa\r\nmotion_vectors=camera_only\r\nsharpness=medium\r\n",     // 4: a file before version=3: camera_only moved to Full once
    "super_resolution=ultra\r\nframe_generation=9x\r\nframe_cap=75\r\npanel_key=f13\r\nvsync=maybe\r\ntechnology=xyz\r\nsharpness=extreme\r\nversion=3\r\n",   // 5: bad values
    "super_resolution=performance\r\nframe_generation=3x\r\nmotion_vectors=camera_only\r\nframe_cap=90\r\ndlss_preset=l\r\nsharpness=high\r\n"
    "vsync=off\r\nfps_counter=bottom_right\r\npanel_key=f10\r\ntechnology=mixed\r\naddon=on\r\nversion=3\r\n",                        // 6: every key
    NULL,                                                                              // 7: addon=off only past the first 4 KB (built below)
    NULL,                                                                              // 8: the real helper.c's start fails (WARP)
};
enum { CASES = 9 };
static int run_case(int n) {   // in the child: install with this case's folder, then say what came of it
    case_dir(n, g_dir, n != 0);
    wchar_t fb[MAX_PATH];
    _snwprintf(fb, MAX_PATH, L"%ls\\FrameBridge", g_dir);
    if (n == 2 || n == 7) {
        static char t[6000];
        strcpy(t, "# help\r\n");
        while (strlen(t) < (n == 2 ? 1500u : 4200u)) strcat(t, "# a long help line to push the switch past the first kilobyte of the file\r\n");
        strcat(t, "addon=off\r\n");
        wfile(fb, L"settings.txt", t);
    } else if (CASE_FILE[n]) wfile(fb, L"settings.txt", CASE_FILE[n]);
    if (n == 8) {
        T_REAL = 1;
        if (!renderer()) return 1;
        CHECK(addon_install() == 1, "addon_install");
        make_swapchain();
        *(void **)(R + 0x1D8) = CTX;
        FakeSC *sc = FF.made;
        CHECK(G.start == 1 && FF.calls == 1 && FF.got.OutputWindow == WND && FF.got.BufferCount == ((DXGI_SWAP_CHAIN_DESC *)(R + 0x154))->BufferCount && FF.got.SwapEffect == 0 && sc && *(void **)(R + 0x13C) == sc,
              "a failed start: the game's swap chain must be the game's own (window %p of %p, %u buffers)", (void *)FF.got.OutputWindow, (void *)WND, FF.got.BufferCount);
        CHECK(P_note && wcsstr(P_note, L"The upscaling add-on did not start - see rome2fix.log"), "the panel's note: %ls", P_note ? P_note : L"(none)");
        UINT before = sc ? sc->presents : 0;
        present();
        CHECK(sc && sc->presents == before + 1 && sc->sync == 1 && G.present == 0, "after a failed start the game presents itself (%u, sync %u), the helper got %d",
              sc ? sc->presents - before : 0, sc ? sc->sync : 9, G.present);
        CHECK(real_fgb_active() == 0 && !g_helper, "the real helper.c is running after a failed start");
    } else {
        CHECK(gfx_install() == 1, "gfx_install");
        int r = addon_install();
        printf("install=%d tech=%u key=%d sr=%d fg=%d mv=%d cap=%d preset=%d sharp=%d vsync=%d fps=%d states=%d\n", r, G.tech, P_key, PS.sr, PS.fg, PS.motion,
               PS.cap, PS.preset, PS.sharp, PS.vsync, PS.fps_corner, PS_n);
    }
    return t_failed;
}
static int run_child(const char *exe, const char *dll, int n, char *out, DWORD cap) {
    char cmd[1024];
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE rd, wr;
    CreatePipe(&rd, &wr, &sa, 0);
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdOutput = wr, .hStdError = wr};
    PROCESS_INFORMATION pi;
    _snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" case %d", exe, dll, n);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) return -1;
    CloseHandle(wr);
    DWORD got = 0, total = 0;
    while (total < cap - 1 && ReadFile(rd, out + total, cap - 1 - total, &got, NULL) && got) total += got;
    out[total] = 0;
    WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess), CloseHandle(pi.hThread), CloseHandle(rd);
    return (int)code;
}
static void settings_cases(const char *exe, const char *dll) {
    static char out[65536], file[8192];
    wchar_t dir[MAX_PATH], fb[MAX_PATH];
    for (int n = 0; n < CASES; n++) {
        int code = run_child(exe, dll, n, out, sizeof out);
        _snwprintf(dir, MAX_PATH, L"%ls\\case%d", ROOT, n);
        _snwprintf(fb, MAX_PATH, L"%ls\\FrameBridge", dir);
        int have = rfile(fb, L"settings.txt", file, sizeof file);
        CHECK(code == 0, "settings case %d: the child failed (%d):\n%s", n, code, out);
        switch (n) {
        case 0: CHECK(strstr(out, "install=0") && !strstr(out, "DLSS add-on") && !have, "no helper: %s", out); break;
        case 1:
        case 2: CHECK(strstr(out, "install=0") && strstr(out, "DLSS add-on found but switched off (addon=off in FrameBridge\\settings.txt) - the game runs with the performance fix only"),
                      "addon=off (case %d) not obeyed: %s", n, out); break;
        case 3: CHECK(strstr(out, "install=1") && strstr(out, "(defaults)") && have && !strcmp(file, DEFAULTS), "no file: defaults not written exactly:\n%s\n---\n%s", out, file);
                CHECK(strstr(out, "tech=1 key=119 sr=2 fg=1 mv=1 cap=1 preset=0 sharp=1 vsync=1 fps=0"), "defaults not handed on: %s", out);
                CHECK(strstr(out, "DLSS add-on found: super resolution quality, frame generation 2x, motion vectors per_object, frame cap auto, preset default, "
                                  "sharpness low, V-Sync on, FPS counter off, panel key F8 (defaults)") &&
                      strstr(out, "  technology: auto (NVIDIA DLSS where the GPU has it, AMD FSR for the rest)"), "the start's lines: %s", out); break;
        case 4: CHECK(strstr(out, "; camera_only was the old default, now per_object (Full)") && strstr(out, "sr=1 fg=1 mv=1") && strstr(out, "sharp=2"),
                      "a file before version=3: %s", out);
                CHECK(strstr(file, "super_resolution=dlaa\r\n") && strstr(file, "motion_vectors=per_object\r\n") && strstr(file, "sharpness=medium\r\n") &&
                      strstr(file, "version=3\r\n"), "the rewritten file:\n%s", file); break;
        case 5: CHECK(strstr(out, "install=1 tech=1 key=119 sr=2 fg=1 mv=1 cap=1 preset=0 sharp=1 vsync=1 fps=0"), "bad values not the defaults: %s", out);
                CHECK(!strcmp(file, CASE_FILE[5]), "a version=3 file was rewritten:\n%s", file); break;
        case 6: CHECK(strstr(out, "install=1 tech=3 key=121 sr=4 fg=2 mv=0 cap=3 preset=3 sharp=3 vsync=0 fps=4"), "every key: %s", out);
                CHECK(strstr(out, "  technology: DLSS upscaling + AMD FSR frame generation"), "technology line: %s", out);
                CHECK(!strcmp(file, CASE_FILE[6]), "a version=3 file was rewritten:\n%s", file); break;
        case 7: CHECK(strstr(out, "install=1") && !strstr(out, "switched off"), "addon=off past the 4 KB the add-on reads was obeyed: %s", out); break;
        case 8: CHECK(strstr(out, "frame bridge: the game runs on a GPU that is not NVIDIA (vendor 0x1414) - off, the game renders as usual") &&
                      strstr(out, "panel (F8): available over the game's frames (the add-on did not start)") && strstr(out, "addon: ok"),
                      "the real helper.c's failed start:\n%s", out); break;
        }
    }
}

// ----------------------------------------------------------------------------------------------------- the scenario
static D3D11_VIEWPORT VP_SCENE, VP_HALF, VP_FIXED;
static float SLOT0_DATA[144];   // pixel constant buffer 0's contents when the scene drew
static ID3D11Buffer *SLOT0;
static ID3D11SamplerState *SLOTS[2];
static int USE_UPDATE;          // the camera through the game's update method instead of its upload
static void (*g_extra)(void);   // more of the main view, after its first draw
static void body_fx(void) { set_rt(RT_OBJ[7], DS_OBJ); }
static void scene(void) {   // the main view: screen-size target and depth, depth test on, the whole viewport, the camera, a draw
    set_rt(RT_OBJ[0], DS_OBJ), set_ds(DSS_OBJ), set_vp(0, 0, 320, 180);
    VP_SCENE = d3d_vp();
    if (USE_UPDATE) update_camera(BLOCK2);
    else make_block(BLOCK, 320, 180, 0.3f), bind_camera();
    ID3D11DeviceContext_PSGetConstantBuffers(CTX, 0, 1, &SLOT0);
    if (SLOT0) read_back((ID3D11Resource *)SLOT0, SLOT0_DATA, 576, 0), ID3D11Buffer_Release(SLOT0);
    bind_samplers(ANISO, CLAMP);
    ID3D11DeviceContext_PSGetSamplers(CTX, 0, 2, SLOTS);
    for (int i = 0; i < 2; i++)
        if (SLOTS[i]) ID3D11SamplerState_Release(SLOTS[i]);
    bind_ps(PS_PLAIN);
    drawii(36, 5, 12, -3);
    if (g_extra) g_extra();
    fx_stage(body_fx);                                                            // the effects: into the HDR copy with depth
    set_rt(RT_OBJ[1], NULL), set_vp(0, 0, 160, 90), VP_HALF = d3d_vp();           // a half-size pass, no depth
    set_rt(RT_OBJ[2], NULL), set_vp(0, 0, 64, 64), VP_FIXED = d3d_vp();           // a fixed-size target (a shadow map, a small step)
}
static D3D11_VIEWPORT UI_VP;
static ID3D11Buffer *UI_CB;
static ID3D11SamplerState *UI_SAMP;
static void ui(void) {   // the picture into the back buffer (no depth), then the UI's first target change: the HUD-less point
    set_rt(RT_OBJ[4], NULL), set_vp(0, 0, 320, 180);
    bind_ps(PS_PLAIN);
    draw(3);
    set_rt(RT_OBJ[4], NULL);
    UI_VP = d3d_vp();
    ID3D11DeviceContext_PSGetConstantBuffers(CTX, 0, 1, &UI_CB);
    ID3D11DeviceContext_PSGetSamplers(CTX, 0, 1, &UI_SAMP);
    if (UI_CB) ID3D11Buffer_Release(UI_CB);
    if (UI_SAMP) ID3D11SamplerState_Release(UI_SAMP);
}
static void frame(int with_scene) {
    if (with_scene) scene();
    ui();
    present();
}
static DWORD WINAPI other_thread(LPVOID p) {
    FgbMotionInfo i = {.size = sizeof i};
    *(ID3D11Texture2D **)p = fgb_motion_vectors(&i);
    return 0;
}
// the per-shader fixes, inside a scaled frame's main view
static int X_OK[8];
static float X_TM[4];
static void extra_water(void) {   // the ocean's draw: its overlay (t3) and reflection (t4) textures are learned
    ID3D11ShaderResourceView *v[2] = {SRV_OVL, SRV_REFL}, *none[2] = {NULL, NULL};
    ID3D11DeviceContext_PSSetShaderResources(CTX, 3, 2, v);
    bind_ps(PS_WATER);
    drawii(6, 1, 0, 0);
    ID3D11DeviceContext_PSSetShaderResources(CTX, 3, 2, none);
}
static void extra_fixes(void) {
    // the tone mapper's measure: a small target, the screen-size HDR scene in t0, its dims buffer in b2
    ID3D11Buffer *game_b2 = CAMBUF2, *b2 = NULL;
    ID3D11DeviceContext_PSSetConstantBuffers(CTX, 2, 1, &game_b2);
    ID3D11DeviceContext_PSSetShaderResources(CTX, 0, 1, &SRV_HDR);
    set_rt(RT_OBJ[2], NULL), set_vp(0, 0, 64, 64);
    bind_ps(PS_TM), PROBE = 1, SNAPS = 0;
    draw(3);
    PROBE = 0;
    memcpy(X_TM, SNAP.cb2, sizeof X_TM);
    ID3D11DeviceContext_PSGetConstantBuffers(CTX, 2, 1, &b2);
    X_OK[0] = SNAPS == 1 && SNAP.cb[2] && SNAP.cb[2] != CAMBUF2 && b2 == CAMBUF2;
    if (b2) ID3D11Buffer_Release(b2);
    // a pixel shader with its camera in b3, the scene's target: the patched copy for that draw only
    ID3D11Buffer *cam = CAMBUF, *b3 = NULL;
    ID3D11DeviceContext_PSSetConstantBuffers(CTX, 3, 1, &cam);
    set_rt(RT_OBJ[0], DS_OBJ), set_vp(0, 0, 320, 180);
    bind_ps(PS_CAM), SNAPS = 0;
    drawi(3);
    ID3D11DeviceContext_PSGetConstantBuffers(CTX, 3, 1, &b3);
    X_OK[1] = SNAPS == 1 && SNAP.cb[3] && SNAP.cb[3] != CAMBUF && SNAP.cb[3] == SNAP.cb[0] && b3 == CAMBUF;
    if (b3) ID3D11Buffer_Release(b3);
    // the terrain's page touch: a quarter-size target, the scene depth (cleared to 0.25) in t0: drawn over the whole
    // target from a render-size crop of it
    ID3D11ShaderResourceView *t0 = NULL;
    set_rt(RT_OBJ[3], NULL), set_vp(0, 0, 80, 45);
    D3D11_VIEWPORT before = d3d_vp();
    ID3D11DeviceContext_ClearDepthStencilView(CTX, DSV, D3D11_CLEAR_DEPTH, 0.25f, 0);
    ID3D11DeviceContext_PSSetShaderResources(CTX, 0, 1, &SRV_DEPTH);
    bind_ps(PS_PT), SNAPS = 0;
    draw(3);
    ID3D11DeviceContext_PSGetShaderResources(CTX, 0, 1, &t0);
    D3D11_VIEWPORT after = d3d_vp();
    X_OK[2] = SNAPS == 1 && SNAP.srv[0] && SNAP.srv[0] != (ID3D11Resource *)DS_TEX && SNAP.srv_w[0] == 212 && SNAP.srv_h[0] == 120 && SNAP.vp.Width == 80 &&
              SNAP.vp.Height == 45 && before.Width == 53 && t0 == SRV_DEPTH && !memcmp(&after, &before, sizeof after);
    if (t0) ID3D11ShaderResourceView_Release(t0);
    ID3D11ShaderResourceView *none = NULL;
    ID3D11DeviceContext_PSSetShaderResources(CTX, 0, 1, &none);
    set_rt(RT_OBJ[0], DS_OBJ), set_vp(0, 0, 320, 180);
}
static D3D11_VIEWPORT VP_OVL, VP_REFL, VP_REFL2;
static ID3D11Buffer *OVL_CB, *REFL_CB;
static void pre_water(void) {   // a naval frame before its main view: the overlays, the reflection and its screen-space pass
    set_rt(RT_OBJ[5], NULL), set_vp(0, 0, 320, 180), VP_OVL = d3d_vp();
    ID3D11DeviceContext_PSGetConstantBuffers(CTX, 0, 1, &OVL_CB);
    if (OVL_CB) ID3D11Buffer_Release(OVL_CB);
    set_rt(RT_OBJ[6], NULL), set_vp(0, 0, 320, 180), VP_REFL = d3d_vp();
    // its screen-space pass: the scene copy (t0) and the depth (t1, cleared to 0.25) read at full-screen uv
    ID3D11ShaderResourceView *v[2] = {SRV_HDR, SRV_DEPTH}, *back[2] = {NULL, NULL}, *none[2] = {NULL, NULL};
    ID3D11DeviceContext_ClearDepthStencilView(CTX, DSV, D3D11_CLEAR_DEPTH, 0.25f, 0);
    ID3D11DeviceContext_PSSetShaderResources(CTX, 0, 2, v);
    bind_ps(PS_SSR), PROBE = 1, SNAPS = 0;
    draw(3);
    PROBE = 0;
    REFL_CB = SNAP.cb[0];
    ID3D11DeviceContext_PSGetShaderResources(CTX, 0, 2, back);
    X_OK[3] = SNAPS == 1 && SNAP.srv[0] && SNAP.srv[0] != (ID3D11Resource *)RT_TEX[7] && SNAP.srv_w[0] == 212 && SNAP.srv_h[0] == 120 && SNAP.srv_w[1] == 212 &&
              SNAP.srv_h[1] == 120 && fabsf(SNAP.probe - 0.25f) < 1e-6f && back[0] == SRV_HDR && back[1] == SRV_DEPTH;
    for (int i = 0; i < 2; i++)
        if (back[i]) ID3D11ShaderResourceView_Release(back[i]);
    ID3D11DeviceContext_PSSetShaderResources(CTX, 0, 2, none);
}
static void post_water(void) {   // the reflection target again after this frame's ocean draw
    set_rt(RT_OBJ[6], NULL), set_vp(0, 0, 320, 180), VP_REFL2 = d3d_vp();
}
static void body_react_off(void) {}

static void scenario(void) {
    wchar_t dir[MAX_PATH], fb[MAX_PATH];
    case_dir(99, dir, 1);
    wcscpy(g_dir, dir);
    _snwprintf(fb, MAX_PATH, L"%ls\\FrameBridge", dir);
    wfile(fb, L"settings.txt", "super_resolution=quality\r\nframe_generation=2x\r\nversion=3\r\n");
    log_to_file();
    if (!renderer()) return;
    HMODULE dc = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    g_compile = dc ? (Compile)(void *)GetProcAddress(dc, "D3DCompile") : NULL;
    CHECK(g_compile != NULL, "no d3dcompiler_47.dll for the test's shaders");
    if (t_failed) return;
    D3D11_TEXTURE2D_DESC mvd = {320, 180, 1, 1, DXGI_FORMAT_R16G16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Device_CreateTexture2D(DEV, &mvd, NULL, &s_mv);
    n_draw = gfx_wrap(GFX_DRAW, spy_draw), n_drawi = gfx_wrap(GFX_DRAW_INDEXED, spy_drawi), n_drawii = gfx_wrap(GFX_DRAW_INDEXED_INSTANCED, spy_drawii);

    uint8_t *fx_game = call_target(site(&S_ad_fx) + 0x63);   // the stage's own function, before the add-on's hook takes its call
    CHECK(addon_install() == 1, "addon_install: %s", log_now());
    if (t_failed) return;
    CHECK(P && PS_n && P_key == VK_F8 && G.tech == 1, "the panel was not given the add-on's page and state");
    CHECK(call_target(site(&S_ad_fx) + 0x63) != fx_game, "the effects stage's call was not taken");
    jump(fx_game, fx_body, 5);   // its body: the stand-in (the hook calls on to the game's address, whose first bytes now jump here)
    PS_PLAIN = made(SRC_PS_PLAIN, "ps_5_0"), PS_WATER = made(SRC_PS_WATER, "ps_5_0"), PS_TM = made(SRC_PS_TM, "ps_5_0"), PS_CAM = made(SRC_PS_CAM, "ps_5_0");
    PS_PT = made(SRC_PS_PT, "ps_5_0"), PS_SSR = made(SRC_PS_SSR, "ps_5_0"), VS_OCEAN = made(SRC_VS_OCEAN, "vs_5_0");
    if (t_failed) return;

    // ---- the start: the game's own swap-chain method; the context object's D3D context is filled only after it
    make_swapchain();
    *(void **)(R + 0x1D8) = CTX;
    FakeSC *sc = FF.made;
    DXGI_SWAP_CHAIN_DESC *game = (DXGI_SWAP_CHAIN_DESC *)(R + 0x154);
    CHECK(G.start == 1 && G.dev == DEV && G.ctx == CTX && G.wnd == WND && G.w == 320 && G.h == 180 && G.fg == 1, "fgb_start: %d calls, (%p %p %p %u %u fg %u)",
          G.start, (void *)G.dev, (void *)G.ctx, (void *)G.wnd, G.w, G.h, G.fg);
    wchar_t want[MAX_PATH];
    _snwprintf(want, MAX_PATH, L"%ls\\helper64.exe", fb);
    CHECK(!wcscmp(G.exe, want) && !wcscmp(G.sl, fb) && !wcscmp(G.logs, fb), "fgb_start's paths: %ls | %ls | %ls", G.exe, G.sl, G.logs);
    CHECK(FF.calls == 1 && sc && *(void **)(R + 0x13C) == sc, "the game's swap chain is not the one DXGI made");
    CHECK(FF.got.OutputWindow && FF.got.OutputWindow != WND && FF.got.Windowed && FF.got.BufferCount == 1 && FF.got.SwapEffect == DXGI_SWAP_EFFECT_SEQUENTIAL &&
          FF.got.BufferDesc.Width == 320 && FF.got.BufferDesc.Height == 180 && FF.got.SampleDesc.Count == 1,
          "DXGI was asked: window %p (game's %p), windowed %d, %u buffers, swap effect %u, %ux%u", (void *)FF.got.OutputWindow, (void *)WND, FF.got.Windowed,
          FF.got.BufferCount, FF.got.SwapEffect, FF.got.BufferDesc.Width, FF.got.BufferDesc.Height);
    CHECK(game->OutputWindow == WND && game->BufferDesc.Width == 320 && game->SwapEffect == 0 && game->Flags == 2, "the game's own description (renderer +154h) was edited");
    CHECK(!IsWindowVisible(FF.got.OutputWindow), "the hidden window is visible");
    {
        DXGI_SWAP_CHAIN_DESC asked;
        HWND hw = NULL;
        IDXGISwapChain_GetDesc((IDXGISwapChain *)sc, &asked);
        IDXGISwapChain1_GetHwnd((IDXGISwapChain1 *)sc, &hw);
        CHECK(asked.OutputWindow == WND && hw == WND, "other mods asking the swap chain get window %p / %p, not the game's %p", (void *)asked.OutputWindow, (void *)hw,
              (void *)WND);
    }
    CHECK(G.sr_on && G.rw == 212 && G.rh == 120, "render size: %d %ux%u (Quality of 320x180 = 212x120)", G.sr_on, G.rw, G.rh);
    CHECK(fabsf(G.sharp - 0.42f) < 1e-6f && G.fgm_init == 1 && G.set_motion == 1 && G.enabled == 1, "start: sharpness %.2f (low), motion %d %d %d", G.sharp,
          G.fgm_init, G.set_motion, G.enabled);
    {   // the game's back buffer as one of its target objects
        ID3D11Device_CreateRenderTargetView(DEV, (ID3D11Resource *)sc->bb, NULL, &RTV[4]);
        *(void **)(RT_OBJ[4] + 0x20) = RTV[4];
    }
    // a second swap chain of the game (+140h): made as the game asks
    {
        DXGI_SWAP_CHAIN_DESC keep = FF.got;
        ((uint8_t(__thiscall *)(uint8_t *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **))site(&S_ad_swapdesc))(R, (DXGI_SWAP_CHAIN_DESC *)(R + 0x190), (IDXGISwapChain **)(R + 0x140));
        CHECK(FF.calls == 2 && FF.got.OutputWindow == WND && FF.got.BufferCount == ((DXGI_SWAP_CHAIN_DESC *)(R + 0x190))->BufferCount && FF.got.Flags == 2 && G.start == 1 && *(void **)(R + 0x13C) == sc,
              "the game's second swap chain was changed (window %p, %u buffers)", (void *)FF.got.OutputWindow, FF.got.BufferCount);
        FF.got = keep;
    }
    // fullscreen: the game's method 50h with "fullscreen" (windowed byte 0, an output index) never switches the hidden swap
    // chain, and its GetFullscreenState says what the game asked; another swap chain gets what the game asks
    R[0x1BBC] = 0, *(int32_t *)(R + 0x1630) = 0;
    ((uintptr_t(__thiscall *)(uint8_t *, uintptr_t))RT[0x50 / 4])(R, 1);
    {
        BOOL fs = FALSE;
        IDXGISwapChain_GetFullscreenState((IDXGISwapChain *)sc, &fs, NULL);
        CHECK(sc->fs_calls == 0 && fs == TRUE && strstr(log_now(), "frame bridge: the game switches to fullscreen - kept as a borderless window"),
              "fullscreen on the hidden swap chain: %d calls, its state says %d", sc->fs_calls, fs);
        FakeSC *other = fake_sc(game);
        *(void **)(R + 0x13C) = other;
        ((uintptr_t(__thiscall *)(uint8_t *, uintptr_t))RT[0x50 / 4])(R, 1);
        *(void **)(R + 0x13C) = sc;
        CHECK(other->fs_calls == 1 && other->fs_last == 1, "fullscreen on a swap chain that is not the hidden one was not passed on");
    }
    R[0x1BBC] = 1, *(int32_t *)(R + 0x1630) = -1;
    ((uintptr_t(__thiscall *)(uint8_t *, uintptr_t))RT[0x50 / 4])(R, 0);

    // ---- frame 1: no scene before it, so not scaled; native (no SR round trip, no HUD-less hand-over)
    s_jx = 0.25f, s_jy = -0.375f;
    frame(1);
    CHECK(VP_SCENE.TopLeftX == 0 && VP_SCENE.Width == 320 && VP_SCENE.Height == 180, "frame 1 (after no scene) was scaled: %.3f %.3f %.0f x %.0f", VP_SCENE.TopLeftX,
          VP_SCENE.TopLeftY, VP_SCENE.Width, VP_SCENE.Height);
    CHECK(G.hudless == 0 && G.fgm_draw == 1 && G.draw_n == 36 && G.draw_inst == 5 && G.draw_si == 12 && G.draw_bv == -3,
          "frame 1: hudless %d (want 0: native), fgm_draw %d (%u %u %u %d)", G.hudless, G.fgm_draw, G.draw_n, G.draw_inst, G.draw_si, G.draw_bv);
    CHECK(sc->presents == 1 && sc->sync == 0 && R[0x1BBD] == 1, "the hidden swap chain: %u presents, sync %u (want 0), the game's V-Sync byte %u", sc->presents, sc->sync,
          R[0x1BBD]);
    CHECK(G.present == 1 && G.present_bb == (ID3D11Resource *)sc->bb && G.fgm_frame_end == 1, "the frame did not go to the helper after the game's present");
    CHECK(G.fgm_mapped >= 1 && G.mapped_res == (ID3D11Resource *)CAMBUF && G.mapped_type == D3D11_MAP_WRITE_DISCARD, "the game's Map was not handed to the motion pass");
    CHECK(G.react_begin == 1 && G.react == (ID3D11Resource *)RT_TEX[7] && G.react_end == 1, "the reactive mask stage: %d %p %d", G.react_begin, (void *)G.react,
          G.react_end);

    // ---- frame 2: scaled (Quality) and jittered from its start to the HUD-less point
    s_jx = 0.125f, s_jy = 0.0625f;
    frame(1);
    CHECK(VP_SCENE.TopLeftX == 0.25f && VP_SCENE.TopLeftY == -0.375f && VP_SCENE.Width == 212 && VP_SCENE.Height == 120,
          "the scene's viewport: %.3f %.3f %.1f x %.1f (want 0.25 -0.375 212 x 120)", VP_SCENE.TopLeftX, VP_SCENE.TopLeftY, VP_SCENE.Width, VP_SCENE.Height);
    CHECK(VP_HALF.TopLeftX == 0 && VP_HALF.Width == 106 && VP_HALF.Height == 60, "a half-size pass: %.3f %.1f x %.1f (want 0 106 x 60)", VP_HALF.TopLeftX, VP_HALF.Width,
          VP_HALF.Height);
    CHECK(VP_FIXED.Width == 64 && VP_FIXED.Height == 64 && VP_FIXED.TopLeftX == 0, "a fixed-size target was changed: %.1f x %.1f", VP_FIXED.Width, VP_FIXED.Height);
    CHECK(G.hudless == 1 && G.hud_bb == (ID3D11Resource *)sc->bb && G.hud_depth == (ID3D11Resource *)DS_TEX && G.hud_dsv_res == (ID3D11Resource *)DS_TEX &&
          !memcmp(G.hud_vp, BLOCK + 36, 64), "the HUD-less point: %d calls, back buffer %d, depth %d, bound depth %d, camera %d", G.hudless,
          G.hud_bb == (ID3D11Resource *)sc->bb, G.hud_depth == (ID3D11Resource *)DS_TEX, G.hud_dsv_res == (ID3D11Resource *)DS_TEX, !memcmp(G.hud_vp, BLOCK + 36, 64));
    {   // the pixel shaders' camera while scaled: a patched copy in slot 0; samplers biased
        double off = cam_check(BLOCK, SLOT0_DATA, 320, 180, 212, 120, 0.25f, -0.375f, 0);
        CHECK(off < 0.002, "the patched camera in pixel slot 0 is off by %.5f", off);
        D3D11_SAMPLER_DESC a;
        ID3D11SamplerState_GetDesc(SLOTS[0], &a);
        CHECK(SLOTS[0] != ANISO && fabsf(a.MipLODBias - (0.5f + log2f(212.0f / 320))) < 1e-5f && SLOTS[1] == CLAMP,
              "samplers while scaled: anisotropic bias %.4f (want %.4f), clamp %s", a.MipLODBias, 0.5f + log2f(212.0f / 320), SLOTS[1] == CLAMP ? "kept" : "CHANGED");
    }
    CHECK(UI_VP.TopLeftX == 0 && UI_VP.Width == 320 && UI_CB == CAMBUF && UI_SAMP == ANISO, "after the HUD-less point: viewport %.3f %.0f, slot 0 %s, sampler %s",
          UI_VP.TopLeftX, UI_VP.Width, UI_CB == CAMBUF ? "the game's" : "NOT the game's", UI_SAMP == ANISO ? "the game's" : "NOT the game's");

    // ---- frame 3: the per-shader fixes, the game reading its viewport back, the camera through its update method
    s_jx = -0.25f, s_jy = 0.125f;
    g_extra = extra_fixes;
    USE_UPDATE = 1, make_block(BLOCK2, 320, 180, -0.2f);
    scene();
    g_extra = NULL, USE_UPDATE = 0;
    CHECK(G.mapped_res == (ID3D11Resource *)CAMBUF2 && G.mapped_type == D3D11_MAP_WRITE_DISCARD, "a buffer's UpdateSubresource was not handed to the motion pass as a refill");
    CHECK(X_OK[0] && fabsf(X_TM[0] - 212.0f / 320 / 64) < 1e-7f && fabsf(X_TM[1] - 120.0f / 180 / 64) < 1e-7f,
          "the tone mapper's measure: %d, its size %.7f %.7f (want %.7f %.7f)", X_OK[0], X_TM[0], X_TM[1], 212.0f / 320 / 64, 120.0f / 180 / 64);
    CHECK(X_OK[1], "a pixel shader with its camera in b3 did not get the patched copy for its draw only");
    CHECK(X_OK[2], "the page touch: not drawn over the whole quarter-size target from a 212x120 crop of the depth, or not put back after its draw");
    {
        int g6[6] = {0};
        set_rt(RT_OBJ[0], DS_OBJ), set_vp(0, 0, 320, 180);
        CO[0x125C] = 0;   // the game's context reset: "+1244h is D3D's" cleared
        get_vp(g6);
        CHECK(g6[0] == 0 && g6[2] == 320 && g6[3] == 180, "the game reads back %d %d %d %d (want its own 0 0 320 180)", g6[0], g6[1], g6[2], g6[3]);
        D3D11_VIEWPORT v = d3d_vp();
        CHECK(v.Width == 212 && v.TopLeftX == 0.125f, "D3D's viewport inside the scaled frame: %.3f %.1f wide (want 0.125: the jitter taken at frame 2's end, 212)",
              v.TopLeftX, v.Width);
    }
    ui(), present();
    CHECK(G.hudless == 2 && !memcmp(G.hud_vp, BLOCK2 + 36, 64), "the camera written through the game's update method did not reach the HUD-less point");
    // a frame with MSAA on: logged once, the frame goes out without a HUD-less hand-over
    set_rt(RT_OBJ[0], MS_OBJ), set_vp(0, 0, 320, 180), ui(), present();
    CHECK(strstr(log_now(), "frame bridge: the game renders with MSAA (4 samples) - set anti-aliasing off in the game's graphics options for DLSS") && G.hudless == 2,
          "MSAA: %d hand-overs", G.hudless);

    // ---- naval: the ocean's textures are learned at its draw in the main view; the next frame's overlay stays full size,
    // its reflection goes to the bottom-left, its screen-space pass reads render-size corners
    frame(1);   // after the MSAA frame (no scene): native
    g_extra = extra_water;
    frame(1);
    g_extra = NULL;
    CHECK(strstr(log_now(), "DLSS: water overlay texture found (slot t3) - drawn into at full size") &&
          strstr(log_now(), "DLSS: water reflection texture found (slot t4) - drawn into in the bottom-left corner below native size"), "the ocean's textures not learned");
    pre_water();
    g_extra = extra_water;
    scene();
    g_extra = NULL;
    post_water(), ui(), present();
    CHECK(VP_OVL.Width == 320 && VP_OVL.TopLeftY == 0 && OVL_CB == CAMBUF, "the water overlay: %.0f wide at %.0f, slot 0 %s", VP_OVL.Width, VP_OVL.TopLeftY,
          OVL_CB == CAMBUF ? "the game's" : "NOT the game's");
    CHECK(VP_REFL.Width == 212 && VP_REFL.Height == 120 && VP_REFL.TopLeftY == 60 && VP_REFL.TopLeftX == 0, "the reflection: %.2f %.2f %.0f x %.0f (want 0 60 212 x 120)",
          VP_REFL.TopLeftX, VP_REFL.TopLeftY, VP_REFL.Width, VP_REFL.Height);
    CHECK(X_OK[3], "the screen-space reflection pass: crops %ux%u / %ux%u (want 212x120), depth %.4f (want 0.25)", SNAP.srv_w[0], SNAP.srv_h[0], SNAP.srv_w[1],
          SNAP.srv_h[1], SNAP.probe);
    // the next naval frame: the reflection's pixel shaders see the main camera (the last frame's write) patched for the
    // bottom-left corner, without the jitter
    pre_water();
    g_extra = extra_water;
    scene();
    g_extra = NULL;
    post_water(), ui(), present();
    {
        float bl[144];
        if (REFL_CB) read_back((ID3D11Resource *)REFL_CB, bl, 576, 0);
        double off = REFL_CB && REFL_CB != CAMBUF ? cam_check(BLOCK, bl, 320, 180, 212, 120, 0, 0, 1) : 99;
        CHECK(off < 0.002, "the reflection's camera (pixel slot 0 %s) is off by %.5f", REFL_CB == CAMBUF ? "the game's" : "a copy", off);
    }
    CHECK(VP_REFL2.TopLeftY == 0 && VP_REFL2.Width == 212, "the reflection target after the frame's ocean draw: %.0f %.0f wide (want the top-left corner, as any "
          "screen-size target: the bottom-left only until the frame's ocean draw)", VP_REFL2.TopLeftY, VP_REFL2.Width);

    // ---- a frame without a scene (a loading screen): the next one is not shrunk, the one after again
    frame(0);
    scene();
    CHECK(VP_SCENE.Width == 320 && VP_SCENE.TopLeftX == 0, "the frame after one without a scene was scaled: %.3f %.1f", VP_SCENE.TopLeftX, VP_SCENE.Width);
    ui(), present();
    // ---- the exports while running (a scaled frame, its camera written)
    {
        scene();
        FgbState st = {.size = sizeof st};
        FgbMotionInfo mi = {.size = sizeof mi};
        CHECK(fgb_state(&st) == 1 && st.running == 1 && st.sr_mode == 2 && st.render_w == 212 && st.render_h == 120 && st.tex_w == 320 && st.scaled == 1 &&
              st.jitter_x == -0.25f && st.frame_generation == 1 && st.per_object == 1 && st.version == FGB_STATE_VERSION,
              "fgb_state: running %u mode %u %ux%u of %ux%u scaled %u", st.running, st.sr_mode,
              st.render_w, st.render_h, st.tex_w, st.tex_h, st.scaled);
        FgbState small = {.size = sizeof small - 4};
        CHECK(fgb_state(&small) == 0, "fgb_state with a short size");
        ID3D11Texture2D *t = fgb_motion_vectors(&mi), *u = (ID3D11Texture2D *)1;
        CHECK(t == s_mv && mi.version == FGB_MOTION_API_VERSION && mi.copy_hook == 0 && mi.frame == 7 && mi.per_object == 1 && mi.render_w == 212 && mi.tex_w == 320 &&
              mi.jitter_y == 0.125f && G.make_vectors == 1, "fgb_motion_vectors: %p, version %u, copy_hook %u, render %ux%u", (void *)t, mi.version, mi.copy_hook,
              mi.render_w, mi.render_h);
        if (t) ID3D11Texture2D_Release(t);
        HANDLE th = CreateThread(NULL, 0, other_thread, &u, 0, NULL);
        WaitForSingleObject(th, 10000), CloseHandle(th);
        CHECK(u == NULL, "fgb_motion_vectors on another thread gave %p", (void *)u);
        FgbMotionInfo bad = {.size = sizeof bad - 4, .version = 99, .copy_hook = 99};
        CHECK(fgb_motion_vectors(&bad) == NULL && bad.version == 99, "a short FgbMotionInfo was written");
        void **cv = *(void ***)CTX;
        CHECK(fgb_d3d11_original(offsetof(ID3D11DeviceContextVtbl, Draw) / sizeof(void *)) == cv[offsetof(ID3D11DeviceContextVtbl, Draw) / sizeof(void *)] &&
              fgb_d3d11_original(10000) == NULL, "fgb_d3d11_original");
        ui(), present();
    }
    // a camera written after the HUD-less point (a UI portrait drawn with depth) is not the main view's
    {
        float main_vp[16], keep[144];
        scene(), ui();
        memcpy(main_vp, BLOCK + 36, sizeof main_vp), memcpy(keep, BLOCK, sizeof keep);
        set_rt(RT_OBJ[0], DS_OBJ), make_block(BLOCK, 320, 180, 1.1f), bind_camera();
        FgbMotionInfo mi = {.size = sizeof mi};
        ID3D11Texture2D *t = fgb_motion_vectors(&mi);
        CHECK(t && !memcmp(G.mv_vp, main_vp, sizeof main_vp), "a camera after the HUD-less point was taken for the main view's");
        if (t) ID3D11Texture2D_Release(t);
        memcpy(BLOCK, keep, sizeof keep);
        set_rt(RT_OBJ[4], NULL), present();
    }
    // input layouts: the game's call now goes to the add-on's function (mov ecx, it; call ecx), which hands them on with
    // the vertex shader's DXBC checksum
    {
        uint8_t *at = site(&S_ad_layout) + 0x1F8;
        HRESULT(__stdcall * cil)(ID3D11Device *, const D3D11_INPUT_ELEMENT_DESC *, UINT, const void *, SIZE_T, ID3D11InputLayout **) = *(void **)(at + 1);
        CHECK(at[0] == 0xB9, "the input layout call was not redirected");
        ID3DBlob *b = hlsl(SRC_VS_OCEAN, "vs_5_0");
        D3D11_INPUT_ELEMENT_DESC e[1] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        ID3D11InputLayout *il = NULL;
        unsigned long long h = 0;
        if (b) memcpy(&h, (const char *)ID3D10Blob_GetBufferPointer(b) + 4, 8);
        HRESULT hr = b ? cil(DEV, e, 1, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), &il) : E_FAIL;
        CHECK(hr == S_OK && G.fgm_layout == 1 && G.layout == il && G.layout_n == 1 && G.layout_hash == h, "the input layout was not handed to the motion pass (%d)",
              G.fgm_layout);
        if (il) ID3D11InputLayout_Release(il);
        if (b) ID3D10Blob_Release(b);
    }
    // panel picks; the render sizes (each side x 1, 1, 2/3, 0.58, 1/2, 1/3, rounded down to even)
    static const UINT size[6][2] = {{320, 180}, {320, 180}, {212, 120}, {184, 104}, {160, 90}, {106, 60}};
    for (int m = 0; m < 6; m++) {
        P->sr(m);
        CHECK(G.rw == size[m][0] && G.rh == size[m][1] && G.sr_on == (m != 0), "mode %d: render %ux%u (want %ux%u), on %d", m, G.rw, G.rh, size[m][0], size[m][1], G.sr_on);
    }
    P->sr(4);
    CHECK(G.rw == 160 && G.rh == 90 && strstr(log_now(), "F11 panel: super resolution Performance, render 160x90"), "Performance: %ux%u", G.rw, G.rh);
    P->tech(1, 1);   // AMD FSR for both: switched at the end of the next present, every setting again
    frame(1);
    CHECK(G.restart == 1 && G.restart_tech == 2 && G.rw == 160 && strstr(log_now(), "F11 panel: technology fsr (switching now)"), "the technology switch: %d restarts (tech %u)",
          G.restart, G.restart_tech);
    {
        char t[4096];
        rfile(fb, L"settings.txt", t, sizeof t);
        CHECK(strstr(t, "super_resolution=performance\r\n") && strstr(t, "technology=fsr\r\n") && strstr(t, "version=3\r\n"), "panel picks not saved:\n%s", t);
    }
    // the reactive mask stops being made once the stage's next target change has come (and nothing outside the stage starts it)
    {
        int b = G.react_begin;
        fx_stage(body_react_off);
        set_rt(RT_OBJ[0], DS_OBJ);
        CHECK(G.react_begin == b, "a target change outside the effects stage started the reactive mask");
    }
    // depth not readable (the helper says so): upscaling goes on (Rome II since 1.9), the frame still goes out scaled
    s_depth_failed = 1;
    frame(1);
    frame(1);
    s_depth_failed = 0;
    CHECK(VP_SCENE.Width == 160, "scaled frames stopped with the depth not readable: %.0f", VP_SCENE.Width);
    // the helper's fences lost: a new helper, three times, then off with a note
    s_fences_lost = 1;
    for (int i = 0; i < 4; i++) frame(1);
    s_fences_lost = 0;
    CHECK(G.restart == 4 && G.stop == 1 && P_note && wcsstr(P_note, L"GPU reset the add-on's helper"), "lost fences: %d restarts, %d stops", G.restart, G.stop);
    // after the bridge: the game's frames reach the window through the fallback, presented with the game's V-Sync; nothing
    // of the glue is left (full-size viewport, the game's camera and samplers)
    FakeSC *own = fake_sc(game);
    s_fallback = (IDXGISwapChain *)own;
    UINT before = sc->presents;
    frame(1);
    CHECK(own->presents == 1 && own->sync == 1 && sc->presents == before + 1 && sc->sync == 0 && G.fallback >= 1, "the fallback: %u presents sync %u; hidden %u sync %u",
          own->presents, own->sync, sc->presents - before, sc->sync);
    CHECK(VP_SCENE.Width == 320 && VP_SCENE.TopLeftX == 0 && SLOTS[0] == ANISO, "after the bridge the scene is still scaled or biased (%.0f)", VP_SCENE.Width);
    {
        FgbState st = {.size = sizeof st};
        fgb_state(&st);
        CHECK(st.running == 0 && st.sr_mode == 0 && st.render_w == 320, "fgb_state after the bridge: running %u", st.running);
    }
    // the device goes (the game's shutdown through its table): everything of ours is let go; the game's shutdown is a stand-in
    ULONG refs, after;
    ID3D11Buffer_AddRef(CAMBUF), refs = ID3D11Buffer_Release(CAMBUF);
    extern void *g_gfx_shutdown;
    g_gfx_shutdown = (void *)no;
    ((void(__thiscall *)(uint8_t *))RT[0x78 / 4])(R);
    ID3D11Buffer_AddRef(CAMBUF), after = ID3D11Buffer_Release(CAMBUF);
    CHECK(G.release_gpu >= 1 && G.fallback_close >= 1 && after == refs - 2, "device gone: release_gpu %d, fallback_close %d, camera buffer references %lu -> %lu (want 2 fewer: "
          "the table's, slot 0's)", G.release_gpu, G.fallback_close, refs, after);
    // a new swap chain after the bridge (a settings change): on the hidden window too, its frames through the fallback
    FF.calls = 0;
    make_swapchain();
    CHECK(FF.calls == 1 && FF.got.OutputWindow != WND && G.start == 1 && strstr(log_now(), "the new swapchain is on a hidden window too"), "after the bridge: window %p, starts %d",
          (void *)FF.got.OutputWindow, G.start);
    printf("%s", log_now());
}

// the documented rule the present order rests on, on this PC's DXGI: a SEQUENTIAL swap chain with one buffer keeps its
// picture after Present (the frame goes to the helper after the game's own present)
static void sequential_check(void) {
    HWND w = CreateWindowExW(0, L"STATIC", L"addon test 2", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    DXGI_SWAP_CHAIN_DESC d = {.BufferDesc = {64, 64, {0, 1}, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0}, .SampleDesc = {1, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
                              .BufferCount = 1, .OutputWindow = w, .Windowed = TRUE, .SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL, .Flags = 2};
    IDXGIFactory1 *f = NULL;
    IDXGISwapChain *sc = NULL;
    CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f);
    HRESULT hr = f ? IDXGIFactory1_CreateSwapChain(f, (IUnknown *)DEV, &d, &sc) : E_FAIL;
    CHECK(hr == S_OK, "a SEQUENTIAL one-buffer swap chain on WARP: %08lX", hr);
    if (hr == S_OK) {
        ID3D11Texture2D *bb = NULL;
        ID3D11RenderTargetView *v = NULL;
        IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&bb);
        ID3D11Device_CreateRenderTargetView(DEV, (ID3D11Resource *)bb, NULL, &v);
        float c[4] = {0.25f, 0.5f, 0.75f, 1};
        ID3D11DeviceContext_ClearRenderTargetView(CTX, v, c);
        int ok = 1;
        for (int i = 0; i < 2; i++) {
            uint32_t px[64];
            IDXGISwapChain_Present(sc, 0, 0);
            read_back((ID3D11Resource *)bb, px, sizeof px, 32);
            ok &= px[32] == 0xFFBF8040u;
        }
        CHECK(ok, "the back buffer lost its picture after Present");
        ID3D11RenderTargetView_Release(v), ID3D11Texture2D_Release(bb), IDXGISwapChain_Release(sc);
    }
    if (f) IDXGIFactory1_Release(f);
    DestroyWindow(w);
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    GetFullPathNameW(L"build\\addon\\t", MAX_PATH, ROOT, NULL);
    _snwprintf(ROOT + wcslen(ROOT), 32, L"%d", g_build);
    CreateDirectoryW(L"build", NULL), CreateDirectoryW(L"build\\addon", NULL), CreateDirectoryW(ROOT, NULL);
    if (argc > 3 && !strcmp(argv[2], "case")) {
        int r = run_case(atoi(argv[3]));
        return t_done("addon") | r;
    }
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    settings_cases(exe, argv[1]);
    scenario();
    if (DEV) sequential_check();
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    return t_done("addon");
}
