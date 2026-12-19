// The game's renderer for the D3D parts (see gfx.h).
//
// In the game (the same code in all three builds; notes/gfx.md):
// - One global holds the renderer object; the game puts one of three renderer classes there, and only the D3D11 one (told
//   by its function table) has these fields: ID3D11Device +138h, the game's IDXGISwapChain +13Ch, the context object at
//   +1D0h (D3D's context at its +8), the game window +1BB8h. They are 0 before the first device and after the
//   renderer's shutdown; every size or mode change is a shutdown and a new device.
// - The renderer's present method and the context object's four draw methods are referenced from their function
//   tables only (no direct call, jump or other pointer in the whole .text), so an entry of those tables carries every
//   call. The tables' addresses are taken from the renderer's constructor, which stores both.
// - The renderer's shutdown is entered through a 5-byte thunk (jmp shutdown), which is what the table holds, and by
//   one direct call in the renderer's destructor.
//@ gfx_e_present 0x1458E90 0x194   the engine's present: mov ecx,[the renderer global] at +0xA7; call [eax+134h] at +0x13B
//@ gfx_r_table   0x1485EF8 0x2D    the renderer's constructor: mov dword ptr [ebx], <its function table> at +0x9
//@ gfx_c_table   0x1486218 0x49    the same, further on: lea esi,[ebx+1D0h], mov dword ptr [esi], <the context object's table> at +0x40, mov [esi+4],ebx
//@ gfx_r_present 0x149CCA0 0x21F   the renderer's present (table +134h): Present of this+140h at +0x160, of this+13Ch at +0x187
//@ gfx_r_gone    0x1496C90 0x50    the thunk jmp shutdown (table +78h and +8Ch), the padding and the helper behind it
//@ gfx_r_dtor    0x1487B80 0x40    the renderer's destructor: mov dword ptr [esi], <its function table> at +0xA; call shutdown at +0x3B
//@ gfx_c_draw    0x1489560 0x7A    the context object's draw methods (table +84h .. +90h), each: D3D's call on [this+8], then inc [this+1260h]
//@ gfx_c_drawi   0x1489740 0x7E
//@ gfx_c_drawii  0x1489930 0x89
//@ gfx_c_drawn   0x1489BF0 0x7E
#include "gfx.h"
#include "gfx.sites.h"

static uint8_t **g_renderer;         // the game's global
static void **g_rtable;              // the D3D11 renderer's function table
static void **g_slot[GFX_METHODS];   // each method's entry in its table
static uint8_t *g_fn[GFX_METHODS];   // the game's own methods
static void (*g_gone[8])(void);
void *g_gfx_shutdown;                // the game's shutdown (not static: the stub's assembly names it)

uint8_t *gfx_renderer(void) {
    uint8_t *r = g_renderer ? *g_renderer : NULL;
    return r && *(void ***)r == g_rtable && *(void **)(r + 0x138) ? r : NULL;
}
uint8_t *gfx_ctx(void) {
    uint8_t *r = gfx_renderer();
    return r ? r + 0x1D0 : NULL;
}
ID3D11Device *gfx_device(void) {
    uint8_t *r = gfx_renderer();
    return r ? *(ID3D11Device **)(r + 0x138) : NULL;
}
ID3D11DeviceContext *gfx_context(void) {
    uint8_t *r = gfx_renderer();
    if (!r) return NULL;
    ID3D11DeviceContext *c = *(ID3D11DeviceContext **)(r + 0x1D0 + 8);
    // still empty when the game makes its swap chain (Attila 7.7 crashed there): D3D's own, the same object
    if (!c) ID3D11Device_GetImmediateContext(*(ID3D11Device **)(r + 0x138), &c), ID3D11DeviceContext_Release(c);
    return c;
}
IDXGISwapChain *gfx_swapchain(void) {
    uint8_t *r = gfx_renderer();
    return r ? *(IDXGISwapChain **)(r + 0x13C) : NULL;
}
HWND gfx_window(void) {
    uint8_t *r = gfx_renderer();
    return r ? *(HWND *)(r + 0x1BB8) : NULL;
}

uint8_t *gfx_method(enum gfx_method m) { return g_fn[m]; }

void *gfx_wrap(enum gfx_method m, const void *wrapper) {
    if (!g_slot[m]) return NULL;
    void *next = *g_slot[m];
    poke(g_slot[m], &wrapper, sizeof wrapper);
    return next;
}

int gfx_on_device_gone(void (*f)(void)) {
    for (int i = 0; g_gfx_shutdown && i < 8; i++)
        if (!g_gone[i]) return g_gone[i] = f, 1;
    return 0;
}
__attribute__((used)) static void gone(void) {
    for (int i = 0; i < 8 && g_gone[i]; i++) g_gone[i]();
}
// In place of the thunk's jump and the destructor's call: the listeners first (every register and flag kept: ecx is the
// renderer), then the game's shutdown (which returns to the destructor when it was called from there).
__attribute__((naked)) static void gone_stub(void) {
    __asm__("pushal\n pushfl\n call _gone\n popfl\n popal\n jmp *_g_gfx_shutdown\n");
}

int gfx_install(void) {
    static struct site *const fn[GFX_METHODS] = {&S_gfx_r_present, &S_gfx_c_draw, &S_gfx_c_drawi, &S_gfx_c_drawii, &S_gfx_c_drawn};
    static const uint16_t slot[GFX_METHODS] = {0x134, 0x84, 0x88, 0x8C, 0x90};
    uint8_t *present = site(&S_gfx_e_present), *rt = site(&S_gfx_r_table), *ct = site(&S_gfx_c_table), *thunk = site(&S_gfx_r_gone),
            *dtor = site(&S_gfx_r_dtor), *f[GFX_METHODS];
    for (int i = 0; i < GFX_METHODS; i++)
        if (!(f[i] = site(fn[i]))) present = NULL;   // every site is asked: each that differs gets its log line
    if (!present || !rt || !ct || !thunk || !dtor) return 0;
    void **rtable = *(void ***)(rt + 0xB), **ctable = *(void ***)(ct + 0x42);
    for (int i = 0; i < GFX_METHODS; i++)
        if ((i ? ctable : rtable)[slot[i] / 4] != f[i]) return say("the renderer's function tables are not the known ones - the D3D parts stay off"), 0;
    if (rtable[0x78 / 4] != thunk || rtable[0x8C / 4] != thunk || *(void ***)(dtor + 0xC) != rtable || call_target(dtor + 0x3B) != call_target(thunk))
        return say("the renderer's shutdown is not where it is known to be - the D3D parts stay off"), 0;
    for (int i = 0; i < GFX_METHODS; i++) g_slot[i] = &(i ? ctable : rtable)[slot[i] / 4], g_fn[i] = f[i];
    g_rtable = rtable;
    g_renderer = *(uint8_t ***)(present + 0xA9);
    g_gfx_shutdown = call_target(thunk);   // a jmp rel32 has its target where a call has it
    jump(thunk, gone_stub, 5);
    call_to(dtor + 0x3B, gone_stub);
    return 1;
}
