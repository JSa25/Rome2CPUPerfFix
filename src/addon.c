// The upscaling add-on's game side ("Upscaling and Framegen for Rome II"): with <game>\FrameBridge\helper64.exe present
// and not switched off, the game's 3D scene is drawn at the render size the player picked with a sub-pixel shift each
// frame, handed to the helper at the point where the UI starts (the HUD-less point), and the helper's DLSS / FSR picture
// and generated frames are what the player sees. Also FrameBridge\settings.txt and the three exports other mods call.
//
// Rome II has no stage driver and no set-camera function the add-on could wrap (Attila's v_render / cam_wrap): its
// stages are found from what the game binds, as the 2.4.1 add-on found them from D3D, but read at the game's own
// context-object methods instead of D3D's table (notes/addon.md section 2 has each rule and where it came from):
// - the HUD-less point: a target change after draws into the back buffer, once the scene depth was bound this frame;
// - the camera: a write of a camera constant buffer (544..576 bytes) while the scene depth is bound, before that point;
//   its view-projection is floats 36..51;
// - the ocean's overlay / reflection targets, the tone mapper's measure pass, the water's screen-space reflection, pixel
//   shaders with their camera outside slot 0 and the terrain's page touch: by the names in each shader's RDEF, read
//   when the game makes the shader (its one shader factory);
// - AMD FSR's reactive mask: the target change inside the game's transparent-effects stage call.
// In the game (all three builds; notes/addon.md section 1 has the proof of each):
// - The context object's methods are the renderer's only callers of RSSetViewports, PSSetConstantBuffers, PSSetSamplers
//   (one call each) and OMSetRenderTargets; Map has one function with four callers, Unmap is called inline by the four
//   resource unlock methods, UpdateSubresource by one update method; CreateSwapChain, CreateInputLayout one call each;
//   every shader the game makes goes through one factory that is handed the device's create method; SetFullscreenState
//   only in the renderer's method 50h. Present is in the renderer's present method (gfx.h).
// - The game's own record of what it bound: context object +1Ch the D3D pixel shader, +10h the D3D vertex shader, +6Ch
//   the depth-stencil object (D3D state +3Ch), +1244h the viewport it set (six floats), +125Ch "the viewport at +1244h is
//   D3D's"; target objects hold their D3D view at +20h, depth objects at +24h; renderer +1BBDh the V-Sync byte.
//@ ad_c_dtor     0x1487A80 0x31    the context object's destructor: mov dword ptr [esi], <its function table> (imm32 at +8)
//@ ad_set_vp     0x149FB90 0x11D   context slot 98h: +1244h = the viewport; at +0x104 mov ecx,[eax]; call [ecx+0B0h] (RSSetViewports)
//@ ad_get_vp     0x149AA20 0xFB    context slot 9Ch: answers from +1244h when +125Ch is set, else asks D3D first
//@ ad_set_rt     0x148A540 0x103   context slot 80h, thiscall (n, targets, n uav, uavs, depth) ret 14h: always calls D3D
//@ ad_set_ds     0x148A490 0x4F    context slot 7Ch, thiscall (state object, stencil ref) ret 8: +6Ch = the object
//@ ad_ps_cb      0x148A780 0x61    context slot 58h: at +0x4E mov edx,[ecx]; push ecx; call [edx+40h] (PSSetConstantBuffers)
//@ ad_ps_samp    0x148AA00 0x59    context slot 54h: at +0x44 mov edx,[ecx]; push ecx; call [edx+28h] (PSSetSamplers)
//@ ad_ps_set     0x148AB30 0x4F    context: the pixel shader's setter: +18h the game's object, +1Ch its D3D shader (object +74h)
//@ ad_vs_set     0x148B970 0x35    context: the vertex shader's setter: +0Ch the game's object, +10h its D3D shader (object +74h)
//@ ad_map        0x148A370 0x83    thiscall (resource, sub, type, &data, &row pitch, &depth pitch, flags) ret 1Ch, al = mapped
//@ ad_locks      0x149B7E0 0x158   three lock methods: call ad_map at +0x33, +0x9C, +0xFC, +0x153
//@ ad_unlocks    0x14A02A0 0xBB    the four unlock methods: mov ecx,[eax]; call [ecx+3Ch] (Unmap) at +0x1E, +0x50, +0x80, +0xAE
//@ ad_update     0x14A0910 0x36    the update method: at +0x29 mov ecx,[eax]; push edx; push eax; call [ecx+0C0h] (UpdateSubresource)
//@ ad_shader     0x1485160 0x148   the shader factory: at +0x33 push edi; call [esp+3Ch] = the device's create method (dev, code, len, 0, &out)
//@ ad_layout     0x1492A30 0x267   CreateInputLayout: at +0x1F8 mov eax,[edx]; mov ecx,[eax+2Ch], then call ecx at +0x219
//@ ad_swapdesc   0x149AF40 0xF1    the game's swap chain: at +0xB4 mov eax,[ecx]; call [eax+28h] (CreateSwapChain)
//@ ad_fullscreen 0x14A0C80 0x9D    renderer slot 50h, thiscall (byte fullscreen) ret 4: at +0x79 mov ecx,[eax]; push eax; call [ecx+28h]
//@ ad_fx         0x1503750 0x6E    the transparent-effects stage: its call at +0x63 (thiscall, 6 args, ret 18h)
#include "addon.h"
#include "gfx.h"
#include "panel.h"
#include "fgb_motion_api.h"
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <stdio.h>
#include "addon.sites.h"
#include "addon.bc.h"

#define AT(p, off, type) (*(type *)((uint8_t *)(p) + (off)))

// ---------------------------------------------------------------------------------------------------------------- state
static int g_state;                  // 0 not started, 1 running, 2 off for the session (no way back: the player restarts)
static int g_motion, g_motion_ok;    // the motion pass is set up; it was this session
static int g_rs;                     // ReShade took the link
static int g_switch;                 // a new helper after this frame's present (technology pick, lost fences)
static wchar_t g_fb[MAX_PATH];       // <game>\FrameBridge
static HWND g_game_wnd, g_hid_wnd;   // the game's window (the helper presents into it), the hidden one
static IDXGISwapChain *g_hid_sc;     // the game's swap chain while it is on the hidden window (the game's own pointer)
static IDXGISwapChain *g_native;     // the real swap chain ReShade named while the game's was made
static BOOL g_fs_wanted;             // the fullscreen state the game asked for (answered, never switched)
static UINT g_w, g_h;                // back buffer size at the start
static DWORD g_tid;                  // the thread of the game's render path: the one that presents
static unsigned g_n;                 // frames (presents) since the install

// settings.txt (Rome II's text, order and defaults: the 2.4.1 add-on's; notes/addon.md section 4)
static const char *const SR_K[6] = {"off", "dlaa", "quality", "balanced", "performance", "ultra_performance"};
static const char *const FG_K[4] = {"off", "2x", "3x", "4x"};
static const char *const MV_K[2] = {"camera_only", "per_object"};
static const char *const CAP_K[5] = {"off", "auto", "60", "90", "120"};
static const unsigned CAP_FPS[5] = {0, 0, 60, 90, 120};
static const char *const PRESET_K[5] = {"default", "j", "k", "l", "m"};
static const unsigned PRESET_NGX[5] = {0, 10, 11, 12, 13};
static const char *const SHARP_K[4] = {"off", "low", "medium", "high"};
static const float SHARP_CON[4] = {0, 0.42f, 0.66f, 0.87f};
static const char *const VSYNC_K[2] = {"off", "on"};
static const char *const FPS_K[5] = {"off", "top_left", "top_right", "bottom_left", "bottom_right"};
static const char *const KEY_K[18] = {"f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12", "insert", "delete", "home", "end", "pause", "page_up"};
static const int KEY_VK[18] = {VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12, VK_INSERT, VK_DELETE, VK_HOME, VK_END, VK_PAUSE, VK_PRIOR};
static const wchar_t *const KEY_NAME[18] = {L"F1", L"F2", L"F3", L"F4", L"F5", L"F6", L"F7", L"F8", L"F9", L"F10", L"F11", L"F12", L"Insert", L"Delete", L"Home", L"End", L"Pause", L"Page Up"};
static const char *const TECH_K[4] = {"auto", "fsr", "dlss", "mixed"};
static const unsigned TECH_FGB[4] = {1, 2, 1, 3};   // what the helper is told: dlss is handed over as auto
static struct { int sr, fg, mv, cap, preset, sharp, vsync, fps, key, tech; } S = {2, 1, 1, 1, 0, 1, 1, 0, 7, 0};
static unsigned g_refresh, g_cap_fps;

// the glue (notes/addon.md section 3)
static UINT g_rw, g_rh;              // render size (= the screen with SR off or DLAA)
static float g_jx, g_jy;
static int g_jit_on;                 // this frame is scaled / jittered and the HUD-less point has not come yet
static int g_frame_scaled;           // the same, for the whole frame (the export, the mip bias)
static int g_jit_cur, g_jit_drawn;   // the viewport applied now is jittered; this frame has drawn with one
static int g_scene_last;             // the previous frame had a HUD-less point
static unsigned g_hud_frame = ~0u, g_vp_frame = ~0u, g_scene_frame = ~0u;
static float g_vp[16];               // this frame's main-view view-projection
static ID3D11Resource *g_bb;         // this frame's back buffer (compared, not held)
// what the game bound last (at its target change): render target 0, the depth
static struct view { void *view; ID3D11Resource *res; UINT w, h, samples; } g_tv[2];
static UINT g_rt_w, g_rt_h;          // the bound target's size: render target 0, else the depth
static int g_lv_bb, g_lv_scene;      // render target 0 is the back buffer; the scene depth is bound
static unsigned g_lv_draws;          // draws since the last target change
static int g_rt_overlay;             // the bound target is the ocean's: 1 an overlay (full size), 2 the reflection (bottom-left)
static int g_dss_depth = 1;
static ID3D11Resource *g_scene_depth;           // the scene depth (one reference)
static ID3D11DepthStencilView *g_scene_dsv;     // our own writable view of it (the depth restore below native size)
static unsigned g_msaa;              // scene-sized MSAA depths seen (logged once)

static uintptr_t(__thiscall *g_set_rt)(uint8_t *, UINT, void **, UINT, void **, void *);
static uint8_t(__thiscall *g_set_ds)(uint8_t *, void *, uint8_t);
static uint8_t(__thiscall *g_get_vp)(uint8_t *, void *);
static uint8_t(__thiscall *g_map)(uint8_t *, ID3D11Resource *, UINT, D3D11_MAP, void **, UINT *, UINT *, UINT);
static uintptr_t(__thiscall *g_fx)(void *, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
static uintptr_t(__thiscall *g_present)(uint8_t *, uintptr_t, uintptr_t);
static void(__thiscall *g_draw)(uint8_t *, UINT, UINT);
static void(__thiscall *g_drawi)(uint8_t *, UINT, UINT, INT, UINT);
static void(__thiscall *g_drawii)(uint8_t *, UINT, UINT, UINT, INT, UINT);
static void(__thiscall *g_drawn)(uint8_t *, UINT, UINT, UINT, UINT);

static int render_thread(void) { return GetCurrentThreadId() == g_tid; }
static int running(void) { return g_state == 1 && render_thread(); }
static int scaled(void) { return g_rw != g_w || g_rh != g_h; }

// ------------------------------------------------------------------------------------------------------------- settings
static int value(const char *text, const char *key, const char *const *names, int n, int fallback) {
    const char *v = strstr(text, key);
    if (!v) return fallback;
    v += strlen(key);
    for (int i = n; i-- > 0;) {   // a value counts up to the line end
        size_t l = strlen(names[i]);
        if (!strncmp(v, names[i], l) && (!v[l] || strchr("\r\n \t", v[l]))) return i;
    }
    return fallback;
}
static int file_text(const wchar_t *name, char *text, DWORD cap) {   // up to cap - 1 bytes; 0: no such file
    wchar_t p[MAX_PATH];
    DWORD got = 0;
    _snwprintf(p, MAX_PATH, L"%ls\\%ls", g_fb, name);
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    memset(text, 0, cap);
    if (f == INVALID_HANDLE_VALUE) return 0;
    ReadFile(f, text, cap - 1, &got, NULL);
    CloseHandle(f);
    return 1;
}
static void settings_save(void) {   // CRLF: the 2.4.1 add-on wrote it in text mode
    char t[3000];
    wchar_t p[MAX_PATH];
    DWORD n = (DWORD)_snprintf(t, sizeof t,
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
        "# technology: auto, dlss, mixed, fsr (auto: NVIDIA DLSS where your GPU has it, AMD FSR for the rest; mixed: DLSS "
        "upscaling + AMD FSR frame generation; fsr: AMD FSR for both)\r\n"
        "# panel_key: the key that opens this panel in game: f1 ... f12, insert, delete, home, end, pause, page_up (default f8)\r\n"
        "# addon: on, off (off: the add-on does nothing at all from the next game start; set on again to use it)\r\n"
        "super_resolution=%s\r\nframe_generation=%s\r\nmotion_vectors=%s\r\nframe_cap=%s\r\ndlss_preset=%s\r\nsharpness=%s\r\nvsync=%s\r\n"
        "fps_counter=%s\r\npanel_key=%s\r\ntechnology=%s\r\naddon=on\r\nversion=3\r\n",
        SR_K[S.sr], FG_K[S.fg], MV_K[S.mv], CAP_K[S.cap], PRESET_K[S.preset], SHARP_K[S.sharp], VSYNC_K[S.vsync], FPS_K[S.fps], KEY_K[S.key], TECH_K[S.tech]);
    _snwprintf(p, MAX_PATH, L"%ls\\settings.txt", g_fb);
    HANDLE f = CreateFileW(p, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD w = 0;
    if (f == INVALID_HANDLE_VALUE || !WriteFile(f, t, n, &w, NULL) || w != n) say("DLSS settings: %ls not writable - choices not saved", p);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}

// ------------------------------------------------------------------------------------------------------------ the panel
static void show(void) {
    unsigned srb = fgb_sr_backend(), fgb = fgb_fg_backend();
    struct panel_state s = {
        .sr = S.sr, .fg = S.fg, .motion = g_motion_ok || !g_state ? S.mv : -1, .cap = S.cap, .cap_fps = g_cap_fps, .preset = S.preset,
        .presets_ok = fgb_helper_has_presets(), .sharp = S.sharp, .vsync = S.vsync, .vsync_ok = fgb_helper_has_vsync(),
        .vsync_driver = fgb_driver_vsync() >= 2 ? fgb_driver_vsync() : 0, .fps_corner = S.fps,
        .sr_amd = S.tech == 1 || (S.tech == 0 && srb == 2), .fg_amd = S.tech == 1 || S.tech == 3 || (S.tech == 0 && fgb == 2)};
    panel_state(&s);
}
// render size per mode: off and DLAA the screen, then Quality 2/3, Balanced 0.58, Performance 1/2, Ultra Performance
// 1/3 of each side, rounded down to even
static void sr_set(int mode) {
    static const float scale[6] = {1, 1, 2.0f / 3, 0.58f, 0.5f, 1.0f / 3};
    S.sr = mode;
    g_rw = (UINT)(g_w * scale[mode]) & ~1u;
    g_rh = (UINT)(g_h * scale[mode]) & ~1u;
    fgb_set_sr(mode != 0, g_rw, g_rh);
}
// The frame cap on rendered frames, through the helper's limiter. Auto: with frame generation on and the screen's rate
// known, that rate / the frames shown per rendered one; else none. No G-Sync margin: the helper presents from another
// process (DLSS_LOG 50).
static void cap_apply(void) {
    unsigned per = (unsigned)S.fg + 1;
    g_cap_fps = S.cap == 1 ? (S.fg && g_refresh ? g_refresh / per : 0) : CAP_FPS[S.cap];
    fgb_set_frame_limit(g_cap_fps ? (1000000 + g_cap_fps * per - 1) / (g_cap_fps * per) : 0);   // microseconds per shown frame, rounded up
    if (g_cap_fps) say("frame cap %s: %u rendered fps, %u shown (screen %u Hz, frame generation %ux)", CAP_K[S.cap], g_cap_fps, g_cap_fps * per, g_refresh, per);
    else say("frame cap %s: none%s", CAP_K[S.cap], S.cap == 1 ? (g_refresh ? " (frame generation off)" : " (screen rate unknown)") : "");
}
static void p_sr(int mode) {
    static const char *const names[6] = {"off", "DLAA", "Quality", "Balanced", "Performance", "Ultra Performance"};
    sr_set(mode >= 0 && mode < 6 ? mode : 0);
    say("F11 panel: super resolution %s, render %ux%u", names[S.sr], g_rw, g_rh);
    settings_save();
}
static void p_fg(int n) {
    S.fg = n >= 0 && n < 4 ? n : 0;
    fgb_set_fg((unsigned)S.fg);
    say("F11 panel: frame generation %s", FG_K[S.fg]);
    cap_apply();   // Auto and the fixed caps depend on the frames shown per rendered one
    show();
    settings_save();
}
static void p_motion(int on) {
    S.mv = on != 0;
    if (g_motion) fgm_set_enabled(S.mv);
    say("F11 panel: per-object motion %s", S.mv ? "on" : "off");
    settings_save();
}
static void p_cap(int c) { S.cap = c >= 0 && c < 5 ? c : 1; cap_apply(); show(); settings_save(); }
static void p_preset(int c) {
    S.preset = c >= 0 && c < 5 ? c : 0;
    fgb_set_preset(PRESET_NGX[S.preset]);
    say("F11 panel: DLSS preset %s", PRESET_K[S.preset]);
    settings_save();
}
static void p_sharp(int c) {
    S.sharp = c >= 0 && c < 4 ? c : 1;
    fgb_set_sharpness(SHARP_CON[S.sharp]);
    say("F11 panel: sharpness %s", SHARP_K[S.sharp]);
    settings_save();
}
static void p_vsync(int on) {
    S.vsync = on != 0;
    fgb_set_vsync(S.vsync);
    say("F11 panel: V-Sync %s", VSYNC_K[S.vsync]);
    settings_save();
}
static void p_fps(int corner) {
    S.fps = corner >= 0 && corner < 5 ? corner : 0;
    say("F11 panel: frame-rate counter %s", FPS_K[S.fps]);
    settings_save();
}
static void p_tech(int sr_amd, int fg_amd) {   // a helper that can be replaced switches now (Attila AGENT_LOG 166), else from the next start
    S.tech = sr_amd ? 1 : fg_amd ? 3 : 2;
    g_switch = g_state == 1 && fgb_can_restart();
    say("F11 panel: technology %s (%s)", TECH_K[S.tech], g_switch ? "switching now" : "from the next game start");
    settings_save();
}
static unsigned p_rw(void) { return g_rw; }
static unsigned p_rh(void) { return g_rh; }
static const wchar_t *p_gpu(void) { const wchar_t *n = fgb_gpu_name(); return n ? n : L""; }
static const struct panel_addon PANEL = {p_sr, p_fg, p_motion, p_cap, p_preset, p_sharp, p_vsync, p_fps, p_tech, p_rw, p_rh,
                                         fgb_fg_max, fgb_sr_backend, fgb_fg_backend, fgb_gpu_caps, p_gpu};

// ------------------------------------------------------------------------- the shaders the game makes (their RDEF names)
// Per pixel shader, what the per-draw fixes look for, set when the game makes it (its loader threads too) and found at a
// draw from the shader the context object says is bound (+1Ch): asking D3D at every draw cost 70-80 ns a draw (0.46 ms
// a frame in a 5700-draw naval battle, DLSS_LOG). A shader made at a freed one's address overwrites its entry.
enum { PSF_WATER = 1, PSF_TM = 2, PSF_CAM = 4, PSF_SSR = 8 };
struct psinfo { void *volatile ps; uint32_t slots, rslots, tmcb; uint8_t f, camslot, pt; };
struct vsinfo { void *volatile vs; uint8_t ocean; };
enum { NPS = 2048, NVS = 4096 };
static struct psinfo *g_ps;          // allocated at install
static struct vsinfo *g_vs;

static int bc_has(const void *bc, SIZE_T len, const char *s) {   // the bytecode names s (its RDEF: cbuffers, variables)
    SIZE_T n = strlen(s);
    for (SIZE_T k = 0; k + n <= len; k++)
        if (!memcmp((const char *)bc + k, s, n)) return 1;
    return 0;
}
static const uint8_t *dxbc_chunk(const void *bc, SIZE_T len, const char *tag, uint32_t *n) {   // a chunk of a DXBC container
    const uint8_t *b = bc;
    uint32_t nc, off, sz;
    if (len < 32 || memcmp(b, "DXBC", 4)) return NULL;
    memcpy(&nc, b + 28, 4);
    for (uint32_t i = 0; i < nc && 32 + 4 * i + 4 <= len; i++) {
        memcpy(&off, b + 32 + 4 * i, 4);
        if (off > len - 8 || memcmp(b + off, tag, 4)) continue;
        memcpy(&sz, b + off + 4, 4);
        if (sz > len - off - 8) return NULL;
        *n = sz;
        return b + off + 8;
    }
    return NULL;
}
static uint32_t rdef_slots(const void *bc, SIZE_T len, const char *name, uint32_t type) {   // slots of the bindings of a type (2 texture,
    uint32_t rlen, nb, bo, slots = 0;                                                       // 0 cbuffer) whose name has *name*
    const uint8_t *r = dxbc_chunk(bc, len, "RDEF", &rlen);
    if (!r || rlen < 16) return 0;
    memcpy(&nb, r + 8, 4);
    memcpy(&bo, r + 12, 4);
    for (uint32_t j = 0; j < nb && bo + 32 * j + 32 <= rlen; j++) {
        uint32_t e[8];
        memcpy(e, r + bo + 32 * j, 32);   // name, type, return type, dimension, samples, bind point, count, flags
        if (e[1] != type || e[5] >= 32 || e[0] >= rlen) continue;
        const char *nm = (const char *)r + e[0];
        if (memchr(nm, 0, rlen - e[0]) && strstr(nm, name)) slots |= 1u << e[5];
    }
    return slots;
}
static int program_type(const void *bc, SIZE_T len) {   // the shader's kind from its code chunk: 0 pixel, 1 vertex, -1 not known
    uint32_t n, tok;
    const uint8_t *s = dxbc_chunk(bc, len, "SHEX", &n);
    if (!s) s = dxbc_chunk(bc, len, "SHDR", &n);
    if (!s || n < 4) return -1;
    memcpy(&tok, s, 4);
    return (int)(tok >> 16);
}
static unsigned long long shader_sum(const void *bc, SIZE_T len) {   // the DXBC checksum (bytes 4..11), else FNV-1a 64 (the motion pass's identity)
    unsigned long long h = 1469598103934665603ull;
    if (len >= 20 && !memcmp(bc, "DXBC", 4)) return memcpy(&h, (const char *)bc + 4, 8), h;
    for (SIZE_T i = 0; i < len; i++) h = (h ^ ((const uint8_t *)bc)[i]) * 1099511628211ull;
    return h;
}
static struct psinfo *ps_find(const void *ps, int add) {
    for (unsigned h = ((unsigned)(uintptr_t)ps >> 4) & (NPS - 1), k = 0; g_ps && ps && k < NPS; h = (h + 1) & (NPS - 1), k++) {
        if (g_ps[h].ps == ps) return &g_ps[h];
        if (!g_ps[h].ps) {
            if (!add) return NULL;
            if (!InterlockedCompareExchangePointer((void *volatile *)&g_ps[h].ps, (void *)ps, NULL)) return &g_ps[h];
            if (g_ps[h].ps == ps) return &g_ps[h];
        }
    }
    return NULL;   // shortcut: 2048 at most (the packs hold 1320 dx11 pixel shaders, DLSS_LOG), the rest skip the fixes
}
static void ps_made(const void *ps, const void *bc, SIZE_T len) {   // the RDEF names of the 2.4.1 add-on's per-draw fixes
    uint32_t slots = rdef_slots(bc, len, "colour_overlay_texture", 2);
    uint32_t rslots = rdef_slots(bc, len, "reflection_texture", 2) | rdef_slots(bc, len, "s_terrain_reflection", 2);
    uint32_t tmcb = bc_has(bc, len, "g_render_target_recip_size") ? rdef_slots(bc, len, "render_target_dims_buffer", 0) : 0;
    uint32_t cams = rdef_slots(bc, len, "camera_VS_PS", 0);
    int ssr = bc_has(bc, len, "screen_space_refl_params"), cam = cams && !(cams & 1);
    uint8_t f = (slots | rslots ? PSF_WATER : 0) | (tmcb ? PSF_TM : 0) | (cam ? PSF_CAM : 0) | (ssr ? PSF_SSR : 0);
    struct psinfo *e = ps_find(ps, f != 0);
    if (!e) return;
    uint8_t sl = 0;
    while (cam && !(cams >> sl & 1)) sl++;
    e->slots = slots, e->rslots = rslots, e->tmcb = tmcb, e->camslot = sl, e->pt = cam && bc_has(bc, len, "g_page_touch_constants");
    e->f = f;
}
static void vs_made(const void *vs, const void *bc, SIZE_T len) {   // the ocean's vertex shader (g_swell_uv_scale)
    int ocean = bc_has(bc, len, "g_swell_uv_scale");
    for (unsigned h = ((unsigned)(uintptr_t)vs >> 4) & (NVS - 1), k = 0; g_vs && vs && k < NVS; h = (h + 1) & (NVS - 1), k++) {
        if (g_vs[h].vs == vs || (!g_vs[h].vs && ocean && !InterlockedCompareExchangePointer((void *volatile *)&g_vs[h].vs, (void *)vs, NULL))) {
            g_vs[h].ocean = (uint8_t)ocean;
            return;
        }
        if (!g_vs[h].vs) return;
    }
}
static int vs_ocean(const void *vs) {
    for (unsigned h = ((unsigned)(uintptr_t)vs >> 4) & (NVS - 1), k = 0; g_vs && vs && k < NVS && g_vs[h].vs; h = (h + 1) & (NVS - 1), k++)
        if (g_vs[h].vs == vs) return g_vs[h].ocean;
    return 0;
}
typedef HRESULT(__stdcall *make_fn)(ID3D11Device *, const void *, SIZE_T, ID3D11ClassLinkage *, void **);
// in place of the factory's call of the device's create method (the stub below puts the method first)
HRESULT __stdcall addon_shader_made(make_fn make, ID3D11Device *dev, const void *bc, SIZE_T len, ID3D11ClassLinkage *cl, void **out) {
    HRESULT hr = make(dev, bc, len, cl, out);
    if (SUCCEEDED(hr) && out && *out && bc) {
        int t = program_type(bc, len);
        if (t == 0) ps_made(*out, bc, len);
        else if (t == 1) vs_made(*out, bc, len);
    }
    return hr;
}
// the factory's `push edi; call [esp+3Ch]` (5 bytes) becomes a call of this: the device pushed as the game did, the
// method from the game's own argument, then addon_shader_made (stdcall, 6 arguments: it removes the 5 the method would)
__asm__(".text\n .globl _addon_shader_stub\n_addon_shader_stub:\n"
        " popl %ecx\n"
        " pushl %edi\n"
        " pushl 0x3C(%esp)\n"
        " pushl %ecx\n"
        " jmp _addon_shader_made@24\n");
void addon_shader_stub(void);

// the game's input layouts, every one from the device's creation on (the motion pass records them before its own start,
// as 2.4.1: the game makes most of them while loading, before its swap chain)
static HRESULT __stdcall my_cil(ID3D11Device *d, const D3D11_INPUT_ELEMENT_DESC *e, UINT n, const void *bc, SIZE_T len, ID3D11InputLayout **out) {
    HRESULT hr = ID3D11Device_CreateInputLayout(d, e, n, bc, len, out);
    if (SUCCEEDED(hr) && out && *out && bc) fgm_layout_created(*out, e, n, shader_sum(bc, len));
    return hr;
}

// -------------------------------------------------------------------------------------- the glue: viewports (section 3)
// Rome II's shader camera is built from position / look-at / FOV (as Attila's), so the jitter is a viewport offset, and
// below native size every whole viewport of a target of the screen's size or a power-of-two part of it shrinks by the
// render scale: the scene lands in the top-left render_w x render_h of each such target (the ocean's reflection in the
// bottom-left; its overlays stay full size).
static D3D11_VIEWPORT g_avp;         // what D3D holds now (set by the game's call through us, or by us)

static int screen_part(UINT tw, UINT th) {   // tw x th = screen / k, k = 1, 2, 4, 8
    for (UINT k = 1; k <= 8; k *= 2)
        if (g_w % k == 0 && g_h % k == 0 && tw == g_w / k && th == g_h / k) return (int)k;
    return 0;
}
static void ps_cb_apply(void);
static void jit_frame_end(void);
static unsigned g_novres;            // ocean textures learned (below)
static D3D11_VIEWPORT vp_want(const D3D11_VIEWPORT *game) {
    D3D11_VIEWPORT v = *game;
    int k = g_jit_on && g_rt_overlay != 1 ? screen_part(g_rt_w, g_rt_h) : 0;
    int jitter = g_jit_on && g_lv_scene && g_dss_depth && k == 1;
    g_jit_cur = jitter && (g_jx || g_jy);
    if (!k || v.TopLeftX != 0 || v.TopLeftY != 0 || v.Width != (float)g_rt_w || v.Height != (float)g_rt_h) return v;
    if (scaled()) {
        v.Width = (float)g_rw / k, v.Height = (float)g_rh / k;
        if (g_rt_overlay == 2) v.TopLeftY = (float)g_rt_h - v.Height;   // the reflection: bottom-left
    }
    if (jitter) v.TopLeftX += g_jx, v.TopLeftY += g_jy;
    return v;
}
static void jit_apply(int force) {   // the game's viewport (context object +1244h, when it has set one), as it should be now
    uint8_t *c = gfx_ctx();
    if (!c || !AT(c, 0x125C, uint8_t)) { ps_cb_apply(); return; }
    D3D11_VIEWPORT v = vp_want(&AT(c, 0x1244, D3D11_VIEWPORT));
    ps_cb_apply();
    if (!force && !memcmp(&v, &g_avp, sizeof v)) return;
    ID3D11DeviceContext_RSSetViewports(gfx_context(), 1, &v);
    g_avp = v;
}
// in place of the game's one RSSetViewports call (context slot 98h): v is the context object's +1244h (+125Ch is set
// only after it)
static void __stdcall my_rsvp(ID3D11DeviceContext *c, UINT n, const D3D11_VIEWPORT *v) {
    if (n != 1 || !v || !running()) { ID3D11DeviceContext_RSSetViewports(c, n, v); if (n == 1 && v) g_avp = *v; return; }
    D3D11_VIEWPORT w = vp_want(v);
    ps_cb_apply();
    ID3D11DeviceContext_RSSetViewports(c, 1, &w);
    g_avp = w;
}
// context slot 9Ch: with +125Ch clear the game would read D3D's viewport into +1244h, and D3D's may be ours: it reads its own
static uint8_t __thiscall my_get_vp(uint8_t *c, void *out) {
    if (!AT(c, 0x125C, uint8_t) && memcmp(&g_avp, &AT(c, 0x1244, D3D11_VIEWPORT), sizeof g_avp)) AT(c, 0x125C, uint8_t) = 1;
    return g_get_vp(c, out);
}

// ----------------------------------------------------------------------------- the pixel shaders' camera (DLSS_LOG 45)
// The game's lighting, decal, SSAO, fog and water shaders turn SV_Position into ndc with the SCREEN's size and then use
// camera_VS_PS (pixel constant buffer 0). While the scene is scaled or jittered pixel shaders get a patched copy of the
// block whose matrices see the full-size target as the screen, with the jitter in it (lighting and shadows see geometry
// where the jittered viewport drew it); vertex shaders keep the game's. A second copy, `bl`, is for the bottom-left
// corner (the ocean's reflection, not jittered).
static void cam_patch(float *f, UINT rw, UINT rh, int bottom, float jx, float jy) {
    float sx = (float)g_w / rw, sy = (float)g_h / rh;
    float ox = sx - 1 - 2 * jx / rw, oy = (bottom ? sy - 1 : 1 - sy) + 2 * jy / rh;
    for (int m = 0; m < 2; m++) {   // inverse_projection (float 68), inv_view_projection (84): rows r_i -> r_i * S
        float *r = f + (m ? 84 : 68);
        for (int i = 0; i < 4; i++, r += 4) r[3] += r[0] * ox + r[1] * oy, r[0] *= sx, r[1] *= sy;
    }
    for (int m = 0; m < 2; m++) {   // projection (20), view_projection (36): rows x, y -> S^-1 * M
        float *x = f + (m ? 36 : 20), *y = x + 4, *w4 = x + 12;
        for (int j = 0; j < 4; j++) x[j] = (x[j] - ox * w4[j]) / sx, y[j] = (y[j] - oy * w4[j]) / sy;
    }
}
// One entry per game buffer (a reference held: a freed address must not come back as another one); shortcut: 8 camera
// buffers at most (Rome II uses 1), no reuse, as the 2.4.1 add-on.
static struct cam { ID3D11Buffer *game, *ours, *bl; UINT size; int valid, bl_valid; } g_cam[8];
static unsigned g_ncam;
static ID3D11Buffer *g_ps0, *g_ps0_bound;   // the game's pixel constant buffer 0 (one reference), what D3D holds in slot 0
static ID3D11Resource *g_cam_res;           // the camera buffer mapped now, and its memory
static void *g_cam_ptr;

static int is_cam_buffer(ID3D11Resource *r) {   // constant buffers of 544..576 bytes (camera_VS_PS uses 548)
    D3D11_RESOURCE_DIMENSION dim;
    D3D11_BUFFER_DESC d;
    ID3D11Resource_GetType(r, &dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return 0;
    ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &d);
    return (d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) && d.ByteWidth >= 544 && d.ByteWidth <= 576;
}
static struct cam *cam_find(ID3D11Resource *r, int add) {   // r is a camera buffer when add is set
    for (unsigned i = 0; i < g_ncam; i++)
        if ((ID3D11Resource *)g_cam[i].game == r) return &g_cam[i];
    if (!add || g_ncam == 8) return NULL;
    D3D11_BUFFER_DESC d;
    ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &d);
    struct cam *e = &g_cam[g_ncam];
    D3D11_BUFFER_DESC od = {d.ByteWidth, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (FAILED(ID3D11Device_CreateBuffer(gfx_device(), &od, NULL, &e->ours))) return e->ours = NULL, NULL;
    ID3D11Resource_AddRef(r);
    e->game = (ID3D11Buffer *)r, e->size = d.ByteWidth, e->valid = e->bl_valid = 0, e->bl = NULL;
    g_ncam++;
    return e;
}
static void cam_write(ID3D11Resource *r, const void *src) {   // every camera block write while below native size or jittered
    if (!scaled() && !g_jx && !g_jy) return;
    struct cam *e = cam_find(r, 1);
    if (!e) return;
    float f[144];
    ID3D11DeviceContext *c = gfx_context();
    memcpy(f, src, e->size < sizeof f ? e->size : sizeof f);
    cam_patch(f, g_rw, g_rh, 0, g_jx, g_jy);
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)e->ours, 0, NULL, f, 0, 0);
    e->valid = 1;
    if (!g_novres) return;   // no ocean seen: no reflection to draw
    D3D11_BUFFER_DESC od = {e->size, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (!e->bl && FAILED(ID3D11Device_CreateBuffer(gfx_device(), &od, NULL, &e->bl))) { e->bl = NULL; return; }
    memcpy(f, src, e->size < sizeof f ? e->size : sizeof f);
    cam_patch(f, g_rw, g_rh, 1, 0, 0);   // the reflection pass is not jittered
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)e->bl, 0, NULL, f, 0, 0);
    e->bl_valid = 1;
}
// below native size the copy from the frame start; at DLAA from the frame's first jittered draw (passes before the scene
// keep the game's camera)
static void ps_cb_apply(void) {
    struct cam *e = g_ps0 && g_jit_on && g_rt_overlay != 1 && (scaled() || ((g_jx || g_jy) && g_jit_drawn)) && screen_part(g_rt_w, g_rt_h)
                        ? cam_find((ID3D11Resource *)g_ps0, 0) : NULL;
    ID3D11Buffer *want = !e ? g_ps0 : g_rt_overlay == 2 ? (scaled() && e->bl_valid ? e->bl : g_ps0) : e->valid ? e->ours : g_ps0;
    if (want != g_ps0_bound) ID3D11DeviceContext_PSSetConstantBuffers(gfx_context(), 0, 1, &want), g_ps0_bound = want;
}
// in place of the game's one PSSetConstantBuffers call (context slot 58h)
static void __stdcall my_pscb(ID3D11DeviceContext *c, UINT start, UINT n, ID3D11Buffer *const *b) {
    if (start || !n || !b || n > 14 || !running()) { ID3D11DeviceContext_PSSetConstantBuffers(c, start, n, b); return; }
    ID3D11Buffer *v[14], *g = b[0];
    for (unsigned i = 0; i < g_ncam; i++)
        if (g && (g == g_cam[i].ours || g == g_cam[i].bl)) g = g_cam[i].game;   // our copy, read back by someone saving state: it stands for the game's
    memcpy(v, b, n * sizeof *v);
    v[0] = g;
    if (g != g_ps0) {
        if (g) ID3D11Buffer_AddRef(g);
        if (g_ps0) ID3D11Buffer_Release(g_ps0);
        g_ps0 = g;
    }
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, n, v);
    g_ps0_bound = g;
    ps_cb_apply();
}

// ------------------------------------------------------------- texture mip bias below native size (DLSS_LOG 45, 46)
// bias = log2(render width / screen width) on material samplers (not comparison / min-max, and anisotropic or wrapping
// in U), only while the scaled scene is drawn into a screen-part target before the HUD-less point: never in shadow maps.
static struct { ID3D11SamplerState *game, *ours; } g_lod[512];   // open addressing by the game's sampler; each held (one reference)
static unsigned g_nlod;
static float g_lod_bias;
static float log2_of(float x) {   // shortcut: x87's fyl2x (exact to the float); the C library's log2f is not linked
    float r;
    __asm__("fld1\n fxch\n fyl2x" : "=t"(r) : "0"(x));
    return r;
}
static void lod_clear(void) {
    for (int i = 0; i < 512; i++) {
        if (g_lod[i].game) ID3D11SamplerState_Release(g_lod[i].game);
        if (g_lod[i].ours) ID3D11SamplerState_Release(g_lod[i].ours);
        g_lod[i].game = g_lod[i].ours = NULL;
    }
    g_nlod = 0;
}
static ID3D11SamplerState *lod_sampler(ID3D11SamplerState *s, float bias) {
    if (!s) return s;
    if (bias != g_lod_bias) lod_clear(), g_lod_bias = bias;   // a new render size: new copies
    unsigned i = ((unsigned)(uintptr_t)s >> 4) * 2654435761u >> 23;
    for (; g_lod[i].game; i = (i + 1) & 511) {
        if (g_lod[i].game == s) return g_lod[i].ours ? g_lod[i].ours : s;
        if (g_lod[i].ours == s) return s;   // our copy, read back and set again by someone saving state
    }
    if (g_nlod >= 256) return s;   // shortcut: 256 game samplers at most (as the 2.4.1 table), the rest keep their bias
    D3D11_SAMPLER_DESC d;
    ID3D11SamplerState *o = NULL;
    ID3D11SamplerState_GetDesc(s, &d);
    if (d.Filter < D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT && (d.Filter == D3D11_FILTER_ANISOTROPIC || d.AddressU == D3D11_TEXTURE_ADDRESS_WRAP)) {
        d.MipLODBias = d.MipLODBias + bias < -16.0f ? -16.0f : d.MipLODBias + bias;
        if (FAILED(ID3D11Device_CreateSamplerState(gfx_device(), &d, &o))) o = NULL;
    }
    ID3D11SamplerState_AddRef(s);
    g_lod[i].game = s, g_lod[i].ours = o, g_nlod++;
    return o ? o : s;
}
static ID3D11SamplerState *lod_game(ID3D11SamplerState *s) {   // ours -> the game's
    for (int i = 0; s && i < 512; i++)
        if (g_lod[i].ours == s) return g_lod[i].game;
    return s;
}
static int lod_active(void) { return g_state == 1 && g_frame_scaled && g_hud_frame != g_n && g_rw < g_w && screen_part(g_rt_w, g_rt_h); }
static float lod_bias(void) { return log2_of((float)g_rw / g_w); }
// in place of the game's one PSSetSamplers call (context slot 54h)
static void __stdcall my_pssamp(ID3D11DeviceContext *c, UINT start, UINT n, ID3D11SamplerState *const *s) {
    if (!s || !n || n > 16 || !render_thread() || !lod_active()) { ID3D11DeviceContext_PSSetSamplers(c, start, n, s); return; }
    ID3D11SamplerState *b[16];
    float bias = lod_bias();
    for (UINT i = 0; i < n; i++) b[i] = lod_sampler(s[i], bias);
    ID3D11DeviceContext_PSSetSamplers(c, start, n, b);
}
// The game does not set a sampler again when its cache says the slot holds it (context object +74h): every slot is
// fixed whenever the biased state starts or ends: the game's -> copies going in, copies -> the game's going out.
static void lod_slots(void) {
    static int active;
    int now = lod_active();
    if (now == active || (!now && !g_nlod)) { active = now; return; }
    active = now;
    ID3D11DeviceContext *c = gfx_context();
    ID3D11SamplerState *s[16], *b[16];
    int changed = 0;
    float bias = now ? lod_bias() : 0;
    ID3D11DeviceContext_PSGetSamplers(c, 0, 16, s);
    for (int i = 0; i < 16; i++) changed |= (b[i] = now ? lod_sampler(s[i], bias) : lod_game(s[i])) != s[i];
    if (changed) ID3D11DeviceContext_PSSetSamplers(c, 0, 16, b);
    for (int i = 0; i < 16; i++)
        if (s[i]) ID3D11SamplerState_Release(s[i]);
}

// --------------------------------------------------------------------------- the ocean's overlays and reflection (st:4)
// Naval battles: before the main view the game draws the wake foam and the selection capsules into two screen-sized
// targets without depth, which only the ocean's pixel shaders read (colour_overlay_texture) at full-screen uv: they stay
// full size (kind 1). The water reflection (reflection_texture, s_terrain_reflection on land water) is read at a flipped
// uv: shrunk into the bottom-left the game's own lookup lands on it (kind 2), until the frame's first ocean draw. The
// textures are learned at the water's draws (their slots from each shader's RDEF); up to 8, each held.
static ID3D11Resource *g_ovres[8];
static int g_ovkind[8];
static unsigned g_ocean_frame = ~0u;
static void overlay_learn(ID3D11DeviceContext *c, const struct psinfo *pi) {
    uint32_t slots = pi ? pi->slots : 0, rslots = pi ? pi->rslots : 0;
    g_ocean_frame = g_n;
    for (UINT s = 0; s < 32 && (slots | rslots) >> s; s++) {
        if (!((slots | rslots) >> s & 1)) continue;
        int kind = slots >> s & 1 ? 1 : 2;
        ID3D11ShaderResourceView *v = NULL;
        ID3D11Resource *r = NULL;
        ID3D11DeviceContext_PSGetShaderResources(c, s, 1, &v);
        if (v) ID3D11ShaderResourceView_GetResource(v, &r), ID3D11ShaderResourceView_Release(v);
        unsigned k = 0;
        while (r && k < g_novres && k < 8 && g_ovres[k] != r) k++;
        if (r && (k == g_novres || k == 8)) {   // new (a new battle makes new ones: the oldest goes)
            unsigned i = g_novres++ % 8;
            if (g_ovres[i]) ID3D11Resource_Release(g_ovres[i]);
            g_ovres[i] = r, g_ovkind[i] = kind;   // the reference is kept: a freed texture's address must not come back as another one
            say("DLSS: water %s texture found (slot t%u) - drawn into %s", kind == 1 ? "overlay" : "reflection", s,
                kind == 1 ? "at full size" : "in the bottom-left corner below native size");
        } else if (r) ID3D11Resource_Release(r);
    }
}

// ------------------------------------------------------------------------------------ the tone mapper's measure (st:5)
// hdr_tone_mapper.hlsl's first step reads the screen-sized HDR scene into a small target at uv = SV_Position *
// g_render_target_recip_size: the whole texture. Below native size only the render-size corner holds the frame, so for
// that draw its render_target_dims_buffer is swapped for {render / screen / target size}. shortcut: the size is made
// from the bound target (as the uv needs at native size), not read from the game's buffer.
static ID3D11Buffer *g_tm_cb, *g_tm_game;
static int g_tm_slot = -1;
static unsigned g_tm_draws;
static UINT tex_size(ID3D11ShaderResourceView *v, D3D11_TEXTURE2D_DESC *d) {   // 1: a 2D texture (d filled)
    ID3D11Resource *r = NULL;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    memset(d, 0, sizeof *d);
    if (!v) return 0;
    ID3D11ShaderResourceView_GetResource(v, &r);
    if (r) ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, d);
    if (r) ID3D11Resource_Release(r);
    return dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D;
}
static void tm_begin(ID3D11DeviceContext *c, const struct psinfo *pi) {
    if (!g_jit_on || g_hud_frame == g_n || !scaled() || !g_rt_w || !g_rt_h || screen_part(g_rt_w, g_rt_h) || !pi->tmcb) return;
    ID3D11ShaderResourceView *v = NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11DeviceContext_PSGetShaderResources(c, 0, 1, &v);
    tex_size(v, &d);
    if (v) ID3D11ShaderResourceView_Release(v);
    if (d.Width != g_w || d.Height != g_h) return;   // the scene itself, not one of the small steps after it
    UINT slot = 0;
    while (!(pi->tmcb >> slot & 1)) slot++;
    if (slot >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT) return;
    D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (!g_tm_cb && FAILED(ID3D11Device_CreateBuffer(gfx_device(), &bd, NULL, &g_tm_cb))) { g_tm_cb = NULL; return; }
    float k[4] = {(float)g_rw / g_w / g_rt_w, (float)g_rh / g_h / g_rt_h, 0, 0};
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)g_tm_cb, 0, NULL, k, 0, 0);
    ID3D11DeviceContext_PSGetConstantBuffers(c, slot, 1, &g_tm_game);
    ID3D11DeviceContext_PSSetConstantBuffers(c, slot, 1, &g_tm_cb);
    g_tm_slot = (int)slot;
    if (!g_tm_draws++) say("DLSS: the tone mapper measures the render-size corner of the scene (%ux%u of %ux%u)", g_rw, g_rh, g_w, g_h);
}
static void tm_end(ID3D11DeviceContext *c) {   // after that draw: the game's buffer back
    if (g_tm_slot < 0) return;
    ID3D11DeviceContext_PSSetConstantBuffers(c, (UINT)g_tm_slot, 1, &g_tm_game);
    if (g_tm_game) ID3D11Buffer_Release(g_tm_game);
    g_tm_game = NULL, g_tm_slot = -1;
}

// ----------------------------------------------------------------- the water reflection's screen-space pass (st:6)
// Into the reflection (while it is drawn bottom-left) the game draws a quad with a pixel shader that marches through the
// scene depth (t1) and samples the scene copy (t0) at full-screen uv (screen_space_refl_params). Below native size both hold the scene in their top-left
// corner: for that draw it gets copies of just that corner, the colour by CopySubresourceRegion, the depth by a small pass
// of our own (a depth texture cannot be copied in part) in a device context state of its own (the game's state untouched).
static ID3D11DeviceContext1 *g_ctx1;
static ID3DDeviceContextState *g_crop_state;
static ID3D11VertexShader *g_crop_vs;
static ID3D11PixelShader *g_crop_ps;
static ID3D11Texture2D *g_crop[2];   // the corner of the scene copy, of the depth (R32_FLOAT)
static ID3D11ShaderResourceView *g_crop_srv[2];
static ID3D11RenderTargetView *g_crop_rtv;
static ID3D11ShaderResourceView *g_ssr_game[2];   // the game's views, put back after the draw
static int g_ssr_on, g_crop_bad;
static unsigned g_ssr_draws;
static int crop_init(void) {
    ID3D11Device *dev = gfx_device();
    ID3D11Device1 *dev1 = NULL;
    D3D_FEATURE_LEVEL fl = ID3D11Device_GetFeatureLevel(dev);
    UINT sflags = ID3D11Device_GetCreationFlags(dev) & D3D11_CREATE_DEVICE_SINGLETHREADED ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    int ok = SUCCEEDED(ID3D11Device_QueryInterface(dev, &IID_ID3D11Device1, (void **)&dev1)) &&
             SUCCEEDED(ID3D11DeviceContext_QueryInterface(gfx_context(), &IID_ID3D11DeviceContext1, (void **)&g_ctx1)) &&
             SUCCEEDED(ID3D11Device1_CreateDeviceContextState(dev1, sflags, &fl, 1, D3D11_SDK_VERSION, &IID_ID3D11Device, NULL, &g_crop_state)) &&
             SUCCEEDED(ID3D11Device_CreateVertexShader(dev, addon_crop_vs, sizeof addon_crop_vs, NULL, &g_crop_vs)) &&
             SUCCEEDED(ID3D11Device_CreatePixelShader(dev, addon_crop_ps, sizeof addon_crop_ps, NULL, &g_crop_ps));
    if (dev1) ID3D11Device1_Release(dev1);
    if (!ok) say("DLSS: water reflection fix not available (no D3D11.1 state or shaders) - reflections of ships stay off below native size");
    return ok;
}
static ID3D11Texture2D *crop_tex(int i, DXGI_FORMAT res, DXGI_FORMAT view, UINT w, UINT h) {   // the crop i, (re)made at w x h
    D3D11_TEXTURE2D_DESC d;
    if (g_crop[i]) {
        ID3D11Texture2D_GetDesc(g_crop[i], &d);
        if (d.Width == w && d.Height == h && d.Format == res) return g_crop[i];
        ID3D11ShaderResourceView_Release(g_crop_srv[i]), g_crop_srv[i] = NULL;
        if (i) ID3D11RenderTargetView_Release(g_crop_rtv), g_crop_rtv = NULL;
        ID3D11Texture2D_Release(g_crop[i]), g_crop[i] = NULL;
    }
    D3D11_TEXTURE2D_DESC nd = {w, h, 1, 1, res, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | (i ? D3D11_BIND_RENDER_TARGET : 0), 0, 0};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {view, D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = {0, 1}};
    ID3D11Device *dev = gfx_device();
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &nd, NULL, &g_crop[i]))) return g_crop[i] = NULL;
    if (FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)g_crop[i], &sd, &g_crop_srv[i])) ||
        (i && FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)g_crop[i], NULL, &g_crop_rtv)))) {
        if (g_crop_srv[i]) ID3D11ShaderResourceView_Release(g_crop_srv[i]), g_crop_srv[i] = NULL;
        ID3D11Texture2D_Release(g_crop[i]), g_crop[i] = NULL;
    }
    return g_crop[i];
}
static int crop_depth(ID3D11DeviceContext *c, ID3D11ShaderResourceView *src, UINT w, UINT h) {   // the top-left w x h of a depth into g_crop[1]
    if (g_crop_bad || (!g_crop_state && !crop_init())) return g_crop_bad = 1, 0;
    if (!crop_tex(1, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, w, h)) return 0;
    ID3DDeviceContextState *game = NULL;
    ID3D11DeviceContext1_SwapDeviceContextState(g_ctx1, g_crop_state, &game);
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    ID3D11ShaderResourceView *none = NULL;
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g_crop_rtv, NULL);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, g_crop_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, g_crop_ps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &src);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
    ID3D11DeviceContext1_SwapDeviceContextState(g_ctx1, game, NULL);
    if (game) ID3DDeviceContextState_Release(game);
    return 1;
}
static void ssr_begin(ID3D11DeviceContext *c) {   // before each draw into the reflection by the screen-space pass
    if (g_crop_bad || !g_jit_on || !scaled()) return;
    ID3D11Resource *r[2] = {NULL, NULL};
    D3D11_TEXTURE2D_DESC d[2];
    D3D11_SHADER_RESOURCE_VIEW_DESC vd[2];
    int k[2] = {0, 0};
    ID3D11DeviceContext_PSGetShaderResources(c, 0, 2, g_ssr_game);
    for (int i = 0; i < 2 && g_ssr_game[i]; i++) {
        ID3D11ShaderResourceView_GetDesc(g_ssr_game[i], &vd[i]);
        if (tex_size(g_ssr_game[i], &d[i])) k[i] = screen_part(d[i].Width, d[i].Height), ID3D11ShaderResourceView_GetResource(g_ssr_game[i], &r[i]);
    }
    // the corner: the viewport shrink's size (render size / k) of the scene copy and of the depth
    ID3D11Texture2D *t0 = k[0] ? crop_tex(0, d[0].Format, vd[0].Format, (g_rw + k[0] - 1) / k[0], (g_rh + k[0] - 1) / k[0]) : NULL;
    if (t0 && k[1] && d[1].SampleDesc.Count == 1 && crop_depth(c, g_ssr_game[1], (g_rw + k[1] - 1) / k[1], (g_rh + k[1] - 1) / k[1])) {
        D3D11_BOX box = {0, 0, 0, (g_rw + k[0] - 1) / k[0], (g_rh + k[0] - 1) / k[0], 1};
        ID3D11DeviceContext_CopySubresourceRegion(c, (ID3D11Resource *)t0, 0, 0, 0, 0, r[0], 0, &box);
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, g_crop_srv);
        if (!g_ssr_draws++) say("DLSS: water reflection's screen-space pass reads the render-size corner of the scene (%ux%u) and its depth", box.right, box.bottom);
        g_ssr_on = 1;
    }
    for (int i = 0; i < 2; i++)
        if (r[i]) ID3D11Resource_Release(r[i]);
    if (!g_ssr_on)
        for (int i = 0; i < 2; i++)
            if (g_ssr_game[i]) ID3D11ShaderResourceView_Release(g_ssr_game[i]), g_ssr_game[i] = NULL;
}
static void ssr_end(ID3D11DeviceContext *c) {   // after it: the game's views back
    if (!g_ssr_on) return;
    g_ssr_on = 0;
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, g_ssr_game);
    for (int i = 0; i < 2; i++)
        if (g_ssr_game[i]) ID3D11ShaderResourceView_Release(g_ssr_game[i]), g_ssr_game[i] = NULL;
}

// ----------------------------------------------- pixel shaders with their camera outside slot 0; the page touch (st:7)
// Below native size, at the draws of such a shader (26 kinds in the packs: the 3D UI's forward lighting, campaign
// borders, MLAA, low-quality sprites) the patched copy goes into that slot for the draw. The terrain's virtual-texture
// page touch (into a quarter-size target the CPU scans, tilescan.c) runs as at native size instead: drawn over the whole
// target from a render-size crop of the depth, its own uv and the game's camera see the full view at native density.
static ID3D11Buffer *g_cs_game;
static int g_cs_slot = -1, g_pt_on;
static ID3D11ShaderResourceView *g_pt_game;
static D3D11_VIEWPORT g_pt_vp;
static unsigned g_cs_draws, g_pt_draws;
static void pt_begin(ID3D11DeviceContext *c) {
    ID3D11ShaderResourceView *v = NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11DeviceContext_PSGetShaderResources(c, 0, 1, &v);
    if (!v) return;
    tex_size(v, &d);
    if (d.Width != g_w || d.Height != g_h || d.SampleDesc.Count != 1 || !crop_depth(c, v, g_rw, g_rh)) { ID3D11ShaderResourceView_Release(v); return; }
    g_pt_game = v;
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &g_crop_srv[1]);
    D3D11_VIEWPORT full = {0, 0, (float)g_rt_w, (float)g_rt_h, 0, 1};
    g_pt_vp = g_avp;   // the one viewport the game sets is what D3D holds
    ID3D11DeviceContext_RSSetViewports(c, 1, &full);
    g_pt_on = 1;
    if (!g_pt_draws++) say("DLSS: the terrain's texture page requests are made over the whole view at native density (%ux%u from %ux%u)", g_rt_w, g_rt_h, g_rw, g_rh);
}
static void cs_begin(ID3D11DeviceContext *c, const struct psinfo *pi) {
    if (!g_jit_on || g_hud_frame == g_n || (!scaled() && (!(g_jx || g_jy) || !g_jit_drawn)) || g_rt_overlay == 1 || !g_rt_w || !screen_part(g_rt_w, g_rt_h))
        return;
    if (pi->camslot >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT) return;
    if (pi->pt) { if (scaled()) pt_begin(c); return; }
    ID3D11Buffer *b = NULL;
    ID3D11DeviceContext_PSGetConstantBuffers(c, pi->camslot, 1, &b);
    struct cam *e = b ? cam_find((ID3D11Resource *)b, 0) : NULL;
    ID3D11Buffer *want = !e ? NULL : g_rt_overlay == 2 ? (scaled() && e->bl_valid ? e->bl : NULL) : e->valid ? e->ours : NULL;
    if (!want) { if (b) ID3D11Buffer_Release(b); return; }
    ID3D11DeviceContext_PSSetConstantBuffers(c, pi->camslot, 1, &want);
    g_cs_game = b, g_cs_slot = pi->camslot;
    if (!g_cs_draws++) say("DLSS: a pixel shader with its camera block in slot %u gets the patched copy below native size", pi->camslot);
}
static void cs_end(ID3D11DeviceContext *c) {   // after that draw: the game's camera, views and viewport back
    if (g_pt_on) {
        g_pt_on = 0;
        ID3D11DeviceContext_RSSetViewports(c, 1, &g_pt_vp);
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &g_pt_game);
        ID3D11ShaderResourceView_Release(g_pt_game), g_pt_game = NULL;
    }
    if (g_cs_slot < 0) return;
    ID3D11DeviceContext_PSSetConstantBuffers(c, (UINT)g_cs_slot, 1, &g_cs_game);
    if (g_cs_game) ID3D11Buffer_Release(g_cs_game);
    g_cs_game = NULL, g_cs_slot = -1;
}

// ------------------------------------------------------------------------------------------------ the game's draws
// Before each: the pixel shaders see the jitter from the frame's first jittered draw on; the main view's draws (the scene
// depth bound, before the HUD-less point) teach the water's textures, its DrawIndexedInstanced calls go to the motion
// pass (the models it redraws are drawn only so); the per-shader fixes.
static void draw_pre(int motion, UINT n, UINT inst, UINT start, INT base) {
    uint8_t *co = gfx_ctx();
    ID3D11DeviceContext *c = gfx_context();
    struct psinfo *pi = co ? ps_find(AT(co, 0x1C, void *), 0) : NULL;
    g_lv_draws++;
    if (g_jit_cur && !g_jit_drawn) g_jit_drawn = 1, ps_cb_apply();
    if (g_lv_scene && g_hud_frame != g_n) {
        if (g_motion && motion) fgm_draw(c, n, inst, start, base, 0);
        if ((pi && (pi->f & PSF_WATER)) || (co && vs_ocean(AT(co, 0x10, void *)))) overlay_learn(c, pi && (pi->f & PSF_WATER) ? pi : NULL);
    }
    if (!pi || !pi->f) return;
    if (g_rt_overlay == 2 && (pi->f & PSF_SSR)) ssr_begin(c);
    if (pi->f & PSF_TM) tm_begin(c, pi);
    if (pi->f & PSF_CAM) cs_begin(c, pi);
}
static void draw_post(void) {
    ID3D11DeviceContext *c = gfx_context();
    ssr_end(c), tm_end(c), cs_end(c);
}
static void __thiscall my_draw(uint8_t *co, UINT n, UINT start) {
    if (!running()) { g_draw(co, n, start); return; }
    draw_pre(0, n, 1, start, 0), g_draw(co, n, start), draw_post();
}
static void __thiscall my_drawi(uint8_t *co, UINT n, UINT start, INT base, UINT v) {
    if (!running()) { g_drawi(co, n, start, base, v); return; }
    draw_pre(0, n, 1, start, base), g_drawi(co, n, start, base, v), draw_post();
}
static void __thiscall my_drawii(uint8_t *co, UINT n, UINT inst, UINT start, INT base, UINT v) {
    if (!running()) { g_drawii(co, n, inst, start, base, v); return; }
    draw_pre(1, n, inst, start, base), g_drawii(co, n, inst, start, base, v), draw_post();
}
static void __thiscall my_drawn(uint8_t *co, UINT n, UINT inst, UINT start, UINT si) {
    if (!running()) { g_drawn(co, n, inst, start, si); return; }
    draw_pre(0, n, inst, start, 0), g_drawn(co, n, inst, start, si), draw_post();
}

// --------------------------------------------------------- Map / Unmap / UpdateSubresource (the game's calls, st:2)
// A camera write while the scene depth is bound is the main view's (captures: the shadow, reflection and environment
// views are written with other depth buffers or none); not after the HUD-less point (a UI portrait).
static void live_camera(const void *cam) {
    if (!g_lv_scene || g_hud_frame == g_n) return;
    memcpy(g_vp, (const float *)cam + 36, 64);
    g_vp_frame = g_n;
}
static uint8_t __thiscall my_map(uint8_t *o, ID3D11Resource *r, UINT sub, D3D11_MAP t, void **data, UINT *row, UINT *depth, UINT flags) {
    uint8_t ok = g_map(o, r, sub, t, data, row, depth, flags);
    if (ok && data && row && depth && running()) {
        D3D11_MAPPED_SUBRESOURCE m = {*data, *row, *depth};
        if (g_motion) fgm_mapped(r, t, &m);
        if ((t == D3D11_MAP_WRITE_DISCARD || t == D3D11_MAP_WRITE) && is_cam_buffer(r)) g_cam_res = r, g_cam_ptr = *data;
    }
    return ok;
}
// in place of D3D's Unmap in the four unlock methods: the camera is read before the game lets go of the memory
static void __stdcall my_unmap(ID3D11DeviceContext *c, ID3D11Resource *r, UINT sub) {
    if (r && r == g_cam_res && g_cam_ptr && running()) cam_write(r, g_cam_ptr), live_camera(g_cam_ptr);
    if (r == g_cam_res) g_cam_res = NULL, g_cam_ptr = NULL;
    ID3D11DeviceContext_Unmap(c, r, sub);
}
// in place of D3D's UpdateSubresource in the update method: a buffer's new contents are a refill for the motion pass
// (as a Map with DISCARD), a camera block is read as at its Unmap
static void __stdcall my_update(ID3D11DeviceContext *c, ID3D11Resource *r, UINT sub, const D3D11_BOX *box, const void *data, UINT rp, UINT dp) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    int run = r && running(), cam = run && !box && data && is_cam_buffer(r);
    if (run) ID3D11Resource_GetType(r, &dim);
    ID3D11DeviceContext_UpdateSubresource(c, r, sub, box, data, rp, dp);
    if (g_motion && dim == D3D11_RESOURCE_DIMENSION_BUFFER) fgm_mapped(r, D3D11_MAP_WRITE_DISCARD, NULL);
    if (cam) cam_write(r, data), live_camera(data);
}

// --------------------------------------------------------------------------- the targets and the HUD-less point (st:1)
static ID3D11Resource *backbuffer(void) {
    ID3D11Resource *r = NULL;
    IDXGISwapChain *sc = gfx_swapchain();
    if (sc && FAILED(IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Resource, (void **)&r))) r = NULL;
    return r;
}
static void view_read(int i, void *view) {   // a reference is held so that another view at the same address cannot inherit the answer
    struct view *v = &g_tv[i];
    if (view == v->view) return;
    if (v->res) ID3D11Resource_Release(v->res);
    if (v->view) ID3D11View_Release((ID3D11View *)v->view);
    memset(v, 0, sizeof *v);
    if (!(v->view = view)) return;
    ID3D11View_AddRef((ID3D11View *)view);
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    ID3D11View_GetResource((ID3D11View *)view, &v->res);
    if (v->res) ID3D11Resource_GetType(v->res, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc((ID3D11Texture2D *)v->res, &d);
        v->w = d.Width, v->h = d.Height, v->samples = d.SampleDesc.Count;
    }
}
static void hudless(void) {
    g_hud_frame = g_n;
    jit_frame_end();   // the UI and what follows: the game's own viewports, camera and samplers
    ID3D11DeviceContext *c = gfx_context();
    ID3D11Resource *bb = backbuffer();
    int cam = g_vp_frame == g_n;
    // ReShade: its effects before the HUD-less copy, or, with this frame's SR round trip, on the upscaled picture after it
    int trip = S.sr && g_frame_scaled && bb && g_scene_depth;
    if (g_rs && bb && !trip) rsl_effects(c, bb, g_scene_depth);
    if ((!S.sr || g_frame_scaled) && (cam || g_frame_scaled) && bb && g_scene_depth) {   // a scene frame not scaled (the first after loading) goes out natively
        // below native size the helper puts the depth back to full size on the depth bound now; Rome II's HUD-less point
        // comes after a back-buffer pass without depth, so the scene's is bound (our writable view of it)
        if (scaled() && g_scene_dsv) ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, g_scene_dsv);
        fgb_hudless(bb, g_scene_depth, g_vp);
    }
    if (g_rs && trip && rsl_effects(c, bb, g_scene_depth)) fgb_hud_post(bb);
    if (g_rs && cam) rsl_camera(g_vp);
    if (bb) ID3D11Resource_Release(bb);
}
// At every target change of the game (before it takes effect): the HUD-less point is the change after draws into the
// back buffer once the scene depth was bound this frame (captures: the scene's copy into the back buffer; the banners and
// the HUD follow). Then what is bound now.
static void live_targets(void *rtv, void *dsv) {
    if (g_lv_bb && g_lv_draws && g_scene_frame == g_n && g_hud_frame != g_n && fgb_active()) hudless();
    view_read(0, rtv), view_read(1, dsv);
    if (!g_bb) {
        g_bb = backbuffer();
        if (g_bb) ID3D11Resource_Release(g_bb);   // compared, not held
    }
    g_rt_w = rtv ? g_tv[0].w : g_tv[1].w, g_rt_h = rtv ? g_tv[0].h : g_tv[1].h;
    g_lv_bb = g_tv[0].res && g_tv[0].res == g_bb;
    g_rt_overlay = 0;
    for (unsigned k = 0; g_tv[0].res && k < g_novres && k < 8; k++)
        if (g_ovres[k] == g_tv[0].res && (g_ovkind[k] == 1 ? !dsv : g_ocean_frame != g_n)) g_rt_overlay = g_ovkind[k];
    g_lv_draws = 0, g_lv_scene = 0;
    if (!dsv || g_tv[1].w != g_w || g_tv[1].h != g_h) return;
    if (g_tv[1].samples > 1) {   // the game's MSAA: DLSS needs it off (its own anti-aliasing replaces it)
        if (!g_msaa++) say("frame bridge: the game renders with MSAA (%u samples) - set anti-aliasing off in the game's graphics options for DLSS; "
                           "until then frames go out without motion vectors", g_tv[1].samples);
        return;
    }
    g_lv_scene = 1, g_scene_frame = g_n;
    if (g_tv[1].res != g_scene_depth) {
        if (g_scene_depth) ID3D11Resource_Release(g_scene_depth);
        if (g_scene_dsv) ID3D11DepthStencilView_Release(g_scene_dsv), g_scene_dsv = NULL;
        g_scene_depth = g_tv[1].res;
        ID3D11Resource_AddRef(g_scene_depth);
    }
    if (!g_scene_dsv) {
        // our own writable view of it, for the depth restore below native size: the game binds the depth read-only in its
        // lighting / fog passes, and writes through that view are dropped (the restored depth stayed shrunk, DLSS_LOG)
        D3D11_DEPTH_STENCIL_VIEW_DESC vd;
        ID3D11DepthStencilView_GetDesc((ID3D11DepthStencilView *)dsv, &vd);
        vd.Flags = 0;
        if (FAILED(ID3D11Device_CreateDepthStencilView(gfx_device(), g_scene_depth, &vd, &g_scene_dsv))) g_scene_dsv = NULL;
    }
}
// AMD FSR's reactive mask (Attila AGENT_LOG 163): the transparent effects' stage (smoke, fire, effects drawn into the lit
// HDR scene with depth, before bloom and tone mapping) is the game's call at ad_fx +0x63: the scene is copied at its
// target change with a depth and compared at the next target change.
static int g_fx_call, g_fx_in;
static uintptr_t __thiscall my_fx(void *self, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) {
    g_fx_call++;
    uintptr_t r = g_fx(self, a, b, c, d, e, f);
    g_fx_call--;
    return r;
}
static void fx_targets(void *rtv, void *dsv) {
    if (g_fx_in) { g_fx_in = 0; fgb_react_end(); return; }
    if (!g_fx_call || !rtv || !dsv || fgb_sr_backend() != 2 || !g_tv[0].res) return;
    fgb_react_begin(g_tv[0].res);
    g_fx_in = 1;
}
static uintptr_t __thiscall my_set_rt(uint8_t *c, UINT n, void **rt, UINT nu, void **u, void *ds) {
    if (!running() || g_fgm_in_pass) return g_set_rt(c, n, rt, nu, u, ds);
    void *rtv = n && rt && rt[0] ? AT(rt[0], 0x20, void *) : NULL, *dsv = ds ? AT(ds, 0x24, void *) : NULL;
    live_targets(rtv, dsv);
    uintptr_t r = g_set_rt(c, n, rt, nu, u, ds);
    fx_targets(rtv, dsv);
    jit_apply(0);
    lod_slots();
    return r;
}
static uint8_t __thiscall my_set_ds(uint8_t *c, void *st, uint8_t ref) {
    static void *last = (void *)1;
    uint8_t r = g_set_ds(c, st, ref);
    if (!running()) return r;
    uint8_t *o = AT(c, 0x6C, uint8_t *);
    ID3D11DepthStencilState *s = o ? AT(o, 0x3C, ID3D11DepthStencilState *) : NULL;
    if (s != last) {
        D3D11_DEPTH_STENCIL_DESC d = {.DepthEnable = TRUE};   // no state = D3D's default: depth test on
        if (s) ID3D11DepthStencilState_GetDesc(s, &d);
        g_dss_depth = d.DepthEnable, last = s;
    }
    jit_apply(0);
    return r;
}

// frame start (the end of the game's present): this frame's jitter; scaled only after a frame with a scene (loading
// screens and movies stay full size); a scene frame after one without is shown at native size
static void jit_frame_start(void) {
    g_frame_scaled = 0;
    if (g_state != 1 || !S.sr) return;
    fgb_jitter(&g_jx, &g_jy);
    g_jit_on = g_frame_scaled = g_scene_last && (g_jx != 0 || g_jy != 0 || scaled());
    g_jit_drawn = 0;
    if (gfx_ctx()) jit_apply(0);
}
static void jit_frame_end(void) {   // the game's own viewports, camera and samplers from here on
    if (!g_jit_on) return;
    g_jit_on = 0;
    if (gfx_ctx()) jit_apply(0), lod_slots();
}

// ------------------------------------------------------------------- the game's swap chain on a hidden window (st:8)
// The helper's flip-model swap chain needs the game's window to itself, so the game's goes to a hidden window of the
// same size. Never exclusive fullscreen there. SEQUENTIAL with one buffer: its contents stay after Present, so the game
// presents first (the panel, overlays and ReShade draw in its present; DXGI presents the hidden one at sync 0, which the
// NVIDIA driver's pacing needs: Map 17.7 ms a frame without it) and the finished frame goes to the helper afterwards.
static HRESULT(__stdcall *r_getdesc)(IDXGISwapChain *, DXGI_SWAP_CHAIN_DESC *);
static HRESULT(__stdcall *r_gethwnd)(IDXGISwapChain1 *, HWND *);
static HRESULT(__stdcall *r_getfs)(IDXGISwapChain *, BOOL *, IDXGIOutput **);
static int is_hidden(const void *sc) { return sc && (sc == g_hid_sc || sc == g_native); }
// Other mods find the game's window through its swap chain (the 4K UI mod's menu, ReShade's keys): the hidden one names
// the game's window, and says the fullscreen state the game asked for
static HRESULT __stdcall my_getdesc(IDXGISwapChain *sc, DXGI_SWAP_CHAIN_DESC *d) {
    HRESULT hr = r_getdesc(sc, d);
    if (SUCCEEDED(hr) && d && g_hid_wnd && d->OutputWindow == g_hid_wnd) d->OutputWindow = g_game_wnd;
    return hr;
}
static HRESULT __stdcall my_gethwnd(IDXGISwapChain1 *sc, HWND *h) {
    HRESULT hr = r_gethwnd(sc, h);
    if (SUCCEEDED(hr) && h && g_hid_wnd && *h == g_hid_wnd) *h = g_game_wnd;
    return hr;
}
static HRESULT __stdcall my_getfs(IDXGISwapChain *sc, BOOL *fs, IDXGIOutput **out) {
    if (!is_hidden(sc)) return r_getfs(sc, fs, out);
    if (fs) *fs = g_fs_wanted;
    if (out && (*out = NULL, g_fs_wanted) && FAILED(IDXGISwapChain_GetContainingOutput(sc, out))) *out = NULL;
    return S_OK;
}
static HMODULE module_of(const void *p) {
    HMODULE m = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)p, &m);
    return m;
}
// once per class (all its objects share the table; a second hook over another mod's recursed), and only while the slot
// holds the class's own function: never over another module's hook
static void slot_hook(void **vt, unsigned i, void *mine, void **orig, const char *name) {
    if (*orig) return;
    if (module_of(vt[i]) != module_of(vt)) {
        wchar_t n[MAX_PATH] = L"?";
        GetModuleFileNameW(module_of(vt[i]), n, MAX_PATH);
        say("frame bridge: %s of the game's swap chain is another module's (%ls) - left to it; other mods may see the hidden window", name,
            wcsrchr(n, L'\\') ? wcsrchr(n, L'\\') + 1 : n);
        *orig = (void *)1;   // asked once
        return;
    }
    *orig = vt[i];
    poke(&vt[i], &mine, sizeof mine);
}
static void hook_class(IDXGISwapChain *native) {
    void **vt = *(void ***)native;
    IDXGISwapChain1 *s1 = NULL;
    slot_hook(vt, offsetof(IDXGISwapChainVtbl, GetDesc) / sizeof(void *), (void *)my_getdesc, (void **)&r_getdesc, "GetDesc");
    slot_hook(vt, offsetof(IDXGISwapChainVtbl, GetFullscreenState) / sizeof(void *), (void *)my_getfs, (void **)&r_getfs, "GetFullscreenState");
    if (SUCCEEDED(IDXGISwapChain_QueryInterface(native, &IID_IDXGISwapChain1, (void **)&s1))) {   // GetHwnd: where IDXGISwapChain1 is the same object
        if ((void *)s1 == (void *)native) slot_hook(vt, offsetof(IDXGISwapChain1Vtbl, GetHwnd) / sizeof(void *), (void *)my_gethwnd, (void **)&r_gethwnd, "GetHwnd");
        IDXGISwapChain1_Release(s1);
    }
}
static int g_creating;
static int sc_is_ours(void *native) {   // reshade.cpp, from ReShade's init_swapchain event: the game's swap chain is being made
    if (!g_creating || !native) return 0;
    g_native = native;
    if (g_hid_wnd) hook_class(native);   // ReShade's runtime asks for the window right away
    return 1;
}
// The far plane the 2.4.1 add-on set is in the player's ReShade preset; it logged it in rome2fix.log, so the first start of
// this link takes it from there as the mod's own value (not the player's)
static void rs_migrate(const wchar_t *state) {
    wchar_t p[MAX_PATH];
    static char t[262144];
    static const char key[] = "RESHADE_DEPTH_LINEARIZATION_FAR_PLANE set to ";
    char last[24] = {0};
    DWORD got = 0, w = 0;
    _snwprintf(p, MAX_PATH, L"%ls\\rome2fix.log", g_dir);
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size = {0};
    GetFileSizeEx(f, &size);
    if (size.QuadPart > (LONGLONG)sizeof t - 1) SetFilePointer(f, -(LONG)(sizeof t - 1), NULL, FILE_END);   // the newest part
    ReadFile(f, t, sizeof t - 1, &got, NULL);
    CloseHandle(f);
    t[got] = 0;
    for (const char *k = strstr(t, key); k; k = strstr(k + 1, key)) {
        const char *v = k + sizeof key - 1;
        size_t n = strcspn(v, " \r\n");
        if (n && n < sizeof last) memcpy(last, v, n), last[n] = 0;
    }
    if (!last[0]) return;
    char line[48];
    DWORD n = (DWORD)_snprintf(line, sizeof line, "far_plane=%s\r\n", last);
    f = CreateFileW(state, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, line, n, &w, NULL);
    CloseHandle(f);
    say("ReShade: the far plane this mod set before (%s, from rome2fix.log) is the mod's, not the player's", last);
}
static void reshade_find(void) {   // ReShade as the game's dxgi.dll or d3d11.dll (the two the game loads): linked once, before its first swap chain
    static int tried;
    static const wchar_t *const dll[2] = {L"dxgi.dll", L"d3d11.dll"};
    for (int i = 0; i < 2 && !tried; i++) {
        HMODULE m = GetModuleHandleW(dll[i]);
        if (!m || !GetProcAddress(m, "ReShadeRegisterAddon")) continue;
        wchar_t state[MAX_PATH];   // the far plane the mod wrote last (ReShade saves it in the player's preset)
        tried = 1;
        _snwprintf(state, MAX_PATH, L"%ls\\reshade_link.txt", g_fb);
        if (GetFileAttributesW(state) == INVALID_FILE_ATTRIBUTES) rs_migrate(state);
        g_rs = rsl_attach(module_of((const void *)reshade_find), m, sc_is_ours, state);
    }
    tried = 1;
}
static HWND hidden_window(UINT w, UINT h) {
    if (!g_hid_wnd) {
        WNDCLASSW wc = {.lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"fgb_hidden"};
        RegisterClassW(&wc);
        g_hid_wnd = CreateWindowExW(0, L"fgb_hidden", L"", WS_POPUP, 0, 0, (int)w, (int)h, NULL, NULL, wc.hInstance, NULL);
    } else SetWindowPos(g_hid_wnd, NULL, 0, 0, (int)w, (int)h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return g_hid_wnd;
}
static unsigned refresh_hz(HWND w) {   // the screen the game's window is on (the frame cap's Auto)
    MONITORINFOEXW mi = {.cbSize = sizeof mi};
    DEVMODEW dm = {.dmSize = sizeof dm};
    HMONITOR m = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
    if (!m || !GetMonitorInfoW(m, (MONITORINFO *)&mi) || !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) return 0;
    return dm.dmDisplayFrequency > 1 ? dm.dmDisplayFrequency : 0;   // 0 / 1: "the hardware's default"
}
static void bridge_off(const wchar_t *note) {   // for the session: the helper stops, the game's viewports, camera and samplers come back
    fgb_stop();
    jit_frame_end();
    g_state = 2;
    if (g_motion) fgm_set_enabled(0), fgm_frame_end(), fgm_release(), g_motion = 0;
    panel_note(note);
    show();
}
static void started(ID3D11Device *dev) {   // the helper is ready: every setting goes to it
    if ((unsigned)S.fg > fgb_fg_max()) S.fg = (int)fgb_fg_max();   // the GPU's rules (helper.c logged them)
    g_refresh = refresh_hz(g_game_wnd);
    sr_set(S.sr);
    fgb_set_preset(PRESET_NGX[S.preset]);
    fgb_set_sharpness(SHARP_CON[S.sharp]);
    fgb_set_vsync(S.vsync);
    if (!S.vsync && !fgb_helper_has_vsync()) say("DLSS add-on: V-Sync off needs add-on version 5 - its helper keeps V-Sync on");
    if (fgb_driver_vsync() >= 2)   // the driver's choice wins over the panel's (Attila AGENT_LOG 157)
        say("DLSS add-on: V-Sync is %s in NVIDIA's settings (Control Panel / app, global profile) - the F11 V-Sync choice has no effect",
            fgb_driver_vsync() == 2 ? "forced on" : fgb_driver_vsync() == 3 ? "forced off" : "Fast Sync");
    if (!fgb_helper_has_presets())   // the engine fix updated, the add-on not (or a hand install of an older one)
        say("DLSS add-on: its helper is older than this engine fix (add-on version 1) - the DLSS preset choice needs add-on version 2: "
            "update the add-on (Workshop: run its install.bat again; elsewhere: copy its FrameBridge folder)");
    cap_apply();
    // per-object motion on every GPU (Attila 6.10.0): AMD FSR's upscaler needs real motion as much as frame generation
    if (fgm_init(dev, gfx_context(), fgb_mv_texture(), g_w, g_h)) fgb_set_motion(fgm_pass), fgm_set_enabled(S.mv), g_motion = g_motion_ok = 1;
    show();
}
// The add-on is installed but did not start (its helper failed, e.g. under Proton, a GPU without it): the game presents
// as without it and the panel opens over its frames with a note why (a dead key was taken for a key conflict, Attila
// AGENT_LOG 201, 203)
static void start_failed(ID3D11Device *dev) {
    static wchar_t gpu[200];
    int d12 = !dev || fgb_d3d12_ok(dev);
    fgb_release_gpu();
    if (g_hid_wnd) DestroyWindow(g_hid_wnd), g_hid_wnd = NULL;
    if (!d12) {   // the card itself: said by name, in the pop-up too
        _snwprintf(gpu, 200, L"%ls can't run DLSS or AMD FSR: it lacks DirectX 12 feature level 12_0.", p_gpu()[0] ? p_gpu() : L"This graphics card");
        say("DLSS add-on: the game's graphics card (%ls) has no Direct3D 12 feature level 12_0 - DLSS and AMD FSR cannot run on it", p_gpu());
    }
    panel_note(d12 ? L"The upscaling add-on did not start - see rome2fix.log in the game folder. Choices made here are saved." : gpu);
    say("panel (%ls): available over the game's frames (the add-on did not start)", KEY_NAME[S.key]);
    show();
}
// in place of the game's one CreateSwapChain call: the same call on the same factory object (ReShade's wrapper or
// DXGI's, with other mods' hooks), with a changed copy of the game's description
static HRESULT __stdcall my_create(IDXGIFactory *f, IUnknown *dev, DXGI_SWAP_CHAIN_DESC *d, IDXGISwapChain **out) {
    uint8_t *r = gfx_renderer();
    if (!r || !d || out != &AT(r, 0x13C, IDXGISwapChain *)) return IDXGIFactory_CreateSwapChain(f, dev, d, out);   // the second one (+140h): as it is
    DXGI_SWAP_CHAIN_DESC c = *d;
    RECT rc = {0};
    GetClientRect(d->OutputWindow, &rc);
    UINT w = d->BufferDesc.Width ? d->BufferDesc.Width : (UINT)rc.right, h = d->BufferDesc.Height ? d->BufferDesc.Height : (UINT)rc.bottom;
    g_tid = GetCurrentThreadId();
    reshade_find();
    if (g_state == 1) {   // shortcut: a new swap chain (a settings change) ends the bridge; the game restarts to get it back
        say("frame bridge: the game makes a new swapchain (%ux%u) - DLSS off until the game restarts", w, h);
        bridge_off(L"Graphics settings changed - restart the game to turn DLSS back on. Choices made here are saved.");
    }
    if (g_state == 0) {   // the start: before the game's swap chain exists on its window (the helper's was refused beside it)
        wchar_t exe[MAX_PATH];
        _snwprintf(exe, MAX_PATH, L"%ls\\helper64.exe", g_fb);
        g_w = w, g_h = h;
        g_state = w && h && hidden_window(w, h) && fgb_start(gfx_device(), gfx_context(), d->OutputWindow, w, h, d->BufferDesc.Format, exe, g_fb, g_fb, (unsigned)S.fg) ? 1 : 2;
        if (g_state == 1) {
            g_game_wnd = d->OutputWindow;
            if (!d->Windowed) say("frame bridge: the game asked for exclusive fullscreen - it runs as a borderless window while the bridge is on");
            started(gfx_device());
        } else start_failed(gfx_device());
    }
    // After the bridge a swap chain on the game's window is never shown (the window keeps the helper's last frame): the
    // game's next ones go to the hidden window too and their frames reach the window through the fallback.
    int hide = w && h && g_game_wnd && d->OutputWindow == g_game_wnd && hidden_window(w, h);
    if (hide) {
        g_fs_wanted = !d->Windowed;
        c.OutputWindow = g_hid_wnd, c.BufferDesc.Width = w, c.BufferDesc.Height = h, c.Windowed = TRUE;
        c.BufferCount = 1, c.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;   // the back buffer keeps its picture after Present
    }
    fgb_fallback_close();   // the mod's own belongs to the previous swap chain
    g_creating = hide, g_native = NULL, g_hid_sc = NULL, g_bb = NULL;
    HRESULT hr = IDXGIFactory_CreateSwapChain(f, dev, &c, out);
    g_creating = 0;
    if (FAILED(hr) && hide) {
        say("frame bridge: the game's swapchain on the hidden window failed (0x%08lX) - %s", (unsigned long)hr, g_state == 1 ? "bridge off" : "made as the game asks");
        if (g_state == 1) bridge_off(L"DLSS is off - restart the game to turn it back on. Choices made here are saved.");
        hide = 0;
        hr = IDXGIFactory_CreateSwapChain(f, dev, d, out);
    }
    g_hid_sc = SUCCEEDED(hr) && hide && out ? *out : NULL;
    if (g_hid_sc) {
        hook_class(g_native ? g_native : g_hid_sc);
        if (g_native && (void *)g_native != (void *)g_hid_sc) say("ReShade: the game's swapchain is ReShade's wrapper - the frames go to the helper after ReShade's present (its menu and effects first)");
        if (g_state == 2) say("frame bridge: the new swapchain is on a hidden window too; the mod shows its frames");
    }
    return hr;
}
// in place of the SetFullscreenState call in renderer slot 50h: the hidden swap chain never goes exclusive fullscreen
// (it covered the screen with a picture nobody draws, Attila 6.3.1): answered without switching, the state kept for
// GetFullscreenState
static HRESULT __stdcall my_setfs(IDXGISwapChain *sc, BOOL fs, IDXGIOutput *target) {
    if (!is_hidden(sc)) return IDXGISwapChain_SetFullscreenState(sc, fs, target);
    if (fs != g_fs_wanted) say("frame bridge: the game switches to %s - kept as a borderless window", fs ? "fullscreen" : "windowed");
    g_fs_wanted = fs;
    return S_OK;
}

// --------------------------------------------------------------------------------------------------- the frame's end
static void fps_tick(void) {   // frame rates for the panel: the game's frames and the frames shown (generated ones included)
    static LARGE_INTEGER t0, qf;
    static unsigned frames, shown0;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (!qf.QuadPart) QueryPerformanceFrequency(&qf), t0 = t, shown0 = fgb_shown();
    frames++;
    double dt = (double)(t.QuadPart - t0.QuadPart) / qf.QuadPart;
    if (dt < 0.5) return;
    unsigned sh = fgb_shown();
    panel_fps(frames / dt, g_state == 1 ? (sh - shown0) / dt : frames / dt);
    frames = 0, t0 = t, shown0 = sh;
}
static void switch_now(void) {   // a new helper (the picked technology), then every setting again
    g_switch = 0;
    int r = fgb_restart(TECH_FGB[S.tech]);
    if (r < 0) { bridge_off(L"The add-on could not switch - restart the game. Choices made here are saved."); return; }
    if (!r) return;
    if ((unsigned)S.fg > fgb_fg_max()) S.fg = (int)fgb_fg_max();
    fgb_set_fg((unsigned)S.fg);
    sr_set(S.sr);
    fgb_set_preset(PRESET_NGX[S.preset]);
    fgb_set_sharpness(SHARP_CON[S.sharp]);
    fgb_set_vsync(S.vsync);
    cap_apply();
    show();
}
// The game's present (gfx.h), the add-on's frame end. The game's own present runs first, with everything other code
// draws inside it; then the finished back buffer goes to the helper (running) or to the fallback (after the bridge).
static uintptr_t __thiscall my_present(uint8_t *r, uintptr_t a, uintptr_t b) {
    static int inside;
    if (inside) return g_present(r, a, b);   // a present inside a present (another program's message pump under DXGI): passed on as it is
    inside = 1;
    g_tid = GetCurrentThreadId();
    int hidden = g_hid_sc && AT(r, 0x13C, IDXGISwapChain *) == g_hid_sc;
    ID3D11Resource *bb = hidden ? backbuffer() : NULL;
    if (g_state == 1 && hidden) {
        D3D11_TEXTURE2D_DESC td = {0};
        if (bb) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)bb, &td);
        if (!bb || td.Width != g_w || td.Height != g_h || !fgb_active()) {   // shortcut: off for the session; the game restarts to get it back
            int alive = fgb_active();
            say("frame bridge: back buffer %ux%u (was %ux%u), helper %s - bridge off until the game restarts", td.Width, td.Height, g_w, g_h, alive ? "running" : "gone");
            bridge_off(alive ? L"The game's size changed - restart the game to turn DLSS back on. Choices made here are saved."
                             : L"DLSS stopped (its helper closed) - restart the game to turn it back on. Choices made here are saved.");
        }
    }
    if (g_state == 1) jit_frame_end();   // a frame without a HUD-less point
    if (g_fx_in) g_fx_in = 0, fgb_react_end();
    uint8_t vsync = AT(r, 0x1BBD, uint8_t);
    if (hidden) AT(r, 0x1BBD, uint8_t) = 0;   // the hidden swap chain at sync 0: the present method's only reader of the byte
    uintptr_t ok = g_present(r, a, b);
    AT(r, 0x1BBD, uint8_t) = vsync;
    fps_tick();
    if (g_state == 1 && bb) {
        static int lost;
        fgb_present(bb);
        if (!g_switch && fgb_fences_lost()) {   // the helper's GPU device was lost: a new helper, 3 times a session at most
            if (lost < 3) say("frame bridge: the helper's GPU fences are stuck (its device was lost) - starting a new helper (%d of 3)", ++lost), g_switch = 1;
            else bridge_off(L"DLSS stopped: the GPU reset the add-on's helper several times. Restart the game.");
        }
        if (g_switch && g_state == 1) switch_now();
        if (g_motion) fgm_frame_end();   // a frame without the pass drops its recorded draws
    } else if (hidden && bb && g_state == 2) {
        if (fgb_fallback_frame(bb)) fgb_fallback_present(vsync != 0);   // through DXGI's own Present: other mods' hooks saw this frame on the game's chain
    }
    if (bb) ID3D11Resource_Release(bb);
    g_scene_last = g_hud_frame == g_n;
    g_n++;
    g_bb = NULL;   // asked again in the next frame (a resize makes new buffers)
    jit_frame_start();
    inside = 0;
    return ok;
}
// the game lets go of its device and swap chain (a mode or size change, a lost device, the game's end): the bridge ends
// for the session (its helper and shared objects belong to this device) and every object of ours goes
static void device_gone(void) {
    // the game's destructor at the process end may run under the loader lock, where the helper's watchdog thread (which
    // fgb_stop waits for) can never end: nothing is let go then (the job object ends the helper with the process)
    BOOLEAN(NTAPI *ending)(void) = (BOOLEAN(NTAPI *)(void))(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress");
    if (ending && ending()) return;
    if (g_state == 1) {
        say("frame bridge: the game makes a new device (a graphics settings change, a lost device, or the game closes) - DLSS off until the game restarts");
        bridge_off(L"Graphics settings changed - restart the game to turn DLSS back on. Choices made here are saved.");
    }
    for (unsigned i = 0; i < g_ncam; i++) {
        ID3D11Buffer_Release(g_cam[i].game), ID3D11Buffer_Release(g_cam[i].ours);
        if (g_cam[i].bl) ID3D11Buffer_Release(g_cam[i].bl);
    }
    memset(g_cam, 0, sizeof g_cam), g_ncam = 0;
    if (g_ps0) ID3D11Buffer_Release(g_ps0);
    g_ps0 = g_ps0_bound = NULL, g_cam_res = NULL, g_cam_ptr = NULL;
    lod_clear();
    view_read(0, NULL), view_read(1, NULL);
    for (unsigned i = 0; i < 8; i++)
        if (g_ovres[i]) ID3D11Resource_Release(g_ovres[i]), g_ovres[i] = NULL;
    g_novres = 0;
    if (g_scene_dsv) ID3D11DepthStencilView_Release(g_scene_dsv);
    if (g_scene_depth) ID3D11Resource_Release(g_scene_depth);
    g_scene_dsv = NULL, g_scene_depth = NULL;
    if (g_tm_cb) ID3D11Buffer_Release(g_tm_cb);
    g_tm_cb = NULL;
    for (int i = 0; i < 2; i++) {
        if (g_crop_srv[i]) ID3D11ShaderResourceView_Release(g_crop_srv[i]);
        if (g_crop[i]) ID3D11Texture2D_Release(g_crop[i]);
        g_crop_srv[i] = NULL, g_crop[i] = NULL;
    }
    if (g_crop_rtv) ID3D11RenderTargetView_Release(g_crop_rtv);
    if (g_crop_vs) ID3D11VertexShader_Release(g_crop_vs);
    if (g_crop_ps) ID3D11PixelShader_Release(g_crop_ps);
    if (g_crop_state) ID3DDeviceContextState_Release(g_crop_state);
    if (g_ctx1) ID3D11DeviceContext1_Release(g_ctx1);
    g_crop_rtv = NULL, g_crop_vs = NULL, g_crop_ps = NULL, g_crop_state = NULL, g_ctx1 = NULL, g_crop_bad = 0;
    fgb_fallback_close();   // it belongs to this swap chain
    fgb_release_gpu();
    g_hid_sc = g_native = NULL, g_bb = NULL;
    memset(&g_avp, 0, sizeof g_avp);
}

// ---------------------------------------------------------------------- the exports other mods call (fgb_motion_api.h)
ID3D11Texture2D *__cdecl fgb_motion_vectors(FgbMotionInfo *info) {
    if (!info || info->size < sizeof *info) return NULL;
    info->version = FGB_MOTION_API_VERSION;
    info->copy_hook = (unsigned)fgm_copy_hooked();
    if (!g_tid || !render_thread()) return NULL;
    ID3D11Texture2D *t = g_state == 1 ? fgb_mv_texture() : NULL;
    if (!t || !fgb_active() || !g_scene_depth || g_vp_frame != g_n || (S.sr && !g_frame_scaled) || !fgb_make_vectors(g_scene_depth, g_vp)) return NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t, &d);
    info->frame = fgb_frames();
    info->per_object = g_motion && S.mv;   // the player's choice in the panel decides, for both mods
    info->render_w = S.sr ? g_rw : d.Width, info->render_h = S.sr ? g_rh : d.Height;
    info->tex_w = d.Width, info->tex_h = d.Height;
    info->jitter_x = S.sr ? g_jx : 0, info->jitter_y = S.sr ? g_jy : 0;
    ID3D11Texture2D_AddRef(t);
    return t;
}
int __cdecl fgb_state(FgbState *s) {   // any thread, no lock: the render thread's values as they are
    if (!s || s->size < sizeof *s) return 0;
    unsigned run = g_state == 1 && fgb_active();
    s->version = FGB_STATE_VERSION;
    s->running = run;
    s->sr_mode = run ? (unsigned)S.sr : 0;
    s->tex_w = g_w, s->tex_h = g_h;
    s->render_w = run && S.sr ? g_rw : g_w, s->render_h = run && S.sr ? g_rh : g_h;
    s->scaled = run && g_jit_on && scaled();
    s->jitter_x = run && S.sr ? g_jx : 0, s->jitter_y = run && S.sr ? g_jy : 0;
    s->frame_generation = run ? (unsigned)S.fg : 0;
    s->per_object = g_motion && S.mv;
    s->frame = fgb_frames();
    return 1;
}
// d3d11's own function for a slot of the game's context: no slot of it is hooked by this DLL any more, so it is the
// slot's own pointer when that lies in d3d11.dll, else NULL; NULL before the game has its context
void *__cdecl fgb_d3d11_original(unsigned slot) {
    ID3D11DeviceContext *c = gfx_context();
    if (!c || slot >= sizeof(ID3D11DeviceContextVtbl) / sizeof(void *)) return NULL;
    void *fn = ((void **)c->lpVtbl)[slot];
    HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
    return fn && d3d && module_of(fn) == d3d ? fn : NULL;
}

// --------------------------------------------------------------------------------------------------------- the install
static void patch_call(uint8_t *at, unsigned n, const char *pre, const void *to) {   // n bytes at `at` become pre; call to; nops
    uint8_t b[16];
    unsigned k = (unsigned)strlen(pre);
    memset(b, 0x90, sizeof b);
    memcpy(b, pre, k);
    b[k] = 0xE8;
    int32_t d = (int32_t)((const uint8_t *)to - (at + k + 5));
    memcpy(b + k + 1, &d, 4);
    poke(at, b, n);
}
static void *slot_swap(void **slot, const void *mine) {   // an entry of the game's own function table; returns the game's
    void *game = *slot;
    poke(slot, &mine, sizeof mine);
    return game;
}
int addon_install(void) {
    static struct site *const need[] = {&S_ad_c_dtor, &S_ad_set_vp, &S_ad_get_vp, &S_ad_set_rt, &S_ad_set_ds, &S_ad_ps_cb, &S_ad_ps_samp, &S_ad_ps_set,
                                        &S_ad_vs_set, &S_ad_map, &S_ad_locks, &S_ad_unlocks, &S_ad_update, &S_ad_shader, &S_ad_layout, &S_ad_swapdesc,
                                        &S_ad_fullscreen, &S_ad_fx};
    enum { C_DTOR, SET_VP, GET_VP, SET_RT, SET_DS, PS_CB, PS_SAMP, PS_SET, VS_SET, MAP, LOCKS, UNLOCKS, UPDATE, SHADER, LAYOUT, SWAPDESC, FULLSCREEN, FX, SITES };
    uint8_t *at[SITES];
    char text[4096];
    _snwprintf(g_fb, MAX_PATH, L"%ls\\FrameBridge", g_dir);
    if (!in_game_dir(L"FrameBridge\\helper64.exe")) return 0;   // not installed: nothing of it, no line (as before)
    int file = file_text(L"settings.txt", text, sizeof text);   // 4 KB: the installed file's addon= is at byte 1486
    if (strstr(text, "\naddon=off") || !strncmp(text, "addon=off", 9))
        return say("DLSS add-on found but switched off (addon=off in FrameBridge\\settings.txt) - the game runs with the performance fix only"), 0;
    int ok = gfx_method(GFX_PRESENT) != NULL;
    for (int i = 0; i < SITES; i++)
        if (!(at[i] = site(need[i]))) ok = 0;   // every site is asked: each that differs gets its line
    void **ct = ok ? *(void ***)(at[C_DTOR] + 8) : NULL;
    if (ok && (ct[0x54 / 4] != at[PS_SAMP] || ct[0x58 / 4] != at[PS_CB] || ct[0x7C / 4] != at[SET_DS] || ct[0x80 / 4] != at[SET_RT] ||
               ct[0x98 / 4] != at[SET_VP] || ct[0x9C / 4] != at[GET_VP] || call_target(at[LOCKS] + 0x33) != at[MAP]))
        ok = 0, say("upscaling add-on: the renderer's function tables are not the known ones");
    if (!ok) return say("this game build is not supported by the upscaling add-on - it stays off (the game runs as without it)"), 0;
    g_ps = VirtualAlloc(NULL, NPS * sizeof *g_ps + NVS * sizeof *g_vs, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_ps || !gfx_on_device_gone(device_gone)) return say("upscaling add-on: no room for its hooks - it stays off"), 0;
    g_vs = (struct vsinfo *)(g_ps + NPS);

    S.sr = value(text, "super_resolution=", SR_K, 6, 2);        // default Quality (faster big battles)
    S.fg = value(text, "frame_generation=", FG_K, 4, 1);        // default 2x (cut to the GPU's at the start)
    S.mv = value(text, "motion_vectors=", MV_K, 2, 1);          // default per object ("Full")
    S.cap = value(text, "frame_cap=", CAP_K, 5, 1);             // default auto
    S.preset = value(text, "dlss_preset=", PRESET_K, 5, 0);     // default: NVIDIA's per mode
    S.sharp = value(text, "sharpness=", SHARP_K, 4, 1);         // default low (Rome II's: "rome2 best sharpness was low")
    S.vsync = value(text, "vsync=", VSYNC_K, 2, 1);             // default on
    S.fps = value(text, "fps_counter=", FPS_K, 5, 0);           // default off
    S.key = value(text, "panel_key=", KEY_K, 18, 7);            // default F8
    S.tech = value(text, "technology=", TECH_K, 4, 0);          // default auto
    say("  technology: %s", S.tech == 1 ? "AMD FSR for upscaling and frame generation" : S.tech == 3 ? "DLSS upscaling + AMD FSR frame generation"
                            : S.tech == 2 ? "NVIDIA DLSS (AMD FSR where the GPU lacks it)" : "auto (NVIDIA DLSS where the GPU has it, AMD FSR for the rest)");
    // camera_only was the default before version=3 (add-on version 6): moved to Full once in older files
    int ver = !file ? 3 : strstr(text, "version=3") ? 3 : 2, reset_mv = ver < 3 && !S.mv;
    if (reset_mv) S.mv = 1;
    say("DLSS add-on found: super resolution %s, frame generation %s, motion vectors %s, frame cap %s, preset %s, sharpness %s, V-Sync %s, "
        "FPS counter %s, panel key %ls (%ls%s%s)", SR_K[S.sr], FG_K[S.fg], MV_K[S.mv], CAP_K[S.cap], PRESET_K[S.preset], SHARP_K[S.sharp], VSYNC_K[S.vsync],
        FPS_K[S.fps], KEY_NAME[S.key], file ? L"settings.txt" : L"defaults", reset_mv ? "; camera_only was the old default, now per_object (Full)" : "", "");
    if (!file || ver < 3) settings_save();   // the file to edit, with its comments, from the first start on
    fgb_set_tech(TECH_FGB[S.tech]);
    panel_addon(&PANEL);
    panel_key(KEY_VK[S.key], KEY_NAME[S.key]);
    show();

    g_map = (void *)at[MAP];
    g_fx = call_target(at[FX] + 0x63);
    static const uint16_t lock[4] = {0x33, 0x9C, 0xFC, 0x153}, unlock[4] = {0x1E, 0x50, 0x80, 0xAE};
    for (int i = 0; i < 4; i++) call_to(at[LOCKS] + lock[i], my_map);
    for (int i = 0; i < 4; i++) patch_call(at[UNLOCKS] + unlock[i], 5, "", my_unmap);        // mov ecx,[eax]; call [ecx+3Ch]
    patch_call(at[UPDATE] + 0x29, 10, "\x52\x50", my_update);                                 // mov ecx,[eax]; push edx; push eax; call [ecx+0C0h]
    patch_call(at[SET_VP] + 0x104, 8, "", my_rsvp);                                           // mov ecx,[eax]; call [ecx+0B0h]
    patch_call(at[PS_CB] + 0x4E, 6, "\x51", my_pscb);                                         // mov edx,[ecx]; push ecx; call [edx+40h]
    patch_call(at[PS_SAMP] + 0x44, 6, "\x51", my_pssamp);                                     // mov edx,[ecx]; push ecx; call [edx+28h]
    patch_call(at[SWAPDESC] + 0xB4, 5, "", my_create);                                        // mov eax,[ecx]; call [eax+28h]
    patch_call(at[FULLSCREEN] + 0x79, 6, "\x50", my_setfs);                                   // mov ecx,[eax]; push eax; call [ecx+28h]
    patch_call(at[SHADER] + 0x33, 5, "", (const void *)addon_shader_stub);                    // push edi; call [esp+3Ch]
    call_to(at[FX] + 0x63, my_fx);
    uint8_t mov[5] = {0xB9};                                                                  // mov eax,[edx]; mov ecx,[eax+2Ch] -> mov ecx, my_cil (its call ecx follows)
    void *cil = (void *)my_cil;
    memcpy(mov + 1, &cil, 4);
    poke(at[LAYOUT] + 0x1F8, mov, 5);
    g_set_rt = slot_swap(&ct[0x80 / 4], my_set_rt);
    g_set_ds = slot_swap(&ct[0x7C / 4], my_set_ds);
    g_get_vp = slot_swap(&ct[0x9C / 4], my_get_vp);
    g_present = gfx_wrap(GFX_PRESENT, my_present);
    g_draw = gfx_wrap(GFX_DRAW, my_draw), g_drawi = gfx_wrap(GFX_DRAW_INDEXED, my_drawi);
    g_drawii = gfx_wrap(GFX_DRAW_INDEXED_INSTANCED, my_drawii), g_drawn = gfx_wrap(GFX_DRAW_INSTANCED, my_drawn);
    say("upscaling add-on: in the game's renderer (targets, camera, viewports, samplers, shaders, its swap chain); the helper starts with the game's swap chain");
    return 1;
}
