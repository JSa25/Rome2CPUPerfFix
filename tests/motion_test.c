// motion.c on a real D3D11 device (WARP: Windows' software device, no graphics card is used) with the game's own shaders.
// 1. In this build: the game makes each input layout from its vertex shader's own bytecode (the shader identity the
//    add-on hands over), and the call the add-on hooks is where notes/motion.md says.
// 2. Our vertex shaders (src/motion.bc.h) against the game's seven (bytecode out of the Steam game's data\data.pack, by
//    the FNV-1a 64 the add-on hands over): the same inputs through stream output, every clip position compared bit for
//    bit - this frame's (the depth test EQUAL needs it) and the last frame's (last bones, record and camera; the time).
// 3. Frames as the game draws them: models into the depth buffer by the game's shaders, the pass, the vectors read back:
//    moving, still, new, far-moved and other-kind models, animated bones, a hidden part, the jitter, a frame without the
//    pass, a new animation texture, off; a swaying tree and a plant, refilled ones skipped; layouts handed over before
//    the pass exists and from eight threads; the game's state as it was, every reference let go, a new device; the cost.
// The game's shaders: data\data.pack from PACK, else the Steam game folder (STEAMDIR, else build.sh's).
#define COBJMACROS
#include "t.h"
#include "../src/addon.h"
#include <d3d11_1.h>
#include <math.h>
#include <stdlib.h>
#include "../src/motion.bc.h"

// ---- what motion.c calls in helper.c
static UINT s_rw = 64, s_rh = 48;
static int s_fills;
void fgb_fill_begin(void) { s_fills++; }
UINT fgb_render_w(void) { return s_rw; }
UINT fgb_render_h(void) { return s_rh; }

static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static uint32_t rng = 12345;
static float frand(float a) { rng = rng * 1664525u + 1013904223u; return ((rng >> 8) / 16777216.0f * 2 - 1) * a; }
static unsigned urand(unsigned n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }
static uint16_t half(float f) {   // exact for the values used here (no rounding needed)
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t s = (x >> 16) & 0x8000, e = (x >> 23) & 255, m = x & 0x7fffff;
    return e < 113 ? (uint16_t)s : (uint16_t)(s | ((e - 112) << 10) | (m >> 13));
}
static float unhalf(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : ldexpf((float)(m | 1024), (int)e - 25);
    return s ? -v : v;
}
static unsigned long long fnv64(const void *p, size_t n) {   // the add-on's shader identity
    const unsigned char *b = p;
    unsigned long long h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}
// a buffer's end: D3D lets go of its private data then (a binding holds a buffer without a count refs() would see)
static int s_gone;
static HRESULT __stdcall w_qi(IUnknown *t, REFIID r, void **o) { (void)t, (void)r, *o = NULL; return E_NOINTERFACE; }
static ULONG __stdcall w_add(IUnknown *t) { (void)t; return 2; }
static ULONG __stdcall w_rel(IUnknown *t) { (void)t, s_gone++; return 1; }
static IUnknownVtbl w_vt = {w_qi, w_add, w_rel};
static IUnknown watcher = {&w_vt};
static const GUID IID_watch = {0x6d6f7469, 0x6f6e, 0x7465, {0x73, 0x74, 0x77, 0x61, 0x74, 0x63, 0x68, 0x31}};
static ULONG refs(void *p) { IUnknown_AddRef((IUnknown *)p); return IUnknown_Release((IUnknown *)p); }

// ---- the game's shaders: SKIN2 a779cfb30091fd73, SKIN4 8dc6a79851998275 / 16ba4ce7298fd83f, TREE_A 72e5f54ba5fa935c /
// ecdb01be03e86b1c, TREE_B fb22dfcbda8c29cf, PLANT 1d3a911d5b740853 (their DXBC checksums), here by the add-on's hash
static const unsigned long long HASH[7] = {0x4e3151ca34ac4677ull, 0xd988ea61bd78a47aull, 0x77b67382759cd799ull, 0xf094362ea672eb85ull,
                                           0x5b099b29a0b068d1ull, 0x33bd776c28882eb8ull, 0x8ecf6015a44e2842ull};
static const int KIND[7] = {0, 1, 1, 2, 2, 3, 4};   // ours: skin2, skin4, tree_a, tree_b, plant
static struct { unsigned char *bc; unsigned n; } G[7];
static int load_game_shaders(void) {
    char p[MAX_PATH];
    const char *e = getenv("PACK"), *s = getenv("STEAMDIR");
    if (e && *e) snprintf(p, sizeof p, "%s", e);
    else snprintf(p, sizeof p, "%s/data/data.pack", s && *s ? s : "E:/SteamLibrary/steamapps/common/Total War Rome II");
    HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return printf("no %s (PACK= the game's data\\data.pack)\n", p), 0;
    enum { CH = 16 << 20, OV = 1 << 20 };
    unsigned char *buf = malloc(CH + OV);
    unsigned long long at = 0;
    DWORD n;
    int got = 0;
    for (;; at += CH) {
        LARGE_INTEGER li = {.QuadPart = (LONGLONG)at};
        SetFilePointerEx(h, li, NULL, FILE_BEGIN);
        if (!ReadFile(h, buf, CH + OV, &n, NULL) || n < 32) break;
        for (DWORD q = 0; q + 32 <= n && q < CH; q++) {
            unsigned one, size;
            if (buf[q] != 'D' || memcmp(buf + q, "DXBC", 4)) continue;
            memcpy(&one, buf + q + 20, 4), memcpy(&size, buf + q + 24, 4);
            if (one != 1 || size < 32 || q + size > n) continue;
            unsigned long long hh = fnv64(buf + q, size);
            for (int k = 0; k < 7; k++)
                if (hh == HASH[k] && !G[k].bc) G[k].bc = malloc(size), memcpy(G[k].bc, buf + q, size), G[k].n = size, got++;
        }
        if (n < CH + OV || got == 7) break;
    }
    CloseHandle(h);
    free(buf);
    return got;
}

// ---- the game's input layouts for them (captures g1 and session_wind1: the elements the game created)
enum { F2 = DXGI_FORMAT_R32G32B32A32_FLOAT, F10 = DXGI_FORMAT_R16G16B16A16_FLOAT, F16 = DXGI_FORMAT_R32G32_FLOAT, F34 = DXGI_FORMAT_R16G16_FLOAT,
       F41 = DXGI_FORMAT_R32_FLOAT, F87 = DXGI_FORMAT_B8G8R8A8_UNORM };
#define V(s, i, f, o) {s, i, f, 0, o, D3D11_INPUT_PER_VERTEX_DATA, 0}
#define I(s, i, f, o) {s, i, f, 1, o, D3D11_INPUT_PER_INSTANCE_DATA, 1}
#define RECORD I("TEXCOORD", 0, F2, 0), I("TEXCOORD", 1, F2, 16), I("TEXCOORD", 2, F2, 32), I("TEXCOORD", 3, F2, 48), I("TEXCOORD", 4, F2, 64), \
               I("TEXCOORD", 5, F16, 80)
static const D3D11_INPUT_ELEMENT_DESC L_SKIN2[] = {V("POSITION", 0, F10, 0), V("POSITION", 1, F87, 8), V("POSITION", 2, F87, 12), V("POSITION", 3, F34, 16),
                                                   V("POSITION", 4, F87, 20), V("POSITION", 5, F87, 24), RECORD};
static const D3D11_INPUT_ELEMENT_DESC L_SKIN4[] = {V("POSITION", 0, F10, 0), V("POSITION", 1, F87, 8), V("POSITION", 2, F87, 12), V("POSITION", 3, F87, 16),
                                                   V("POSITION", 4, F34, 20), V("POSITION", 5, F87, 24), V("POSITION", 6, F87, 28), RECORD};
static D3D11_INPUT_ELEMENT_DESC L_TREE[16] = {V("POSITION", 0, F10, 0), V("POSITION", 1, F10, 8), V("POSITION", 2, F10, 16), V("POSITION", 3, F10, 24),
                                              V("POSITION", 4, F10, 32), V("POSITION", 5, F34, 40), V("POSITION", 6, F10, 44), V("POSITION", 7, F10, 52),
                                              I("TEXCOORD", 0, F2, 0), I("TEXCOORD", 1, F2, 16), I("TEXCOORD", 2, F2, 32), I("TEXCOORD", 3, F16, 48),
                                              I("TEXCOORD", 4, F2, 56), I("TEXCOORD", 5, F2, 72), I("TEXCOORD", 6, F2, 88)};
static const D3D11_INPUT_ELEMENT_DESC L_PLANT[] = {V("POSITION", 0, F10, 0), V("TEXCOORD", 0, F16, 8), V("NORMAL", 0, F87, 16), V("NORMAL", 1, F87, 20),
                                                   V("COLOR", 0, F87, 24), I("TEXCOORD", 1, F2, 0), I("TEXCOORD", 2, F2, 16), I("TEXCOORD", 3, F2, 32),
                                                   I("TEXCOORD", 4, F41, 48)};
static const struct { const D3D11_INPUT_ELEMENT_DESC *e; UINT n, vstride, istride; } LAY[5] = {
    {L_SKIN2, 12, 28, 88}, {L_SKIN4, 13, 32, 88}, {L_TREE, 15, 60, 104}, {L_TREE, 15, 60, 104}, {L_PLANT, 9, 28, 52}};
static const struct { const unsigned char *bc; unsigned n; } OURS[5] = {
    {fgm_vs_skin2, sizeof fgm_vs_skin2}, {fgm_vs_skin4, sizeof fgm_vs_skin4}, {fgm_vs_tree_a, sizeof fgm_vs_tree_a},
    {fgm_vs_tree_b, sizeof fgm_vs_tree_b}, {fgm_vs_plant, sizeof fgm_vs_plant}};

// ---- D3D helpers
static ID3D11Buffer *buffer(const void *data, UINT bytes, UINT bind) {
    D3D11_BUFFER_DESC bd = {bytes, D3D11_USAGE_DEFAULT, bind, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sd = {data, 0, 0};
    ID3D11Buffer *b = NULL;
    HRESULT hr = ID3D11Device_CreateBuffer(dev, &bd, data ? &sd : NULL, &b);
    if (FAILED(hr)) printf("FAIL: buffer %u bytes (%08lx)\n", bytes, hr), ExitProcess(5);
    return b;
}
static ID3D11Buffer *dynamic(UINT bytes, UINT bind) {   // the game's vegetation buffers: refilled with Map DISCARD
    D3D11_BUFFER_DESC bd = {bytes, D3D11_USAGE_DYNAMIC, bind, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Buffer *b = NULL;
    if (FAILED(ID3D11Device_CreateBuffer(dev, &bd, NULL, &b))) printf("FAIL: dynamic buffer\n"), ExitProcess(5);
    return b;
}
static void refill(ID3D11Buffer *b, const void *data, UINT bytes) {   // the game's Map DISCARD, as the add-on hands it over
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    fgm_mapped((ID3D11Resource *)b, D3D11_MAP_WRITE_DISCARD, &m);
    memcpy(m.pData, data, bytes);
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)b, 0);
}
static ID3D11Texture2D *texture(UINT w, UINT h, DXGI_FORMAT f, UINT bind, const void *data, UINT pitch) {
    D3D11_TEXTURE2D_DESC td = {w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
    D3D11_SUBRESOURCE_DATA sd = {data, pitch, 0};
    ID3D11Texture2D *t = NULL;
    HRESULT hr = ID3D11Device_CreateTexture2D(dev, &td, data ? &sd : NULL, &t);
    if (FAILED(hr)) printf("FAIL: texture (%08lx)\n", hr), ExitProcess(5);
    return t;
}
static ID3D11ShaderResourceView *srv_of(ID3D11Texture2D *t) {
    ID3D11ShaderResourceView *v = NULL;
    ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)t, NULL, &v);
    return v;
}
static ID3D11InputLayout *layout(const D3D11_INPUT_ELEMENT_DESC *e, UINT n, const void *bc, UINT len) {
    ID3D11InputLayout *l = NULL;
    HRESULT hr = ID3D11Device_CreateInputLayout(dev, e, n, bc, len, &l);
    if (FAILED(hr)) printf("FAIL: input layout (%08lx)\n", hr), ExitProcess(5);
    return l;
}
static void put16(unsigned char *p, uint16_t v) { memcpy(p, &v, 2); }
static void putf(unsigned char *p, float v) { memcpy(p, &v, 4); }
// count entries of slot's data, random by format: halves in +-1.5, bytes < 85 (bones within the texture, 3 weights < 1)
static void fill(unsigned char *p, int k, UINT slot, UINT count) {
    UINT stride = slot ? LAY[k].istride : LAY[k].vstride;
    for (UINT r = 0; r < count; r++)
        for (UINT i = 0; i < LAY[k].n; i++) {
            const D3D11_INPUT_ELEMENT_DESC *e = &LAY[k].e[i];
            unsigned char *q = p + r * stride + e->AlignedByteOffset;
            if (e->InputSlot != slot) continue;
            switch ((int)e->Format) {
            case F10: for (int c = 0; c < 4; c++) put16(q + 2 * c, half(frand(1.5f))); break;
            case F34: for (int c = 0; c < 2; c++) put16(q + 2 * c, half(frand(1.5f))); break;
            case F87: for (int c = 0; c < 4; c++) q[c] = (unsigned char)urand(85); break;
            case F2: for (int c = 0; c < 4; c++) putf(q + 4 * c, frand(2)); break;
            case F16: for (int c = 0; c < 2; c++) putf(q + 4 * c, frand(2)); break;
            case F41: putf(q, frand(2)); break;
            }
        }
}

// ---- 1. the game's code in this build
static void game_code(void) {
    static const unsigned vt[3] = {0x191D258, 0x18C14E4, 0x191D2B8}, cil[3] = {0x1492A30, 0x146C230, 0x1492830}, vs[3] = {0x14853BC, 0x145EBBC, 0x14851AC};
    int b = g_build;
    // the layout object's table: method 1 makes the D3D layout; it calls CreateInputLayout (call ecx, +219h) with the
    // bytecode it is given, and the vertex shader's creation calls that method ([eax+4]) with the shader's own bytecode
    CHECK(*(uint32_t *)(g_game + vt[b] + 4) == (uint32_t)(uintptr_t)(g_game + cil[b]), "the layout object's method 1 is not at +%X", cil[b]);
    CHECK(!memcmp(g_game + cil[b] + 0x217, "\x50\x52\xff\xd1\x5f\x5e", 6), "the CreateInputLayout call is not at +%X", cil[b] + 0x219);
    CHECK(!memcmp(g_game + vs[b], "\xff\x50\x04", 3), "the shader's layout call is not at +%X", vs[b]);
}

// ---- 2. our shaders against the game's: stream output of the clip positions
enum { NV = 64, NI = 8, AW = 256, AH = 8 };
static ID3D11SamplerState *point;
static ID3D11GeometryShader *so_shader(const void *bc, UINT n, int ours) {
    static const D3D11_SO_DECLARATION_ENTRY d[3] = {{0, "SV_Position", 0, 0, 4, 0}, {0, "TEXCOORD", 0, 0, 4, 0}, {0, "TEXCOORD", 1, 0, 4, 0}};
    UINT stride = ours ? 48 : 16;
    ID3D11GeometryShader *gs = NULL;
    HRESULT hr = ID3D11Device_CreateGeometryShaderWithStreamOutput(dev, bc, n, d, ours ? 3 : 1, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL, &gs);
    if (FAILED(hr)) printf("FAIL: stream output shader (%08lx)\n", hr), ExitProcess(5);
    return gs;
}
static float *so_run(ID3D11InputLayout *il, ID3D11VertexShader *vs, ID3D11GeometryShader *gs, ID3D11Buffer **vb, const UINT *st, UINT nvb, ID3D11Buffer **cb,
                     UINT ncb, ID3D11ShaderResourceView **srv, UINT nsrv, UINT stride) {
    UINT bytes = NV * NI * stride, zero = 0;
    ID3D11Buffer *out = buffer(NULL, bytes, D3D11_BIND_STREAM_OUTPUT);
    D3D11_BUFFER_DESC sd = {bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    ID3D11Buffer *rd = NULL;
    ID3D11Device_CreateBuffer(dev, &sd, NULL, &rd);
    UINT of[3] = {0};
    ID3D11DeviceContext_ClearState(ctx);
    ID3D11DeviceContext_IASetInputLayout(ctx, il);
    ID3D11DeviceContext_IASetVertexBuffers(ctx, 0, nvb, vb, st, of);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    ID3D11DeviceContext_VSSetShader(ctx, vs, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(ctx, 0, ncb, cb);
    ID3D11DeviceContext_VSSetShaderResources(ctx, 0, nsrv, srv);
    ID3D11DeviceContext_VSSetSamplers(ctx, 0, 1, &point);
    ID3D11DeviceContext_GSSetShader(ctx, gs, NULL, 0);
    ID3D11DeviceContext_SOSetTargets(ctx, 1, &out, &zero);
    ID3D11DeviceContext_DrawInstanced(ctx, NV, NI, 0, 0);
    ID3D11DeviceContext_ClearState(ctx);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)rd, (ID3D11Resource *)out);
    D3D11_MAPPED_SUBRESOURCE m;
    float *r = malloc(bytes);
    ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)rd, 0, D3D11_MAP_READ, 0, &m);
    memcpy(r, m.pData, bytes);
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)rd, 0);
    ID3D11Buffer_Release(out), ID3D11Buffer_Release(rd);
    return r;
}
static void shaders(void) {
    // the blocks: cameras A (this frame) and B (the last), 560 bytes as the game's camera_VS_PS (time_in_sec c26.x); the
    // game's animation size block {rows - 1, 1 / rows, columns - 1, 1 / (columns - 1)}; a wind block; ours {size, dt, cull}
    float camA[140], camB[140], wind[8], asz[4] = {AH - 1, 1.0f / AH, AW - 1, 1.0f / (AW - 1)}, mcb[4] = {(float)s_rw, (float)s_rh, 0.016f, 0};
    for (int i = 0; i < 140; i++) camA[i] = frand(1), camB[i] = frand(1);
    camA[104] = 37.25f + frand(1), camB[104] = 37.2f + frand(1);
    for (int i = 0; i < 8; i++) wind[i] = frand(1.5f);
    ID3D11Buffer *cA = buffer(camA, 560, D3D11_BIND_CONSTANT_BUFFER), *cB = buffer(camB, 560, D3D11_BIND_CONSTANT_BUFFER),
                 *cAsz = buffer(asz, 16, D3D11_BIND_CONSTANT_BUFFER), *cW = buffer(wind, 32, D3D11_BIND_CONSTANT_BUFFER), *cM = buffer(mcb, 16, D3D11_BIND_CONSTANT_BUFFER);
    static float animA[AH][AW][4], animB[AH][AW][4];
    for (int y = 0; y < AH; y++)
        for (int x = 0; x < AW; x++)
            for (int c = 0; c < 4; c++) animA[y][x][c] = frand(1), animB[y][x][c] = frand(1);
    ID3D11Texture2D *tA = texture(AW, AH, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE, animA, AW * 16),
                    *tB = texture(AW, AH, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE, animB, AW * 16);
    ID3D11ShaderResourceView *sA = srv_of(tA), *sB = srv_of(tB);
    for (int g = 0; g < 7; g++) {
        int k = KIND[g], skin = k < 2;
        static unsigned char vd[NV * 64], idata[NI * 104], ipast[NI * 104], prev[NI * 64];
        fill(vd, k, 0, NV), fill(idata, k, 1, NI);
        memcpy(ipast, idata, sizeof ipast);
        for (int i = 0; skin && i < NI; i++) {   // records: row TEXCOORD3.x; the last frame's: other world rows and row
            float row = (float)urand(AH), prow = (float)urand(AH), h = i & 1 ? 1.0f : -1.0f;   // odd: history; even: none
            putf(idata + i * 88 + 48, row);
            for (int c = 0; c < 12; c++) putf(prev + i * 64 + 4 * c, frand(2));
            float p3[4] = {prow, h, 0, 0};
            memcpy(prev + i * 64 + 48, p3, 16);
            if (h > 0) memcpy(ipast + i * 88, prev + i * 64, 48), putf(ipast + i * 88 + 48, prow);
        }
        ID3D11Buffer *v0 = buffer(vd, NV * LAY[k].vstride, D3D11_BIND_VERTEX_BUFFER), *v1 = buffer(idata, NI * LAY[k].istride, D3D11_BIND_VERTEX_BUFFER),
                     *v1p = buffer(ipast, NI * LAY[k].istride, D3D11_BIND_VERTEX_BUFFER), *v2 = buffer(prev, sizeof prev, D3D11_BIND_VERTEX_BUFFER);
        ID3D11InputLayout *gl = layout(LAY[k].e, LAY[k].n, G[g].bc, G[g].n);
        D3D11_INPUT_ELEMENT_DESC e[20];
        memcpy(e, LAY[k].e, LAY[k].n * sizeof *e);
        for (UINT p = 0; p < 4; p++) e[LAY[k].n + p] = (D3D11_INPUT_ELEMENT_DESC){"PREV", p, F2, 2, 16 * p, D3D11_INPUT_PER_INSTANCE_DATA, 1};
        ID3D11InputLayout *ol = layout(e, LAY[k].n + (skin ? 4 : 0), OURS[k].bc, OURS[k].n);
        ID3D11VertexShader *gvs = NULL, *ovs = NULL;
        ID3D11Device_CreateVertexShader(dev, G[g].bc, G[g].n, NULL, &gvs);
        ID3D11Device_CreateVertexShader(dev, OURS[k].bc, OURS[k].n, NULL, &ovs);
        ID3D11GeometryShader *ggs = so_shader(G[g].bc, G[g].n, 0), *ogs = so_shader(OURS[k].bc, OURS[k].n, 1);
        UINT st[3] = {LAY[k].vstride, LAY[k].istride, 64};
        ID3D11Buffer *vb[3] = {v0, v1, v2}, *vbp[2] = {v0, v1p};
        ID3D11Buffer *gA[2] = {cA, skin ? cAsz : cW}, *gB[2] = {cB, skin ? cAsz : cW};
        ID3D11Buffer *ocb[8] = {cM, cA, cB, cAsz, cAsz, cA, cB, cW};
        ID3D11ShaderResourceView *ta[2] = {sA, sB}, *tb[1] = {sB};
        float *cur = so_run(gl, gvs, ggs, vb, st, 2, gA, 2, ta, 1, 16);          // the game's, this frame
        float *last = so_run(gl, gvs, ggs, vbp, st, 2, gB, 2, tb, 1, 16);        // the game's, the last frame (records with history)
        float *again = so_run(gl, gvs, ggs, vb, st, 2, gB, 2, ta, 1, 16);        // without history: this pose through the last camera
        float *ours = so_run(ol, ovs, ogs, vb, st, skin ? 3 : 2, ocb, 8, ta, 2, 48);
        int bad = 0;
        for (int i = 0; i < NV * NI; i++) {
            int inst = i / NV, hist = !skin || (inst & 1);
            const float *o = ours + i * 12, *want_prev = hist ? last + i * 4 : again + i * 4;
            bad += memcmp(o, cur + i * 4, 16) || memcmp(o + 4, cur + i * 4, 16) || memcmp(o + 8, want_prev, 16);
            if (bad == 1 && (memcmp(o, cur + i * 4, 16) || memcmp(o + 8, want_prev, 16)))
                printf("  shader %d vertex %d: ours (%g %g %g %g) prev (%g %g %g %g), the game's (%g %g %g %g) prev (%g %g %g %g)\n", g, i, o[0], o[1], o[2], o[3],
                       o[8], o[9], o[10], o[11], cur[i * 4], cur[i * 4 + 1], cur[i * 4 + 2], cur[i * 4 + 3], want_prev[0], want_prev[1], want_prev[2], want_prev[3]);
        }
        CHECK(!bad, "game shader %016llx: %d of %d positions not the game's bit for bit", HASH[g], bad, NV * NI);
        free(cur), free(last), free(again), free(ours);
        ID3D11Buffer_Release(v0), ID3D11Buffer_Release(v1), ID3D11Buffer_Release(v1p), ID3D11Buffer_Release(v2);
        ID3D11InputLayout_Release(gl), ID3D11InputLayout_Release(ol), ID3D11VertexShader_Release(gvs), ID3D11VertexShader_Release(ovs);
        ID3D11GeometryShader_Release(ggs), ID3D11GeometryShader_Release(ogs);
    }
    ID3D11Buffer_Release(cA), ID3D11Buffer_Release(cB), ID3D11Buffer_Release(cAsz), ID3D11Buffer_Release(cW), ID3D11Buffer_Release(cM);
    ID3D11ShaderResourceView_Release(sA), ID3D11ShaderResourceView_Release(sB), ID3D11Texture2D_Release(tA), ID3D11Texture2D_Release(tB);
}

// ---- 3. frames. Camera: x in [-10, 10] m and y in [-8, 8] m across the 64 x 48 render, depth 0.5 + z / 100 (w = 1, so
// a move is the same number of pixels everywhere). Models are 3 x 3 m squares (one draw = an instanced batch).
enum { AW2 = 16, AH2 = 4 };
static const float SX = 0.1f, SY = 0.125f, JX = 0.25f, JY = -0.375f;
static ID3D11Texture2D *VEC, *DEPTH, *ANIM, *VEC_RD;
static ID3D11RenderTargetView *VEC_RTV;
static ID3D11DepthStencilView *DSV;
static ID3D11DepthStencilState *DLESS;
static ID3D11RasterizerState *RS;
static ID3D11ShaderResourceView *ANIM_SRV;
static ID3D11Buffer *CAM, *ASZ, *WIND, *IB, *QUAD2, *QUAD4, *QTREE, *QPLANT, *REC, *TREE_I, *PLANT_I;
static ID3D11VertexShader *GVS[7];
static ID3D11InputLayout *GIL[7];
static float cam[140];
static void camera(float t) {   // the game's camera block this frame (time_in_sec t)
    memset(cam, 0, sizeof cam);
    float vp[16] = {SX, 0, 0, 0, 0, SY, 0, 0, 0, 0, 0.01f, 0.5f, 0, 0, 0, 1};
    memcpy(cam + 36, vp, 64);
    cam[104] = t;
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)CAM, 0, NULL, cam, 0, 0);
}
static void bones(int row, float tx) {   // every bone of the row: identity, moved tx metres along x
    float b[AW2][4] = {{0}};
    for (int i = 0; i < AW2; i++) b[i][i % 3] = 1, b[i][3] = i % 3 ? 0 : tx;
    D3D11_BOX box = {0, (UINT)row, 0, AW2, (UINT)row + 1, 1};
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)ANIM, 0, &box, b, sizeof b, 0);
}
typedef struct { float x, y, z, row; } Model;
static void records(const Model *m, int n) {   // the game's instance buffer, as it writes it before its draws
    static float r[64][22];
    memset(r, 0, sizeof r);
    for (int i = 0; i < n; i++) {
        float rows[12] = {1, 0, 0, m[i].x, 0, 1, 0, m[i].y, 0, 0, 1, m[i].z};
        memcpy(r[i], rows, 48);
        r[i][12] = m[i].row;
    }
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)REC, 0, NULL, r, 0, 0);
}
static void begin(float t) {
    camera(t);
    ID3D11DeviceContext_ClearState(ctx);
    ID3D11DeviceContext_ClearDepthStencilView(ctx, DSV, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
    D3D11_VIEWPORT v = {JX, JY, (float)s_rw, (float)s_rh, 0, 1};
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 0, NULL, DSV);
    ID3D11DeviceContext_OMSetDepthStencilState(ctx, DLESS, 0);
    ID3D11DeviceContext_RSSetState(ctx, RS);
    ID3D11DeviceContext_RSSetViewports(ctx, 1, &v);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetSamplers(ctx, 0, 1, &point);
}
// one of the game's draws (g: its shader) of inst instances from the instance buffer at byte offset ioff; tell: the
// add-on hands it over (a draw the pass is not told of only writes depth, as the game's other draws)
static void draw(int g, ID3D11Buffer *inst_buf, UINT ioff, UINT inst, int tell) {
    int k = KIND[g];
    ID3D11Buffer *vb[2] = {k == 0 ? QUAD2 : k == 1 ? QUAD4 : k < 4 ? QTREE : QPLANT, inst_buf}, *cb[2] = {CAM, k < 2 ? ASZ : WIND};
    UINT st[2] = {LAY[k].vstride, LAY[k].istride}, of[2] = {0, ioff};
    ID3D11DeviceContext_IASetInputLayout(ctx, GIL[g]);
    ID3D11DeviceContext_IASetVertexBuffers(ctx, 0, 2, vb, st, of);
    ID3D11DeviceContext_IASetIndexBuffer(ctx, IB, DXGI_FORMAT_R16_UINT, 0);
    ID3D11DeviceContext_VSSetShader(ctx, GVS[g], NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(ctx, 0, 2, cb);
    ID3D11DeviceContext_VSSetShaderResources(ctx, 0, 1, &ANIM_SRV);
    ID3D11DeviceContext_DrawIndexedInstanced(ctx, 6, inst, 0, 0, 0);
    if (tell) fgm_draw(ctx, 6, inst, 0, 0, 0);
}
static const float SENT[2] = {100, -50};   // the camera's vectors (helper.c's, from depth), as the pass finds them
static uint16_t vecs[48][64][2];
static int pass(void) {   // the pass at the HUD-less point, the vectors read back, the frame's end
    float c[4] = {SENT[0], SENT[1], 0, 0};
    ID3D11DeviceContext_ClearRenderTargetView(ctx, VEC_RTV, c);
    int r = fgm_pass((ID3D11Resource *)DEPTH, JX, JY);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)VEC_RD, (ID3D11Resource *)VEC);
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)VEC_RD, 0, D3D11_MAP_READ, 0, &m);
    for (UINT y = 0; y < s_rh; y++) memcpy(vecs[y], (char *)m.pData + y * m.RowPitch, s_rw * 4);
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)VEC_RD, 0);
    return r;
}
static void at(float x, float y, float *v) {   // the vector at the pixel of world point (x, y)
    int px = (int)floorf((SX * x + 1) * 0.5f * s_rw + JX), py = (int)floorf((1 - SY * y) * 0.5f * s_rh + JY);
    v[0] = unhalf(vecs[py][px][0]), v[1] = unhalf(vecs[py][px][1]);
}
static int camera_only(float x, float y) { float v[2]; at(x, y, v); return v[0] == SENT[0] && v[1] == SENT[1]; }
static int near_v(float x, float y, float vx, float vy) {
    float v[2];
    at(x, y, v);
    int ok = fabsf(v[0] - vx) < 0.01f && fabsf(v[1] - vy) < 0.01f;
    if (!ok) printf("  at (%g, %g): (%g, %g), expected (%g, %g)\n", x, y, v[0], v[1], vx, vy);
    return ok;
}
static int changed(float x0, float y0, float x1, float y1) {   // pixels in the box that are not the camera's
    int n = 0;
    for (float y = y0; y <= y1; y += 0.25f)
        for (float x = x0; x <= x1; x += 0.25f) n += !camera_only(x, y);
    return n;
}
// the trees' side sway (tree_sway's r0.x; weight 0.5 squared, wind0 = (1, 0, 0, 1), wind1.x = 1)
static float sway(float t, float ph) { return (sinf(ph * 4 + t) * sinf(t * 3) * 0.5f + 1) * (sinf(t * 0.5f) * 0.5f + 0.75f) * 0.25f; }

static ID3D11Buffer *peek_vs_cb(int slot) { ID3D11Buffer *b = NULL; ID3D11DeviceContext_VSGetConstantBuffers(ctx, slot, 1, &b); return b; }

static DWORD WINAPI hand_over(void *arg) {   // the game's loader thread
    (void)arg;
    for (int g = 0; g < 7; g++) fgm_layout_created(GIL[g], LAY[KIND[g]].e, LAY[KIND[g]].n, fnv64(G[g].bc, G[g].n));
    return 0;
}
static ID3D11InputLayout *MANY[160];
static const D3D11_INPUT_ELEMENT_DESC *MANY_E[160];
static DWORD WINAPI hand_over_many(void *arg) {
    int k = (int)(intptr_t)arg;
    for (int i = k; i < 160; i += 8) fgm_layout_created(MANY[i], MANY_E[i], 16, HASH[3]);
    return 0;
}

static void frames(void) {
    // the resources: the bridge's vectors (R16G16_FLOAT), the game's depth (R24G8), its animation texture and buffers
    VEC = texture(s_rw, s_rh, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, NULL, 0);
    D3D11_TEXTURE2D_DESC rd = {s_rw, s_rh, 1, 1, DXGI_FORMAT_R16G16_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Device_CreateTexture2D(dev, &rd, NULL, &VEC_RD);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)VEC, NULL, &VEC_RTV);
    DEPTH = texture(s_rw, s_rh, DXGI_FORMAT_R24G8_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, NULL, 0);
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_DSV_DIMENSION_TEXTURE2D, 0, {{0}}};
    ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)DEPTH, &dv, &DSV);
    D3D11_DEPTH_STENCIL_DESC dd = {TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_LESS, FALSE, 0, 0, {1, 1, 1, 8}, {1, 1, 1, 8}};
    ID3D11Device_CreateDepthStencilState(dev, &dd, &DLESS);
    D3D11_RASTERIZER_DESC rs = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    ID3D11Device_CreateRasterizerState(dev, &rs, &RS);
    ANIM = texture(AW2, AH2, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE, NULL, 0);
    ANIM_SRV = srv_of(ANIM);
    float asz[4] = {AH2 - 1, 1.0f / AH2, AW2 - 1, 1.0f / (AW2 - 1)}, wind[8] = {1, 0, 0, 1, 1, 0, 0, 0};
    CAM = buffer(NULL, 560, D3D11_BIND_CONSTANT_BUFFER), ASZ = buffer(asz, 16, D3D11_BIND_CONSTANT_BUFFER), WIND = buffer(wind, 32, D3D11_BIND_CONSTANT_BUFFER);
    uint16_t idx[6] = {0, 1, 2, 2, 1, 3};
    IB = buffer(idx, sizeof idx, D3D11_BIND_INDEX_BUFFER);
    // the squares: corners (+-1.5, +-1.5, 0); models: bones 0 and 1 (2-bone weight 0.5; 4-bone 0.25 each), trees: weight
    // 0.5 (no up-down sway), its own position (POSITION6.x = 1); plants: COLOR0.w = 1
    unsigned char q2[4 * 28] = {0}, q4[4 * 32] = {0}, qt[4 * 60] = {0}, qp[4 * 28] = {0};
    for (int i = 0; i < 4; i++) {
        uint16_t p[4] = {half(i & 1 ? 1.5f : -1.5f), half(i & 2 ? 1.5f : -1.5f), 0, half(1)};
        memcpy(q2 + i * 28, p, 8), memcpy(q4 + i * 32, p, 8), memcpy(qt + i * 60, p, 8), memcpy(qp + i * 28, p, 8);
        q2[i * 28 + 8] = 0, q2[i * 28 + 9] = 1, q2[i * 28 + 10] = 128;            // bone A 0 (.z), bone B 1 (.y), weight (.x)
        q4[i * 32 + 8] = 0, q4[i * 32 + 9] = 1, q4[i * 32 + 10] = 1, q4[i * 32 + 11] = 0;
        q4[i * 32 + 12] = 64, q4[i * 32 + 13] = 64, q4[i * 32 + 14] = 64;
        uint16_t p6[4] = {half(1), 0, 0, 0}, p7[4] = {0, 0, 0, half(0.5f)};
        memcpy(qt + i * 60 + 44, p6, 8), memcpy(qt + i * 60 + 52, p7, 8);
        qp[i * 28 + 27] = 255;
    }
    QUAD2 = buffer(q2, sizeof q2, D3D11_BIND_VERTEX_BUFFER), QUAD4 = buffer(q4, sizeof q4, D3D11_BIND_VERTEX_BUFFER);
    QTREE = buffer(qt, sizeof qt, D3D11_BIND_VERTEX_BUFFER), QPLANT = buffer(qp, sizeof qp, D3D11_BIND_VERTEX_BUFFER);
    REC = buffer(NULL, 64 * 88, D3D11_BIND_VERTEX_BUFFER);
    TREE_I = dynamic(104, D3D11_BIND_VERTEX_BUFFER), PLANT_I = dynamic(52, D3D11_BIND_VERTEX_BUFFER);
    float tree[26] = {1, 0, 0, 8, 0, 1, 0, -6, 0, 0, 1, 0, 0.7f, 0}, plant[13] = {1, 0, 0, -8, 0, 1, 0, -6, 0, 0, 1, 0, 0};
    for (int g = 0; g < 7; g++) ID3D11Device_CreateVertexShader(dev, G[g].bc, G[g].n, NULL, &GVS[g]);


    // the layouts: made by the game's device, handed over on a loader thread before the pass is set up (as the game's
    // start may), one with another record (not kept)
    for (int g = 0; g < 7; g++) GIL[g] = layout(LAY[KIND[g]].e, LAY[KIND[g]].n, G[g].bc, G[g].n);
    ULONG il0 = refs(GIL[0]);
    HANDLE th = CreateThread(NULL, 0, hand_over, NULL, 0, NULL);
    WaitForSingleObject(th, INFINITE), CloseHandle(th);
    CHECK(refs(GIL[0]) == il0 + 1 && refs(GIL[6]) == il0 + 1, "a layout handed over before the pass is set up is not kept");
    ID3D11InputLayout *other = layout(L_SKIN2, 12, G[0].bc, G[0].n);
    D3D11_INPUT_ELEMENT_DESC e[12];
    memcpy(e, L_SKIN2, sizeof e);
    e[9].Format = DXGI_FORMAT_R32G32_FLOAT;   // TEXCOORD3: the row the history reads is not there
    ULONG o0 = refs(other);
    fgm_layout_created(other, e, 12, HASH[0]);
    fgm_layout_created(other, L_SKIN2, 12, 0x1234);   // a shader that is not one of the seven
    CHECK(refs(other) == o0, "a layout of another record or shader is kept");

    ULONG dev0 = refs(dev);
    CHECK(fgm_init(dev, ctx, VEC, s_rw, s_rh) == 1, "fgm_init on the game's device");
    ULONG rec0 = refs(REC), quad0 = refs(QUAD2), ib0 = refs(IB), anim0 = refs(ANIM), srv0 = refs(ANIM_SRV), tree0 = refs(TREE_I), dsv0 = refs(DEPTH);

    // frame 1 (time 1): A, B, D and F, E0 (another draw, further into the buffer); a tree and a plant. Nothing has a
    // last frame: everything keeps the camera's vectors
    Model f1[5] = {{-6, 4, 0, 0}, {-1, 4, 0, 0}, {-6, -2, 0, 0}, {4, -2, 0, 1}, {-1, -2, 0, 0}};
    begin(1);
    bones(0, 0), bones(1, 0.3f);
    records(f1, 5);
    draw(0, REC, 0, 3, 1), draw(0, REC, 3 * 88, 2, 1);
    refill(TREE_I, tree, 104), draw(3, TREE_I, 0, 1, 1);
    refill(PLANT_I, plant, 52), draw(6, PLANT_I, 0, 1, 1);
    CHECK(pass() == 1, "frame 1: the pass did not run");
    CHECK(camera_only(-6, 4) && camera_only(4, -2) && camera_only(8, -6) && camera_only(-8, -6), "frame 1: drawn without a last frame");
    CHECK(s_fills == 1, "frame 1: the hole fill's copy was taken %d times", s_fills);
    fgm_frame_end();

    // frame 2 (time 2): A moved (0.25, 0.2), B still, C new, D moved 0.5 m, F's bones moved back 0.3 m, E (4 bones)
    // 0.25 m from E0 (2 bones); a part of A hidden by a draw the pass is not told of; the instance buffer rewritten after
    // the draws (the records as drawn count); the plant's buffer refilled after its draw (another batch's now); H1, H2
    // 0.3 m apart
    Model f2[9] = {{-5.75f, 4.2f, 0, 0}, {-1, 4, 0, 0}, {4, 4, 0, 0}, {-5.5f, -2, 0, 0}, {4, -2, 0, 1}, {-0.75f, -2, 0, 0}, {-3.25f, 4.2f, -1, 0},
                   {6, 1, 0, 0}, {6.3f, 1, 0, 0}};
    begin(2);
    bones(0, 0), bones(1, 0);
    records(f2, 9);
    draw(0, REC, 0, 4, 1), draw(0, REC, 4 * 88, 1, 1), draw(1, REC, 5 * 88, 1, 1), draw(0, REC, 6 * 88, 1, 0), draw(0, REC, 7 * 88, 2, 1);
    refill(TREE_I, tree, 104), draw(3, TREE_I, 0, 1, 1);
    refill(PLANT_I, plant, 52), draw(6, PLANT_I, 0, 1, 1), refill(PLANT_I, plant, 52);
    Model junk[9];
    for (int i = 0; i < 9; i++) junk[i] = (Model){50, 50, 3, 2};
    records(junk, 9);
    CHECK(pass() == 1, "frame 2: the pass did not run");
    CHECK(near_v(-5.75f, 4.2f, -0.8f, 0.6f), "frame 2: the moving model's vector");
    CHECK(camera_only(-4.5f, 4.2f), "frame 2: drawn over what hides the model (depth EQUAL)");
    CHECK(camera_only(-1, 4), "frame 2: a model standing still is redrawn (its pixels keep the camera's)");
    CHECK(camera_only(4, 4), "frame 2: a new model got a last frame");
    CHECK(camera_only(-5.5f, -2), "frame 2: a model 0.5 m away got a last frame (beyond 0.35 m)");
    CHECK(camera_only(-0.75f, -2), "frame 2: a 4-bone model took a 2-bone model's last frame");
    CHECK(near_v(4, -2, 0.96f, 0), "frame 2: the animated model's vector (last frame's bones)");
    float tx = SX * (sway(1, 0.7f) - sway(2, 0.7f)) * 0.5f * s_rw;
    CHECK(fabsf(tx) > 0.2f && near_v(8 + sway(2, 0.7f), -6, tx, 0), "frame 2: the tree's sway");
    CHECK(camera_only(-8, -6), "frame 2: a plant whose buffer was refilled after its draw is redrawn");
    CHECK(s_fills == 2, "frame 2: the hole fill's copy");
    fgm_frame_end();

    // frame 3 (time 3): A on, E (4 bones) on, H between H1 and H2 (the nearer is its last frame), the records in
    // another order; the tree drawn twice the same (once in the pass); a draw after the pass is not taken. The
    // index buffer is one the game lets go of after the frame: it must be gone then (nothing of ours holds it)
    Model f3[4] = {{-5.5f, 4.4f, 0, 0}, {4, -2, 0, 1}, {-0.5f, -2, 0, 0}, {6.25f, 1, 0, 0}};
    ID3D11Buffer *keep_ib = IB;
    D3D11_BUFFER_DESC qd;
    ID3D11Buffer_GetDesc(IB, &qd);
    ID3D11Device_CreateBuffer(dev, &qd, NULL, &IB);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)IB, (ID3D11Resource *)keep_ib);
    ID3D11Buffer_SetPrivateDataInterface(IB, &IID_watch, &watcher);
    begin(3);
    records(f3, 4);
    draw(0, REC, 0, 2, 1), draw(0, REC, 3 * 88, 1, 1), draw(1, REC, 2 * 88, 1, 1);
    refill(TREE_I, tree, 104), draw(3, TREE_I, 0, 1, 1), draw(3, TREE_I, 0, 1, 1);
    refill(PLANT_I, plant, 52), draw(6, PLANT_I, 0, 1, 1);
    CHECK(pass() == 1, "frame 3: the pass did not run");
    CHECK(near_v(-5.5f, 4.4f, -0.8f, 0.6f), "frame 3: the moving model");
    CHECK(camera_only(4, -2), "frame 3: the animated model, now still, is redrawn");
    CHECK(near_v(-0.5f, -2, -0.8f, 0), "frame 3: the moving 4-bone model");
    CHECK(near_v(6.25f, 1, 0.16f, 0), "frame 3: the last frame is not the nearer record");
    tx = SX * (sway(2, 0.7f) - sway(3, 0.7f)) * 0.5f * s_rw;
    CHECK(near_v(8 + sway(3, 0.7f), -6, tx, 0), "frame 3: the tree drawn twice");
    CHECK(changed(-9, -7, -7, -5) > 20, "frame 3: the plant is not drawn");
    draw(0, REC, 0, 2, 1);   // the HUD, a 3D portrait: after the pass
    CHECK(refs(QUAD2) == quad0, "a draw after the pass is taken");
    fgm_frame_end();
    ID3D11DeviceContext_ClearState(ctx);
    ID3D11Buffer_Release(IB), IB = keep_ib;
    for (int i = 0; i < 50 && !s_gone; i++) ID3D11DeviceContext_Flush(ctx), Sleep(1);
    CHECK(s_gone == 1, "a buffer the game let go of is kept alive by the pass's state");
    CHECK(refs(REC) == rec0 && refs(QUAD2) == quad0 && refs(IB) == ib0 && refs(ANIM) == anim0 && refs(ANIM_SRV) == srv0 && refs(TREE_I) == tree0 &&
          refs(DEPTH) == dsv0, "after a frame the game's buffers / textures are still referenced");

    // frame 4 without the pass (no HUD-less point); frame 5: no last frame; frame 6: again. Frame 6's pass leaves the
    // game's state as it was
    Model m = {-5.5f, 4.4f, 0, 0};
    for (int f = 4; f <= 6; f++) {
        m.x += 0.25f, m.y += 0.2f;
        begin((float)f);
        records(&m, 1);
        draw(0, REC, 0, 1, 1);
        if (f == 4) { fgm_frame_end(); continue; }
        ID3D11Texture2D *rt = NULL;
        ID3D11RenderTargetView *grtv = NULL;
        ID3D11BlendState *bs = NULL;
        if (f == 6) {   // more of the game's state: a render target, a blend state, a stencil reference
            rt = texture(s_rw, s_rh, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, NULL, 0);
            ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)rt, NULL, &grtv);
            D3D11_BLEND_DESC bd = {0};
            bd.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15};
            ID3D11Device_CreateBlendState(dev, &bd, &bs);
            float bf[4] = {0.5f, 0.25f, 1, 0};
            ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &grtv, DSV);
            ID3D11DeviceContext_OMSetBlendState(ctx, bs, bf, 0x77);
            ID3D11DeviceContext_OMSetDepthStencilState(ctx, DLESS, 5);
        }
        int r = pass();
        if (f == 6) {
            ID3D11InputLayout *il = NULL;
            ID3D11Buffer *vb[2] = {0}, *ib = NULL, *c0 = peek_vs_cb(0), *c1 = peek_vs_cb(1);
            UINT st[2], of[2], iof, sref = 0, sm = 0, nv = 1;
            DXGI_FORMAT ifmt;
            ID3D11VertexShader *vs = NULL;
            ID3D11ShaderResourceView *sv = NULL;
            ID3D11SamplerState *sp = NULL;
            ID3D11RenderTargetView *rv = NULL;
            ID3D11DepthStencilView *dv = NULL;
            ID3D11DepthStencilState *ds = NULL;
            ID3D11RasterizerState *rr = NULL;
            ID3D11BlendState *bb = NULL;
            D3D11_VIEWPORT vp;
            D3D11_PRIMITIVE_TOPOLOGY top;
            float bf[4];
            ID3D11DeviceContext_IAGetInputLayout(ctx, &il);
            ID3D11DeviceContext_IAGetVertexBuffers(ctx, 0, 2, vb, st, of);
            ID3D11DeviceContext_IAGetIndexBuffer(ctx, &ib, &ifmt, &iof);
            ID3D11DeviceContext_IAGetPrimitiveTopology(ctx, &top);
            ID3D11DeviceContext_VSGetShader(ctx, &vs, NULL, NULL);
            ID3D11DeviceContext_VSGetShaderResources(ctx, 0, 1, &sv);
            ID3D11DeviceContext_VSGetSamplers(ctx, 0, 1, &sp);
            ID3D11DeviceContext_OMGetRenderTargets(ctx, 1, &rv, &dv);
            ID3D11DeviceContext_OMGetDepthStencilState(ctx, &ds, &sref);
            ID3D11DeviceContext_OMGetBlendState(ctx, &bb, bf, &sm);
            ID3D11DeviceContext_RSGetState(ctx, &rr);
            ID3D11DeviceContext_RSGetViewports(ctx, &nv, &vp);
            CHECK(il == GIL[0] && vb[0] == QUAD2 && vb[1] == REC && st[0] == 28 && st[1] == 88 && of[1] == 0 && ib == IB && ifmt == DXGI_FORMAT_R16_UINT &&
                      top == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST && vs == GVS[0] && c0 == CAM && c1 == ASZ && sv == ANIM_SRV && sp == point && rv == grtv &&
                      dv == DSV && ds == DLESS && sref == 5 && bb == bs && bf[0] == 0.5f && bf[1] == 0.25f && sm == 0x77 && rr == RS && nv == 1 && vp.TopLeftX == JX &&
                      vp.TopLeftY == JY && vp.Width == (float)s_rw,
                  "the game's state is not as it was after the pass");
            IUnknown *got[16] = {(IUnknown *)il, (IUnknown *)vb[0], (IUnknown *)vb[1], (IUnknown *)ib, (IUnknown *)vs, (IUnknown *)sv, (IUnknown *)sp,
                                 (IUnknown *)rv, (IUnknown *)dv, (IUnknown *)ds, (IUnknown *)bb, (IUnknown *)rr, (IUnknown *)c0, (IUnknown *)c1};
            for (int i = 0; i < 16; i++)
                if (got[i]) IUnknown_Release(got[i]);
        }
        CHECK(r == 1, "frame %d: the pass did not run", f);
        CHECK(f == 5 ? camera_only(m.x, m.y) : near_v(m.x, m.y, -0.8f, 0.6f), "frame %d: %s", f,
              f == 5 ? "a last frame taken across a frame without the pass" : "the moving model");
        fgm_frame_end();
        ID3D11DeviceContext_ClearState(ctx);
        if (grtv) ID3D11RenderTargetView_Release(grtv), ID3D11Texture2D_Release(rt), ID3D11BlendState_Release(bs);
    }

    // frames 7 and 8: the game's animation texture is another one (another size): no last bones in 7, then again
    ID3D11Texture2D *keep = ANIM;
    ID3D11ShaderResourceView *keep_srv = ANIM_SRV;
    ANIM = texture(AW2 * 2, AH2, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE, NULL, 0), ANIM_SRV = srv_of(ANIM);
    float asz2[4] = {AH2 - 1, 1.0f / AH2, AW2 * 2 - 1, 1.0f / (AW2 * 2 - 1)}, asz1[4] = {AH2 - 1, 1.0f / AH2, AW2 - 1, 1.0f / (AW2 - 1)};
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)ASZ, 0, NULL, asz2, 0, 0);
    for (int f = 7; f <= 8; f++) {
        m.x += 0.25f, m.y += 0.2f;
        begin((float)f);
        bones(0, 0);
        records(&m, 1);
        draw(0, REC, 0, 1, 1);
        CHECK(pass() == 1, "frame %d: the pass did not run", f);
        CHECK(f == 7 ? camera_only(m.x, m.y) : near_v(m.x, m.y, -0.8f, 0.6f), "frame %d: %s", f,
              f == 7 ? "last bones taken from another animation texture" : "the moving model on the new texture");
        fgm_frame_end();
    }
    ID3D11DeviceContext_ClearState(ctx);
    ID3D11ShaderResourceView_Release(ANIM_SRV), ID3D11Texture2D_Release(ANIM);
    ANIM = keep, ANIM_SRV = keep_srv;
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)ASZ, 0, NULL, asz1, 0, 0);

    // frame 9: off (the panel); frame 10: on again, no last frame; frame 11: drawn
    for (int f = 9; f <= 11; f++) {
        fgm_set_enabled(f != 9);
        m.x += 0.25f, m.y += 0.2f;
        begin((float)f);
        bones(0, 0);
        records(&m, 1);
        draw(0, REC, 0, 1, 1);
        int fills = s_fills, r = pass();
        CHECK(f == 9 ? r == 0 && s_fills == fills : r == 1, "frame %d: the pass %s", f, f == 9 ? "ran while off" : "did not run");
        CHECK(f == 11 ? near_v(m.x, m.y, -0.8f, 0.6f) : camera_only(m.x, m.y), "frame %d: %s", f,
              f == 9 ? "drawn while off" : f == 10 ? "a last frame from the frame it was off" : "the moving model after off");
        fgm_frame_end();
    }

    // the cost: 2000 draws handed over (one model each), then the pass (CPU side; WARP draws on the CPU too)
    begin(12);
    records(&m, 1);
    draw(0, REC, 0, 1, 0);
    LARGE_INTEGER t0, t1, t2, hz;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 2000; i++) fgm_draw(ctx, 6, 1, 0, 0, 0);
    QueryPerformanceCounter(&t1);
    pass();
    QueryPerformanceCounter(&t2);
    fgm_frame_end();
    printf("cost: %.2f us a draw handed over, %.2f ms the pass of 2000 draws (CPU side, WARP)\n", (t1.QuadPart - t0.QuadPart) * 1e6 / hz.QuadPart / 2000,
           (t2.QuadPart - t1.QuadPart) * 1e3 / hz.QuadPart);
    ID3D11DeviceContext_ClearState(ctx);

    // eight loader threads hand over 160 layouts at once: each one kept
    static D3D11_INPUT_ELEMENT_DESC many[160][16];
    for (int i = 0; i < 160; i++) {
        memcpy(many[i], L_TREE, 15 * sizeof *L_TREE);
        many[i][15] = (D3D11_INPUT_ELEMENT_DESC){"BLENDINDICES", 0, F87, 3, 4 * (UINT)i, D3D11_INPUT_PER_VERTEX_DATA, 0};
        MANY[i] = layout(many[i], 16, G[3].bc, G[3].n);
        MANY_E[i] = many[i];
    }
    HANDLE ts[8];
    for (int k = 0; k < 8; k++) ts[k] = CreateThread(NULL, 0, hand_over_many, (void *)(intptr_t)k, 0, NULL);
    WaitForMultipleObjects(8, ts, TRUE, INFINITE);
    int kept = 0;
    for (int k = 0; k < 8; k++) CloseHandle(ts[k]);
    for (int i = 0; i < 160; i++) kept += refs(MANY[i]) == 2;
    CHECK(kept == 160, "of 160 layouts handed over by 8 threads at once %d kept", kept);

    // a new device (the game's went): the old one's layouts let go, the new one works
    ID3D11Device *dev2 = NULL;
    ID3D11DeviceContext *ctx2 = NULL;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, &fl, 1, D3D11_SDK_VERSION, &dev2, NULL, &ctx2);
    D3D11_TEXTURE2D_DESC vd = {s_rw, s_rh, 1, 1, DXGI_FORMAT_R16G16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *vec2 = NULL;
    ID3D11Device_CreateTexture2D(dev2, &vd, NULL, &vec2);
    CHECK(dev2 && fgm_init(dev2, ctx2, vec2, s_rw, s_rh) == 1, "fgm_init on a new device");
    CHECK(refs(GIL[0]) == il0 && refs(MANY[0]) == 1, "the old device's layouts are still referenced");
    fgm_release();
    for (int i = 0; i < 160; i++) ID3D11InputLayout_Release(MANY[i]);
    ID3D11Texture2D_Release(vec2), ID3D11DeviceContext_Release(ctx2);
    CHECK(ID3D11Device_Release(dev2) == 0, "the new device is still referenced after fgm_release");
    CHECK(refs(dev) == dev0, "the game's device has %lu references after fgm_release (%lu before fgm_init)", refs(dev), dev0);

    char a[8] = "abcdefg", b[8] = {0};
    CHECK(fgm_copy(b, a, 8) == b && !memcmp(a, b, 8) && !fgm_copy_hooked(), "fgm_copy: a plain copy, never hooked here");
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    game_code();
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;   // the game's: feature level 11_0, single-threaded
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, &fl, 1, D3D11_SDK_VERSION, &dev, NULL, &ctx);
    if (FAILED(hr)) return printf("FAIL: no WARP device (%08lx)\n", hr), 1;
    int got = load_game_shaders();
    CHECK(got == 7, "%d of the game's 7 motion shaders found in data.pack", got);
    if (got != 7) return t_done("motion");
    D3D11_SAMPLER_DESC sd = {D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP,
                             0, 1, D3D11_COMPARISON_NEVER, {0, 0, 0, 0}, 0, D3D11_FLOAT32_MAX};
    ID3D11Device_CreateSamplerState(dev, &sd, &point);
    shaders();
    frames();
    return t_done("motion");
}
