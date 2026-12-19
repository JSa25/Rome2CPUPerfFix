// Main menu: "Engine Fix <version>" / "by JGdaCaesar" in the top right while the game's front end (its menus) is up.
// The panel (fgpanel.c, g_fgp_menu_label) draws it, in Rome II's place and wording, on the frames on which this file says
// the menus are up.
//
// In the game: the front end keeps a pointer to its one object (Attila's UIDLL::FRONT_END_UI::s_ui; Rome II's code is
// the same shape). Its constructor stores it and its destructor sets it to 0; nothing else in the game writes it. The
// pointer's address is taken from the main menu's own code (its OnCreate), which loads it right after it looks up the
// "version_number" box to reach the game's version text. Nothing in the game is changed.
//@ menuver_s_ui 0x106E3F9 0x36   push "version_number"; call; push 1; lea; push; push; call; mov ecx,[s_ui] at +0x17; mov esi,eax; lea; mov ecx,[ecx+168h]; mov ecx,[ecx+38h]; add ecx,48h; push; push; call
#include "base.h"
#include "menuver.sites.h"
#include "version.h"

extern int (*g_fgp_menu_label)(void);   // fgpanel.c: asked on every frame, 1 while the menus are up
static void *const volatile *g_s_ui;

static int menus_up(void) { return *g_s_ui != NULL; }

int menuver_install(void) {
    uint8_t *at = site(&S_menuver_s_ui);
    if (!at) return say("main menu label: the game's main menu code differs from the known game versions - left out"), 0;
    memcpy(&g_s_ui, at + 0x19, 4);
    g_fgp_menu_label = menus_up;
    say("main menu: \"Engine Fix " MOD_VERSION_STR "\" in the top right while the menus are up");
    return 1;
}
