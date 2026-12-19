// ---- ATTILA_PICKER_TEST (tests only): a script of steps run in the window, so every state can be checked without anyone
// clicking, on the exe that ships. ATTILA_PICKER_TEST=@file reads the steps from a file, one per line; otherwise they are
// separated by ';'. Positions are in 100%-screen units from the client area's corner.
//   size:WxH  at:x,y (screen pixels)  click:x,y  drag:x,y,dy  key:[ctrl+|shift+|alt+]name
//   type:text  search:text  act:id,arg (the W_ list)  menu:preset|import|export|theme|log  mode:0|1  preset:name
//   samelist:0|1  import:file  go:0|1|2 (Play / 64-bit Attila's own window / CA's launcher)  wait:ms  shot:file.png
//   dump:file.txt  quit
// ATTILA_PICKER_FAKE_STEAM="id:state:done:total,..." (work.inc) stands in for Steam.
static DWORD g_open_ms;   // from the start of the program to the window's first drawing

static void shot(const char *path) {
    RECT r;
    UpdateWindow(g_win);
    GetWindowRect(g_win, &r);
    HDC sdc = GetDC(NULL), dc = CreateCompatibleDC(sdc);
    HBITMAP b = CreateCompatibleBitmap(sdc, r.right - r.left, r.bottom - r.top), o = SelectObject(dc, b);
    PrintWindow(g_win, dc, 2 /* PW_RENDERFULLCONTENT */);
    SelectObject(dc, o);
    GpBitmap *img = NULL;
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    if (!GdipCreateBitmapFromHBITMAP(b, NULL, &img)) { GdipSaveImageToFile(img, W(path), &png, NULL); GdipDisposeImage(img); }
    DeleteObject(b);
    DeleteDC(dc);
    ReleaseDC(NULL, sdc);
}
static void dump(const char *path) {   // what is on screen, for the checks
    Buf b = {0};
    List l = {0};
    char code[10];
    ticked(&l);
    list_code(&l, code);
    int inst64 = 0;
#if HAS64
    inst64 = g_inst64;
#endif
    put(&b, "overlay %d\nmode %d\nask %d\ncode %s\nhave64 %d\ninst64 %d\n", (g_menu.owner || g_sheet) ? g_overlay_from : -1, g_mode, g_sheet == SH_ASK ? g_ask : -1, code, g_have64, inst64);
    AcquireSRWLockShared(&g_ws_lock);
    for (int i = 0; i < g_ws_n; i++) if (g_ws_items[i].watch) put(&b, "ws %llu asked=%d state=%u\n", g_ws_items[i].id, g_ws_items[i].asked, g_ws_items[i].state);
    ReleaseSRWLockShared(&g_ws_lock);
    put(&b, "dpi %d\nopen_ms %lu\nscale %.2f\nclient %d %d\ntheme %s\npreset %s\nsteam %ld\nfilter %d\nsel %d\nsheet %d\nmenu %d\n", g_dpi, g_open_ms, g_scale, g_w, g_h,
        g_theme_keys[g_theme], g_preset, g_steam, g_filter, g_sel, g_sheet, g_menu.owner);
    put(&b, "settings size=%d sharp=%d shadow=%d fps=%d gfx=%d perf=%d up=%d dx11_note=%d crashed=%d\n", g_set_size, g_set_sharp, g_set_shadow, g_set_fps, g_set_gfx, g_perf, g_up, g_dx11_note, g_crashed);
    for (int i = 0; i < g_nmods; i++)
        put(&b, "mod %d on=%d missing=%d ws=%llu under=%d by=%d over=%d of=%d thumb=%d %s\n", i, g_mods[i].on, g_mods[i].missing, g_mods[i].ws, g_mods[i].under_n, g_mods[i].under_by,
            g_mods[i].over_n, g_mods[i].over_of, g_mods[i].thumb_state, g_mods[i].name);
    for (int i = 0; i < g_nmods; i++) if (g_mods[i].title[0]) put(&b, "title %d %s\n", i, g_mods[i].title);
    for (int i = 0; i < g_nhits; i++)
        put(&b, "hit %d %d %d %ld %ld %ld %ld %s\n", g_hits[i].id, g_hits[i].arg, g_hits[i].focus, g_hits[i].r.left, g_hits[i].r.top, g_hits[i].r.right, g_hits[i].r.bottom, g_hits[i].tip ? g_hits[i].tip : "");
    put(&b, "toast %s\n", g_toast);
    for (int a = 0; a < N_ADDONS; a++) { WsView v = ws_view(g_addon_ws[a]); put(&b, "addon %llu known=%d subscribed=%d installed=%d disk=%d\n", g_addon_ws[a], v.known, v.subscribed, v.installed, g_addon_disk[a]); }
    file_write(path, b.p, b.n);
    free(b.p);
    free(l.e);
}
static int vk_of(const char *s) {
    static const struct { const char *n; int vk; } k[] = {{"up", VK_UP}, {"down", VK_DOWN}, {"space", VK_SPACE}, {"enter", VK_RETURN}, {"esc", VK_ESCAPE}, {"tab", VK_TAB},
                                                           {"home", VK_HOME}, {"end", VK_END}, {"pgup", VK_PRIOR}, {"pgdn", VK_NEXT}};
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) if (!_stricmp(s, k[i].n)) return k[i].vk;
    return strlen(s) == 1 ? toupper((unsigned char)s[0]) : 0;
}
static void test_step(void) {
    static char *script, *at;
    static const char *const menus[] = {"preset", "import", "export", "theme", "log"};
    static const int menu_ids[] = {W_PRESET, W_IMPORT, W_EXPORT, W_THEME, W_LOG};
    char t[PATHN], *cmd, *a;
    KillTimer(g_win, T_SCRIPT);
    if (!script) {
        if (!env("ATTILA_PICKER_TEST", t, sizeof t)) return;
        script = t[0] == '@' ? file_read(t + 1, 4 << 20, NULL) : _strdup(t);
        for (char *c = script; c && *c && t[0] != '@'; c++) if (*c == ';') *c = '\n';
        if (!(at = script)) return;
    }
    while ((cmd = next_line(&at))) {
        int x = 0, y = 0, n = 0;
        if ((a = strchr(cmd, ':'))) *a++ = 0; else a = "";
        cmd = trim(cmd);
        if (sscanf(a, "%d,%d", &x, &y) == 2) { x = S((float)x); y = S((float)y); }
        if (!strcmp(cmd, "size") && sscanf(a, "%dx%d", &x, &y) == 2) {   // all of it on one screen, or the picture has holes
            MONITORINFO mi = {sizeof mi};
            RECT w = {0, 0, S((float)x), S((float)y)};
            adjust_rect(&w);
            GetMonitorInfoW(MonitorFromWindow(g_win, MONITOR_DEFAULTTONEAREST), &mi);
            SetWindowPos(g_win, NULL, mi.rcWork.left, mi.rcWork.top, w.right - w.left, w.bottom - w.top, SWP_NOZORDER | SWP_NOACTIVATE);
        } else if (!strcmp(cmd, "at") && sscanf(a, "%d,%d", &x, &y) == 2) SetWindowPos(g_win, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);   // another monitor
        else if (!strcmp(cmd, "click")) { UpdateWindow(g_win); mouse_move(x, y, 0); mouse_down(x, y, 0); mouse_up(x, y); }
        else if (!strcmp(cmd, "drag") && sscanf(a, "%*d,%*d,%d", &n) == 1) {   // drag:x,y,dy (dy in 100% units)
            UpdateWindow(g_win);
            mouse_move(x, y, 0);
            mouse_down(x, y, 0);
            for (int k = 1; k <= 8; k++) { mouse_move(x, y + S((float)n) * k / 8, MK_LBUTTON); UpdateWindow(g_win); }
            mouse_up(x, y + S((float)n));
        } else if (!strcmp(cmd, "key")) {
            for (g_fake_mods = 0;; a = strchr(a, '+') + 1) {
                if (!_strnicmp(a, "ctrl+", 5)) g_fake_mods |= 1; else if (!_strnicmp(a, "shift+", 6)) g_fake_mods |= 2; else if (!_strnicmp(a, "alt+", 4)) g_fake_mods |= 4; else break;
            }
            HWND f = GetFocus();
            g_kbd = g_kbd || vk_of(a) == VK_TAB;
            if (f == g_search || f == g_name_edit) SendMessageW(f, WM_KEYDOWN, (WPARAM)vk_of(a), 0); else key_down(vk_of(a));
            g_fake_mods = 0;
        } else if (!strcmp(cmd, "type")) { for (const wchar_t *w = W(a); *w; w++) SendMessageW(GetFocus() == g_name_edit ? g_name_edit : g_search, WM_CHAR, *w, 0); }
        else if (!strcmp(cmd, "search")) SetWindowTextW(g_search, W(a));
        else if (!strcmp(cmd, "act") && sscanf(a, "%d,%d", &x, &y) == 2) { UpdateWindow(g_win); activate(x, y); if (!IsWindow(g_win)) return; }   // presses that control
        else if (!strcmp(cmd, "menu")) { UpdateWindow(g_win); for (int i = 0; i < 5; i++) if (!_stricmp(a, menus[i])) activate(menu_ids[i], 0); }
        else if (!strcmp(cmd, "mode")) host_switch_mode(atoi(a));
        else if (!strcmp(cmd, "preset")) switch_preset(a);   // as picked in the Preset menu
        else if (!strcmp(cmd, "samelist")) host_same_list(atoi(a));
        else if (!strcmp(cmd, "import")) open_import(file_read(a, 4 << 20, NULL), "From a test file");
        else if (!strcmp(cmd, "go")) { host_play(atoi(a)); return; }
        else if (!strcmp(cmd, "wait")) { SetTimer(g_win, T_SCRIPT, (UINT)atoi(a), NULL); redraw(); return; }
        else if (!strcmp(cmd, "shot")) { redraw(); shot(a); }
        else if (!strcmp(cmd, "dump")) { redraw(); UpdateWindow(g_win); dump(a); }
        else if (!strcmp(cmd, "quit")) { DestroyWindow(g_win); return; }
        redraw();
        UpdateWindow(g_win);
    }
}
