// menuver.c on the real game DLL: the pointer it found is the one the game's front end writes. The game has exactly one
// instruction that stores it (in the front end's constructor: mov [s_ui], ebp) and one that clears it (in its
// destructor: mov dword [s_ui], 0); both are run here, as the loader relocated them, and the panel's question "are the
// menus up?" must follow them. Nothing in the game is changed.
// usage: menuver_test <empire.retail.dll>
#include "t.h"
#include "../src/menuver.sites.h"

int menuver_install(void);
int (*g_fgp_menu_label)(void);   // fgpanel.c in the DLL

// the one place in the game's code where these bytes stand, or NULL
static uint8_t *only(const uint8_t *bytes, unsigned n) {
    const IMAGE_NT_HEADERS32 *nt = (const void *)(g_game + ((const IMAGE_DOS_HEADER *)g_game)->e_lfanew);
    const IMAGE_SECTION_HEADER *text = IMAGE_FIRST_SECTION(nt);   // .text is the first section in all three builds
    uint8_t *found = NULL;
    int count = 0;
    for (uint8_t *p = g_game + text->VirtualAddress, *end = p + text->Misc.VirtualSize - n; p < end; p++)
        if (*p == bytes[0] && !memcmp(p, bytes, n)) found = p, count++;
    return count == 1 ? found : NULL;
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *at = site(&S_menuver_s_ui);
    CHECK(at != NULL, "the main menu's code is not the known one");
    if (t_failed) return t_done("menuver");
    static uint8_t before[0x36];
    memcpy(before, at, sizeof before);
    CHECK(menuver_install() == 1 && g_fgp_menu_label != NULL, "menuver_install");
    CHECK(memcmp(before, at, sizeof before) == 0, "the game's code was changed");
    if (t_failed) return t_done("menuver");

    // the game's store and clear of the pointer whose address the main menu's code holds
    uint8_t store[6] = {0x89, 0x2D}, clear[10] = {0xC7, 0x05}, *in_ctor, *in_dtor;
    memcpy(store + 2, at + 0x19, 4), memcpy(clear + 2, at + 0x19, 4);
    CHECK((in_ctor = only(store, 6)) != NULL, "the game does not store the front end's pointer in exactly one place");
    CHECK((in_dtor = only(clear, 10)) != NULL, "the game does not clear the front end's pointer in exactly one place");
    if (t_failed) return t_done("menuver");
    // Steam and GOG: +0x364 into the constructor (+0x1077A40) and +0xA2 into the destructor (+0x1079FD0); beta: the same
    // distances into +0x1052E60 and +0x10553E0
    static const int want[NBUILDS][2] = {{0x1077DA4, 0x107A072}, {0x10531C4, 0x1055482}, {0x1077DA4, 0x107A072}};
    CHECK(in_ctor - g_game == want[g_build][0] && in_dtor - g_game == want[g_build][1], "the store (+0x%X) and the clear (+0x%X) are not in the front end's constructor and destructor",
          (unsigned)(in_ctor - g_game), (unsigned)(in_dtor - g_game));

    uint8_t code[24] = {0x55, 0x8B, 0x6C, 0x24, 0x08};   // push ebp; mov ebp,[esp+8]; the game's store; pop ebp; ret
    memcpy(code + 5, in_ctor, 6);
    code[11] = 0x5D, code[12] = 0xC3;
    void(__cdecl *game_store)(void *front_end) = stub(code, 13);
    memcpy(code, in_dtor, 10);   // the game's clear; ret
    code[10] = 0xC3;
    void(__cdecl *game_clear)(void) = stub(code, 11);

    CHECK(g_fgp_menu_label() == 0, "menus up before the game made its front end");
    for (int round = 0; round < 3; round++) {
        game_store(&round);
        CHECK(g_fgp_menu_label() == 1, "round %d: the front end exists, the label is not shown", round);
        game_clear();
        CHECK(g_fgp_menu_label() == 0, "round %d: the front end is gone, the label is still shown", round);
    }
    return t_done("menuver");
}
