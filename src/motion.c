// Moving models in the motion vectors of the upscaling add-on. DLSS / FSR frame generation and upscaling need to know how
// each pixel moved since the last frame: the camera's part comes from depth (helper.c); this part adds what moves on its
// own - soldiers, horses, campaign models, swaying trees and plants - so they do not smear or leave ghosts. After the
// camera's vectors, the models the game drew this frame are drawn once more into the vector texture, with this frame's
// and the last frame's placement, depth test EQUAL against the game's own depth. Rome II 2.4.1's pass (r2motion.c), on
// the rewrite's design: shaders built in, the game's draws through its own renderer, D3D state of its own.
//
// In the game (all three builds; notes/motion.md 1):
// - Soldiers, horses and campaign models are drawn instanced (DrawIndexedInstanced) by three vertex shaders that skin
//   from an animation texture (VS t0, its size block VS cb1) and an 88-byte record per model in vertex buffer slot 1
//   (world rows TEXCOORD0..2, the model's row of the animation texture TEXCOORD3.x); camera block VS cb0. The game makes
//   each input layout from its vertex shader's own bytecode, so the layout tells the shader (the add-on gives its hash).
// - Records are copied on the GPU at the draw (the game rewrites its instance buffers in the frame). Poses are shared
//   rows of the texture and records carry no model id, so a model's last record is the last frame's record nearest to
//   it (< 0.35 m, same shader kind): found on the GPU. Its last bones: the same row in last frame's copy of the texture.
// - Trees and plants sway by the game's wind code, a function of the time (camera block c26.x) and the wind block (VS
//   cb1, 32 bytes): redrawn at this frame's and the last frame's time, without history of their own.
#include "addon.h"
#include <d3d11_1.h>
#include "base.h"
#include "motion.bc.h"

enum { REC = 88,            // record bytes: slot 1's stride in the skinned layouts
       RECS = 65536,        // records a frame (a captured battle: ~5,200)
       DRAWS = 4096,        // model redraws a frame (captured: up to 276)
       WDRAWS = 2048,       // tree and plant redraws a frame (a benchmark battle: ~90)
       LAYOUTS = 512,       // hash slots for the game's layouts of the shaders below; half of them are used at most
       ELEMS = 16, CELLS = 65536, WHASH = 4096, FILLS = 1024 };
#define CULL_PX 0.125f      // what moves on its own less than this many render pixels is not redrawn (0.93 -> 0.52 ms a pass)
static void rel(IUnknown **p) { if (*p) IUnknown_Release(*p), *p = NULL; }
#define REL(p) rel((IUnknown **)&(p))
static void heap_free(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

static const GUID IID_dev = {0xdb6f6ddb, 0xac77, 0x4e88, {0x82, 0x53, 0x81, 0x9d, 0xf9, 0xbb, 0xf1, 0x40}};    // ID3D11Device
static const GUID IID_dev1 = {0xa04bfb29, 0x08ef, 0x43d6, {0xa4, 0x9c, 0xa9, 0xbd, 0xbd, 0xcb, 0xe6, 0x86}};   // ID3D11Device1
static const GUID IID_ctx1 = {0xbb2c6faa, 0xb5fb, 0x4082, {0x8e, 0x6b, 0x38, 0x8b, 0x8c, 0xfa, 0x90, 0xe1}};   // ID3D11DeviceContext1

int g_fgm_in_pass;
static ID3D11Device *m_dev;
static ID3D11DeviceContext *m_ctx;
static ID3D11DeviceContext1 *m_ctx1;
static ID3DDeviceContextState *m_state;
static volatile int m_on, m_enabled = 1;

// ---- the game's input layouts of its motion shaders (by the FNV-1a 64 of the bytecode they were made with), each with
// ours. Recorded on whatever thread the game makes them (its loader threads too), from the game's start: before the pass
// is set up too (2.4.1 recorded them from the device's creation; the game may make them at its start). Ours is made at
// the first draw, on the render thread, as every other D3D call of this file. A layout of another device is let go at
// fgm_init (its entry stays as a gap in the probe chain: game = NULL).
enum { SKIN2 = 1, SKIN4, TREE_A, TREE_B, PLANT };
static const struct { const unsigned char *bc; unsigned n; } BC[5] = {
    {fgm_vs_skin2, sizeof fgm_vs_skin2}, {fgm_vs_skin4, sizeof fgm_vs_skin4}, {fgm_vs_tree_a, sizeof fgm_vs_tree_a},
    {fgm_vs_tree_b, sizeof fgm_vs_tree_b}, {fgm_vs_plant, sizeof fgm_vs_plant}};
static ID3D11VertexShader *m_vs[5];
typedef struct {
    void *game;                    // kept referenced: its address cannot come back as another layout's
    int kind, bad;
    UINT n;
    ID3D11InputLayout *ours;
    D3D11_INPUT_ELEMENT_DESC e[ELEMS + 4];
    char name[ELEMS][24];
} Layout;
static Layout *volatile m_lay[LAYOUTS];
static volatile LONG m_nlay;

static int kind_of(unsigned long long h) {
    static const unsigned long long hash[7] = {0x4e3151ca34ac4677ull,                         // vs a779cfb30091fd73 (2 bones)
                                               0xd988ea61bd78a47aull, 0x77b67382759cd799ull,  // vs 8dc6a79851998275, 16ba4ce7298fd83f (4 bones)
                                               0xf094362ea672eb85ull, 0x5b099b29a0b068d1ull,  // vs 72e5f54ba5fa935c, ecdb01be03e86b1c (tree_a)
                                               0x33bd776c28882eb8ull, 0x8ecf6015a44e2842ull}; // vs fb22dfcbda8c29cf (tree_b), 1d3a911d5b740853 (plant)
    static const char kind[7] = {SKIN2, SKIN4, SKIN4, TREE_A, TREE_A, TREE_B, PLANT};
    for (int i = 0; i < 7; i++)
        if (h == hash[i]) return kind[i];
    return 0;
}
static unsigned lay_hash(const void *p) { return ((unsigned)(uintptr_t)p >> 3) * 2654435761u >> 23; }

void fgm_layout_created(const void *layout, const D3D11_INPUT_ELEMENT_DESC *e, UINT n, unsigned long long hash) {
    int kind = kind_of(hash), rows = 0;
    if (!kind || !layout || !e || n > ELEMS) return;
    for (UINT i = 0; i < n; i++) {   // the record as the history reads it: world rows and row = TEXCOORD0..3, per instance in slot 1
        if (!e[i].SemanticName || strlen(e[i].SemanticName) >= 24 || e[i].InputSlot == 2) return;
        if (!_stricmp(e[i].SemanticName, "TEXCOORD") && e[i].SemanticIndex < 4)
            rows += e[i].InputSlot == 1 && e[i].AlignedByteOffset == 16 * e[i].SemanticIndex && e[i].Format == DXGI_FORMAT_R32G32B32A32_FLOAT &&
                    e[i].InputSlotClass == D3D11_INPUT_PER_INSTANCE_DATA && e[i].InstanceDataStepRate == 1;
    }
    if (kind <= SKIN4 && rows != 4) return (void)say("motion pass: input layout for shader %016llx not the known record - not redrawn", hash);
    LONG nth = InterlockedIncrement(&m_nlay);
    if (nth > LAYOUTS / 2) {
        if (nth == LAYOUTS / 2 + 1) say("motion pass: %d input layouts recorded - models loaded from now get the camera's motion only", LAYOUTS / 2);
        return;
    }
    Layout *L = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *L);
    if (!L) return;
    L->game = (void *)layout, L->kind = kind, L->n = n;
    memcpy(L->e, e, n * sizeof *e);
    for (UINT i = 0; i < n; i++) memcpy(L->name[i], e[i].SemanticName, strlen(e[i].SemanticName) + 1), L->e[i].SemanticName = L->name[i];
    static const char prev[] = "PREV";   // ours read the last record from slot 2
    for (UINT k = 0; kind <= SKIN4 && k < 4; k++) L->e[n + k] = (D3D11_INPUT_ELEMENT_DESC){prev, k, DXGI_FORMAT_R32G32B32A32_FLOAT, 2, 16 * k, D3D11_INPUT_PER_INSTANCE_DATA, 1};
    ID3D11InputLayout_AddRef((ID3D11InputLayout *)layout);
    for (unsigned h = lay_hash(layout);; h = (h + 1) % LAYOUTS)   // at most half full: a slot is always found
        if (!InterlockedCompareExchangePointer((void *volatile *)&m_lay[h], L, NULL)) break;
}
static Layout *lay_find(const void *g) {
    Layout *L;
    for (unsigned h = lay_hash(g), n = 0; n < LAYOUTS && (L = m_lay[h]); n++, h = (h + 1) % LAYOUTS)
        if (L->game == g) {
            if (!L->ours && !L->bad &&
                (L->bad = FAILED(ID3D11Device_CreateInputLayout(m_dev, L->e, L->n + (L->kind <= SKIN4 ? 4 : 0), BC[L->kind - 1].bc, BC[L->kind - 1].n, &L->ours))))
                say("motion pass: no input layout for the game's layout %p (type %d)", g, L->kind - 1);
            return L->ours ? L : NULL;
        }
    return NULL;
}

// ---- this frame's redraws, both kinds in one list in the order drawn; models: their records copied into m_rec[m_cur]
typedef struct {
    Layout *lay;
    ID3D11Buffer *vb[4], *ib;
    UINT st[4], of[4], ioff, idx, inst, start, rec;   // rec: models, the first record's index (our draw's first instance)
    INT base;
    DXGI_FORMAT ifmt;
    unsigned fill;                                    // trees and plants: m_fill_serial when recorded
} Draw;
static Draw *m_draw;
static UINT m_ndraw, m_nskin, m_nwind, m_nrec, m_nprev;
static UINT *m_cls;                                   // each record's kind (SKIN2 / SKIN4) for the history
static int m_cur, m_hist, m_passed, m_drew, m_drew_models;
static ID3D11Buffer *m_rec[2], *m_clsb[2], *m_prev, *m_heads, *m_next;   // [m_cur]: this frame's, the other the last frame's
static ID3D11ShaderResourceView *m_rec_srv[2], *m_cls_srv[2];
static ID3D11UnorderedAccessView *m_prev_uav, *m_heads_uav, *m_next_uav;
// byte copies of the game's blocks, taken at the frame's first recorded draw: camera (432 bytes: up to time_in_sec),
// animation size (16) [m_cur] this frame, the other the last; the wind block (32)
static ID3D11Buffer *m_cam[2], *m_asz[2], *m_wind;
static int m_cam_have, m_asz_have, m_wind_have, m_cam_last;
static ID3D11ShaderResourceView *m_anim;              // the frame's animation texture (the first model draw's; one a frame)
static ID3D11Resource *m_anim_res;
static ID3D11Texture2D *m_prev_anim;                  // its copy at the last pass: the last frame's bones
static ID3D11ShaderResourceView *m_prev_anim_srv;

// trees and plants whose buffers the game refilled (Map DISCARD) after they were recorded: by the pass their instance
// data is another batch's, so they are not redrawn. Direct-mapped by address: an entry taken over by another buffer
// only loses its note (redrawn as before), it never skips a draw that was not refilled.
static struct { const void *res; unsigned serial; } m_fill[FILLS];
static unsigned m_fill_serial;
static unsigned fill_slot(const void *r) { return (unsigned)((uintptr_t)r >> 4) % FILLS; }
static struct { unsigned gen, idx; } *m_wh;           // this frame's tree and plant draws by their geometry (WHASH)
static unsigned m_wgen = 1;

void fgm_mapped(ID3D11Resource *r, D3D11_MAP type, const D3D11_MAPPED_SUBRESOURCE *mapped) {
    (void)mapped;
    if (!m_on || !m_nwind || type != D3D11_MAP_WRITE_DISCARD) return;   // nothing recorded this frame
    unsigned s = fill_slot(r);
    m_fill[s].res = r;
    m_fill[s].serial = ++m_fill_serial;
}
static int refilled(const Draw *d) {
    for (int k = 0; k < 4; k++) {
        unsigned s = fill_slot(d->vb[k]);
        if (d->vb[k] && m_fill[s].res == d->vb[k] && m_fill[s].serial > d->fill) return 1;
    }
    return 0;
}

// Rome II has no record copy of the game's to redirect (records are copied on the GPU): the game's memcpy is not hooked
void *__cdecl fgm_copy(void *dst, const void *src, size_t n) { return memcpy(dst, src, n); }
int fgm_copy_hooked(void) { return 0; }

static void release_draws(void) {
    for (UINT i = 0; i < m_ndraw; i++) {
        for (int k = 0; k < 4; k++) REL(m_draw[i].vb[k]);
        REL(m_draw[i].ib);
    }
    REL(m_anim), REL(m_anim_res);
    m_ndraw = m_nskin = m_nwind = 0;
    m_wgen++;   // the geometry table starts empty
}
// the first bytes of the game's VS block in slot, if it is at least that big, into ours
static int block(ID3D11DeviceContext *c, UINT slot, UINT bytes, ID3D11Buffer *to, int *have) {
    ID3D11Buffer *cb = NULL;
    D3D11_BUFFER_DESC bd = {0};
    if (*have) return 1;
    ID3D11DeviceContext_VSGetConstantBuffers(c, slot, 1, &cb);
    if (cb) ID3D11Buffer_GetDesc(cb, &bd);
    if (bd.ByteWidth >= bytes) {
        D3D11_BOX box = {0, 0, 0, bytes, 1, 1};
        ID3D11DeviceContext_CopySubresourceRegion(c, (ID3D11Resource *)to, 0, 0, 0, 0, (ID3D11Resource *)cb, 0, &box);
        *have = 1;
    }
    REL(cb);
    return *have;
}

static void skin_draw(ID3D11DeviceContext *c, Draw *d) {
    ID3D11ShaderResourceView *srv = NULL;
    ID3D11Resource *tex = NULL;
    ID3D11DeviceContext_IAGetVertexBuffers(c, 0, 2, d->vb, d->st, d->of);
    ID3D11DeviceContext_VSGetShaderResources(c, 0, 1, &srv);
    if (srv) ID3D11ShaderResourceView_GetResource(srv, &tex);
    int ok = d->vb[0] && d->vb[1] && d->st[1] == REC && d->ib && tex && m_nskin < DRAWS && m_nrec + d->inst <= RECS &&
             (!m_anim_res || tex == m_anim_res) &&   // one animation texture a frame (the captures have one); draws on another: camera motion only
             block(c, 0, 432, m_cam[m_cur], &m_cam_have) && block(c, 1, 16, m_asz[m_cur], &m_asz_have);
    if (ok) {   // the records into ours: the game rewrites its instance buffers in the frame
        D3D11_BOX box = {d->of[1] + d->rec * REC, 0, 0, d->of[1] + (d->rec + d->inst) * REC, 1, 1};
        ID3D11DeviceContext_CopySubresourceRegion(c, (ID3D11Resource *)m_rec[m_cur], 0, m_nrec * REC, 0, 0, (ID3D11Resource *)d->vb[1], 0, &box);
        for (UINT k = 0; k < d->inst; k++) m_cls[m_nrec + k] = (UINT)d->lay->kind;
        d->rec = m_nrec;
        m_nrec += d->inst;
        REL(d->vb[1]);   // ours is read instead
        if (!m_anim) m_anim = srv, m_anim_res = tex, srv = NULL, tex = NULL;
        m_draw[m_ndraw++] = *d, m_nskin++;
    } else REL(d->vb[0]), REL(d->vb[1]), REL(d->ib);
    REL(srv), REL(tex);
}

static void wind_draw(ID3D11DeviceContext *c, Draw *d) {
    if (m_nwind >= WDRAWS || !block(c, 0, 432, m_cam[m_cur], &m_cam_have) || !block(c, 1, 32, m_wind, &m_wind_have)) return (void)REL(d->ib);
    ID3D11DeviceContext_IAGetVertexBuffers(c, 0, 4, d->vb, d->st, d->of);
    d->fill = m_fill_serial;
    // the same geometry drawn again under the same shader is recorded once (the same pixels, the same motion)
    unsigned h = 2166136261u;
    const unsigned key[15] = {(unsigned)(uintptr_t)d->vb[0], (unsigned)(uintptr_t)d->vb[1], (unsigned)(uintptr_t)d->vb[2], (unsigned)(uintptr_t)d->vb[3],
                              d->of[0], d->of[1], d->of[2], d->of[3], (unsigned)(uintptr_t)d->ib, d->ioff, d->idx, d->inst, d->start, (unsigned)d->base, d->rec};
    for (int k = 0; k < 15; k++) h = (h ^ key[k]) * 16777619u;
    for (unsigned s = h % WHASH;; s = (s + 1) % WHASH) {
        if (m_wh[s].gen != m_wgen) { m_wh[s].gen = m_wgen, m_wh[s].idx = m_ndraw; break; }
        Draw *o = &m_draw[m_wh[s].idx];
        if (memcmp(o->vb, d->vb, sizeof d->vb) || memcmp(o->of, d->of, sizeof d->of) || o->ib != d->ib || o->ioff != d->ioff || o->idx != d->idx ||
            o->inst != d->inst || o->start != d->start || o->base != d->base || o->rec != d->rec || o->lay->kind != d->lay->kind) continue;
        o->fill = m_fill_serial;   // drawn again: its buffers hold what this draw used
        for (int k = 0; k < 4; k++) REL(d->vb[k]);
        return (void)REL(d->ib);
    }
    m_draw[m_ndraw++] = *d, m_nwind++;
}

// At the game's DrawIndexedInstanced of the main view (D3D's start instance: the game always passes 0), before the pass.
void fgm_draw(ID3D11DeviceContext *c, UINT idx, UINT inst, UINT start_idx, INT base_v, UINT start_inst) {
    if (!m_on || !m_enabled || m_passed || c != m_ctx || !inst) return;   // after this frame's pass: nothing more (2.4.1's glue)
    ID3D11InputLayout *il = NULL;
    ID3D11DeviceContext_IAGetInputLayout(c, &il);
    if (!il) return;
    ID3D11InputLayout_Release(il);   // the table holds one
    Layout *L = lay_find(il);
    if (!L) return;
    Draw d = {.lay = L, .idx = idx, .inst = inst, .start = start_idx, .base = base_v, .rec = start_inst};
    ID3D11DeviceContext_IAGetIndexBuffer(c, &d.ib, &d.ifmt, &d.ioff);
    if (!d.ib) return;
    if (L->kind <= SKIN4) skin_draw(c, &d);
    else wind_draw(c, &d);
}

// ---- the pass, after the camera's vectors and before the HUD-less copy
static ID3D11PixelShader *m_ps;
static ID3D11ComputeShader *m_cs_build, *m_cs_match;
static ID3D11Buffer *m_cb, *m_cb_cs;
static ID3D11RenderTargetView *m_rtv;
static ID3D11Resource *m_depth;
static ID3D11DepthStencilView *m_dsv;
static ID3D11DepthStencilState *m_dss;
static ID3D11RasterizerState *m_rs;
static ID3D11SamplerState *m_point;
static LARGE_INTEGER m_last;

static int depth_view(ID3D11Resource *depth) {   // a read-only view of the game's depth buffer
    static const DXGI_FORMAT as[8][2] = {{DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT}, {DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_D24_UNORM_S8_UINT},
                                         {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT}, {DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_D32_FLOAT_S8X24_UINT},
                                         {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT}, {DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D32_FLOAT},
                                         {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM}, {DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_D16_UNORM}};
    if (depth == m_depth) return m_dsv != NULL;
    REL(m_dsv);
    m_depth = depth;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    D3D11_TEXTURE2D_DESC td = {0};
    if (depth) ID3D11Resource_GetType(depth, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)depth, &td);
    D3D11_DEPTH_STENCIL_VIEW_DESC dvd = {DXGI_FORMAT_UNKNOWN, D3D11_DSV_DIMENSION_TEXTURE2D, D3D11_DSV_READ_ONLY_DEPTH, {{0}}};
    for (int i = 0; i < 8; i++)
        if (td.Format == as[i][0]) dvd.Format = as[i][1], dvd.Flags |= i < 4 ? D3D11_DSV_READ_ONLY_STENCIL : 0;
    if (!dvd.Format || td.ArraySize != 1 || td.SampleDesc.Count != 1 || FAILED(ID3D11Device_CreateDepthStencilView(m_dev, depth, &dvd, &m_dsv)))
        say("motion pass: no depth view of the game's depth (format %u, %u samples) - not drawn", td.Format, td.SampleDesc.Count);
    return m_dsv != NULL;
}

// the copy of the animation texture the last frame's bones come from: 1 when it is that of this frame's texture's kind
static int prev_anim_fits(void) {
    D3D11_TEXTURE2D_DESC a, b = {0};
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)m_anim_res, &a);
    if (m_prev_anim) ID3D11Texture2D_GetDesc(m_prev_anim, &b);
    if (m_prev_anim && a.Width == b.Width && a.Height == b.Height && a.Format == b.Format && a.MipLevels == b.MipLevels && a.ArraySize == b.ArraySize)
        return 1;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd;
    ID3D11ShaderResourceView_GetDesc(m_anim, &vd);   // the game's view of it (its format may be typeless)
    REL(m_prev_anim_srv), REL(m_prev_anim);
    a.Usage = D3D11_USAGE_DEFAULT, a.BindFlags = D3D11_BIND_SHADER_RESOURCE, a.CPUAccessFlags = a.MiscFlags = 0;
    if (FAILED(ID3D11Device_CreateTexture2D(m_dev, &a, NULL, &m_prev_anim)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(m_dev, (ID3D11Resource *)m_prev_anim, &vd, &m_prev_anim_srv)))
        REL(m_prev_anim), say("motion pass: no copy of the animation texture (%ux%u format %u) - models get the camera's motion only", a.Width, a.Height, a.Format);
    return 0;   // a new texture: no last frame's bones
}

int fgm_pass(ID3D11Resource *depth, float jx, float jy) {   // 1: the pass ran (helper.c then fills the holes for AMD backends)
    if (!m_on) return 0;
    m_passed = 1;
    if (!m_enabled || !m_ndraw || !depth_view(depth)) return release_draws(), 0;
    ID3D11DeviceContext *c = m_ctx;
    ID3DDeviceContextState *game = NULL;
    ID3D11DeviceContext1_SwapDeviceContextState(m_ctx1, m_state, &game);
    g_fgm_in_pass = 1;
    // the models' history: the last frame's records into a grid, each of this frame's matched (only with the last frame's bones)
    int hist = m_nskin && prev_anim_fits() && m_hist && m_prev_anim;
    if (m_nskin) {   // each record's kind: this frame's matching, and the next frame's as its last frame
        D3D11_BOX box = {0, 0, 0, m_nrec * 4, 1, 1};
        ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)m_clsb[m_cur], 0, &box, m_cls, 0, 0);
    }
    if (hist) {
        UINT cs[4] = {m_nrec, m_nprev, 0, 0}, zero[4] = {0};
        ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)m_cb_cs, 0, NULL, cs, 0, 0);
        ID3D11DeviceContext_ClearUnorderedAccessViewUint(c, m_heads_uav, zero);
        ID3D11ShaderResourceView *srv[4] = {m_rec_srv[m_cur], m_cls_srv[m_cur], m_rec_srv[!m_cur], m_cls_srv[!m_cur]};
        ID3D11UnorderedAccessView *uav[3] = {m_heads_uav, m_next_uav, m_prev_uav}, *none[3] = {NULL, NULL, NULL};
        ID3D11DeviceContext_CSSetShaderResources(c, 0, 4, srv);
        ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 3, uav, NULL);
        ID3D11DeviceContext_CSSetConstantBuffers(c, 0, 1, &m_cb_cs);
        if (m_nprev) ID3D11DeviceContext_CSSetShader(c, m_cs_build, NULL, 0), ID3D11DeviceContext_Dispatch(c, (m_nprev + 63) / 64, 1, 1);
        ID3D11DeviceContext_CSSetShader(c, m_cs_match, NULL, 0);
        ID3D11DeviceContext_Dispatch(c, (m_nrec + 63) / 64, 1, 1);
        ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 3, none, NULL);
    }
    LARGE_INTEGER now, hz;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&hz);
    float dt = m_last.QuadPart ? (float)(now.QuadPart - m_last.QuadPart) / (float)hz.QuadPart : 0.1f;   // the limbs' allowance: seconds since the last pass
    m_last = now;
    UINT rw = fgb_render_w(), rh = fgb_render_h();
    float k[4] = {(float)rw, (float)rh, dt > 0.1f ? 0.1f : dt, CULL_PX};
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)m_cb, 0, NULL, k, 0, 0);
    int last = m_cam_last ? !m_cur : m_cur;   // no last camera (the first frame, after a menu): this one
    ID3D11Buffer *cb[8] = {m_cb, m_cam[m_cur], m_cam[last], m_asz[m_cur], m_asz[!m_cur], m_cam[m_cur], m_cam[last], m_wind};
    ID3D11ShaderResourceView *tex[2] = {m_anim, m_prev_anim_srv};
    D3D11_VIEWPORT v = {jx, jy, (float)rw, (float)rh, 0, 1};
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &m_rtv, m_dsv);
    ID3D11DeviceContext_OMSetDepthStencilState(c, m_dss, 0);
    ID3D11DeviceContext_RSSetState(c, m_rs);
    ID3D11DeviceContext_RSSetViewports(c, 1, &v);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 8, cb);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &m_cb);
    ID3D11DeviceContext_VSSetShaderResources(c, 0, 2, tex);
    ID3D11DeviceContext_VSSetSamplers(c, 0, 1, &m_point);
    ID3D11DeviceContext_PSSetShader(c, m_ps, NULL, 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (int skin = 0; skin < 2; skin++) {   // the trees and plants first, then the models
        if (skin) fgb_fill_begin();   // the hole fill's "camera only" copy after the wind: vegetation is not spread like units
        for (UINT i = 0; i < m_ndraw && (!skin || hist); i++) {   // a model without history would get the camera's motion: not drawn
            Draw *d = &m_draw[i];
            if ((d->lay->kind <= SKIN4) != skin || (!skin && refilled(d))) continue;
            ID3D11Buffer *vb[3] = {d->vb[0], m_rec[m_cur], m_prev};
            UINT st[3] = {d->st[0], REC, 64}, of[3] = {d->of[0], 0, 0};
            ID3D11DeviceContext_IASetInputLayout(c, d->lay->ours);
            if (skin) ID3D11DeviceContext_IASetVertexBuffers(c, 0, 3, vb, st, of);
            else ID3D11DeviceContext_IASetVertexBuffers(c, 0, 4, d->vb, d->st, d->of);
            ID3D11DeviceContext_IASetIndexBuffer(c, d->ib, d->ifmt, d->ioff);
            ID3D11DeviceContext_VSSetShader(c, m_vs[d->lay->kind - 1], NULL, 0);
            ID3D11DeviceContext_DrawIndexedInstanced(c, d->idx, d->inst, d->start, d->base, d->rec);
        }
    }
    if (m_nskin && m_prev_anim) ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)m_prev_anim, m_anim_res);   // the next frame's last bones
    ID3D11DeviceContext_ClearState(c);   // ours holds nothing of the game's between passes
    ID3D11DeviceContext1_SwapDeviceContextState(m_ctx1, game, NULL);
    REL(game);
    g_fgm_in_pass = 0;
    m_drew = 1, m_drew_models = m_nskin && m_prev_anim;
    release_draws();
    return 1;
}

// ---- frame end (after the game's Present): this frame becomes the last one. A frame whose pass did not run or drew no
// models leaves the next one without history (its records are not the last frame's).
void fgm_frame_end(void) {
    if (!m_on) return;
    release_draws();
    m_hist = m_drew_models;
    m_nprev = m_drew_models ? m_nrec : 0;
    m_cam_last = m_drew && m_cam_have;
    m_cur = !m_cur;
    m_nrec = 0, m_cam_have = m_asz_have = m_wind_have = m_passed = m_drew = m_drew_models = 0;
}

void fgm_set_enabled(int on) { m_enabled = on; }

// The bridge ends or the game's device goes: every D3D object of this file (render thread).
void fgm_release(void) {
    m_on = 0;
    if (m_draw) release_draws();
    for (int i = 0; i < LAYOUTS; i++)   // the game's stay recorded (fgm_init lets go of another device's)
        if (m_lay[i]) REL(m_lay[i]->ours), m_lay[i]->bad = 0;
    for (int k = 0; k < 2; k++)
        REL(m_rec_srv[k]), REL(m_cls_srv[k]), REL(m_rec[k]), REL(m_clsb[k]), REL(m_cam[k]), REL(m_asz[k]);
    for (int k = 0; k < 5; k++) REL(m_vs[k]);
    REL(m_prev_uav), REL(m_heads_uav), REL(m_next_uav), REL(m_prev), REL(m_heads), REL(m_next), REL(m_wind), REL(m_prev_anim_srv), REL(m_prev_anim);
    REL(m_ps), REL(m_cs_build), REL(m_cs_match), REL(m_cb), REL(m_cb_cs), REL(m_rtv), REL(m_dsv), REL(m_dss), REL(m_rs), REL(m_point);
    REL(m_state), REL(m_ctx1);
    heap_free(m_draw), heap_free(m_cls), heap_free(m_wh);
    m_draw = NULL, m_cls = NULL, m_wh = NULL, m_depth = NULL, m_dev = NULL, m_ctx = NULL;
    m_nrec = m_nprev = 0, m_hist = m_cam_last = m_cam_have = m_asz_have = m_wind_have = m_passed = m_drew = m_drew_models = 0;
    m_last.QuadPart = 0;
    memset(m_fill, 0, sizeof m_fill);
}

static ID3D11Buffer *buffer(UINT size, UINT bind, UINT misc) {
    D3D11_BUFFER_DESC d = {size, D3D11_USAGE_DEFAULT, bind, 0, misc, 0};
    ID3D11Buffer *b = NULL;
    return SUCCEEDED(ID3D11Device_CreateBuffer(m_dev, &d, NULL, &b)) ? b : NULL;
}
static ID3D11Buffer *raw(UINT size, UINT bind, ID3D11ShaderResourceView **srv, ID3D11UnorderedAccessView **uav) {
    ID3D11Buffer *b = buffer(size, bind, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {DXGI_FORMAT_R32_TYPELESS, D3D11_SRV_DIMENSION_BUFFEREX, .BufferEx = {0, size / 4, D3D11_BUFFEREX_SRV_FLAG_RAW}};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER, .Buffer = {0, size / 4, D3D11_BUFFER_UAV_FLAG_RAW}};
    if (b && srv && FAILED(ID3D11Device_CreateShaderResourceView(m_dev, (ID3D11Resource *)b, &sd, srv))) *srv = NULL;
    if (b && uav && FAILED(ID3D11Device_CreateUnorderedAccessView(m_dev, (ID3D11Resource *)b, &ud, uav))) *uav = NULL;
    return b;
}

int fgm_init(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *vectors, UINT w, UINT h) {
    (void)w, (void)h;
    fgm_release();
    if (!dev || !ctx || !vectors) return 0;
    m_dev = dev, m_ctx = ctx;
    for (int i = 0; i < LAYOUTS; i++) {   // layouts of a device that is gone: let go (it goes with them)
        Layout *L = m_lay[i];
        ID3D11Device *of = NULL;
        if (!L || !L->game) continue;
        ID3D11DeviceChild_GetDevice((ID3D11DeviceChild *)L->game, &of);
        if (of != dev) REL(L->game);
        REL(of);
    }
    ID3D11Device1 *d1 = NULL;
    if (FAILED(ID3D11Device_QueryInterface(dev, &IID_dev1, (void **)&d1)) || FAILED(ID3D11DeviceContext_QueryInterface(ctx, &IID_ctx1, (void **)&m_ctx1))) {
        REL(d1);
        say("motion pass: no D3D11.1 device - off");
        return fgm_release(), 0;
    }
    // the game's device is single-threaded: a state of its own must say so, or it is refused (0x80070057)
    D3D_FEATURE_LEVEL fl = ID3D11Device_GetFeatureLevel(dev);
    UINT one = ID3D11Device_GetCreationFlags(dev) & D3D11_CREATE_DEVICE_SINGLETHREADED ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    HRESULT hr = ID3D11Device1_CreateDeviceContextState(d1, one, &fl, 1, D3D11_SDK_VERSION, &IID_dev, NULL, &m_state);
    REL(d1);
    if (FAILED(hr)) {
        say("motion pass: no device context state of its own (0x%08lx) - off", (unsigned long)hr);
        return fgm_release(), 0;
    }
    int ok = 1;
    for (int k = 0; k < 5; k++) ok = ok && SUCCEEDED(ID3D11Device_CreateVertexShader(dev, BC[k].bc, BC[k].n, NULL, &m_vs[k]));
    ok = ok && SUCCEEDED(ID3D11Device_CreatePixelShader(dev, fgm_ps, sizeof fgm_ps, NULL, &m_ps)) &&
         SUCCEEDED(ID3D11Device_CreateComputeShader(dev, fgm_cs_build, sizeof fgm_cs_build, NULL, &m_cs_build)) &&
         SUCCEEDED(ID3D11Device_CreateComputeShader(dev, fgm_cs_match, sizeof fgm_cs_match, NULL, &m_cs_match));
    for (int k = 0; ok && k < 2; k++)
        ok = (m_rec[k] = raw(RECS * REC, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_SHADER_RESOURCE, &m_rec_srv[k], NULL)) && m_rec_srv[k] &&
             (m_clsb[k] = raw(RECS * 4, D3D11_BIND_SHADER_RESOURCE, &m_cls_srv[k], NULL)) && m_cls_srv[k] &&
             (m_cam[k] = buffer(432, D3D11_BIND_CONSTANT_BUFFER, 0)) && (m_asz[k] = buffer(16, D3D11_BIND_CONSTANT_BUFFER, 0));
    ok = ok && (m_prev = raw(RECS * 64, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS, NULL, &m_prev_uav)) && m_prev_uav &&
         (m_heads = raw(CELLS * 4, D3D11_BIND_UNORDERED_ACCESS, NULL, &m_heads_uav)) && m_heads_uav &&
         (m_next = raw(RECS * 4, D3D11_BIND_UNORDERED_ACCESS, NULL, &m_next_uav)) && m_next_uav && (m_wind = buffer(32, D3D11_BIND_CONSTANT_BUFFER, 0)) &&
         (m_cb = buffer(16, D3D11_BIND_CONSTANT_BUFFER, 0)) && (m_cb_cs = buffer(16, D3D11_BIND_CONSTANT_BUFFER, 0)) &&
         SUCCEEDED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)vectors, NULL, &m_rtv));
    D3D11_SAMPLER_DESC sd = {D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP,
                             0, 1, D3D11_COMPARISON_NEVER, {0, 0, 0, 0}, 0, D3D11_FLOAT32_MAX};
    D3D11_DEPTH_STENCIL_DESC dd = {TRUE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_EQUAL, FALSE, 0, 0, {1, 1, 1, 8}, {1, 1, 1, 8}};
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    ok = ok && SUCCEEDED(ID3D11Device_CreateSamplerState(dev, &sd, &m_point)) && SUCCEEDED(ID3D11Device_CreateDepthStencilState(dev, &dd, &m_dss)) &&
         SUCCEEDED(ID3D11Device_CreateRasterizerState(dev, &rd, &m_rs));
    HANDLE heap = GetProcessHeap();
    ok = ok && (m_draw = HeapAlloc(heap, 0, (DRAWS + WDRAWS) * sizeof *m_draw)) && (m_cls = HeapAlloc(heap, 0, RECS * sizeof *m_cls)) &&
         (m_wh = HeapAlloc(heap, HEAP_ZERO_MEMORY, WHASH * sizeof *m_wh));
    if (!ok) {
        say("motion pass: shaders / buffers not made - off");
        return fgm_release(), 0;
    }
    m_on = 1;
    say("motion pass ready: per-object motion of the animated models (GPU records, history matched on the GPU), trees and plants with their wind");
    return 1;
}
