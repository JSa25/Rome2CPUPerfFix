// uicache.c on the real game DLL and a real D3D11 device (WARP: Windows' software device, no graphics card is used).
// The game's own code runs, the way the game runs it: Component::Draw (through the jump the fix puts at its start) on
// stand-in components, the sprite batch's "set technique" and its flush (through the fix's jump at its start) on a
// stand-in batch, the context object's draw methods through the game's own function table (wrapped by gfx.c, as in the
// game), and the back end's CopyResource methods with their redirected D3D calls. The stand-ins hold what that code reads
// (notes/uicache.md lists the fields); the quads are a model of the cards: gathered in the batch's own buffer and sent
// late, when the next state comes, in the cards' three blend states and a three-pass technique.
//   1. Pictures: the frame with the cards drawn into the cache, and shown from it over another scene without being drawn
//      again, against the same frame drawn by the unchanged game: all four channels, OFF of 255 at most (rounding: the
//      game's 8-bit target rounds after each draw, the cache's half floats once at the end).
//   2. Nothing of d3d11.dll changes: the context's vtable is d3d11's own; of the game's code only the known bytes differ.
//   3. The redraw rule, with the test's own clock, keys and cursor (this program's imports of those Windows functions).
//   4. What cannot be cached (each in a process of its own, since it is for good): the frame it is found in is still the
//      game's picture, and from then on the game draws the panel alone. What can (other code's draw, copies into other
//      textures, a scissor rectangle, the player's ui_scale): cached, every frame the game's picture.
// usage: uicache_test <empire.retail.dll> [case]
#define COBJMACROS
#include "t.h"
#include "../src/gfx.h"
#include "../src/gfx.sites.h"
#include "../src/uicache.sites.h"
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>

int uicache_install(void);
extern void *g_gfx_shutdown;
extern ULONG _tls_index;   // this program's TLS slot: Component::Draw reads a thread's static-init epoch through the game's

enum { W = 512, ROOT = 256, STRIDE = 0x74, B_VB = 0x20, B_IB = 0x24, B_NOW = 0x40, B_LAST = 0x14, B_VERTS = 0x64, B_COUNT = 0x714E4, CTX = 0x1D0,
       CTX_DRAWS = 0x1260, OFF = 2, NSITES = 9 };
enum { T_OVER = 1, T_MUL, T_ADD, T_NONE, T_DESTALPHA, T_DEPTH, T_SCISSOR, T_SQUARE, T_MIN, T_COUNT, T_THREE = 0x11 };
// a component, as Component::Draw reads it
enum { C_UI = 8, C_NAME = 0x70, C_PARENT = 0x7C, C_POS = 0x94, C_STATE = 0xA8, C_VISIBLE = 0xE5, C_CB = 0x174 };
#define U32(p, off) (*(uint32_t *)((uint8_t *)(p) + (off)))
#define F32(p, off) (*(float *)((uint8_t *)(p) + (off)))

// ---- D3D
static ID3D11Device *dev;
static ID3D11DeviceContext *c;
static ID3D11Texture2D *bbt, *side_tex, *pattern_tex;
static ID3D11RenderTargetView *bb, *side;
static ID3D11DepthStencilView *dsv;
static ID3D11Buffer *vb, *ib, *far_vb;   // far_vb: other code's triangle, far from the cards
static ID3D11InputLayout *il;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11BlendState *blend[T_COUNT];
static ID3D11DepthStencilState *depth_off, *depth_on;
static ID3D11RasterizerState *raster, *raster_scissor;

// ---- the game's code and the stand-ins for its objects
static unsigned(__thiscall *game_draw)(void *self, uint8_t *details, unsigned time, unsigned top, unsigned focus);
static void(__thiscall *game_technique)(void *batch, unsigned id);
static void(__thiscall *game_flush)(void *batch);
static char(__thiscall *game_copy)(void *ctx, ID3D11Resource *dst, ID3D11Resource *src);          // the context object's CopyResource
static char(__thiscall *game_copy_tex)(void *dst, void *ctx, void *src);                          // a texture's copy from another
static void(STDMETHODCALLTYPE *copyr)(ID3D11DeviceContext *, ID3D11Resource *, UINT, UINT, UINT, UINT, ID3D11Resource *, UINT, const D3D11_BOX *);
static uint8_t R[0x2000];                                       // the renderer object: tables at +0 and +1D0h (the context object)
static uint8_t *ctx = R + CTX, *batch, *engine, *shaders;      // the sprite batch; the engine object and its shader manager
static void **ctable;                                           // the context object's function table (the game's)
static void *engine_table[0x400], *vb_vt[8], *comp_vt[16], *cb_vt[4], *ui_vt[0x100], *batch_vt[16];
static struct { void **vt; } vbobj = {vb_vt}, ui = {ui_vt};
static uint8_t tech[T_COUNT][0x200], tech_obj[0x200];          // techniques: +4 an object with a byte at +1F4h, +8 a byte, +F0h
static struct { uint8_t pad[0x18]; ID3D11Resource *res; } tex_side, tex_pattern;   // the game's texture objects: D3D's at +18h

typedef struct { int len, cap; const char *text; } name_t;
typedef struct { void **vt; void (*draw)(void); } cb_t;
typedef struct comp { uint8_t m[0x200]; uint8_t state[0x200]; cb_t cb; } comp_t;
static comp_t root, orders, pane, docker, panel, plain;
static uint8_t details[0x38];
static int g_case, g_panel_draws, g_mapped;
static unsigned g_time = 1000000;   // the game's clock (Draw's second argument)
static float g_scale = 1;           // the player's ui_scale: the game's projection scales the layout's units once more

// ---- this program's own clock, keys and cursor
static DWORD t_now = 5000000, t_input = 1;
static uint8_t t_key[256];
static POINT t_cursor = {-1000, -1000};
static DWORD WINAPI my_tick(void) { return t_now; }
static BOOL WINAPI my_last_input(LASTINPUTINFO *li) { li->dwTime = t_input; return TRUE; }
static SHORT WINAPI my_key(int vk) { return t_key[vk & 255] ? (SHORT)0x8000 : 0; }
static BOOL WINAPI my_cursor(POINT *p) { *p = t_cursor; return TRUE; }
static BOOL WINAPI my_client(HWND w, RECT *r) { (void)w; *r = (RECT){0, 0, W, W}; return TRUE; }
static BOOL WINAPI my_to_client(HWND w, POINT *p) { (void)w, (void)p; return TRUE; }
static void own_import(const char *name, void *to) {   // this program's import of a Windows function now goes to `to`
    uint8_t *m = (uint8_t *)GetModuleHandleW(NULL);
    const IMAGE_NT_HEADERS32 *nt = (const void *)(m + ((const IMAGE_DOS_HEADER *)m)->e_lfanew);
    const IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (const IMAGE_IMPORT_DESCRIPTOR *d = (const void *)(m + dd->VirtualAddress); d->Name; d++) {
        const IMAGE_THUNK_DATA32 *names = (const void *)(m + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA32 *iat = (void *)(m + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++)
            if (!IMAGE_SNAP_BY_ORDINAL32(names->u1.Ordinal) && !strcmp((const char *)((const IMAGE_IMPORT_BY_NAME *)(m + names->u1.AddressOfData))->Name, name)) {
                poke(&iat->u1.Function, &to, sizeof to);
                return;
            }
    }
    CHECK(0, "this program does not import %s", name);
}

// ---- the log, read back
static wchar_t g_log_path[MAX_PATH];
static int logged(const char *text) {   // lines of the fix's log that hold `text`
    static char buf[1 << 16];
    DWORD n = 0;
    HANDLE f = CreateFileW(g_log_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, buf, sizeof buf - 1, &n, NULL), CloseHandle(f);
    buf[n] = 0;
    int hits = 0;
    for (const char *p = buf; (p = strstr(p, text)) != NULL; p++) hits++;
    return hits;
}

// ---- the model's drawing
static void quad(unsigned id, float x, float y, float w, float h, float r, float g, float b, float a) {   // in the layout's units
    game_technique(batch, id);   // the game's: another state than the waiting quads' sends them to D3D first
    float s = g_scale / ROOT * 2, x0 = x * s - 1, x1 = (x + w) * s - 1, y0 = 1 - y * s, y1 = 1 - (y + h) * s;
    const float corner[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, colour[4] = {r, g, b, a};
    for (int i = 0; i < 4; i++) {
        uint8_t *v = batch + B_VERTS + U32(batch, B_COUNT)++ * STRIDE;
        memcpy(v, corner[i], 8);
        memcpy(v + 0x30, colour, 16);
    }
}
// The game's vertex buffer object (the batch's, +20h): lock (context object, offset, bytes, D3D11_MAP, out, 0) and unlock
static char __thiscall vb_lock(void *self, void *cx, unsigned offset, unsigned bytes, unsigned how, void **out, unsigned zero) {
    D3D11_MAPPED_SUBRESOURCE m;
    (void)self, (void)cx, (void)bytes, (void)zero;
    if (FAILED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)vb, 0, (D3D11_MAP)how, 0, &m))) return 0;
    g_mapped++;
    *out = (uint8_t *)m.pData + offset;
    return 1;
}
static void __thiscall vb_unlock(void *self, void *cx) {
    (void)self, (void)cx;
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)vb, 0);
}
// The context object's "set vertex buffers" (slot, count, buffers, strides, offsets): the flush calls it after the copy.
// Here also what the game's technique does at that moment: the state of the quads that are about to be drawn.
static void __thiscall ctx_set_vb(void *self, unsigned slot, unsigned n, void **bufs, unsigned *strides, unsigned *offsets) {
    static const FLOAT one[4] = {1, 1, 1, 1};
    static const D3D11_RECT cut = {0, 0, W, W / 2 + 6};
    unsigned id = U32(batch, B_NOW);
    (void)self, (void)bufs;
    ID3D11DeviceContext_IASetVertexBuffers(c, slot, n, &vb, strides, offsets);
    ID3D11DeviceContext_OMSetBlendState(c, id < T_COUNT ? blend[id] : blend[T_OVER], one, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(c, id == T_DEPTH ? depth_on : depth_off, 0);
    ID3D11DeviceContext_RSSetScissorRects(c, 1, &cut);
    ID3D11DeviceContext_RSSetState(c, id == T_SCISSOR ? raster_scissor : raster);
}
static uintptr_t __thiscall ctx_one(void *self, uintptr_t a) { (void)self, (void)a; return 0; }   // the technique's shader calls
static uintptr_t no(void) { return 0; }
static char __thiscall comp_is_top(void *self) { (void)self; return 0; }                           // Component vtable +28h
static void __thiscall comp_callback(cb_t *self, unsigned time) { (void)time; if (self->draw) self->draw(); }
static void __thiscall ui_size(void *self, int *out, int zero) { (void)self, (void)zero; out[0] = out[1] = ROOT; }   // ui vtable +E8h
static int __thiscall ui_thing(void *self) { (void)self; return 0; }                                // ui vtable +3D0h

// The component before the panel (the radar's button in the game): its quad is far from the panel and still waiting
// in the batch when the panel begins.
static void draw_plain(void) { quad(T_OVER, 230, 10, 10, 10, 1, 1, 0, 1); }
// The cards. The first three states are the cards' (over, multiply, additive); one quad reaches 7 units out of the
// panel's rectangle; the last is still waiting in the batch when the panel's Draw returns.
static void draw_cards(void) {
    static const D3D11_VIEWPORT full = {0, 0, W, W, 0, 1}, small = {64, 64, 256, 256, 0, 1};
    float x = F32(panel.m, C_POS), y = F32(panel.m, C_POS + 4);   // the panel's corner: 100, 110 but where it is moved
    g_panel_draws++;
    quad(T_OVER, x + 2, y + 2, 30, 24, 0.9f, 0.2f, 0.1f, 0.6f);
    quad(T_MUL, x + 4, y + 4, 26, 10, 0.5f, 0.75f, 1, 1);
    quad(T_ADD, x + 10, y + 8, 20, 14, 0.2f, 0.2f, 0.4f, 0.3f);
    quad(T_OVER, x - 7, y - 7, 14, 14, 0, 1, 0, 0.25f);
    quad(T_OVER, x - 4, y - 6, 40, 4, 0.3f, 0.3f, 0.3f, 0.5f);   // the same state: gathered with the one before
    quad(T_NONE, x + 26, y + 22, 8, 6, 0.25f, 0.5f, 0.75f, 0.5f);
    quad(T_THREE, x + 12, y + 16, 12, 10, 0.4f, 0.1f, 0.6f, 0.2f);   // drawn three times, once a pass
    if (g_case == 'a') quad(T_DESTALPHA, x + 6, y + 10, 16, 8, 1, 1, 1, 1);
    if (g_case == 'z') quad(T_DEPTH, x + 6, y + 10, 16, 8, 1, 0, 1, 0.5f);
    if (g_case == 's') quad(T_SCISSOR, x, y + 14, 30, 12, 1, 0, 1, 0.5f);
    if (g_case == 'q') quad(T_SQUARE, x + 6, y + 10, 16, 8, 0.5f, 0.5f, 0.5f, 1);
    if (g_case == 'm') quad(T_MIN, x + 6, y + 10, 16, 8, 0.5f, 0.5f, 0.5f, 1);
    if (g_case == 't') {   // something of its own rendered into another texture, then back to the screen
        game_flush(batch);
        ID3D11DeviceContext_OMSetRenderTargets(c, 1, &side, NULL);
        quad(T_NONE, 0, 0, ROOT, ROOT, 1, 1, 1, 1);
        game_flush(batch);
        ID3D11DeviceContext_OMSetRenderTargets(c, 1, &bb, dsv);
    }
    if (g_case == 'v') {   // a viewport of its own for some quads
        game_flush(batch);
        ID3D11DeviceContext_RSSetViewports(c, 1, &small);
        quad(T_OVER, x, y, 60, 60, 0, 0, 1, 0.5f);
        game_flush(batch);
        ID3D11DeviceContext_RSSetViewports(c, 1, &full);
    }
    if (g_case == 'd') {   // a draw that is not the batch's (a triangle of its own, far from the cards): the context object's Draw method through its table
        static const UINT stride = STRIDE, zero = 0;
        game_flush(batch);
        ID3D11DeviceContext_IASetVertexBuffers(c, 0, 1, &far_vb, &stride, &zero);
        ((void(__thiscall *)(void *, unsigned, unsigned))ctable[0x84 / 4])(ctx, 3, 0);
    }
    if (g_case == 'b') {   // the game's Draw method called past its table: the draw count one higher, as a clear makes it
        game_flush(batch);
        ((void(__thiscall *)(void *, unsigned, unsigned))gfx_method(GFX_DRAW))(ctx, 3, 0);
    }
    if (g_case == 'c') game_flush(batch), game_copy_tex(&tex_side, ctx, &tex_pattern);              // the game's: into a texture of its own
    if (g_case == 'C') game_flush(batch), game_copy(ctx, (ID3D11Resource *)bbt, (ID3D11Resource *)pattern_tex);   // the game's: into the target
    if (g_case == 'r') {   // a texture's update: D3D's CopySubresourceRegion as the game's two calls make it, then the game's count
        game_flush(batch);
        copyr(c, (ID3D11Resource *)side_tex, 0, 0, 0, 0, (ID3D11Resource *)pattern_tex, 0, NULL);
        U32(ctx, CTX_DRAWS)++;
    }
    quad(T_OVER, x + 20, y + 15, 14, 13, 0.2f, 0.3f, 1, 0.5f);
}

static uint8_t shot[W * W * 4];
static void read_back(void) {
    D3D11_TEXTURE2D_DESC td;
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Texture2D *s = NULL;
    ID3D11Texture2D_GetDesc(bbt, &td);
    td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    memset(shot, 0x77, sizeof shot);
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &s))) return;
    ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)s, (ID3D11Resource *)bbt);
    if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m))) {
        for (int y = 0; y < W; y++) memcpy(shot + y * W * 4, (uint8_t *)m.pData + y * m.RowPitch, W * 4);
        ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)s, 0);
    }
    ID3D11Texture2D_Release(s);
}
static char g_where[96];   // where the last comparison was furthest off
static int worst(const uint8_t *want) {   // the largest difference of any channel between the target now and `want`
    int d = 0, at = 0;
    read_back();
    for (int i = 0; i < W * W * 4; i++)
        if (abs(shot[i] - want[i]) > d) d = abs(shot[i] - want[i]), at = i / 4;
    _snprintf(g_where, sizeof g_where, "at %d,%d: %d %d %d %d, the game's %d %d %d %d", at % W, at / W, shot[at * 4], shot[at * 4 + 1], shot[at * 4 + 2], shot[at * 4 + 3],
              want[at * 4], want[at * 4 + 1], want[at * 4 + 2], want[at * 4 + 3]);
    return d;
}

// One frame as the game makes it: the scene (its target with a depth buffer, its viewport, its states), then the UI:
// the root, the component before the panel, the panel, and at the end of the UI what still waits in the batch.
static DWORD g_err;   // the last error the game had after the panel's Draw
static void frame(int which) {
    static const D3D11_VIEWPORT full = {0, 0, W, W, 0, 1};
    static const FLOAT bg[2][4] = {{0.2f, 0.4f, 0.6f, 1}, {0.5f, 0.1f, 0.3f, 0.25f}}, one[4] = {1, 1, 1, 1};
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &bb, dsv);
    ID3D11DeviceContext_RSSetViewports(c, 1, &full);
    ID3D11DeviceContext_ClearRenderTargetView(c, bb, bg[which & 1]);
    ID3D11DeviceContext_ClearDepthStencilView(c, dsv, D3D11_CLEAR_DEPTH, 0.25f, 0);   // nearer than the UI's quads (z 0.5): a depth test hides them
    ID3D11DeviceContext_IASetInputLayout(c, il);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetIndexBuffer(c, ib, DXGI_FORMAT_R16_UINT, 0);
    ID3D11DeviceContext_VSSetShader(c, vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    ID3D11DeviceContext_OMSetBlendState(c, NULL, one, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(c, depth_on, 0);
    ID3D11DeviceContext_RSSetState(c, raster);
    g_time += 9;
    game_draw(&root, details, g_time, 0, 0);
    game_draw(&plain, details, g_time, 0, 0);
    SetLastError(0xC0DE);
    game_draw(&panel, details, g_time, 0, which >> 1 & 1);
    g_err = GetLastError();
    game_flush(batch);
    ID3D11DeviceContext_Flush(c);
}

static void component(comp_t *k, const char *name, comp_t *parent, void (*draw)(void)) {
    static name_t names[8];
    static int n;
    memset(k, 0, sizeof *k);
    U32(k->m, 0) = (uint32_t)(uintptr_t)comp_vt;
    U32(k->m, C_UI) = (uint32_t)(uintptr_t)&ui;
    names[n] = (name_t){(int)strlen(name), (int)strlen(name), name};
    memcpy(k->m + C_NAME, &names[n++], sizeof(name_t));
    U32(k->m, C_PARENT) = (uint32_t)(uintptr_t)parent;
    U32(k->m, C_STATE) = (uint32_t)(uintptr_t)k->state;   // its state: nothing of its own to draw (no pictures +20h, no text +38h)
    k->m[C_VISIBLE] = 1;
    k->cb.vt = cb_vt, k->cb.draw = draw;
    U32(k->m, C_CB) = (uint32_t)(uintptr_t)&k->cb;        // called by Draw with the time: where the model draws
}
static void rename_panel(const char *name) { ((name_t *)(panel.m + C_NAME))->text = name; }

typedef HRESULT(WINAPI *compile_fn)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
static void *blob(compile_fn compile, const char *src, const char *entry, const char *target, SIZE_T *n) {
    ID3DBlob *b = NULL;
    if (FAILED(compile(src, strlen(src), "t", NULL, NULL, entry, target, 0, 0, &b, NULL)) || !b) return NULL;
    *n = ID3D10Blob_GetBufferSize(b);
    return ID3D10Blob_GetBufferPointer(b);
}

static int setup(void) {
    static const char hlsl[] = "struct V { float4 p : SV_Position; float4 c : COLOR; };\n"
                               "V vs(float2 p : POSITION, float4 c : COLOR) { V o; o.p = float4(p, 0.5, 1); o.c = c; return o; }\n"
                               "float4 ps(V i) : SV_Target { return i.c; }\n";
    static const D3D11_INPUT_ELEMENT_DESC layout[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                       {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0x30, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    SetProcessAffinityMask(GetCurrentProcess(), 0xFF);   // WARP draws on as many threads as it finds processors: 8 here
    HMODULE comp = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    compile_fn compile = comp ? (compile_fn)(void *)GetProcAddress(comp, "D3DCompile") : NULL;
    SIZE_T nv = 0, np = 0;
    const void *bv = compile ? blob(compile, hlsl, "vs", "vs_4_0", &nv) : NULL, *bp = compile ? blob(compile, hlsl, "ps", "ps_4_0", &np) : NULL;
    CHECK(SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, &c)), "no WARP device");
    CHECK(bv && bp, "the model's shaders do not compile (d3dcompiler_47.dll)");
    if (t_failed) return 0;
    ID3D11Device_CreateVertexShader(dev, bv, nv, NULL, &vs);
    ID3D11Device_CreatePixelShader(dev, bp, np, NULL, &ps);
    ID3D11Device_CreateInputLayout(dev, layout, 2, bv, nv, &il);
    D3D11_TEXTURE2D_DESC td = {W, W, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};   // the game's target format (28)
    ID3D11Texture2D *t = NULL;
    ID3D11Device_CreateTexture2D(dev, &td, NULL, &bbt);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)bbt, NULL, &bb);
    ID3D11Device_CreateTexture2D(dev, &td, NULL, &side_tex);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)side_tex, NULL, &side);
    static uint32_t stripes[W * W];   // what the copies copy: stripes the target's size
    for (int i = 0; i < W * W; i++) stripes[i] = (i / W / 8) & 1 ? 0xFF2080E0u : 0x80E04010u;
    D3D11_SUBRESOURCE_DATA sd = {stripes, W * 4, 0};
    ID3D11Device_CreateTexture2D(dev, &td, &sd, &pattern_tex);
    tex_side.res = (ID3D11Resource *)side_tex, tex_pattern.res = (ID3D11Resource *)pattern_tex;
    td.Format = DXGI_FORMAT_D32_FLOAT, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Device_CreateTexture2D(dev, &td, NULL, &t);
    ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)t, NULL, &dsv);
    D3D11_BUFFER_DESC bd = {4000 * STRIDE, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};   // the game's: 4,000 vertices, a ring
    ID3D11Device_CreateBuffer(dev, &bd, NULL, &vb);
    static float tri[3][STRIDE / 4];   // units (10,200) (60,200) (10,250): pixels 20..120 x 400..500
    static const float corner[3][2] = {{10, 200}, {60, 200}, {10, 250}}, colour[4] = {0.1f, 0.9f, 0.6f, 0.7f};
    for (int i = 0; i < 3; i++) tri[i][0] = corner[i][0] / ROOT * 2 - 1, tri[i][1] = 1 - corner[i][1] / ROOT * 2, memcpy(&tri[i][12], colour, 16);
    D3D11_BUFFER_DESC fd = {sizeof tri, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA fi = {tri, 0, 0};
    ID3D11Device_CreateBuffer(dev, &fd, &fi, &far_vb);
    static uint16_t index[6000];
    for (int q = 0; q < 1000; q++) {   // quads: 0 2 1, 3 2 0
        static const uint16_t pattern[6] = {0, 2, 1, 3, 2, 0};
        for (int i = 0; i < 6; i++) index[q * 6 + i] = (uint16_t)(q * 4 + pattern[i]);
    }
    D3D11_BUFFER_DESC id = {sizeof index, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {index, 0, 0};
    ID3D11Device_CreateBuffer(dev, &id, &init, &ib);
    static const D3D11_RENDER_TARGET_BLEND_DESC states[T_COUNT] = {
        [T_OVER] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, 15},
        [T_MUL] = {TRUE, D3D11_BLEND_ZERO, D3D11_BLEND_SRC_COLOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15},
        [T_ADD] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15},
        [T_NONE] = {FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15},
        [T_DESTALPHA] = {TRUE, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15},
        [T_SQUARE] = {TRUE, D3D11_BLEND_ZERO, D3D11_BLEND_DEST_COLOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15},
        [T_MIN] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_MIN, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15}};
    for (int i = 1; i < T_COUNT; i++) {
        D3D11_BLEND_DESC d = {0};
        d.RenderTarget[0] = states[i == T_DEPTH || i == T_SCISSOR ? T_OVER : i];
        ID3D11Device_CreateBlendState(dev, &d, &blend[i]);
    }
    D3D11_DEPTH_STENCIL_DESC zd = {0};
    ID3D11Device_CreateDepthStencilState(dev, &zd, &depth_off);
    zd.DepthEnable = TRUE, zd.DepthFunc = D3D11_COMPARISON_LESS, zd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ID3D11Device_CreateDepthStencilState(dev, &zd, &depth_on);
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    ID3D11Device_CreateRasterizerState(dev, &rd, &raster);
    rd.ScissorEnable = TRUE;
    ID3D11Device_CreateRasterizerState(dev, &rd, &raster_scissor);
    CHECK(vs && ps && il && bb && side && dsv && vb && ib && far_vb && blend[T_MIN] && depth_on && raster_scissor, "the model's D3D objects");
    return !t_failed;
}

// The game's globals and the stand-ins its code reads. Addresses of globals come from the operands of the verified code.
static __thread uint8_t tls_room[0x400];   // this program's TLS block: Draw reads its +314h through the game's TLS index
static int game_objects(uint8_t **at) {
    uint8_t *draw = at[0], *flush = at[4], *e_present = site(&S_gfx_e_present), *r_present = site(&S_gfx_r_present), *rt = site(&S_gfx_r_table),
            *ct = site(&S_gfx_c_table);
    CHECK(e_present && r_present && rt && ct, "the renderer's sites are not the known code");
    if (t_failed) return 0;
    batch = VirtualAlloc(NULL, 0x72000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    engine = VirtualAlloc(NULL, 0x72000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    shaders = VirtualAlloc(NULL, 0xB0000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    game_draw = (void *)draw, game_technique = (void *)at[3], game_flush = (void *)flush, game_copy = (void *)at[5], game_copy_tex = (void *)at[6];
    // Draw's thread-safe static: set up (its epoch below every thread's), read through the game's TLS index
    tls_room[0x314] = 0;
    ULONG index = _tls_index;
    int set_up = INT_MIN;
    poke(*(void **)(draw + 0x5E), &index, 4);
    poke(*(void **)(draw + 0x6C), &set_up, 4);
    // the engine: its table (gfx's present asks method 304h), its statistics switch (+71CBAh) off, the shader manager at +71574h
    engine_table[0x304 / 4] = (void *)no;
    *(void ***)engine = engine_table;
    U32(engine, 0x71574) = (uint32_t)(uintptr_t)shaders;
    **(uint8_t ***)(r_present + 0x1A) = engine;
    **(uint8_t ***)(flush + 0x111) = engine;
    // the renderer and its context object, as gfx_test lays them out; the flush asks the renderer (method 9Ch, the game's)
    ctable = *(void ***)(ct + 0x42);
    *(void ***)R = *(void ***)(rt + 0xB), *(void ***)(R + CTX) = ctable, *(uint8_t **)(R + CTX + 4) = R, *(uint32_t *)(R + 0x1624) = 1;
    **(uint8_t ***)(e_present + 0xA9) = R;
    CHECK(*(uint8_t ***)(e_present + 0xA9) == *(uint8_t ***)(flush + 0x30), "the flush's renderer global is not gfx's");
    CHECK(gfx_install() == 1, "gfx_install");
    *(void **)(R + 0x138) = dev, *(void **)(R + CTX + 8) = c, *(HWND *)(R + 0x1BB8) = (HWND)(uintptr_t)0x1234;
    CHECK(gfx_ctx() == ctx && gfx_context() == c, "gfx does not find the stand-in renderer");
    // the technique's calls on the context object (one argument each) and its "set vertex buffers": stand-ins; its draw
    // methods (+84h .. +90h) stay the game's
    static const uint8_t one_arg[] = {0x08, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    for (unsigned i = 0; i < sizeof one_arg; i++) { void *f = (void *)ctx_one; poke(&ctable[one_arg[i] / 4], &f, 4); }
    void *f = (void *)ctx_set_vb;
    poke(&ctable[0xC / 4], &f, 4);
    uint8_t *drawi = gfx_method(GFX_DRAW_INDEXED);   // the draw and copy methods ask two of the game's switches (bytes at its operands +2, +0Eh)
    **(uint8_t **)(drawi + 2) = 1, **(uint8_t **)(drawi + 0xE) = 1;
    // techniques: single-pass by number at the manager +A0A0Ch +BF80h, the three passes of 11h at +4474h, +4668h, +485Ch
    uint8_t *table = shaders + 0xA0A0C;
    tech_obj[0x1F4] = 1;
    for (int i = 0; i < T_COUNT + 3; i++) {
        uint8_t *t = i < T_COUNT ? tech[i] : table + 0x4474 + (i - T_COUNT) * 0x1F4;
        U32(t, 4) = (uint32_t)(uintptr_t)tech_obj, t[8] = 1, U32(t, 0xF0) = 1;   // "ready": what the flush's three tests read
        if (i < T_COUNT) U32(table, 0xBF80 + i * 4) = (uint32_t)(uintptr_t)t;
    }
    // the batch: its buffers, no technique yet
    U32(batch, 0) = (uint32_t)(uintptr_t)batch_vt, batch_vt[8] = at[3];
    vb_vt[0xC / 4] = (void *)vb_lock, vb_vt[0x10 / 4] = (void *)vb_unlock;
    U32(batch, B_VB) = (uint32_t)(uintptr_t)&vbobj, U32(batch, B_IB) = 1;
    U32(batch, B_NOW) = U32(batch, B_LAST) = 0xFFFF;
    // the components
    comp_vt[0x28 / 4] = (void *)comp_is_top, cb_vt[0xC / 4] = (void *)comp_callback;
    ui_vt[0xE8 / 4] = (void *)ui_size, ui_vt[0x3D0 / 4] = (void *)ui_thing;
    component(&root, "root", NULL, NULL);
    component(&orders, "battle_orders", &root, NULL);
    component(&pane, "battle_orders_pane", &orders, NULL);
    component(&docker, "card_panel_docker", &pane, NULL);
    component(&panel, "cards_panel", &docker, draw_cards);
    component(&plain, "button_toggle_radar", &root, draw_plain);
    F32(panel.m, C_POS) = 100, F32(panel.m, C_POS + 4) = 110, F32(panel.state, 0x28) = 36, F32(panel.state, 0x2C) = 30;
    U32(details, 0) = (uint32_t)(uintptr_t)batch;
    F32(details, 0x14) = 1;
    return !t_failed;
}

static int g_created;   // textures made on the device by anyone but this test's read_back
static HRESULT(STDMETHODCALLTYPE *dev_tex)(ID3D11Device *, const D3D11_TEXTURE2D_DESC *, const D3D11_SUBRESOURCE_DATA *, ID3D11Texture2D **);
static HRESULT STDMETHODCALLTYPE my_tex(ID3D11Device *d, const D3D11_TEXTURE2D_DESC *t, const D3D11_SUBRESOURCE_DATA *i, ID3D11Texture2D **out) {
    g_created += t->Usage != D3D11_USAGE_STAGING;
    return dev_tex(d, t, i, out);
}

static uint8_t ref[4][W * W * 4];   // the unchanged game's frames: scene 0 / 1, the panel's last argument 0 / 1
static unsigned ref_draws;          // what the context object counts in one of them
static void references(void) {
    unsigned n0 = U32(ctx, CTX_DRAWS);
    for (int i = 0; i < 4; i++) frame(i), read_back(), memcpy(ref[i], shot, sizeof shot);
    ref_draws = (U32(ctx, CTX_DRAWS) - n0) / 4;
}
static void after_install(uint8_t **at) { copyr = call_target(at[7] + 0x40); }   // the stretches' redirected D3D call

// What cannot be cached, one case a process: found in the first frame that goes through the cache; that frame must
// already be the game's picture (but for a draw past the game's draw methods, seen only afterwards), every later one too,
// and from then on the fix makes nothing of its own.
static int unfit_case(int which, const char *why, uint8_t **at) {
    g_case = which;
    references();
    int draws0 = g_panel_draws;
    CHECK(uicache_install() == 1, "install");
    after_install(at);
    frame(0);
    int first = worst(ref[0]);
    CHECK(logged("is drawn the game's way from now on") == 1 && logged(why) == 1, "case %c: not found, or not for this reason (%s)", which, why);
    CHECK(which == 'b' || first <= OFF, "case %c: the frame it was found in is %d of 255 off (%s)", which, first, g_where);
    int created = g_created;
    for (int i = 1; i < 6; i++) {
        unsigned n0 = U32(ctx, CTX_DRAWS);
        t_now += 100;
        frame(i & 3);
        int d = worst(ref[i & 3]);
        CHECK(d == 0 && U32(ctx, CTX_DRAWS) - n0 == ref_draws, "case %c: a later frame is %d of 255 off (%s), %u draws (the game's %u)", which, d, g_where,
              U32(ctx, CTX_DRAWS) - n0, ref_draws);
    }
    CHECK(g_panel_draws - draws0 == 6 && g_created == created, "case %c: the game does not draw the panel alone afterwards", which);
    t_now += 2000;
    frame(0);
    CHECK(worst(ref[0]) == 0, "case %c: after its textures were let go", which);
    printf("  %-52s found in its first frame (%d of 255 off there), the game's way after\n", why, first);
    return t_done("uicache case");
}

// What can be cached with the cards: other code that draws inside them through the context object's table ('d'), copies
// into a texture of its own ('c' the game's CopyResource, 'r' its CopySubresourceRegion), a scissor rectangle ('s'), the
// player's ui_scale ('u': the layout's units are not the target's pixels). Every frame the game's picture, the table as
// before after each redraw, other code logged once.
static int cached_case(int which, const char *note, uint8_t **at) {
    g_case = which;
    if (which == 'u') g_scale = 1.375f;
    references();
    void *table[4];
    memcpy(table, &ctable[0x84 / 4], sizeof table);
    CHECK(uicache_install() == 1, "install");
    after_install(at);
    int drawn = g_panel_draws;
    for (int i = 0; i < 8; i++) {
        t_now += i & 1 ? 5 : 100;   // redrawn, then shown from the cache
        frame(i & 3);
        int d = worst(ref[i & 3]);
        CHECK(d <= OFF, "case %c: frame %d is %d of 255 off (%s)", which, i, d, g_where);
    }
    CHECK(g_panel_draws - drawn < 8 && logged("is drawn the game's way from now on") == 0, "case %c: not cached (drawn %d times in 8 frames)", which, g_panel_draws - drawn);
    CHECK(note ? logged(note) == 1 : logged("that is not the sprite batch's") == 0, "case %c: not logged once (%s)", which, note ? note : "nothing");
    printf("  case %c: cached with the cards (%d of 8 frames drawn)%s%s\n", which, g_panel_draws - drawn, note ? ", logged once: " : "", note ? note : "");
    return t_done("uicache case");
}

static double seconds(void) {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
    return (double)t.QuadPart / (double)f.QuadPart;
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    GetTempPathW(MAX_PATH, g_log_path);
    _snwprintf(g_log_path + wcslen(g_log_path), 40, L"enginefix32_uicache_%lu.log", GetCurrentProcessId());
    g_log = CreateFileW(g_log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    static struct site *const sites[NSITES] = {&S_uic_draw, &S_uic_width, &S_uic_height, &S_uic_technique, &S_uic_flush, &S_uic_copy, &S_uic_copy_tex, &S_uic_copyr_a, &S_uic_copyr_b};
    static const unsigned changed_at[NSITES] = {0, ~0u, ~0u, ~0u, 0, 0x1A, 0x29, 0x40, 0x40}, changed_len[NSITES] = {5, 0, 0, 0, 6, 6, 6, 6, 6};
    static uint8_t before[NSITES][0xA00];
    uint8_t *at[NSITES];
    int missing = 0;
    for (int i = 0; i < NSITES; i++) {
        if ((at[i] = site(sites[i])) != NULL) memcpy(before[i], at[i], sites[i]->len);
        missing += !at[i];
    }
    // the beta: its UI code is another compile (Component::Draw is not the known code): not installed, nothing changed
    if (g_build == 1) {
        CHECK(!at[0] && missing == 1, "the beta's sites: %d missing, Draw %s", missing, at[0] ? "found" : "not found");
        CHECK(uicache_install() == 0 && logged("battle UI cache NOT installed: the game's UI drawing is not the known code") == 1, "the beta: installed, or not logged");
        for (int i = 1; i < NSITES; i++) CHECK(!memcmp(before[i], at[i], sites[i]->len), "the beta: %s was changed", sites[i]->name);
        printf("  the beta: not installed (Component::Draw is another compile), nothing of the game changed\n");
        return t_done("uicache");
    }
    CHECK(!missing, "%d of the sites are not the known code", missing);
    if (t_failed || !setup() || !game_objects(at)) return t_done("uicache");
    own_import("GetTickCount", (void *)my_tick), own_import("GetLastInputInfo", (void *)my_last_input), own_import("GetAsyncKeyState", (void *)my_key);
    own_import("GetCursorPos", (void *)my_cursor), own_import("GetClientRect", (void *)my_client), own_import("ScreenToClient", (void *)my_to_client);
    void **dvt = *(void ***)dev, **vt = *(void ***)c, *mine = (void *)my_tex;
    dev_tex = dvt[offsetof(ID3D11DeviceVtbl, CreateTexture2D) / sizeof(void *)];
    poke(&dvt[offsetof(ID3D11DeviceVtbl, CreateTexture2D) / sizeof(void *)], &mine, sizeof mine);
    copyr = vt[offsetof(ID3D11DeviceContextVtbl, CopySubresourceRegion) / sizeof(void *)];   // the unchanged game's call: D3D's own
    if (argc > 2) {
        static const struct { char which; const char *why; } unfit[] = {{'a', "blending that reads the target"}, {'q', "blending that reads the target"},
            {'m', "blending that reads the target"}, {'z', "a depth or stencil test"}, {'t', "a render target of its own"}, {'v', "a viewport of its own"},
            {'b', "a clear, or another change of the game's draw count"}, {'C', "a copy into or out of the target"}};
        static const struct { char which; const char *note; } fit[] = {{'d', "a Draw that is not the sprite batch's, from"},
            {'c', "a CopyResource that is not the sprite batch's, from the game's code at +0x"}, {'r', "a CopySubresourceRegion that is not the sprite batch's, from"},
            {'s', NULL}, {'u', NULL}};
        for (unsigned i = 0; i < sizeof unfit / sizeof *unfit; i++)
            if (unfit[i].which == argv[2][0]) return unfit_case(argv[2][0], unfit[i].why, at);
        for (unsigned i = 0; i < sizeof fit / sizeof *fit; i++)
            if (fit[i].which == argv[2][0]) return cached_case(argv[2][0], fit[i].note, at);
        return 9;
    }

    // ---- 1. the unchanged game: the pictures to match; d3d11's vtable as it is (it swaps some draw entries at a Flush)
    static void *vt_was[2][sizeof(ID3D11DeviceContextVtbl) / sizeof(void *)];
    memcpy(vt_was[0], vt, sizeof vt_was[0]);
    int maps0 = g_mapped;
    unsigned draws0 = U32(ctx, CTX_DRAWS);
    references();
    memcpy(vt_was[1], vt, sizeof vt_was[1]);
    // the game's frame is 9 draws from 7 maps: the first component's quad goes with the panel's first (the same state), the
    // three-pass quads are three draws. Through the cache the panel's are 9 of their own: the batch is flushed before it.
    int maps_frame = (g_mapped - maps0) / 4, frame_draws = (int)(U32(ctx, CTX_DRAWS) - draws0) / 4;
    CHECK(memcmp(ref[0], ref[1], sizeof ref[0]) && ref[0][(30 * W + 470) * 4] == 255 && ref[0][(240 * W + 230) * 4] != ref[0][(4 * W + 4) * 4], "the model draws nothing (%d %d %d)",
          ref[0][(30 * W + 470) * 4], ref[0][(240 * W + 230) * 4], ref[0][(4 * W + 4) * 4]);
    CHECK(frame_draws == 9 && maps_frame == 7, "the model's frame: %d draws, %d maps", frame_draws, maps_frame);
    unsigned ret = game_draw(&plain, details, 1, 0, 1);   // the game's Draw itself runs on the stand-ins
    CHECK((ret & 0xFF) == 1 && U32(batch, B_COUNT) == 4, "the game's Draw on a stand-in component: returned %u, %u vertices", ret & 0xFF, U32(batch, B_COUNT));
    game_flush(batch);

    // ---- 2. the fix goes in: of its stretches only Draw's first instruction, the flush's first 6 bytes and the four D3D
    // calls differ; the context object's draw entries are wrappers that call on to the game's methods
    void *game_entries[4];
    memcpy(game_entries, &ctable[0x84 / 4], sizeof game_entries);
    CHECK(uicache_install() == 1, "uicache_install");
    after_install(at);
    for (int i = 0; i < NSITES; i++)
        for (unsigned k = 0; k < sites[i]->len; k++)
            if ((k < changed_at[i] || k >= changed_at[i] + changed_len[i]) && at[i][k] != before[i][k]) { CHECK(0, "%s +0x%X was changed", sites[i]->name, k); break; }
    CHECK(at[0][0] == 0xE9 && at[4][0] == 0xE9, "Draw and the flush do not start with a jump");
    for (int i = 5; i < NSITES; i++) {
        uint8_t *call = at[i] + changed_at[i], *to = call_target(call);
        HMODULE owner = NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)to, &owner);
        CHECK(call[0] == 0xE8 && call[5] == 0x90 && owner == GetModuleHandleW(NULL), "%s: the D3D call is not redirected here", sites[i]->name);
    }
    CHECK(call_target(at[5] + 0x1A) == call_target(at[6] + 0x29) && call_target(at[7] + 0x40) == call_target(at[8] + 0x40) &&
          call_target(at[5] + 0x1A) != call_target(at[7] + 0x40), "the copies do not go to one function each kind");
    for (int i = 0; i < 4; i++) CHECK(ctable[0x84 / 4 + i] != game_entries[i] && gfx_method(GFX_DRAW + i) == game_entries[i], "draw entry %d", i);
    CHECK(logged("battle UI cache installed") == 1, "the log line");

    // ---- 3. no cards panel (another name of the same length, or not under battle_orders): the game's frame to the last
    // draw, nothing made
    int draws = g_panel_draws;
    rename_panel("unit_cards_");
    for (int pass = 0; pass < 2; pass++) {
        maps0 = g_mapped, draws0 = U32(ctx, CTX_DRAWS);
        for (int i = 0; i < 4; i++) {
            frame(i);
            CHECK(worst(ref[i]) == 0, "a frame without a cards panel is not the game's");
        }
        CHECK(g_mapped - maps0 == 4 * maps_frame && (int)(U32(ctx, CTX_DRAWS) - draws0) == 4 * frame_draws && g_created == 0,
              "without a cards panel the fix changed the frame (%d maps, %u draws, %d textures)", g_mapped - maps0, U32(ctx, CTX_DRAWS) - draws0, g_created);
        rename_panel("cards_panel");
        U32(docker.m, C_PARENT) = pass ? (uint32_t)(uintptr_t)&pane : (uint32_t)(uintptr_t)&root;   // second pass: a cards_panel that is not the battle's
    }
    CHECK(g_panel_draws - draws == 8, "the panel was not drawn by the game");

    // ---- 4. the cards through the cache: drawn into it, then shown from it over another scene, and with the other last
    // argument drawn again; the box is the quads' (2.3's padding); the game's last error is as the game left it
    draws = g_panel_draws, draws0 = U32(ctx, CTX_DRAWS);
    frame(0);
    int d0 = worst(ref[0]);
    CHECK(g_panel_draws - draws == 1 && d0 <= OFF, "drawn into the cache: %d of 255 off (%s)", d0, g_where);
    CHECK(U32(ctx, CTX_DRAWS) - draws0 == (unsigned)frame_draws + 1, "a redrawn frame: %u draws counted (the game's %d and the panel's own first)", U32(ctx, CTX_DRAWS) - draws0, frame_draws);
    CHECK(g_created == 3 && logged("cards_panel gets two 512x512 half-float textures and one of the target's kind (5 MB)") == 1, "its textures: %d made", g_created);
    CHECK(logged("cards_panel drawn at 184,204 to 275,279 on the 512 x 512 target") == 1, "the box is not the quads' (quads 186,206 .. 272,276)");
    CHECK(g_err == 0xC0DE, "redrawn: the game's last error is %lu", g_err);
    frame(1);
    int d1 = worst(ref[1]);
    CHECK(g_panel_draws - draws == 1 && d1 <= OFF && g_err == 0xC0DE, "shown from the cache over another scene: %d of 255 off (%s), last error %lu", d1, g_where, g_err);
    frame(2);
    int d2 = worst(ref[2]);
    CHECK(g_panel_draws - draws == 2 && d2 <= OFF, "another last argument: %d of 255 off, drawn %d times", d2, g_panel_draws - draws);
    printf("  pictures: drawn into the cache %d of 255 off, shown from it over another scene %d, with other arguments %d\n", d0, d1, d2);
    CHECK(logged("that is not the sprite batch's") == 0, "the batch's own draws were logged as another's");
    {   // what the game finds bound afterwards: its own, as its last draw left it
        ID3D11RenderTargetView *rt = NULL; ID3D11DepthStencilView *ds = NULL; ID3D11BlendState *bs = NULL; ID3D11VertexShader *v = NULL; ID3D11PixelShader *p = NULL;
        ID3D11InputLayout *l = NULL; ID3D11DepthStencilState *z = NULL; ID3D11RasterizerState *r = NULL; ID3D11ShaderResourceView *srv[2] = {NULL, NULL};
        D3D11_VIEWPORT v2[2]; D3D11_PRIMITIVE_TOPOLOGY topo; FLOAT f[4]; UINT m, n = 2;
        frame(0), frame(1);   // drawn again (the last argument), then shown from the cache
        ID3D11DeviceContext_OMGetRenderTargets(c, 1, &rt, &ds);
        ID3D11DeviceContext_OMGetBlendState(c, &bs, f, &m);
        ID3D11DeviceContext_OMGetDepthStencilState(c, &z, &m);
        ID3D11DeviceContext_RSGetState(c, &r);
        ID3D11DeviceContext_VSGetShader(c, &v, NULL, NULL);
        ID3D11DeviceContext_PSGetShader(c, &p, NULL, NULL);
        ID3D11DeviceContext_PSGetShaderResources(c, 0, 2, srv);
        ID3D11DeviceContext_IAGetInputLayout(c, &l);
        ID3D11DeviceContext_IAGetPrimitiveTopology(c, &topo);
        ID3D11DeviceContext_RSGetViewports(c, &n, v2);
        CHECK(rt == bb && ds == dsv && bs == blend[T_OVER] && z == depth_off && r == raster && v == vs && p == ps && l == il && !srv[0] && !srv[1] &&
                  topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST && n == 1 && v2[0].Width == W && v2[0].TopLeftX == 0, "what is bound after a frame from the cache is not the game's");
        IUnknown *all[10] = {(IUnknown *)rt, (IUnknown *)ds, (IUnknown *)bs, (IUnknown *)z, (IUnknown *)r, (IUnknown *)v, (IUnknown *)p, (IUnknown *)l, (IUnknown *)srv[0], (IUnknown *)srv[1]};
        for (int i = 0; i < 10; i++) if (all[i]) IUnknown_Release(all[i]);
    }
    for (unsigned i = 0; i < sizeof vt_was[0] / sizeof(void *); i++)
        CHECK(vt[i] == vt_was[0][i] || vt[i] == vt_was[1][i], "the context's vtable slot %u is not d3d11's", i);

    // ---- 5. the redraw rule (this program's clock, keys and cursor)
#define STEP(ms, scene, drawn, what) do { int was = g_panel_draws; t_now += (ms); frame(scene); int d = worst(ref[(scene) & 3]); \
        CHECK(g_panel_draws - was == (drawn) && d <= OFF, "redraw rule, %s: drawn %d times (%d expected), %d of 255 off (%s)", what, g_panel_draws - was, drawn, d, g_where); } while (0)
    STEP(100, 0, 1, "after 100 ms");
    STEP(1, 1, 0, "the next frame");
    STEP(64, 0, 0, "65 ms after the redraw");
    STEP(1, 1, 1, "66 ms after it");
    t_key[VK_RBUTTON] = 1, t_input++;
    STEP(10, 0, 1, "a mouse button went down");
    STEP(240, 1, 1, "240 ms later");
    STEP(15, 0, 0, "held, 255 ms after it went down");
    STEP(70, 0, 1, "held: the interval's redraw");
    STEP(5, 1, 0, "held, the frame after");
    t_key[VK_RBUTTON] = 0, t_input++;
    STEP(5, 0, 1, "it came up");
    STEP(300, 0, 1, "the interval");
    t_key['W'] = 1, t_input++;
    STEP(5, 1, 0, "a camera key");
    t_key['W'] = 0, t_key['5'] = 1, t_input++;
    STEP(5, 1, 1, "a number key");
    t_key['5'] = 0, t_input++;
    STEP(300, 0, 1, "it came up");
    STEP(300, 0, 1, "the interval");
    t_cursor = (POINT){2 * 100 - 20, 2 * 110 + 20};   // 4 px left of the box (184..), inside the 16 px around it
    STEP(5, 1, 1, "the cursor over the panel");
    STEP(5, 0, 1, "still over it");
    t_cursor = (POINT){2 * 100 - 40, 2 * 110 + 20};
    STEP(5, 1, 0, "the cursor away");
    F32(panel.m, C_POS) = 96;   // moved: drawn again (the picture is another: only the count is asked)
    { int was = g_panel_draws; t_now += 5; frame(0); CHECK(g_panel_draws - was == 1, "redraw rule: the panel moved"); }
    F32(panel.m, C_POS) = 100;
    STEP(5, 0, 1, "moved back");
    STEP(5, 1, 0, "the frame after");
    F32(panel.state, 0x28) = 40;   // its width (the game's Width())
    STEP(5, 0, 1, "another width");
    F32(panel.state, 0x28) = 36;
    STEP(5, 0, 1, "the width back");
    F32(details, 0x20) = 0.5f;   // the draw details its parent hands it
    STEP(5, 0, 1, "other draw details");
    F32(details, 0x20) = 0;
    STEP(5, 0, 1, "the details back");
    details[0x12] = 0x5A, details[0x2F] = 0xA5;   // the struct's padding: whatever the stack held
    STEP(5, 1, 0, "other bytes in the details' padding");
    details[0x12] = details[0x2F] = 0;
    panel.m[C_VISIBLE] = 0;   // hidden: left to the game (which draws nothing of it but what its Draw is asked to here)
    STEP(5, 1, 1, "hidden");
    panel.m[C_VISIBLE] = 1;
    STEP(5, 0, 1, "shown again");
    STEP(5, 1, 0, "the frame after");

    // ---- 6. nothing is kept when the cards are gone: a second without them, and the textures are made anew afterwards
    rename_panel("unit_cards_");
    STEP(900, 0, 1, "no cards panel");
    CHECK(logged("cards_panel gets two") == 1, "the textures were made again too early");
    STEP(200, 1, 1, "no cards panel for more than a second");
    rename_panel("cards_panel");
    STEP(5, 0, 1, "the cards are back");
    CHECK(logged("cards_panel gets two 512x512") == 2 && g_created == 6, "after a second without the cards their textures were kept (%d made in all)", g_created);
    STEP(5, 1, 0, "the frame after");

    // ---- 7. the game lets its device go (a mode change): everything is let go before, made anew after
    {
        void **rtable = *(void ***)R, *keep = g_gfx_shutdown;
        static const uint8_t ret_only = 0xC3;   // the game's own shutdown walks engine state the stand-in renderer does not have
        uint8_t *stand_in = VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        *stand_in = ret_only, g_gfx_shutdown = stand_in;
        ((void(__thiscall *)(uint8_t *))rtable[0x78 / 4])(R);
        g_gfx_shutdown = keep;
        STEP(5, 1, 1, "after the device was let go");
        CHECK(g_created == 9 && logged("cards_panel gets two 512x512") == 3, "after the device was let go the textures were not made anew (%d)", g_created);
        STEP(5, 0, 0, "the frame after");
    }

    // ---- 8. at the target's edge: the box is cut to the target
    static uint8_t edge[W * W * 4];
    F32(panel.m, C_POS) = 226, F32(panel.m, C_POS + 4) = 4;
    rename_panel("unit_cards_");
    frame(0), read_back(), memcpy(edge, shot, sizeof shot);
    rename_panel("cards_panel");
    t_now += 100;
    frame(0);
    int de = worst(edge);
    t_now += 5;
    frame(0);
    CHECK(de <= OFF && worst(edge) <= OFF, "at the target's edge: %d of 255 off (%s)", de, g_where);
    F32(panel.m, C_POS) = 100, F32(panel.m, C_POS + 4) = 110;
    CHECK(ID3D11Device_GetDeviceRemovedReason(dev) == S_OK, "the device");

    // ---- 9. what it costs (WARP draws on the CPU: the calls' own time is what counts here, the drawing is the same)
    enum { CALLS = 2000000, FRAMES = 300 };
    rename_panel("unit_cards_");
    plain.cb.draw = NULL;
    double t0 = seconds();
    for (int i = 0; i < CALLS; i++) game_draw(&plain, details, 1, 0, 1);
    double hooked = (seconds() - t0) / CALLS * 1e9;
    uint8_t jump5[5];
    memcpy(jump5, at[0], 5);
    poke(at[0], before[0], 5);   // the game's own first instruction for a moment
    t0 = seconds();
    for (int i = 0; i < CALLS; i++) game_draw(&plain, details, 1, 0, 1);
    double plainly = (seconds() - t0) / CALLS * 1e9;
    poke(at[0], jump5, 5);
    plain.cb.draw = draw_plain;
    // every draw of the game through the context object's table passes the wrapper: with the game's switch off its method
    // makes no D3D call, so the wrapper's own cost is what is timed
    typedef void(__thiscall * drawi_fn)(void *, unsigned, unsigned, int, unsigned);
    uint8_t *drawi_switch = *(uint8_t **)(gfx_method(GFX_DRAW_INDEXED) + 2);
    *drawi_switch = 0;
    t0 = seconds();
    for (int i = 0; i < CALLS; i++) ((drawi_fn)ctable[0x88 / 4])(ctx, 6, 0, 0, 4);
    double wrapped = (seconds() - t0) / CALLS * 1e9;
    t0 = seconds();
    for (int i = 0; i < CALLS; i++) ((drawi_fn)gfx_method(GFX_DRAW_INDEXED))(ctx, 6, 0, 0, 4);
    double direct = (seconds() - t0) / CALLS * 1e9;
    *drawi_switch = 1;
    for (int i = 0; i < 6; i++) frame(0);
    double game_ms = 0, cache_ms = 0, redraw_ms = 0;
    for (int pass = 0; pass < 3; pass++) {
        rename_panel(pass ? "cards_panel" : "unit_cards_");
        t_now += 100;
        frame(0);
        for (int i = 0; i < FRAMES; i++) {
            if (pass == 2) t_now += 100;
            ID3D11DeviceContext_OMSetRenderTargets(c, 1, &bb, dsv);
            t0 = seconds();
            game_draw(&panel, details, g_time, 0, 0);
            game_flush(batch);
            *(pass == 0 ? &game_ms : pass == 1 ? &cache_ms : &redraw_ms) += (seconds() - t0) * 1000 / FRAMES;
            if (!(i & 31)) ID3D11DeviceContext_Flush(c);
        }
    }
    printf("  cost: Draw of another component %.1f ns with the fix, %.1f without (%+.1f ns each); a game draw through the table %.1f ns, its method "
           "alone %.1f (%+.1f ns each); the panel's Draw: the game's %.4f ms, from the cache %.4f ms, redrawn %.4f ms\n", hooked, plainly, hooked - plainly,
           wrapped, direct, wrapped - direct, game_ms, cache_ms, redraw_ms);

    // ---- 10. what cannot be cached, and what can besides the cards' own draws: each case in a process of its own
    char self[MAX_PATH], cmd[2 * MAX_PATH + 16];
    GetModuleFileNameA(NULL, self, MAX_PATH);
    for (const char *k = "aqmztvbCdcrsu"; *k && !t_failed; k++) {
        STARTUPINFOA si = {.cb = sizeof si};
        PROCESS_INFORMATION pi;
        DWORD code = 99;
        _snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" %c", self, argv[1], *k);
        if (CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 60000);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hProcess), CloseHandle(pi.hThread);
        }
        CHECK(code == 0, "the case %c failed (%lu)", *k, code);
    }
    return t_done("uicache");
}
