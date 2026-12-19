// The battle's unit cards are drawn from a cache. The game walks its whole UI tree every frame and builds every element
// again; the cards (the component cards_panel under battle_orders) are most of that. Here the game draws them into
// textures about 15 times a second and whenever mouse buttons or keys are used or the cursor is over them, and in the
// frames between two draws the textures go over the scene (Attila: 0.83 ms a frame less in a 110 fps battle).
//
// How the picture stays the game's. A draw of the cards leaves "what was there x k + a" on the target, cut off at 1
// (the cards' three blend states: over, multiply, additive); so do any number of them one after the other: the least of
// (target x K + A) and a limit C. While the game draws the panel its target is a half-float texture cleared to black, and
// every draw is made twice more, with the game's own states: into a half-float one cleared to white, and into one of
// the target's own kind cleared to white. The first two never cut off: they end as A and K + A. The third does what the
// game's target does, step for step: it ends as what the game leaves on white, which is the limit where there is one.
// Showing them is target x (white - black) + black, then the least of that and the third: the game's own result for
// whatever is behind, colour and alpha, but for the rounding (the game rounds to 8 bits after every draw).
// The textures are the target's size and the game's viewport stays as it is: every draw lands in them where it would
// have landed on the target, whatever the game's layout units are (Rome II scales them again in its projection by the
// player's ui_scale: 2.3's lesson). What is shown is the box of what the panel drew: the corners of the quads the game's
// sprite batch sends (clip space) through the game's viewport, as 2.3 measured them in game.
// A draw that is not of that kind (blending that reads the target or is not a sum, a depth or stencil test, a target or
// viewport of its own, a copy into or out of the target, a draw past the game's draw methods) ends it on the spot: what
// was drawn so far is put on the game's target, the rest is drawn the game's way, and so is the panel from then on.
//
// In the game (Steam and GOG; notes/uicache.md has how each was read; the beta's UI code is another compile: not there):
// - Component::Draw (thiscall: DrawDetails *, time, bool, bool; ret 10h; al = 1) is the one draw function of every UI
//   component, in the vtable slot 1 of its two classes, called through that slot only. Its first instruction (mov eax,
//   [abs]: 5 bytes, no relative operand) is the jump to draw_stub, which passes every component but the cards on
//   untouched. A component: name +70h (the game's string: length, capacity, text), parent +7Ch, position +94h (layout
//   units), visible +E5h; Width() / Height() are the game's.
// - DrawDetails +0 is the sprite batch the component draws with. The batch gathers quads (records of 74h bytes from +64h,
//   x and y in clip space first, their count at +714E4h) and sends them to D3D only when the next quad has another state
//   (its "set technique", vtable slot 8, calls the flush on itself). So at the panel's two edges the batch is flushed
//   with the game's own function: before, or the quads of the component before it land in the cache; after, or the
//   panel's last quads land on the screen. The flush's first 6 bytes jump to flush_stub: while a panel is redrawn it
//   takes the box of the records the flush is about to draw (whichever batch it is), and counts that a flush is on.
// - The flush draws through the game's context object (gfx_ctx(); D3D's context at +8) with its DrawIndexed method, an
//   entry of the context object's table, which gfx wraps: the four draw entries are wrapped here and pass every draw on
//   at once unless the panel is redrawn. The context object counts its draws (+1260h, in its four draw methods), its
//   copies (four D3D CopyResource / CopySubresourceRegion calls in the back end, each followed by the count) and its
//   clear; nothing else does. The four copy calls are redirected here: a copy into or out of the game's target cannot be
//   cached, another (a texture the cards draw with, filled: Attila in game, 2026-11-29) is the game's to make. So a
//   count of the panel that did not come here is a clear.
// - Component::Draw keeps its clip rectangles in globals without a lock, and the batch its quads: the UI is drawn by
//   one thread at a time, which is all the state below needs.
//@ uic_draw      0x1048FB0 0x9AC   Component::Draw, whole (its thread-safe static's set-up included); ret 10h, al = 1; children through [vtable+4] at +0x84C
//@ uic_width     0x1062620 0x26    thiscall () -> float in st0: [[this+A8h]+28h], 0 without a state
//@ uic_height    0x104DE60 0x26    the same, +2Ch
//@ uic_technique 0x143E210 0x5A    the batch's vtable slot 8 (vtable +190EB00h), thiscall (technique): cmp edi,[esi+40h]; je; mov ecx,esi; call flush at +0x2D
//@ uic_flush     0x1457FC0 0x404   thiscall (): sub esp,4Ch; push esi; mov esi,ecx (6 bytes); records +64h, count +714E4h; DrawIndexed (call [edx+88h]) at +0x39A and +0x3ED
//@ uic_copy      0x14892F0 0x2A    the context object's CopyResource: D3D's (call [edx+0BCh], 6 bytes) at +0x1A, then inc [esi+1260h]
//@ uic_copy_tex  0x148E930 0x42    a texture's copy from another (context object as argument): call [ecx+0BCh] at +0x29, then inc [esi+1260h]
//@ uic_copyr_a   0x148F452 0x4C    a texture's update: call [ecx+0B8h] (CopySubresourceRegion) at +0x40, then inc [esi+1260h]
//@ uic_copyr_b   0x148F65B 0x4C    another texture's: the same at +0x40
#include "gfx.h"
#include "uicache.sites.h"
#include "uicache.bc.h"
#include <stddef.h>

enum { C_NAME = 0x70, C_PARENT = 0x7C, C_POS = 0x94, C_VISIBLE = 0xE5, DETAILS = 0x38, CTX_DRAWS = 0x1260, B_RECORDS = 0x64, B_STRIDE = 0x74,
       B_COUNT = 0x714E4, B_ROOM = 4000, INTERVAL = 66 };
#define REL(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)
#define DRAWS(ctx) (*(unsigned *)((uint8_t *)(ctx) + CTX_DRAWS))

typedef struct { int len, cap; const char *text; } name_t;   // the game's string
typedef unsigned(__thiscall *draw_fn)(void *self, uint8_t *details, unsigned time, unsigned top, unsigned focus);
typedef struct { ID3D11RenderTargetView *rt; ID3D11DepthStencilView *ds; D3D11_VIEWPORT vp[16]; UINT nvp; } bound_t;
typedef struct { uint8_t details[DETAILS]; unsigned top, focus; float rect[4]; D3D11_VIEWPORT vp; } key_t;

__attribute__((used)) static draw_fn g_draw;      // the game's Component::Draw (its first instruction, then the rest)
__attribute__((used)) static void *g_flush_next;  // the game's flush (its first 6 bytes, then the rest)
__attribute__((used)) static void *g_panel;       // the battle's cards_panel as last seen
__attribute__((used)) static int g_red;           // the game is drawing the panel into the textures
__attribute__((used)) static int g_in_flush;      // a flush of the game's is on (while g_red)
static void(__thiscall *g_flush)(void *batch);    // the game's flush, its entry (through flush_stub)
static float(__thiscall *g_width)(void *component), (__thiscall *g_height)(void *component);
static void *g_technique;                         // what a sprite batch has in vtable slot 8
static void *g_next[4];                           // what the context object's four draw entries held before this file's

static struct {
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps, *ps_limit;
    ID3D11BlendState *blend, *least;
    ID3D11DepthStencilState *depth;
    ID3D11RasterizerState *raster;
    ID3D11Texture2D *tex[3];                      // the panel drawn over black, over white (half floats), over white (the target's kind)
    ID3D11RenderTargetView *rtv[3];
    ID3D11ShaderResourceView *srv[3];
    unsigned tw, th;                              // the textures' size: the target's
    DXGI_FORMAT kind;                             // the third one's format
    int box[4];                                   // what is shown: x0, y0, x1, y1 on the target
    key_t key;                                    // what the textures were drawn for
    int valid, off, said;                         // off: the cards are drawn the game's way from now on
    DWORD drawn, used;                            // GetTickCount of the last redraw, of the last frame the cards came here
} g;
static struct {                                   // while the game draws the panel into the textures
    ID3D11DeviceContext *c;
    void *ctx;                                    // the game's context object
    bound_t was;                                  // the game's target and viewports
    unsigned draws, n;                            // the context object's count at the start, the draws and copies that came here
    float lo[2], hi[2];                           // the box of what the panel drew, in the target's pixels
    ID3D11Resource *target;                       // the game's target's texture (held by the game: compared, not used)
} R;

static void drop(void) {   // everything made on the device is let go (also when the game lets its device go: gfx)
    for (int i = 0; i < 3; i++) { REL(g.srv[i]); REL(g.rtv[i]); REL(g.tex[i]); }
    REL(g.vs); REL(g.ps); REL(g.ps_limit); REL(g.blend); REL(g.least); REL(g.depth); REL(g.raster);
    g.tw = g.th = g.valid = 0;
}

// The cache's own shaders and states on the game's device. 0: they cannot be made, nothing is cached.
static int ready(void) {
    if (g.vs) return 1;
    ID3D11Device *d = gfx_device();
    D3D11_BLEND_DESC b = {0}, m = {0};   // target x keep + add; the least of target and limit: colour and alpha
    b.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){TRUE, D3D11_BLEND_ONE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_SRC1_ALPHA,
                                                         D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    m.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_MIN, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_MIN,
                                                         D3D11_COLOR_WRITE_ENABLE_ALL};
    D3D11_DEPTH_STENCIL_DESC z = {0};
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    if (!d || FAILED(ID3D11Device_CreateVertexShader(d, uic_vs, sizeof uic_vs, NULL, &g.vs)) ||
        FAILED(ID3D11Device_CreatePixelShader(d, uic_ps, sizeof uic_ps, NULL, &g.ps)) ||
        FAILED(ID3D11Device_CreatePixelShader(d, uic_limit, sizeof uic_limit, NULL, &g.ps_limit)) || FAILED(ID3D11Device_CreateBlendState(d, &b, &g.blend)) ||
        FAILED(ID3D11Device_CreateBlendState(d, &m, &g.least)) || FAILED(ID3D11Device_CreateDepthStencilState(d, &z, &g.depth)) ||
        FAILED(ID3D11Device_CreateRasterizerState(d, &r, &g.raster))) {
        drop();
        g.off = 1;
        say("battle UI cache: its shaders and states cannot be made on this device - the unit cards are drawn the game's way");
    }
    return g.vs != NULL;
}

// The three textures, the target's size and kind. Two are half floats whatever the target is (nothing is cut off or
// rounded in them), the third is of the target's own kind (it rounds and cuts off as that does).
static int textures(unsigned w, unsigned h, DXGI_FORMAT kind) {
    if (g.tex[0] && g.tw == w && g.th == h && g.kind == kind) return 1;
    D3D11_TEXTURE2D_DESC t = {w, h, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Device *d = gfx_device();
    int ok = 1;
    for (int i = 0; i < 3; i++) {
        REL(g.srv[i]); REL(g.rtv[i]); REL(g.tex[i]);
        if (i == 2) t.Format = kind;
        ok = ok && SUCCEEDED(ID3D11Device_CreateTexture2D(d, &t, NULL, &g.tex[i])) &&
             SUCCEEDED(ID3D11Device_CreateRenderTargetView(d, (ID3D11Resource *)g.tex[i], NULL, &g.rtv[i])) &&
             SUCCEEDED(ID3D11Device_CreateShaderResourceView(d, (ID3D11Resource *)g.tex[i], NULL, &g.srv[i]));
    }
    g.valid = 0;
    g.tw = w, g.th = h, g.kind = kind;
    if (ok) say("battle UI cache: cards_panel gets two %ux%u half-float textures and one of the target's kind (%u MB)", w, h, (w * h * 5 + 131072) / 262144);
    else {
        drop();
        g.off = 1;
        say("battle UI cache: no video memory for three %ux%u textures - the unit cards are drawn the game's way", w, h);
    }
    return ok;
}

// What the game draws to now. 0: not one plain target with a viewport.
static int bound(ID3D11DeviceContext *c, bound_t *b) {
    ID3D11RenderTargetView *rt[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {0};
    int one = 1;
    b->ds = NULL;
    b->nvp = 16;
    ID3D11DeviceContext_OMGetRenderTargets(c, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rt, &b->ds);
    ID3D11DeviceContext_RSGetViewports(c, &b->nvp, b->vp);
    for (int i = 1; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++)
        if (rt[i]) one = 0, ID3D11RenderTargetView_Release(rt[i]);
    b->rt = rt[0];
    return one && b->rt && b->nvp;
}

// The textures over the scene, in the panel's box on the target. Everything set for it is put back: the game keeps its
// own record of what is bound.
static void composite(ID3D11DeviceContext *c) {
    static const FLOAT one[4] = {1, 1, 1, 1};
    if (g.box[2] <= g.box[0] || g.box[3] <= g.box[1]) return;   // the panel drew nothing
    ID3D11VertexShader *vs = NULL; ID3D11PixelShader *ps = NULL; ID3D11GeometryShader *gs = NULL; ID3D11HullShader *hs = NULL; ID3D11DomainShader *ds = NULL;
    ID3D11InputLayout *il = NULL; ID3D11ShaderResourceView *tex[2] = {NULL, NULL}; ID3D11BlendState *bs = NULL;
    ID3D11DepthStencilState *zs = NULL; ID3D11RasterizerState *rs = NULL;
    D3D11_PRIMITIVE_TOPOLOGY topology; FLOAT factor[4]; UINT mask, ref, n = 16;
    D3D11_VIEWPORT vp[16], mine = {(FLOAT)g.box[0], (FLOAT)g.box[1], (FLOAT)(g.box[2] - g.box[0]), (FLOAT)(g.box[3] - g.box[1]), 0, 1};
    ID3D11DeviceContext_VSGetShader(c, &vs, NULL, NULL);
    ID3D11DeviceContext_PSGetShader(c, &ps, NULL, NULL);
    ID3D11DeviceContext_GSGetShader(c, &gs, NULL, NULL);
    ID3D11DeviceContext_HSGetShader(c, &hs, NULL, NULL);
    ID3D11DeviceContext_DSGetShader(c, &ds, NULL, NULL);
    ID3D11DeviceContext_IAGetInputLayout(c, &il);
    ID3D11DeviceContext_IAGetPrimitiveTopology(c, &topology);
    ID3D11DeviceContext_PSGetShaderResources(c, 0, 2, tex);
    ID3D11DeviceContext_OMGetBlendState(c, &bs, factor, &mask);
    ID3D11DeviceContext_OMGetDepthStencilState(c, &zs, &ref);
    ID3D11DeviceContext_RSGetState(c, &rs);
    ID3D11DeviceContext_RSGetViewports(c, &n, vp);

    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, g.vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, g.ps, NULL, 0);
    if (gs) ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);   // left over from the scene when no UI draw came before
    if (hs) ID3D11DeviceContext_HSSetShader(c, NULL, NULL, 0);
    if (ds) ID3D11DeviceContext_DSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, g.srv);
    ID3D11DeviceContext_OMSetBlendState(c, g.blend, one, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(c, g.depth, 0);
    ID3D11DeviceContext_RSSetState(c, g.raster);
    ID3D11DeviceContext_RSSetViewports(c, 1, &mine);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShader(c, g.ps_limit, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &g.srv[2]);
    ID3D11DeviceContext_OMSetBlendState(c, g.least, one, 0xFFFFFFFF);
    ID3D11DeviceContext_Draw(c, 3, 0);

    ID3D11DeviceContext_IASetInputLayout(c, il);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, topology);
    ID3D11DeviceContext_VSSetShader(c, vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    if (gs) ID3D11DeviceContext_GSSetShader(c, gs, NULL, 0);
    if (hs) ID3D11DeviceContext_HSSetShader(c, hs, NULL, 0);
    if (ds) ID3D11DeviceContext_DSSetShader(c, ds, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, tex);
    ID3D11DeviceContext_OMSetBlendState(c, bs, factor, mask);
    ID3D11DeviceContext_OMSetDepthStencilState(c, zs, ref);
    ID3D11DeviceContext_RSSetState(c, rs);
    ID3D11DeviceContext_RSSetViewports(c, n, vp);
    REL(vs); REL(ps); REL(gs); REL(hs); REL(ds); REL(il); REL(tex[0]); REL(tex[1]); REL(bs); REL(zs); REL(rs);
}

// The targets the limit holds for: they keep 0..1 and cut every draw's result off at 1. Others (a float target of an HDR
// mod) were never run through the cache: on them the game draws the panel.
static int keeps_0_to_1(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           f == DXGI_FORMAT_B8G8R8X8_UNORM || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f == DXGI_FORMAT_R10G10B10A2_UNORM || f == DXGI_FORMAT_R16G16B16A16_UNORM;
}

// From here the game's draws go into the textures. Takes over what `was` holds. 0: not possible, it is drawn the game's way.
static int begin(ID3D11DeviceContext *c, void *ctx, const bound_t *was) {
    static const FLOAT black[4] = {0, 0, 0, 0}, white[4] = {1, 1, 1, 1};
    ID3D11Resource *res = NULL;
    D3D11_RESOURCE_DIMENSION dim;
    D3D11_TEXTURE2D_DESC t = {0};
    D3D11_RENDER_TARGET_VIEW_DESC view;
    ID3D11RenderTargetView_GetDesc(was->rt, &view);
    ID3D11RenderTargetView_GetResource(was->rt, &res);
    ID3D11Resource_GetType(res, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &t);
    ID3D11Resource_Release(res);
    if (!keeps_0_to_1(view.Format) || t.SampleDesc.Count != 1 || view.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice) {
        g.off = 1;
        say("battle UI cache: the UI's target (format %u, %u samples) is not one the cards are cached for - they are drawn the game's way", view.Format, t.SampleDesc.Count);
        return 0;
    }
    if (!textures(t.Width, t.Height, view.Format)) return 0;
    R.c = c, R.ctx = ctx, R.was = *was, R.draws = DRAWS(ctx), R.n = 0;
    R.lo[0] = R.lo[1] = 1e30f, R.hi[0] = R.hi[1] = -1e30f;
    ID3D11DeviceContext_ClearRenderTargetView(c, g.rtv[0], black);
    ID3D11DeviceContext_ClearRenderTargetView(c, g.rtv[1], white);
    ID3D11DeviceContext_ClearRenderTargetView(c, g.rtv[2], white);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g.rtv[0], NULL);   // no depth buffer: a draw that tests depth is not cached
    ID3D11View_GetResource((ID3D11View *)was->rt, &R.target);
    ID3D11Resource_Release(R.target);
    g_red = 1;
    return 1;
}

static void grow(float x, float y) {   // the box of what the panel drew takes in this point (target pixels)
    if (x < R.lo[0]) R.lo[0] = x;
    if (y < R.lo[1]) R.lo[1] = y;
    if (x > R.hi[0]) R.hi[0] = x;
    if (y > R.hi[1]) R.hi[1] = y;
}

// From flush_stub while the panel is redrawn: the quads the batch is about to draw, through the game's viewport.
__attribute__((used)) static void __cdecl records(const uint8_t *batch) __asm__("uic_records");
static void __cdecl records(const uint8_t *batch) {
    const D3D11_VIEWPORT *v = &R.was.vp[0];
    unsigned n = *(const unsigned *)(batch + B_COUNT);
    if (n > B_ROOM) n = B_ROOM;   // never more (the flush's ring: 0FA0h)
    for (unsigned i = 0; i < n; i++) {
        const float *p = (const float *)(batch + B_RECORDS + i * B_STRIDE);
        grow(v->TopLeftX + (p[0] + 1) * v->Width / 2, v->TopLeftY + (1 - p[1]) * v->Height / 2);
    }
}

// The device gets the game's target again; the box of what was drawn is taken (2 px round, 3 at the far edges: 2.3).
static void end(void) {
    ID3D11DeviceContext_OMSetRenderTargets(R.c, 1, &R.was.rt, R.was.ds);
    REL(R.was.rt); REL(R.was.ds);
    g_red = 0;
    float x0 = R.lo[0] - 2, y0 = R.lo[1] - 2, x1 = R.hi[0] + 3, y1 = R.hi[1] + 3;
    if (!(x0 < x1 && y0 < y1)) x0 = y0 = x1 = y1 = 0;   // nothing drawn
    g.box[0] = x0 > 0 ? (int)x0 : 0, g.box[1] = y0 > 0 ? (int)y0 : 0;
    g.box[2] = x1 < (float)g.tw ? (int)x1 : (int)g.tw, g.box[3] = y1 < (float)g.th ? (int)y1 : (int)g.th;
}

// The panel cannot be cached. What it has drawn so far goes on the game's target, where the game would have drawn it;
// what the game set for itself meanwhile stays; the rest of the panel, and the panel from now on, is drawn the game's way.
static void leave(const char *why) {
    ID3D11DeviceContext *c = R.c;
    ID3D11RenderTargetView *rt[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {0};
    ID3D11DepthStencilView *ds = NULL;
    ID3D11DeviceContext_OMGetRenderTargets(c, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rt, &ds);
    end();
    composite(c);
    if (rt[0] != g.rtv[0]) ID3D11DeviceContext_OMSetRenderTargets(c, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rt, ds);
    for (int i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++) REL(rt[i]);
    REL(ds);
    g.off = 1, g.valid = 0;
    say("battle UI cache: cards_panel is drawn the game's way from now on (%s)", why);
}

// 1 if what a draw with this blend state leaves is "what was there x k + a" (k and a not below 0), colour and alpha
// each from its own: a sum, whose factors do not read the target's alpha for the colour and do not square the target.
static int affine(const D3D11_RENDER_TARGET_BLEND_DESC *b) {
#define DA(f) ((f) == D3D11_BLEND_DEST_ALPHA || (f) == D3D11_BLEND_INV_DEST_ALPHA)
    return !b->BlendEnable ||
           (b->BlendOp == D3D11_BLEND_OP_ADD && b->BlendOpAlpha == D3D11_BLEND_OP_ADD && !DA(b->SrcBlend) && b->SrcBlend != D3D11_BLEND_SRC_ALPHA_SAT &&
            !DA(b->DestBlend) && b->DestBlend != D3D11_BLEND_SRC_ALPHA_SAT && b->DestBlend != D3D11_BLEND_DEST_COLOR && b->DestBlend != D3D11_BLEND_INV_DEST_COLOR &&
            !DA(b->DestBlendAlpha));
#undef DA
}

// Why the textures are no longer what the game draws to, or the box no longer the game's viewport's; NULL: they are.
static const char *moved(ID3D11DeviceContext *c) {
    ID3D11RenderTargetView *rt = NULL;
    D3D11_VIEWPORT v;
    UINT n = 1;
    ID3D11DeviceContext_OMGetRenderTargets(c, 1, &rt, NULL);
    ID3D11DeviceContext_RSGetViewports(c, &n, &v);
    if (rt) ID3D11RenderTargetView_Release(rt);
    return rt != g.rtv[0] ? "a render target of its own" : n != 1 || memcmp(&v, &R.was.vp[0], sizeof v) ? "a viewport of its own" : NULL;
}

// Why the draw the game is about to make cannot go into the textures; NULL: it can. A scissor rectangle can: it is in
// the target's pixels, and so are the textures.
static const char *unfit(ID3D11DeviceContext *c) {
    ID3D11BlendState *b = NULL; ID3D11DepthStencilState *z = NULL;
    D3D11_BLEND_DESC blend = {0};   // without a state object D3D's defaults hold: no blending, a depth test
    D3D11_DEPTH_STENCIL_DESC depth = {.DepthEnable = TRUE};
    FLOAT factor[4];
    UINT m;
    const char *why = moved(c);
    if (why) return why;
    ID3D11DeviceContext_OMGetBlendState(c, &b, factor, &m);
    ID3D11DeviceContext_OMGetDepthStencilState(c, &z, &m);
    if (b) ID3D11BlendState_GetDesc(b, &blend);
    if (z) ID3D11DepthStencilState_GetDesc(z, &depth);
    REL(b); REL(z);
    return !affine(&blend.RenderTarget[0]) ? "blending that reads the target" : depth.DepthEnable || depth.StencilEnable ? "a depth or stencil test" : NULL;
}

// A draw of the panel that is not a flush of the game's, or a copy: which code made it, in the log once (up to 8 places).
static void note(const void *from, int m) {
    static const void *seen[8];
    static const char *const name[] = {"Draw", "DrawIndexed", "DrawIndexedInstanced", "DrawInstanced", "CopyResource", "CopySubresourceRegion"};
    unsigned i = 0;
    HMODULE mod = NULL;
    while (i < 8 && seen[i] && seen[i] != from) i++;
    if (i == 8 || seen[i]) return;
    seen[i] = from;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, from, &mod);
    if (mod == (HMODULE)g_game) say("battle UI cache: cards_panel has a %s that is not the sprite batch's, from the game's code at +0x%X", name[m], (unsigned)((const uint8_t *)from - g_game));
    else say("battle UI cache: cards_panel has a %s that is not the sprite batch's, from %p (not the game's code)", name[m], from);
}

// 1: the draw about to be made is the panel's and goes into the textures; else it goes on as the game's. A draw that is
// not a flush's has no records: the box takes the whole viewport.
static int in_panel(int m, const void *from) {
    if (!g_in_flush) {
        const D3D11_VIEWPORT *v = &R.was.vp[0];
        note(from, m);
        grow(v->TopLeftX, v->TopLeftY), grow(v->TopLeftX + v->Width, v->TopLeftY + v->Height);
    }
    const char *why = unfit(R.c);
    if (why) leave(why);
    return g_red;
}

static void again(int m, const unsigned *a) {   // the draw just made into the black texture, into the two white ones
    for (int i = 1; i < 3; i++) {
        ID3D11DeviceContext_OMSetRenderTargets(R.c, 1, &g.rtv[i], NULL);
        if (m == 0) ID3D11DeviceContext_Draw(R.c, a[0], a[1]);
        else if (m == 1) ID3D11DeviceContext_DrawIndexed(R.c, a[0], a[1], (INT)a[2]);
        else if (m == 2) ID3D11DeviceContext_DrawIndexedInstanced(R.c, a[0], a[1], a[2], (INT)a[3], 0);
        else ID3D11DeviceContext_DrawInstanced(R.c, a[0], a[1], a[2], a[3]);
    }
    ID3D11DeviceContext_OMSetRenderTargets(R.c, 1, &g.rtv[0], NULL);
}

// The context object's four draw methods (arguments: gfx.h), wrapped through gfx for good: passed on at once unless the
// panel is redrawn. Then each draw is checked first, made by what the entry held before (the game's method, or another
// wrapper), and, when the game's method drew (its two switches can make it skip), made twice more by D3D.
#define PANEL_DRAW(fn, m, params, args, ...)                                                                \
    static void __thiscall fn params {                                                                      \
        if (!g_red || ctx != R.ctx) { ((void(__thiscall *) params)g_next[m]) args; return; }                 \
        DWORD err = GetLastError();                                                                          \
        int mine = in_panel(m, __builtin_return_address(0));                                                 \
        unsigned before = DRAWS(ctx), a[] = {__VA_ARGS__};                                                   \
        SetLastError(err);                                                                                   \
        ((void(__thiscall *) params)g_next[m]) args;                                                         \
        if (mine && g_red && DRAWS(ctx) != before) err = GetLastError(), R.n++, again(m, a), SetLastError(err); \
    }
PANEL_DRAW(panel_draw, 0, (void *ctx, unsigned v, unsigned s), (ctx, v, s), v, s)
PANEL_DRAW(panel_drawi, 1, (void *ctx, unsigned n, unsigned s, int b, unsigned v), (ctx, n, s, b, v), n, s, (unsigned)b)
PANEL_DRAW(panel_drawii, 2, (void *ctx, unsigned n, unsigned k, unsigned s, int b, unsigned v), (ctx, n, k, s, b, v), n, k, s, (unsigned)b)
PANEL_DRAW(panel_drawn, 3, (void *ctx, unsigned v, unsigned k, unsigned s, unsigned i), (ctx, v, k, s, i), v, k, s, i)

// The back end's four copy calls (D3D's own, on the game's context): made as the game makes them. While the panel is
// redrawn, one into or out of the game's target ends the cache first (it would land on, or read, the screen, not the
// textures); any other is counted: the game counts it right after.
static void copied(ID3D11Resource *dst, ID3D11Resource *src, int m, const void *from) {
    DWORD err = GetLastError();
    note(from, m);
    if (dst == R.target || src == R.target) leave("a copy into or out of the target");
    else R.n++;
    SetLastError(err);
}
static void STDMETHODCALLTYPE panel_copy(ID3D11DeviceContext *c, ID3D11Resource *dst, ID3D11Resource *src) {
    if (g_red && c == R.c) copied(dst, src, 4, __builtin_return_address(0));
    ID3D11DeviceContext_CopyResource(c, dst, src);
}
static void STDMETHODCALLTYPE panel_copyr(ID3D11DeviceContext *c, ID3D11Resource *dst, UINT sub, UINT x, UINT y, UINT z, ID3D11Resource *src, UINT src_sub,
                                          const D3D11_BOX *box) {
    if (g_red && c == R.c) copied(dst, src, 5, __builtin_return_address(0));
    ID3D11DeviceContext_CopySubresourceRegion(c, dst, sub, x, y, z, src, src_sub, box);
}

// For 250 ms after a mouse button or a key that can change the cards goes down or comes up. Held, it does not count
// (a button held to turn the camera kept the cards redrawn: Attila, 620 of 877 frames), nor do the camera's keys (W A S
// D Q E Z X, the arrows, the number pad), the modifiers alone, the mouse moving or its wheel. The keys are only looked
// at when Windows has seen input: none goes down or up without.
static int input(DWORD now) {
    static const uint8_t keys[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2, VK_BACK, VK_TAB, VK_RETURN, VK_ESCAPE, VK_SPACE,
                                   VK_PRIOR, VK_NEXT, VK_END, VK_HOME, VK_INSERT, VK_DELETE, '0', '1', '2', '3', '4', '5', '6', '7', '8', '9',
                                   'B', 'C', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P', 'R', 'T', 'U', 'V', 'Y',
                                   VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12};
    static uint8_t was[sizeof keys], live;
    static DWORD seen, at;
    LASTINPUTINFO li = {sizeof li, 0};
    GetLastInputInfo(&li);
    if (li.dwTime != seen)
        for (unsigned i = 0; i < sizeof keys; i++) {
            uint8_t down = GetAsyncKeyState(keys[i]) < 0;
            if (down != was[i]) was[i] = down, live = 1, at = now;
        }
    seen = li.dwTime;
    if (now - at >= 250) live = 0;
    return live;
}

// The cursor over the panel's box (the game window's client area taken as the whole target), 16 window pixels around.
static int hover(void) {
    POINT p;
    RECT r;
    HWND w = gfx_window();
    if (!w || !GetCursorPos(&p) || !GetClientRect(w, &r) || r.right <= 0 || r.bottom <= 0 || !ScreenToClient(w, &p)) return 0;
    float sx = (float)g.tw / (float)r.right, sy = (float)g.th / (float)r.bottom, x = (float)p.x * sx, y = (float)p.y * sy;
    return x >= g.box[0] - 16 * sx && y >= g.box[1] - 16 * sy && x <= g.box[2] + 16 * sx && y <= g.box[3] + 16 * sy;
}

static int named(const uint8_t *component, const char *name, int len) {
    const name_t *n = (const name_t *)(component + C_NAME);
    return n->len == len && !memcmp(n->text, name, (size_t)len);
}
static int is_cards(const uint8_t *p) {   // the battle's: the campaign's unit cards are another layout, never run through the cache
    if (!named(p, "cards_panel", 11)) return 0;
    for (int i = 0; i < 12 && (p = *(const uint8_t *const *)(p + C_PARENT)) != NULL; i++)
        if (named(p, "battle_orders", 13)) return 1;
    return 0;
}

// Component::Draw of the cards, of a root, or of a component whose name is as long as the cards' (from draw_stub).
__attribute__((used)) static unsigned __thiscall on_draw(void *self, uint8_t *details, unsigned time, unsigned top, unsigned focus) __asm__("uic_on_draw");
static unsigned __thiscall on_draw(void *self, uint8_t *details, unsigned time, unsigned top, unsigned focus) {
    uint8_t *p = self;
    void *batch = *(void **)details, *ctx;
    ID3D11DeviceContext *c;
    if (!is_cards(p)) {
        if (self == g_panel) g_panel = NULL;   // its memory is another component's now
        // a root, once a frame: no cards for a second (the battle is over, or they are hidden) - nothing is kept
        if (!*(void **)(p + C_PARENT) && g.vs && GetTickCount() - g.used > 1000) drop();
        return g_draw(self, details, time, top, focus);
    }
    if (self != g_panel) g_panel = self, g.valid = 0;
    DWORD err = GetLastError(), now = GetTickCount();   // the game's last error stays the game's around everything done here
    if (g.off || !p[C_VISIBLE] || !batch || (*(void ***)batch)[8] != g_technique || !(ctx = gfx_ctx()) || !(c = gfx_context()) || !ready()) {
        g.valid = 0;   // hidden, or not the game's D3D11 drawing: when it comes back it is drawn anew
        SetLastError(err);
        return g_draw(self, details, time, top, focus);
    }
    bound_t was;
    key_t k = {.top = top & 0xFF, .focus = focus & 0xFF};
    unsigned r = 1;
    g.used = now;
    int fit = bound(c, &was), keys = input(now), redraw = 0;
    memcpy(k.details, details, DETAILS);
    memset(k.details + 0x11, 0, 3), memset(k.details + 0x2E, 0, 2);   // not the struct's fields: whatever the stack held
    memcpy(k.rect, p + C_POS, 2 * sizeof(float));
    k.rect[2] = g_width(self), k.rect[3] = g_height(self);
    k.vp = was.vp[0];
    g_flush(batch);   // the quads gathered before the panel: drawn now, where they belong
    if (fit && g.valid && !memcmp(&k, &g.key, sizeof k) && !keys && !hover() && now - g.drawn < INTERVAL) composite(c);
    else {
        if (fit && (redraw = begin(c, ctx, &was))) g.key = k, g.drawn = now;
        g.valid = 0;
        SetLastError(err);
        r = g_draw(self, details, time, top, focus);
        err = GetLastError();
        if (g_red) g_flush(batch);   // the panel's last quads: into the textures
        if (g_red) {
            const char *why = DRAWS(ctx) - R.draws != R.n ? "a clear, or another change of the game's draw count" : moved(c);
            if (why) leave(why);
            else {
                end(), g.valid = 1, composite(c);
                if (!g.said++) say("battle UI cache: cards_panel drawn at %d,%d to %d,%d on the %u x %u target", g.box[0], g.box[1], g.box[2], g.box[3], g.tw, g.th);
            }
        }
    }
    if (!redraw) { REL(was.rt); REL(was.ds); }
    SetLastError(err);
    return r;
}
__attribute__((naked)) static void draw_stub(void) {   // at the start of Component::Draw: nothing is touched on the way to the game's
    __asm__("cmpl _g_panel, %ecx\n je uic_on_draw\n cmpl $11, 0x70(%ecx)\n je uic_on_draw\n cmpl $0, 0x7c(%ecx)\n je uic_on_draw\n jmp *_g_draw\n");
}
// At the start of the flush (thiscall, no argument; al back): straight on unless the panel is redrawn. Then the records
// first, and the flush called, so that its draws know they are a flush's.
__attribute__((naked)) static void flush_stub(void) {
    __asm__("cmpl $0, _g_red\n je 1f\n pushl %ecx\n pushl %ecx\n call uic_records\n addl $4, %esp\n popl %ecx\n"
            "incl _g_in_flush\n call *_g_flush_next\n decl _g_in_flush\n ret\n"
            "1: jmp *_g_flush_next\n");
}

int uicache_install(void) {
    static struct site *const copies[4] = {&S_uic_copy, &S_uic_copy_tex, &S_uic_copyr_a, &S_uic_copyr_b};
    static const uint8_t at[4] = {0x1A, 0x29, 0x40, 0x40};
    static const void *const to[4] = {(void *)panel_copy, (void *)panel_copy, (void *)panel_copyr, (void *)panel_copyr};
    static const void *const draws[4] = {(void *)panel_draw, (void *)panel_drawi, (void *)panel_drawii, (void *)panel_drawn};
    // every site is asked here, before the x87 fix rewrites rounding blocks inside Draw (main.c installs it last)
    uint8_t *draw = site(&S_uic_draw), *flush = site(&S_uic_flush), *technique = site(&S_uic_technique), *width = site(&S_uic_width), *height = site(&S_uic_height), *copy[4];
    int ok = draw && flush && technique && width && height;
    for (int i = 0; i < 4; i++) ok = (copy[i] = site(copies[i])) != NULL && ok;
    if (!ok || call_target(technique + 0x2D) != flush) {
        say("battle UI cache NOT installed: the game's UI drawing is not the known code");
        return 0;
    }
    if (!gfx_method(GFX_DRAW) || !gfx_on_device_gone(drop)) {
        say("battle UI cache NOT installed: the game's renderer is not the known code");
        return 0;
    }
    g_flush = (void *)flush, g_width = (void *)width, g_height = (void *)height, g_technique = technique;
    // the game's code runs none of this before its own start-up (the loader installs first): the order of the writes is free
    for (int i = 0; i < 4; i++) g_next[i] = gfx_wrap(GFX_DRAW + i, draws[i]);
    for (int i = 0; i < 4; i++) {   // call [reg+disp32] (6 bytes) -> call rel32; nop
        uint8_t b[6] = {0xE8, 0, 0, 0, 0, 0x90};
        int32_t d = (int32_t)((const uint8_t *)to[i] - (copy[i] + at[i] + 5));
        memcpy(b + 1, &d, 4);
        poke(copy[i] + at[i], b, 6);
    }
    g_flush_next = detour(flush, flush_stub, 6);   // sub esp,4Ch; push esi; mov esi,ecx
    g_draw = (draw_fn)detour(draw, draw_stub, 5);  // mov eax,[abs]: the address is absolute, it runs anywhere
    if (!g_flush_next || !g_draw) {
        say("battle UI cache NOT installed: no room for its hooks");   // what was written passes everything on: no panel is ever redrawn
        return 0;
    }
    say("battle UI cache installed: the unit cards (cards_panel) are shown from a cache, redrawn about 15 times a second and on input");
    return 1;
}
