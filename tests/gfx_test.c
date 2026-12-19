// gfx.c on the real game DLL with a real (software) D3D11 device: a renderer object laid out as the game's own code
// reads it is put behind the game's renderer global, and the game's OWN present, draw and shutdown methods are run on it
// through the game's own function tables, as the game calls them.
// usage: gfx_test <empire.retail.dll>
#include "t.h"
#include "../src/gfx.h"
#include "../src/gfx.sites.h"
#include <dxgi.h>

// the renderer object (the game allocates 1BC8h): table +0, device +138h, swap chain +13Ch, context object +1D0h (its
// table, +4 the renderer, +8 D3D's context, +1260h draw count), GPU count +1624h / turn +1628h, window +1BB8h, V-Sync +1BBDh
static uint8_t R[0x2000];
static void *engine_table[0x400];
static uint8_t engine[0x72000];   // the engine object: its table at +0; the draw methods read a statistics switch at +71CBAh (off)
static uintptr_t no(void) { return 0; }   // the engine's method 304h (a yes / no the present method asks): no

static char order[32];
static void mark(char c) { order[strlen(order)] = c; }
static void fresh(void) { memset(order, 0, sizeof order); }
static uintptr_t(__thiscall *present_1)(uint8_t *, uintptr_t, uintptr_t), (__thiscall *present_2)(uint8_t *, uintptr_t, uintptr_t);
static uintptr_t __thiscall wrap_1(uint8_t *r, uintptr_t a, uintptr_t b) { mark('1'); return present_1(r, a, b); }
static uintptr_t __thiscall wrap_2(uint8_t *r, uintptr_t a, uintptr_t b) { mark('2'); return present_2(r, a, b); }
static void(__thiscall *drawi_next)(uint8_t *, unsigned, unsigned, int, unsigned);
static unsigned seen[4];
static void __thiscall wrap_drawi(uint8_t *ctx, unsigned indices, unsigned start, int base, unsigned vertices) {
    mark('d'), seen[0] = indices, seen[1] = start, seen[2] = (unsigned)base, seen[3] = vertices;
    drawi_next(ctx, indices, start, base, vertices);
}
static ID3D11Device *alive_a, *alive_b;
static void gone_a(void) { mark('a'), alive_a = gfx_device(); }
static void gone_b(void) { mark('b'), alive_b = gfx_device(); }
extern void *g_gfx_shutdown;   // gfx.c: where the stub goes on to
static uint8_t *shut;
static void __thiscall stand_in(uint8_t *r) { mark('s'), shut = r, *(void **)(r + 0x138) = NULL, *(void **)(r + 0x13C) = NULL; }   // what the game's does to these two fields

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *e_present = site(&S_gfx_e_present), *r_present = site(&S_gfx_r_present), *rt = site(&S_gfx_r_table), *ct = site(&S_gfx_c_table),
            *dtor = site(&S_gfx_r_dtor);
    CHECK(e_present && r_present && rt && ct && dtor, "the renderer's sites are not the known code");
    if (t_failed) return t_done("gfx");
    void **rtable = *(void ***)(rt + 0xB), **ctable = *(void ***)(ct + 0x42);
    uint8_t **renderer_global = *(uint8_t ***)(e_present + 0xA9);
    void ***engine_global = *(void ****)(r_present + 0x1A);   // mov ecx,[the engine] at +18h
    uint8_t *shutdown = call_target(dtor + 0x3B);
    engine_table[0x304 / 4] = (void *)no;
    *(void ***)engine = engine_table;
    *engine_global = (void **)engine;

    CHECK(gfx_renderer() == NULL && gfx_device() == NULL, "before gfx_install something is given");
    CHECK(gfx_install() == 1, "gfx_install");
    CHECK(gfx_renderer() == NULL && gfx_swapchain() == NULL && gfx_window() == NULL, "without a renderer object something is given");
    *(void ***)R = rtable, *(void ***)(R + 0x1D0) = ctable, *(uint8_t **)(R + 0x1D4) = R, *(uint32_t *)(R + 0x1624) = 1;
    *renderer_global = R;
    CHECK(gfx_renderer() == NULL && gfx_device() == NULL && gfx_context() == NULL, "a renderer without a device counts as one");

    // a device as the game makes its own: single-threaded, with a swap chain on a window that is never shown
    HWND w = CreateWindowExA(0, "STATIC", "gfx test", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    DXGI_SWAP_CHAIN_DESC d = {.BufferDesc = {64, 64, {0, 1}, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0}, .SampleDesc = {1, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
                              .BufferCount = 1, .OutputWindow = w, .Windowed = TRUE};
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    IDXGISwapChain *sc = NULL;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_SINGLETHREADED, NULL, 0, D3D11_SDK_VERSION, &d, &sc, &dev, NULL, &ctx);
    CHECK(hr == S_OK && w, "no software D3D11 device (%08lX)", hr);
    if (t_failed) return t_done("gfx");

    // the game's other renderers (D3D11 could not be made) live behind the same global with other fields at +138h
    static void *other_table[0x80];
    *(void ***)R = other_table, *(void **)(R + 0x138) = dev;
    CHECK(gfx_renderer() == NULL && gfx_device() == NULL, "another renderer class taken for the D3D11 one");
    *(void ***)R = rtable;

    // the device is there, the context object's field not yet (the game makes its swap chain before it fills it): D3D's own
    // immediate context, with its reference count as it was
    ID3D11DeviceContext_AddRef(ctx);
    ULONG refs = ID3D11DeviceContext_Release(ctx);
    CHECK(gfx_context() == ctx, "with the context field still empty gfx_context gives %p, not the device's context %p", (void *)gfx_context(), (void *)ctx);
    ID3D11DeviceContext_AddRef(ctx);
    CHECK(ID3D11DeviceContext_Release(ctx) == refs, "gfx_context changed the context's reference count");

    *(void **)(R + 0x13C) = sc, *(void **)(R + 0x1D8) = ctx, *(HWND *)(R + 0x1BB8) = w;
    CHECK(gfx_renderer() == R && gfx_ctx() == R + 0x1D0 && gfx_device() == dev && gfx_context() == ctx && gfx_swapchain() == sc && gfx_window() == w,
          "the renderer's fields are not read where the game keeps them");

    // present: wrapped twice, called through the table as the engine does; the game's own method must still present
    UINT before = 0, after = 0;
    IDXGISwapChain_GetLastPresentCount(sc, &before);
    present_1 = gfx_wrap(GFX_PRESENT, wrap_1);
    present_2 = gfx_wrap(GFX_PRESENT, wrap_2);
    CHECK((uint8_t *)present_1 == gfx_method(GFX_PRESENT) && (void *)present_2 == (void *)wrap_1 && gfx_method(GFX_PRESENT) == r_present,
          "the first wrapper does not call on to the game's method, or the second not to the first");
    uintptr_t ok = ((uintptr_t(__thiscall *)(uint8_t *, uintptr_t, uintptr_t))rtable[0x134 / 4])(R, 0, 0);
    IDXGISwapChain_GetLastPresentCount(sc, &after);
    CHECK(!strcmp(order, "21") && after == before + 1 && (ok & 0xFF) == 1, "present: wrappers ran as \"%s\", %u Present(s), the game's method said %u", order,
          after - before, (unsigned)(ok & 0xFF));

    // a draw: the wrapper gets the game's arguments, the game's method counts the draw (context object +1260h)
    fresh();
    uint8_t *drawi = gfx_method(GFX_DRAW_INDEXED);   // it asks two of the game's switches first (bytes at its operands +2, +0Eh), off in a DLL that was never started
    **(uint8_t **)(drawi + 2) = 1, **(uint8_t **)(drawi + 0xE) = 1;
    drawi_next = gfx_wrap(GFX_DRAW_INDEXED, wrap_drawi);
    unsigned draws = *(uint32_t *)(R + 0x1D0 + 0x1260);
    ((void(__thiscall *)(uint8_t *, unsigned, unsigned, int, unsigned))ctable[0x88 / 4])(R + 0x1D0, 6, 12, -3, 4);
    CHECK(!strcmp(order, "d") && seen[0] == 6 && seen[1] == 12 && (int)seen[2] == -3 && seen[3] == 4 && *(uint32_t *)(R + 0x1D0 + 0x1260) == draws + 1,
          "DrawIndexed: wrapper \"%s\" saw (%u, %u, %d, %u), the game's method counted %u", order, seen[0], seen[1], (int)seen[2], seen[3],
          *(uint32_t *)(R + 0x1D0 + 0x1260) - draws);
    CHECK(gfx_wrap(GFX_DRAW, NULL) == gfx_method(GFX_DRAW) && gfx_wrap(GFX_DRAW, gfx_method(GFX_DRAW)) == NULL, "an unwrapped method is not the game's own");

    // the device goes: the listeners run first, in order, with the device still there; then on to the shutdown with the
    // renderer still in ecx. The game's own shutdown walks engine state a made-up renderer does not have, so a stand-in
    // takes its place here, after the check that the stub was going to the game's.
    fresh();
    CHECK((uint8_t *)g_gfx_shutdown == (uint8_t *)rtable[0x78 / 4] + 0x50 && *(uint8_t *)rtable[0x78 / 4] == 0xE9, "the thunk's stub does not go on to the game's shutdown");
    CHECK(call_target(dtor + 0x3B) == call_target(rtable[0x78 / 4]) && g_gfx_shutdown == shutdown, "the destructor's call does not go where the table's thunk goes");
    g_gfx_shutdown = (void *)stand_in;
    CHECK(gfx_on_device_gone(gone_a) && gfx_on_device_gone(gone_b), "gfx_on_device_gone");
    ((void(__thiscall *)(uint8_t *))rtable[0x78 / 4])(R);
    CHECK(!strcmp(order, "abs") && alive_a == dev && alive_b == dev && shut == R, "device gone: ran as \"%s\", device seen %p %p, shutdown got %p", order, (void *)alive_a,
          (void *)alive_b, (void *)shut);
    CHECK(*(void **)(R + 0x138) == NULL && *(void **)(R + 0x13C) == NULL && gfx_renderer() == NULL && gfx_device() == NULL,
          "after the game's shutdown the renderer still has a device");

    // the destructor's way in (at exit): the same listeners, then the shutdown, which returns to the destructor
    fresh();
    *(void **)(R + 0x138) = dev, *(void **)(R + 0x13C) = sc, alive_a = alive_b = NULL, shut = NULL;
    if (call_target(dtor + 0x3B) != shutdown) ((void(__thiscall *)(uint8_t *))call_target(dtor + 0x3B))(R);   // never the game's own shutdown on a made-up renderer
    CHECK(!strcmp(order, "abs") && alive_a == dev && alive_b == dev && shut == R, "destructor: ran as \"%s\", device seen %p %p, shutdown got %p", order,
          (void *)alive_a, (void *)alive_b, (void *)shut);
    DestroyWindow(w);
    return t_done("gfx");
}
