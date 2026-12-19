// panel.c on the real game DLL: the game's OWN present method (called through its function table, as the engine calls
// it, with gfx.c's wrappers) puts the panel on the back buffer of a real software D3D11 swap chain, and the game's own
// mouse poll runs through the panel's redirect. Windows' key, cursor, window and clock functions are the test's
// (replaced at link time), so the panel is driven exactly as a player would, frame by frame.
// - Pictures: every page, pop-up, the counter and the label at 1280x720, 1920x1080 and 3840x2160 (a new device for
//   every size, as the game makes one), each frame's hash against REF: the frames build/panel/compare.c showed to be
//   byte for byte Rome II 2.4.1's panel (Rome2/src/fgpanel.c), the Culling pages excepted (Attila's decided new layout).
// - The D3D state put back, nothing held by the panel when its device goes or while nothing shows, a present inside a
//   present, panel_draw() onto the add-on's own target, the picks' callbacks, the pop-ups' order and 20 s, the key.
// - The game's input poll on stand-in DirectInput devices: its input record as the game's own poll makes it, and with the
//   cursor on the open panel as the game's poll makes it from a mouse state without wheel and buttons (2.4.1's effect).
// usage: panel_test <empire.retail.dll>
#include "t.h"
#include "../src/gfx.h"
#include "../src/gfx.sites.h"
#include "../src/panel.h"
#include "../src/panel.sites.h"
#include "../src/panel.bc.h"
#include <dxgi.h>

// ---- what the panel reads from Windows, as the test sets it (real = 1: Windows' own, for the cost measurement)
static POINT cur;
static int held[256], real;
static DWORD t_now = 1000000;
static HWND wnd;
static unsigned W, H;
static SHORT(WINAPI *w_key)(int);
static HWND(WINAPI *w_fg)(void);
static DWORD(WINAPI *w_tick)(void);
static SHORT WINAPI f_key(int vk) { return real ? w_key(vk) : vk >= 0 && vk < 256 && held[vk] ? (SHORT)0x8000 : 0; }
static HWND WINAPI f_fg(void) { return real ? (w_fg(), wnd) : wnd; }   // as in game: the game window is in front
static BOOL WINAPI f_cursor(POINT *p) { *p = cur; return TRUE; }
static BOOL WINAPI f_s2c(HWND h, POINT *p) { (void)h, (void)p; return TRUE; }
static int client_div = 1;   // 2: the window's client area is half the back buffer (a scaled window)
static BOOL WINAPI f_client(HWND h, RECT *r) { (void)h, *r = (RECT){0, 0, (LONG)(W / client_div), (LONG)(H / client_div)}; return TRUE; }
static DWORD WINAPI f_tick(void) { return real ? w_tick() : t_now; }
void *i_key __asm__("__imp__GetAsyncKeyState@4") = (void *)f_key;
void *i_fg __asm__("__imp__GetForegroundWindow@0") = (void *)f_fg;
void *i_cur __asm__("__imp__GetCursorPos@4") = (void *)f_cursor;
void *i_s2c __asm__("__imp__ScreenToClient@8") = (void *)f_s2c;
void *i_cl __asm__("__imp__GetClientRect@8") = (void *)f_client;
void *i_t __asm__("__imp__GetTickCount@0") = (void *)f_tick;

// ---- the add-on and the cull as the panel asks them (the values of build/panel/compare.c)
static struct panel_state s;
static unsigned fgmax = 3, srb = 1, fgb = 1, cull_den = 4;
static int dsr = 1, dfg = 1, calls, cull_calls, cull_last = -1;
void partcull_counts(unsigned *p, unsigned *k) { static unsigned n; n += 1000, *p = n, *k = n / cull_den; }
unsigned partcull_forced(void) { static unsigned n; return n += 30; }
void culling_pick(int c) { cull_calls++, cull_last = c; }
static unsigned a_rw(void) { return s.sr > 1 ? (W * 2 / 3) & ~1u : W; }
static unsigned a_rh(void) { return s.sr > 1 ? (H * 2 / 3) & ~1u : H; }
static unsigned a_fgmax(void) { return fgmax; }
static unsigned a_srb(void) { return srb; }
static unsigned a_fgb(void) { return fgb; }
static void a_caps(int *a, int *b) { *a = dsr, *b = dfg; }
static const wchar_t *a_gpu(void) { return L"NVIDIA GeForce RTX 5090"; }
static void cb_sr(int v) { calls++, s.sr = v; }
static void cb_fg(int v) { calls++, s.fg = v; }
static void cb_motion(int v) { calls++, s.motion = v; }
static void cb_cap(int v) { calls++, s.cap = v; }
static void cb_preset(int v) { calls++, s.preset = v; }
static void cb_sharp(int v) { calls++, s.sharp = v; }
static void cb_vsync(int v) { calls++, s.vsync = v; }
static void cb_fps(int v) { calls++, s.fps_corner = v; }
static void cb_tech(int a, int b) { calls++, s.sr_amd = a, s.fg_amd = b; }
static const struct panel_addon ADDON = {cb_sr, cb_fg, cb_motion, cb_cap, cb_preset, cb_sharp, cb_vsync, cb_fps, cb_tech, a_rw, a_rh, a_fgmax, a_srb, a_fgb, a_caps, a_gpu};
static int menus(void) { return 1; }

// ---- the frames build/panel/compare.c proved: hashes of the whole back buffer at 1280x720, 1920x1080, 3840x2160, each
// byte for byte Rome II 2.4.1's panel on the same input (the Culling pages: Attila's decided layout). The ones with this
// version's number or What's new text (whatsnew*, toast_whatsnew, label, closed_label_counter_*) hold version 2.5 and its
// What's new text: recorded from this panel on 2026-12-14 and looked at (compare.c proved them with 2.4.1's
// text). When the owner writes the text: PANEL_DUMP=1 writes build/panel/shot_<name>_<size>.bmp for those shots; look,
// then put the new hashes here.
static const struct { const char *name; unsigned h[3]; } REF[] = {
    {"cull_only_first", {0xDB398BF5, 0x4F9A40A5, 0xEC9013FA}},
    {"cull_only", {0xC1FDB84B, 0x8DC15E0E, 0xED0E71D3}},
    {"cull_off", {0xB6CA7D40, 0x27A1ED78, 0xC90A5AFA}},
    {"cull_unavailable", {0xAD875462, 0x3F9FB770, 0x3CBBB710}},
    {"cull_hover_defaults", {0xDA6142B9, 0x0738396A, 0xEBA6DD83}},
    {"whatsnew_cullonly", {0xC1F31139, 0x4C62B370, 0x07F85DCF}},
    {"whatsnew_hover_back", {0xBA81BDF2, 0xABA2A8B5, 0x74CFF3FF}},
    {"label", {0x94CDBB0B, 0x5F5A6C08, 0x697E914B}},
    {"toast_whatsnew", {0x570AE01B, 0xFC168576, 0x30851DAD}},
    {"toast_update1", {0xF3236433, 0xA945C5ED, 0x951F364F}},
    {"toast_update2", {0x8A248A0F, 0xCF84F23B, 0x59AA2C57}},
    {"closed_nothing", {0x1DDF9DC5, 0x19D35DC5, 0x03F79DC5}},
    {"page0_dlss", {0x9ED65FD4, 0x7BDC1D64, 0xA7D049F1}},
    {"page0_hover_defaults", {0x9963B516, 0xB9FFE4FC, 0x425ED695}},
    {"page0_hover_sr4", {0x4B01448C, 0x06E31FD4, 0x9534222E}},
    {"page0_sr_performance", {0xB8828696, 0x83A5C8CA, 0xD04C4B76}},
    {"page0_dropdown9", {0xA35B11DE, 0x045F4DAD, 0x519B745F}},
    {"page0_dropdown9_hover", {0xFF9C0C0D, 0xCD6F99F8, 0x48DA066A}},
    {"page0_dropdown10", {0xA5E48E9E, 0x3087E94B, 0x737D1CE9}},
    {"page0_fsr", {0xCD21AEBF, 0x3E0F7FD0, 0xB26ABC40}},
    {"page0_mixed", {0x9FC251F9, 0x3508B71F, 0xE336B477}},
    {"page0_nofg", {0x4755FCD9, 0xAF7F3EA1, 0x6601E71F}},
    {"page0_note", {0x89DD44F6, 0x8C7105C3, 0xEBEF0A52}},
    {"page0_defaults", {0x338581C0, 0x00188FB3, 0xA7D049F1}},
    {"cull_with_back", {0x2CC7A5C1, 0xD348267D, 0x42CEC419}},
    {"whatsnew", {0xC1F31139, 0x4C62B370, 0x07F85DCF}},
    {"whatsnew_update1", {0x223CCDE8, 0xE7B723AC, 0x5D6829A4}},
    {"whatsnew_update2", {0x0D94BB7F, 0xAE9E8AF9, 0xB39B7C4A}},
    {"closed_label_counter_tr", {0x794CEBA5, 0x822229F6, 0xCE8201CB}},
    {"closed_label_counter_tl", {0x20EDF589, 0x78E7F316, 0x2FE5D58B}},
    {"closed_label_counter_br", {0xBB4EA8DD, 0x8C29898A, 0xEDE1FF17}},
    {"toast_note", {0xE6F99999, 0xE58C9591, 0x9AA0643C}},
    {"closed_addon", {0x1DDF9DC5, 0x19D35DC5, 0x03F79DC5}},
};
static int si;   // which size

// ---- the game's renderer on a software device (as tests/gfx_test.c)
static uint8_t R[0x2000];
static void *engine_table[0x400];
static uint8_t engine[0x72000];
static uintptr_t no(void) { return 0; }
static void **rtable;
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static IDXGISwapChain *sc;
static ID3D11RenderTargetView *rtv_bb;
static ID3D11Texture2D *stg;
static int grab, nest, reached;
static unsigned last_hash;
typedef uintptr_t(__thiscall *present_fn)(uint8_t *, uintptr_t, uintptr_t);
static present_fn next_present;
static uintptr_t present(void) { return ((present_fn)rtable[0x134 / 4])(R, 0, 0); }   // as the engine calls it
static const char *g_dump;   // PANEL_DUMP=1: each What's new shot also as build/panel/shot_<name>_<size>.bmp, to look at
static unsigned hash_of(ID3D11Texture2D *t) {
    D3D11_MAPPED_SUBRESOURCE m;
    unsigned h = 2166136261u;
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)stg, (ID3D11Resource *)t);
    ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)stg, 0, D3D11_MAP_READ, 0, &m);
    for (unsigned y = 0; y < H; y++)
        for (const uint8_t *p = (const uint8_t *)m.pData + (size_t)y * m.RowPitch, *e = p + W * 4; p < e; p++) h = (h ^ *p) * 16777619u;
    if (g_dump) {   // top-down 32-bit BMP of the frame as drawn (the back buffer is RGBA, a BMP BGRA)
        char path[MAX_PATH];
        _snprintf(path, MAX_PATH, "build/panel/shot_%s_%d.bmp", g_dump, si);
        FILE *f = fopen(path, "wb");
        if (f) {
            BITMAPINFOHEADER bi = {sizeof bi, (LONG)W, -(LONG)H, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            BITMAPFILEHEADER fh = {0x4D42, (DWORD)(sizeof fh + sizeof bi + W * H * 4), 0, 0, sizeof fh + sizeof bi};
            fwrite(&fh, sizeof fh, 1, f), fwrite(&bi, sizeof bi, 1, f);
            for (unsigned y = 0; y < H; y++)
                for (const uint8_t *p = (const uint8_t *)m.pData + (size_t)y * m.RowPitch, *e = p + W * 4; p < e; p += 4) fputc(p[2], f), fputc(p[1], f), fputc(p[0], f), fputc(p[3], f);
            fclose(f);
        }
        g_dump = NULL;
    }
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)stg, 0);
    return h;
}
// After the panel drew (it wrapped the present method later, so it runs first), before the game's Present.
static uintptr_t __thiscall reader(uint8_t *r, uintptr_t a, uintptr_t b) {
    reached++;
    if (nest) nest = 0, present();   // a present inside the present (another program's message pump)
    if (grab) {
        ID3D11Texture2D *bb;
        IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&bb);
        last_hash = hash_of(bb), grab = 0;
        ID3D11Texture2D_Release(bb);
    }
    return next_present(r, a, b);
}
static uintptr_t __thiscall nop_present(uint8_t *r, uintptr_t a, uintptr_t b) { (void)r, (void)a, (void)b; return 1; }
static const FLOAT sky[4] = {0.35f, 0.45f, 0.55f, 1};
static void frame(void) { t_now += 16, ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv_bb, sky), present(); }
static unsigned grabbed(void) { grab = 1, frame(); return last_hash; }

// ---- a device as the game makes one; and its end through the game's shutdown thunk (gfx.c's listeners first)
extern void *g_gfx_shutdown;
static ULONG last_count;
static DWORD gdi_base, gdi_gone;
static void *vt_sc[18], *vt_dev[43], *vt_ctx[115];   // the swap chain's, the device's and the context's function tables (every method)
static DWORD gdi(void) { return GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS); }
static ULONG dev_count(void) { return ID3D11Device_AddRef(dev), ID3D11Device_Release(dev); }
static void __thiscall shutdown_stand_in(uint8_t *r) {   // the game's: device, context and swap chain released, fields 0
    gdi_gone = gdi();
    IDXGISwapChain_Release(sc), ID3D11DeviceContext_Release(ctx), last_count = ID3D11Device_Release(dev);
    *(void **)(r + 0x138) = *(void **)(r + 0x13C) = *(void **)(r + 0x1D0 + 8) = NULL, dev = NULL;
}
static void device(unsigned w, unsigned h, DXGI_FORMAT format) {
    if (dev) {
        ID3D11RenderTargetView_Release(rtv_bb), ID3D11Texture2D_Release(stg);
        ((void(__thiscall *)(uint8_t *))rtable[0x78 / 4])(R);
        CHECK(last_count == 0, "%ux%u: the device lives on after the game released it (%lu references: the panel kept an object of it)", W, H, last_count);
        CHECK(gdi_gone == gdi_base, "%ux%u: %lu GDI objects when the device went, %lu before the panel drew", W, H, gdi_gone, gdi_base);
    }
    W = w, H = h;
    DXGI_SWAP_CHAIN_DESC d = {.BufferDesc = {W, H, {0, 1}, format, 0, 0}, .SampleDesc = {1, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 1,
                              .OutputWindow = wnd, .Windowed = TRUE};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, NULL, 0, D3D11_SDK_VERSION, &d, &sc, &dev, NULL, &ctx);
    if (hr) printf("FAIL: no software D3D11 device (%08lX)\n", hr), ExitProcess(1);
    *(void **)(R + 0x138) = dev, *(void **)(R + 0x13C) = sc, *(void **)(R + 0x1D0 + 8) = ctx, *(HWND *)(R + 0x1BB8) = wnd, R[0x1BBC] = 1;
    ID3D11Texture2D *bb;
    IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&bb);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)bb, NULL, &rtv_bb);
    D3D11_TEXTURE2D_DESC td;
    ID3D11Texture2D_GetDesc(bb, &td);
    ID3D11Texture2D_Release(bb);
    td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Device_CreateTexture2D(dev, &td, NULL, &stg);
    gdi_base = gdi();
    memcpy(vt_sc, *(void ***)sc, sizeof vt_sc), memcpy(vt_dev, *(void ***)dev, sizeof vt_dev), memcpy(vt_ctx, *(void ***)ctx, sizeof vt_ctx);
}

// ---- inputs: places in u inside the panel's picture (its top left at 3 % / 8 % of the frame, less 20u)
static float u;
static int px, py;
static void at(float x, float y) {
    u = H / 1080.0f, px = (int)(W * 0.03f - 20 * u), py = (int)(H * 0.08f - 20 * u);
    cur.x = (px + (int)(x * u)) / client_div, cur.y = (py + (int)(y * u)) / client_div;
}
static void park(void) { cur.x = cur.y = 0; }
static void press(int vk) { held[vk] = 1, frame(), held[vk] = 0, frame(); }
static void click(float x, float y) { at(x, y), frame(), press(VK_LBUTTON); }
static void wait_ms(unsigned ms) { t_now += ms, frame(); }
static unsigned ref(const char *name) {
    for (unsigned i = 0; i < sizeof REF / sizeof REF[0]; i++)
        if (!strcmp(REF[i].name, name)) return REF[i].h[si];
    return 0;
}
// the What's new page's Back button: 26 units higher for each line under five (panel.c: the page is 150 + lines x 26 high)
enum { WN_LINES = 5, BACK_Y = 284 - (5 - WN_LINES) * 26 };
static void shot(const char *name) {
    frame();
    if (getenv("PANEL_DUMP") && (strstr(name, "whatsnew") || strstr(name, "label"))) g_dump = name;
    unsigned h = grabbed();
    CHECK(h == ref(name), "%ux%u %s: frame %08X, the proved one %08X", W, H, name, h, ref(name));
}

// Without the add-on: Culling, What's new, the label, the pop-ups.
static void part_a(void) {
    press(VK_F8), park(), shot("cull_only_first");
    wait_ms(600), shot("cull_only");   // the share line needs two samples 500 ms apart
    panel_culling(0, 1), shot("cull_off");
    panel_culling(1, 0), shot("cull_unavailable");
    panel_culling(1, 1);
    at(634, 54), shot("cull_hover_defaults");
    click(524, 54), park(), shot("whatsnew_cullonly");
    at(106, BACK_Y), shot("whatsnew_hover_back");
    click(106, BACK_Y), park();
    if (si == 0) {   // Culling: a pick, Defaults, and the counter "right now" with no redraw from the mouse
        click(642, 117), park();
        CHECK(cull_calls == 1 && cull_last == 2, "a click on Normal: culling_pick called %d times, last with %d", cull_calls, cull_last);
        click(642, 117), click(634, 54), park();
        CHECK(cull_calls == 2 && cull_last == 1, "Normal again, then Defaults: culling_pick called %d times, last with %d (want 2, 1: Light)", cull_calls, cull_last);
        panel_culling(1, 1), cull_den = 2, wait_ms(600), wait_ms(600);
        unsigned h = grabbed();
        CHECK(h != ref("cull_only"), "the Culling counter stands still while the mouse rests");
        cull_den = 4, wait_ms(600), wait_ms(600), frame();
        CHECK(grabbed() == ref("cull_only"), "the Culling counter does not come back to the cull's share");
    }
    press(VK_F8), g_fgp_menu_label = menus, shot("label");
    g_fgp_menu_label = NULL;
    panel_whatsnew(), shot("toast_whatsnew");
    if (si == 0) {
        wait_ms(19900);
        CHECK(grabbed() == ref("toast_whatsnew"), "a pop-up gone before its 20 s");
    }
    wait_ms(20000);
    panel_update(1), shot("toast_update1"), wait_ms(20000);
    panel_update(2), shot("toast_update2"), wait_ms(20000);
    panel_update(0), shot("closed_nothing");
}
// With the add-on: the upscaling page, its lists, the AMD FSR variants, a note, Defaults, the counter.
static void part_b(void) {
    s = (struct panel_state){.sr = 2, .fg = 1, .motion = 1, .cap = 1, .cap_fps = 120, .presets_ok = 1, .sharp = 1, .vsync = 1, .vsync_ok = 1};
    panel_addon(&ADDON), panel_state(&s), panel_fps(87, 174);
    press(VK_F8), park(), shot("page0_dlss");
    if (si == 1) {   // the add-on's own frame: panel_draw onto its 1280x720 target gives the 1280x720 picture; the game's present after it is left alone
        D3D11_TEXTURE2D_DESC td = {1280, 720, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        ID3D11Texture2D *t, *keep = stg;
        ID3D11RenderTargetView *v;
        ID3D11Device_CreateTexture2D(dev, &td, NULL, &t), ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)t, NULL, &v);
        td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Device_CreateTexture2D(dev, &td, NULL, &stg);
        W = 1280, H = 720;   // what the add-on says it renders at goes with the target
        ID3D11DeviceContext_ClearRenderTargetView(ctx, v, sky), panel_draw((struct ID3D11RenderTargetView *)v, 1280, 720);
        unsigned h = hash_of(t);
        si = 0;
        unsigned want = ref("page0_dlss");
        si = 1;
        CHECK(h == want, "panel_draw onto a 1280x720 target: %08X, the 1280x720 page %08X", h, want);
        ID3D11Texture2D_Release(stg), stg = keep, W = 1920, H = 1080;
        CHECK(grabbed() == ref("closed_addon"), "the game's present after panel_draw drew the panel again");
        shot("page0_dlss");
        ID3D11RenderTargetView_Release(v), ID3D11Texture2D_Release(t);
    }
    at(634, 54), shot("page0_hover_defaults");
    at(626, 233), shot("page0_hover_sr4");
    calls = 0, click(626, 233), park(), shot("page0_sr_performance");
    CHECK(calls == 1 && s.sr == 4, "a click on Performance: %d calls, sr %d", calls, s.sr);
    click(626, 233), click(563, 233), park();
    CHECK(calls == 2 && s.sr == 3, "Performance again, then Balanced: %d calls, sr %d (want 2 calls, 3)", calls, s.sr);
    click(533, 117), shot("page0_dropdown9");
    at(533, 189), shot("page0_dropdown9_hover");
    click(300, 50), click(533, 175), shot("page0_dropdown10");
    click(300, 50), park();
    CHECK(calls == 2 && !s.sr_amd && !s.fg_amd, "opening and closing the lists picked something");
    srb = 2, fgb = 2, s.sr_amd = 1, s.fg_amd = 1, s.sharp = 3, panel_state(&s), shot("page0_fsr");
    srb = 1, fgb = 2, s.sr_amd = 0, s.fg_amd = 1, panel_state(&s), shot("page0_mixed");
    fgb = 1, s.fg_amd = 0, s.sharp = 1, fgmax = 0, dfg = 0, s.fg = 0, s.motion = -2, panel_state(&s), shot("page0_nofg");
    fgmax = 3, dfg = 1, s.fg = 1, s.motion = 1, s.presets_ok = 0, s.vsync_ok = 0, panel_state(&s), panel_note(L"The upscaling add-on did not start"
        L" - see rome2fix.log in the game folder. Choices made here are saved."), shot("page0_note");
    s.presets_ok = 1, s.vsync_ok = 1, panel_state(&s), panel_note(NULL);
    s.sr = 4, s.cap = 0, s.preset = 3, s.sharp = 0, s.vsync = 0, s.sr_amd = 1, panel_state(&s), click(634, 54), park(), shot("page0_defaults");
    struct panel_state want = {.sr = si == 2 ? 2 : 1, .fg = 1, .motion = 1, .cap = 1, .cap_fps = 120, .presets_ok = 1, .sharp = 1, .vsync = 1, .vsync_ok = 1};
    CHECK(!memcmp(&s, &want, sizeof s), "Defaults (RTX 5090 at %u lines): sr %d fg %d motion %d cap %d preset %d sharp %d vsync %d tech %d %d", H, s.sr, s.fg, s.motion,
          s.cap, s.preset, s.sharp, s.vsync, s.sr_amd, s.fg_amd);
    click(414, 54), park(), wait_ms(600), shot("cull_with_back");
    click(524, 54), park(), shot("whatsnew");
    panel_update(1), shot("whatsnew_update1");
    panel_update(2), shot("whatsnew_update2");
    panel_update(0);
    click(106, BACK_Y), park(), press(VK_F8);
    s.fps_corner = 2, panel_state(&s), g_fgp_menu_label = menus, shot("closed_label_counter_tr");
    s.fps_corner = 1, panel_state(&s), shot("closed_label_counter_tl");
    s.fps_corner = 4, panel_state(&s), shot("closed_label_counter_br");
    s.fps_corner = 0, panel_state(&s), g_fgp_menu_label = NULL;
    panel_note(L"The upscaling add-on did not start - see rome2fix.log in the game folder. Choices made here are saved."), shot("toast_note"), wait_ms(20000);
    panel_note(NULL), shot("closed_addon");
}

// Every D3D state the panel's draw changes, set to known objects first: the same objects (and reference counts) after.
static void state_kept(void) {
    D3D11_TEXTURE2D_DESC td = {64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    ID3D11Texture2D *tex, *tex2, *tex3, *tex4, *depth;   // one texture per view: D3D refuses one bound twice as output, or as output and input
    ID3D11RenderTargetView *rt[8] = {0};
    ID3D11UnorderedAccessView *ua[8] = {0};
    ID3D11DepthStencilView *ds;
    ID3D11ShaderResourceView *srv;
    ID3D11BlendState *blend;
    ID3D11RasterizerState *raster;
    ID3D11DepthStencilState *dss;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11InputLayout *layout = NULL;
    ID3D11Device_CreateTexture2D(dev, &td, NULL, &tex), ID3D11Device_CreateTexture2D(dev, &td, NULL, &tex2), ID3D11Device_CreateTexture2D(dev, &td, NULL, &tex3), ID3D11Device_CreateTexture2D(dev, &td, NULL, &tex4);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)tex, NULL, &rt[0]);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)tex4, NULL, &rt[2]);   // a gap at slot 1
    ID3D11Device_CreateUnorderedAccessView(dev, (ID3D11Resource *)tex2, NULL, &ua[3]);
    ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)tex3, NULL, &srv);
    td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Device_CreateTexture2D(dev, &td, NULL, &depth);
    ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)depth, NULL, &ds);
    D3D11_BLEND_DESC bd = {.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 7}};
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_WIREFRAME, D3D11_CULL_FRONT, TRUE, 3, 0, 0, FALSE, TRUE, FALSE, FALSE};
    D3D11_DEPTH_STENCIL_DESC dd = {TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_LESS, TRUE, 0xF0, 0x0F, {1, 1, 1, 8}, {1, 1, 1, 8}};
    ID3D11Device_CreateBlendState(dev, &bd, &blend), ID3D11Device_CreateRasterizerState(dev, &rd, &raster), ID3D11Device_CreateDepthStencilState(dev, &dd, &dss);
    ID3D11Device_CreateVertexShader(dev, panel_vs, sizeof panel_vs, NULL, &vs), ID3D11Device_CreatePixelShader(dev, panel_ps, sizeof panel_ps, NULL, &ps);
    ID3D11Device_CreateInputLayout(dev, NULL, 0, panel_vs, sizeof panel_vs, &layout);   // the game's draws have one; this vertex shader takes none
    static const UINT keep[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    D3D11_VIEWPORT vp[3] = {{1, 2, 30, 40, 0.1f, 0.9f}, {5, 6, 7, 8, 0, 1}, {0, 0, 64, 64, 0.5f, 0.5f}};
    FLOAT factor[4] = {0.1f, 0.2f, 0.3f, 0.4f};
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(ctx, 3, rt, ds, 3, 1, ua + 3, keep);
    ID3D11DeviceContext_OMSetBlendState(ctx, blend, factor, 0x1234);
    ID3D11DeviceContext_RSSetViewports(ctx, 3, vp);
    ID3D11DeviceContext_RSSetState(ctx, raster);
    ID3D11DeviceContext_OMSetDepthStencilState(ctx, dss, 7);
    ID3D11DeviceContext_VSSetShader(ctx, vs, NULL, 0), ID3D11DeviceContext_PSSetShader(ctx, ps, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(ctx, layout), ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 1, &srv);
    IUnknown *obj[] = {(IUnknown *)rt[0], (IUnknown *)rt[2], (IUnknown *)ua[3], (IUnknown *)ds, (IUnknown *)blend, (IUnknown *)raster, (IUnknown *)dss,
                       (IUnknown *)vs, (IUnknown *)ps, (IUnknown *)srv, (IUnknown *)layout};
    enum { NOBJ = sizeof obj / sizeof obj[0] };
    ULONG count[NOBJ];
    for (int i = 0; i < NOBJ; i++) count[i] = obj[i] ? (obj[i]->lpVtbl->AddRef(obj[i]), obj[i]->lpVtbl->Release(obj[i])) : 0;
    uint8_t game_ctx[0x1270];
    memcpy(game_ctx, R + 0x1D0, sizeof game_ctx);

    for (int pass = 0; pass < 2; pass++) {   // as the test bound it, then after a present (the panel is open: it draws in there)
    const char *when = pass ? "not put back" : "not bound by the test";
    if (pass) reached = 0, present();
    ID3D11RenderTargetView *rt2[8];
    ID3D11UnorderedAccessView *ua2[8] = {0};
    ID3D11DepthStencilView *ds2;
    ID3D11BlendState *blend2;
    ID3D11RasterizerState *raster2;
    ID3D11DepthStencilState *dss2;
    ID3D11VertexShader *vs2;
    ID3D11PixelShader *ps2;
    ID3D11GeometryShader *gs2;
    ID3D11HullShader *hs2;
    ID3D11DomainShader *dsh2;
    ID3D11InputLayout *layout2;
    ID3D11ShaderResourceView *srv2;
    D3D11_PRIMITIVE_TOPOLOGY topo2;
    D3D11_VIEWPORT vp2[16];
    FLOAT factor2[4];
    UINT mask2, ref2, nvp = 16;
    ID3D11DeviceContext_OMGetRenderTargets(ctx, 8, rt2, &ds2);
    ID3D11DeviceContext_OMGetRenderTargetsAndUnorderedAccessViews(ctx, 0, NULL, NULL, 3, 5, ua2 + 3);
    ID3D11DeviceContext_OMGetBlendState(ctx, &blend2, factor2, &mask2);
    ID3D11DeviceContext_RSGetViewports(ctx, &nvp, vp2);
    ID3D11DeviceContext_RSGetState(ctx, &raster2);
    ID3D11DeviceContext_OMGetDepthStencilState(ctx, &dss2, &ref2);
    ID3D11DeviceContext_VSGetShader(ctx, &vs2, NULL, NULL), ID3D11DeviceContext_PSGetShader(ctx, &ps2, NULL, NULL), ID3D11DeviceContext_GSGetShader(ctx, &gs2, NULL, NULL);
    ID3D11DeviceContext_HSGetShader(ctx, &hs2, NULL, NULL), ID3D11DeviceContext_DSGetShader(ctx, &dsh2, NULL, NULL);
    ID3D11DeviceContext_IAGetInputLayout(ctx, &layout2), ID3D11DeviceContext_IAGetPrimitiveTopology(ctx, &topo2);
    ID3D11DeviceContext_PSGetShaderResources(ctx, 0, 1, &srv2);
    CHECK(!pass || reached == 1, "the present did not reach the game's method once (%d)", reached);
    CHECK(rt2[0] == rt[0] && !rt2[1] && rt2[2] == rt[2] && !rt2[3] && ds2 == ds, "render targets / depth %s", when);
    CHECK(ua2[3] == ua[3] && !ua2[4], "the unordered-access view bound with the targets %s", when);
    CHECK(blend2 == blend && !memcmp(factor2, factor, sizeof factor) && mask2 == 0x1234, "blend state / factor / mask %s", when);
    CHECK(nvp == 3 && !memcmp(vp2, vp, sizeof vp), "viewports %s (%u)", when, nvp);
    CHECK(raster2 == raster && dss2 == dss && ref2 == 7, "raster / depth-stencil state or stencil reference %s", when);
    CHECK(vs2 == vs && ps2 == ps && !gs2 && !hs2 && !dsh2, "shaders %s", when);
    CHECK(layout2 == layout && topo2 == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST && srv2 == srv, "input layout / topology / pixel shader resource 0 %s", when);
    CHECK(!memcmp(game_ctx, R + 0x1D0, sizeof game_ctx), "the game's context object (its record of what is bound) was written");
    for (int i = 0; i < 8; i++)
        if (rt2[i]) ID3D11RenderTargetView_Release(rt2[i]);
    IUnknown *got[] = {(IUnknown *)ua2[3], (IUnknown *)ds2, (IUnknown *)blend2, (IUnknown *)raster2, (IUnknown *)dss2, (IUnknown *)vs2, (IUnknown *)ps2, (IUnknown *)gs2,
                       (IUnknown *)hs2, (IUnknown *)dsh2, (IUnknown *)srv2, (IUnknown *)layout2};
    for (unsigned i = 0; i < sizeof got / sizeof got[0]; i++)
        if (got[i]) got[i]->lpVtbl->Release(got[i]);
    }
    for (int i = 0; i < NOBJ; i++) {
        ULONG n = obj[i] ? (obj[i]->lpVtbl->AddRef(obj[i]), obj[i]->lpVtbl->Release(obj[i])) : 0;
        CHECK(n == count[i], "object %d: %lu references before the panel drew, %lu after", i, count[i], n);
    }
    ID3D11DeviceContext_ClearState(ctx);
    for (int i = 0; i < NOBJ; i++)
        if (obj[i]) obj[i]->lpVtbl->Release(obj[i]);
    ID3D11Texture2D_Release(tex), ID3D11Texture2D_Release(tex2), ID3D11Texture2D_Release(tex3), ID3D11Texture2D_Release(tex4), ID3D11Texture2D_Release(depth);
}

// The game's input poll on stand-in DirectInput devices (keyboard and mouse), through the panel's redirect: al and the
// input record it writes (x, y, wheel as floats, three button bytes) against the game's own poll run directly on the
// same answers; with the cursor on the open panel, against the game's poll on a mouse state without wheel and buttons
// (what 2.4.1's DirectInput filter gave the game).
static uint8_t mouse_read[16];
static HRESULT kb_hr, mouse_hr;
static HRESULT __stdcall di_state(void *self, DWORD n, void *to) {
    (void)self;
    if (n == 16) return memcpy(to, mouse_read, 16), mouse_hr;
    return memset(to, 0, n), kb_hr;
}
static HRESULT __stdcall di_fail(void *self) { (void)self; return E_FAIL; }   // Acquire after lost input: fails
static HRESULT __stdcall di_ok(void *self) { (void)self; return S_OK; }
static void *di_vt[16];
static void *di_dev = di_vt;
static void mouse(uint8_t *poll_call, uint8_t *game_poll) {
    void **kb = *(void ***)(game_poll + 0x33), **ms = *(void ***)(game_poll + 0x7E), *kb_was = *kb, *ms_was = *ms;   // mov ecx,[keyboard] / [mouse]
    uint8_t *record = *(uint8_t **)(game_poll + 0x27) - 8;   // x, y, wheel, buttons
    uintptr_t(__cdecl *poll)(void) = call_target(poll_call), (__cdecl *game)(void) = (void *)game_poll;
    di_vt[0x24 / 4] = (void *)di_state, di_vt[0x1C / 4] = (void *)di_fail, di_vt[0x20 / 4] = (void *)di_ok, *kb = *ms = &di_dev;
    CHECK((uint8_t *)poll != game_poll, "the input poll still calls the game's own function directly");
    static const uint8_t states[3][16] = {{5, 0, 0, 0, 0xFD, 0xFF, 0xFF, 0xFF, 120, 0, 0, 0, 0x80, 0x80, 0, 0x80},
                                          {0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0},
                                          {0xF6, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0x10, 0xFF, 0xFF, 0xFF, 0x80, 0, 0x80, 0x01}};
    static const HRESULT answers[3][2] = {{S_OK, S_OK}, {S_OK, (HRESULT)0x8007001E}, {E_FAIL, S_OK}};   // keyboard, mouse: read; mouse lost; keyboard failed
    struct { int open, on_card; } when[] = {{0, 0}, {1, 1}, {1, 0}};
    for (int k = 0; k < 3; k++) {
        if (when[k].open) press(VK_F8);
        when[k].on_card ? at(200, 200) : park(), frame();
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) {
                uint8_t want[16], got[16];
                kb_hr = answers[j][0], mouse_hr = answers[j][1];
                memcpy(mouse_read, states[i], 16);
                if (when[k].on_card) memset(mouse_read + 8, 0, 8);   // 2.4.1: lZ and rgbButtons blanked in DirectInput's answer
                memset(record, 0x55, 16);
                uintptr_t r0 = game() & 0xFF;
                memcpy(want, record, 16), memcpy(mouse_read, states[i], 16), memset(record, 0x55, 16);
                uintptr_t r1 = poll() & 0xFF;
                memcpy(got, record, 16);
                CHECK(r0 == r1 && !memcmp(want, got, 16), "input poll, panel %s, cursor %s the card, state %d, answers %d: al %u / game's %u, wheel %08X / %08X, buttons %02X %02X %02X / %02X %02X %02X",
                      when[k].open ? "open" : "closed", when[k].on_card ? "on" : "off", i, j, (unsigned)r1, (unsigned)r0, *(unsigned *)(got + 8), *(unsigned *)(want + 8),
                      got[12], got[13], got[14], want[12], want[13], want[14]);
            }
        if (when[k].open) press(VK_F8);
    }
    *kb = kb_was, *ms = ms_was, park();
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *e_present = site(&S_gfx_e_present), *r_present = site(&S_gfx_r_present), *rt = site(&S_gfx_r_table), *ct = site(&S_gfx_c_table);
    uint8_t *poll_call = site(&S_panel_mouse_call), *game_poll = site(&S_panel_di_poll);
    CHECK(e_present && r_present && rt && ct && poll_call && game_poll, "the game's code is not the known code");
    if (t_failed) return t_done("panel");
    poll_call += 0x11;   // the call of the poll in the stretch
    rtable = *(void ***)(rt + 0xB);
    void **ctable = *(void ***)(ct + 0x42);
    engine_table[0x304 / 4] = (void *)no, *(void ***)engine = engine_table, **(void ****)(r_present + 0x1A) = (void **)engine;
    *(void ***)R = rtable, *(void ***)(R + 0x1D0) = ctable, *(uint8_t **)(R + 0x1D4) = R, *(uint32_t *)(R + 0x1624) = 1;
    **(uint8_t ***)(e_present + 0xA9) = R;
    wnd = CreateWindowExA(0, "STATIC", "panel test", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    {   // GDI keeps one object of its own after a process's first text: drawn once here, so the counts below are the panel's
        HDC dc = CreateCompatibleDC(NULL);
        RECT r = {0, 0, 8, 8};
        DrawTextW(dc, L"x", -1, &r, DT_SINGLELINE);
        DeleteDC(dc);
    }
    panel_culling(1, 1);   // as the loader says it: Light, available
    CHECK(gfx_install() == 1, "gfx_install");
    next_present = gfx_wrap(GFX_PRESENT, reader);
    CHECK(panel_install() == 1, "panel_install");
    g_gfx_shutdown = (void *)shutdown_stand_in;   // the game's own shutdown walks engine state this renderer does not have

    // a back buffer the panel does not draw on: nothing drawn, the key not taken, nothing made
    device(1280, 720, DXGI_FORMAT_B8G8R8A8_UNORM);
    frame();
    unsigned plain = grabbed();
    press(VK_F8), frame();
    CHECK(grabbed() == plain, "the panel drew on a back buffer that is not R8G8B8A8_UNORM");
    for (si = 0; si < 3; si++) {   // a new device for every size, as the game makes one
        static const unsigned size[3][2] = {{1280, 720}, {1920, 1080}, {3840, 2160}};
        device(size[si][0], size[si][1], DXGI_FORMAT_R8G8B8A8_UNORM);
        ULONG n = dev_count();
        for (int i = 0; i < 4; i++) frame();
        CHECK(gdi() == gdi_base && dev_count() == n, "%ux%u: GDI objects (%lu, %lu before) or D3D objects (%lu references, %lu before) made while nothing showed", W, H,
              gdi(), gdi_base, dev_count(), n);
        part_a();
    }
    for (si = 0; si < 3; si++) {
        static const unsigned size[3][2] = {{1280, 720}, {1920, 1080}, {3840, 2160}};
        device(size[si][0], size[si][1], DXGI_FORMAT_R8G8B8A8_UNORM);
        part_b();
        if (si != 1) continue;
        // 1920x1080, the panel closed and nothing showing: everything let go 2 s after it last showed
        wait_ms(2100), frame();
        CHECK(gdi() == gdi_base, "nothing shows for 2 s: %lu GDI objects still held (%lu before the panel drew)", gdi(), gdi_base);
        // pop-ups: a newer version first, then What's new, then the note; 20 s each; opening the panel ends them all
        panel_note(L"The upscaling add-on did not start - see rome2fix.log in the game folder."), panel_whatsnew(), panel_update(1);
        shot("toast_update1"), wait_ms(20000), shot("toast_whatsnew"), wait_ms(20000);
        unsigned h = grabbed();
        CHECK(h != ref("closed_addon"), "the note's pop-up did not come third");
        wait_ms(20000), shot("closed_addon");
        panel_whatsnew(), panel_update(2), frame(), press(VK_F8), press(VK_F8), panel_update(0), panel_note(NULL), shot("closed_addon");
        // another key: F8 does nothing, the new one opens and closes
        panel_key(VK_F11, L"F11"), press(VK_F8), frame();
        CHECK(grabbed() == ref("closed_addon"), "F8 still opens the panel after panel_key(F11)");
        press(VK_F11), frame();
        CHECK(grabbed() != ref("closed_addon"), "the panel's own key does not open it");
        press(VK_F11), panel_key(VK_F8, L"F8"), shot("closed_addon");
        // the open page: the D3D state kept, a present inside the present drawn on once, the game's mouse
        press(VK_F8), park(), wait_ms(600), shot("cull_with_back");
        state_kept();
        nest = 1, frame(), frame();
        nest = 1, grab = 1, reached = 0, frame();
        CHECK(reached == 2 && last_hash == ref("cull_with_back"), "a present inside the present: the game's method reached %d times, frame %08X (once drawn: %08X)",
              reached, last_hash, ref("cull_with_back"));
        press(VK_F8), mouse(poll_call, game_poll), shot("closed_addon");
        // a window scaled to half the back buffer: the cursor in its client area still finds the button under it
        s.sr = 2, panel_state(&s), panel_addon(&ADDON), press(VK_F8), client_div = 2, at(634, 54), shot("page0_hover_defaults");   // (Defaults had made it DLAA)
        client_div = 1, park(), press(VK_F8), shot("closed_addon");
        // nothing of the panel holds the back buffer: the game could resize its swap chain right after a drawn frame
        ID3D11RenderTargetView_Release(rtv_bb);
        HRESULT hr = IDXGISwapChain_ResizeBuffers(sc, 1, W, H, DXGI_FORMAT_R8G8B8A8_UNORM, 0);
        CHECK(hr == S_OK, "ResizeBuffers after a drawn frame: %08lX (a reference to the back buffer is held)", hr);
        ID3D11Texture2D *bb;
        IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&bb);
        ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)bb, NULL, &rtv_bb), ID3D11Texture2D_Release(bb);
        // no function table of Windows' objects written (other mods' hooks there stay as they are)
        CHECK(!memcmp(vt_sc, *(void ***)sc, sizeof vt_sc) && !memcmp(vt_dev, *(void ***)dev, sizeof vt_dev) && !memcmp(vt_ctx, *(void ***)ctx, sizeof vt_ctx),
              "a function table of the swap chain, the device or the context changed");
    }
    // what the present costs while nothing shows: the panel's wrapper with Windows' own key and clock functions (the
    // game's method behind it replaced by a no-op), less the test's reader alone
    next_present = nop_present, real = 1;
    w_key = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), "GetAsyncKeyState"), w_fg = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), "GetForegroundWindow");
    w_tick = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetTickCount");
    LARGE_INTEGER f, t0, t1, t2;
    enum { N = 20000 };
    double ns = 1e9;
    QueryPerformanceFrequency(&f);
    for (int round = 0; round < 7; round++) {   // the best of 7: other programs' time slices left out
        QueryPerformanceCounter(&t0);
        for (int i = 0; i < N; i++) present();
        QueryPerformanceCounter(&t1);
        for (int i = 0; i < N; i++) reader(R, 0, 0);
        QueryPerformanceCounter(&t2);
        double r = ((t1.QuadPart - t0.QuadPart) - (t2.QuadPart - t1.QuadPart)) * 1e9 / f.QuadPart / N;
        ns = r < ns ? r : ns;
    }
    printf("a present with nothing showing costs the panel %.0f ns\n", ns);
    CHECK(ns < 5000, "the closed panel costs %.0f ns a frame", ns);
    CHECK(!GetModuleHandleA("d3dcompiler_47.dll") && !GetModuleHandleA("d3dcompiler_43.dll"), "a shader compiler was loaded");
    DestroyWindow(wnd);
    return t_done("panel");
}
