// ---- The window: what clicks and keys do, what Play saves, results from the background threads, and the window itself.

static const Hit *find_hit(int id, int arg) {
    for (int i = g_nhits - 1; i >= 0; i--) if (g_hits[i].id == id && g_hits[i].arg == arg) return &g_hits[i];
    return NULL;
}
static const Hit *hit_test(POINT p) {   // the topmost thing at a point; under an open menu or question, only theirs
    for (int i = g_nhits - 1; i >= ((g_menu.owner || g_sheet) ? g_overlay_from : 0); i--)
        if (g_hits[i].id != W_TIP && PtInRect(&g_hits[i].r, p)) return &g_hits[i];
    return NULL;
}
static void redraw(void) { InvalidateRect(g_win, NULL, FALSE); }

static void set_theme(int t) {   // also the title bar: dark mode on Windows 10, the theme's colours on Windows 11
    g_theme = t < 0 || t >= N_THEMES ? TH_DARK : t;
    BOOL dark = PAL->dark;
    COLORREF cap = cref(PAL->bg), txt = cref(PAL->dim);
    if (g_field_brush) DeleteObject(g_field_brush);
    g_field_brush = CreateSolidBrush(cref(PAL->field));
    DwmSetWindowAttribute(g_win, 20, &dark, sizeof dark);   // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(g_win, 35, &cap, sizeof cap);     // DWMWA_CAPTION_COLOR
    DwmSetWindowAttribute(g_win, 36, &txt, sizeof txt);     // DWMWA_TEXT_COLOR
    InvalidateRect(g_search, NULL, TRUE);
    redraw();
}

// ---- the list
static void select_mod(int i, int scroll) {
    g_sel = i;
    if (scroll && i >= 0) ensure_visible(i);
    redraw();
}
static void tick(int i) {   // the tick box of row i; the selection stays with its mod
    if (i < 0 || i >= g_nmods) return;
    char keep[160] = "";
    if (g_sel >= 0 && g_sel < g_nmods && g_sel != i) strcpy(keep, g_mods[g_sel].name);
    int to = set_tick(i, !g_mods[i].on);
    Mod *k = keep[0] ? find_mod(keep) : NULL;
    g_sel = keep[0] ? (k ? (int)(k - g_mods) : -1) : to;
    changed();
}
static void move_sel(int by) {
    int to = g_sel + by;
    if (g_sel < 0 || !g_mods[g_sel].on || g_mods[g_sel].always || !reorder_ok() || to < always_count() || to >= ticked_count()) return;
    move_row(g_sel, to);
    g_sel = to;
    changed();
    ensure_visible(g_sel);
}
static void list_changed(const char *said) {   // a whole new list is in use: from the top, with a way back
    g_sel = g_nmods ? 0 : -1;
    g_scroll = 0;
    changed();
    ui_toast(0, said);
    g_toast_undo = 1;
}
static void set_all(int on) {
    undo_keep();
    for (int i = g_nmods - 1; i >= 0; i--) if (!on && g_mods[i].missing) drop_row(i); else g_mods[i].on = on || g_mods[i].always;
    sort_rest();
    for (int i = 0, t = always_count(); on && i < g_undo.n; i++) {   // the newly ticked ones after the old load order, A to Z
        Mod *m = find_mod(g_undo.e[i].name);
        if (m) move_row((int)(m - g_mods), t++);
    }
    list_changed(on ? "Every mod is ticked." : "Every mod is unticked: the game starts without mods.");
}
static void do_undo(void) {
    if (!g_undo_ok) { ui_toast(1, "Nothing to undo."); return; }
    List now = {0};
    char preset[64];
    ticked(&now);
    strcpy(preset, g_preset);
    apply_list(&g_undo);
    preset_use(g_undo_preset);
    list_copy(&g_undo, &now);   // undo again = redo
    strcpy(g_undo_preset, preset);
    free(now.e);
    list_changed("Back to the list before. Ctrl+Z again goes forward.");
}
static void switch_preset(const char *name) {
    List l = {0};
    if (!preset_read(name, &l)) { ui_toast(2, "Could not read that preset."); return; }
    undo_keep();
    int miss = apply_list(&l);
    preset_use(name);
    list_changed(preset_builtin(name) ? "\"No mods\" in use: every mod is unticked, the game starts without mods." :
                 miss ? pool("Preset \"%s\" in use: %d mod%s, %d of them not on this PC.", name, l.n, plural(l.n), miss) : pool("Preset \"%s\" in use: %d mod%s.", name, l.n, plural(l.n)));
    free(l.e);
}

static void subscribe(u64 ws) {
    if (!ws) return;
    g_last_asked = ws;
    ws_mark(ws, WS_SUBSCRIBE);
    redraw();
}
static void subscribe_missing(const List *l) {
    int k = 0;
    for (int i = 0; i < l->n; i++) {
        Mod *m = find_mod(l->e[i].name);
        if ((!m || m->missing) && l->e[i].ws && !ws_view(l->e[i].ws).subscribed) { subscribe(l->e[i].ws); k++; }
    }
    if (k) ui_toast(1, k == 1 ? "Steam is downloading 1 mod. It is ticked in its place when it arrives." : "Steam is downloading the mods. Each is ticked in its place when it arrives.");
}

// ---- presets by name, import, export
static void sheet_close(void) { g_sheet = SH_NONE; SetFocus(g_win); redraw(); }
static void name_sheet(int for_import) {
    g_sheet = SH_NAME;
    g_name_for = for_import;
    g_name_err[0] = 0;
    g_name_overwrite = 0;
    SetWindowTextW(g_name_edit, L"");
    redraw();
    UpdateWindow(g_win);   // places the edit box
    SetFocus(g_name_edit);
}
static void name_save(void) {
    wchar_t w[128];
    char name[384];
    GetWindowTextW(g_name_edit, w, 128);
    char *n = trim(U(w, name, sizeof name));
    const char *err = !n[0] ? "Type a name first." : !preset_name_ok(n) ? "That name cannot be a file name. Use letters, numbers, spaces and - _ ( ) , . ' & + !" :
                      preset_builtin(n) ? "\"No mods\" is the built-in preset and cannot be changed. Type another name." : NULL;
    if (!err && !g_name_overwrite && exists(preset_path(n))) {
        g_name_overwrite = 1;
        err = pool("There is a preset called \"%s\" already. Press Replace it to save over it, or type another name.", n);
    } else g_name_overwrite = g_name_overwrite && !err;
    if (!err) {
        if (g_name_for) { undo_keep(); apply_list(&g_imp); subscribe_missing(&g_imp); }
        if (!preset_write(n)) err = "Could not save it (is the " TITLE " folder read-only?).";
    }
    if (err) { snprintf(g_name_err, sizeof g_name_err, "%s", err); redraw(); return; }
    sheet_close();
    g_sel = g_nmods ? 0 : -1;
    changed();
    ui_toast(0, pool("Saved as preset \"%s\".", n));
    g_toast_undo = g_name_for;
}
static void menu_close(void);
static void open_import(char *text, const char *from) {   // frees text
    list_parse(text, &g_imp, g_imp_code);
    free(text);
    if (!g_imp.n) { ui_toast(2, pool("No mod list found in %s. A list has one line per mod: the pack's name and its Workshop link.", from)); return; }
    snprintf(g_imp_from, sizeof g_imp_from, "%s", from);
    for (int i = 0; i < g_imp.n; i++) ws_mark(g_imp.e[i].ws, WS_WATCH | WS_TITLE);   // Steam's state and the mods' names, for the box
    g_sheet = SH_IMPORT;
    g_sheet_scroll = 0;
    menu_close();
    SetFocus(g_win);
}
static void import_use(void) {
    undo_keep();
    int miss = apply_list(&g_imp);
    g_preset[0] = 0;
    g_sheet = SH_NONE;
    list_changed(miss ? pool("The imported list is in use: %d mods, %d of them not on this PC yet.", g_imp.n, miss) : pool("The imported list is in use: %d mods.", g_imp.n));
    subscribe_missing(&g_imp);   // the missing ones from the Workshop: Steam downloads them, each is ticked when it arrives
}
static int file_dialog(int save, char *out, int size) {   // 1 = a file was chosen. Windows' file box is loaded when first asked for
    static BOOL (WINAPI *fn[2])(OPENFILENAMEW *);
    HMODULE d = fn[0] ? NULL : LoadLibraryW(L"comdlg32.dll");
    if (d) { fn[0] = (void *)GetProcAddress(d, "GetOpenFileNameW"); fn[1] = (void *)GetProcAddress(d, "GetSaveFileNameW"); }
    wchar_t file[MAX_PATH] = L"";
    if (save) wcscpy(file, L"" GAME_SHORT " mod list.txt");
    OPENFILENAMEW o = {.lStructSize = sizeof o, .hwndOwner = g_win, .lpstrFilter = L"Mod lists (*.txt)\0*.txt\0All files\0*.*\0", .lpstrFile = file, .nMaxFile = MAX_PATH,
                       .lpstrDefExt = L"txt", .Flags = OFN_NOCHANGEDIR | OFN_EXPLORER | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST)};
    return fn[save] && fn[save](&o) && U(file, out, size)[0];
}
static void export_list(int how) {   // 0 clipboard, 1 file, 2 the code only
    List l = {0};
    char code[10], path[PATHN];
    ticked(&l);
    list_code(&l, code);
    char *t = list_format(&l);
    if (how == 2) { copy_text(code); ui_toast(0, pool("List code %s copied.", code)); }
    else if (t && how == 0) { copy_text(t); ui_toast(0, pool("The list of %d mod%s is copied. Paste it (Ctrl+V) for your friends: they press Import.", l.n, plural(l.n))); }
    else if (t && file_dialog(1, path, sizeof path)) { int ok = file_write(path, t, strlen(t)); ui_toast(ok ? 0 : 2, ok ? "The list is saved to the file." : "Could not write that file."); }
    free(t);
    free(l.e);
}

// ---- the two versions, their settings, and what Play saves
static void host_read_settings(void) {   // what the window shows for the version in use
    char v[64];
    for (int a = 0; a < N_ADDONS; a++) g_addon_disk[a] = addon_on_disk(a);
    g_perf = exists(P("%s\\dinput8.dll", g_game));   // off = dinput8.dll.off
    g_up = addon_upscale_on();
    g_dx11_note = 0;
    if (g_mode) {
        // 64-bit Attila's safety net, which only its own window runs (its picker.c settings_dx11_failed_last_time): a
        // DirectX 11 start that never reached a running game left dx11_starting.txt; from then on this PC uses OpenGL
        if (DeleteFileW(W(P("%s\\attila64\\dx11_starting.txt", g_game)))) { ini_put(g_sol_ini, "graphics", "opengl_fallback"); lg("64-bit: DirectX 11 did not start last time, graphics=opengl_fallback"); }
        int gfx = sol_get("graphics", v, sizeof v);
        g_dx11_note = gfx && !_stricmp(v, "opengl_fallback");
        g_set_gfx = g_gfx_was = g_dx11_note || (gfx && !_stricmp(v, "opengl_chosen"));
        g_set_size = SIZE_AUTO;
        if (sol_get("interface_size", v, sizeof v) && atoi(v) > 0) for (int i = 0; i < N_SIZES; i++) if (g_sizes[i].percent == atoi(v)) g_set_size = i;
        g_set_sharp = sol_get("texture_sharpness", v, sizeof v) && v[0] >= '0' && v[0] <= '4' && !v[1] ? v[0] - '0' + 1 : 0;
        g_set_shadow = sol_get("shadow_refresh", v, sizeof v) && v[0] >= '1' && v[0] <= '4' && !v[1] ? v[0] - '1' : 0;
        g_set_fps = sol_flag("show_fps", 0);
        g_perf = sol_flag("perf_fix", 1);   // off: perffix64.dll waits in attila64\plugins_off (plugin64_place)
        if (sol_get("upscaling", v, sizeof v)) g_up = v[0] != '0';
    } else if (HAS64 && !exists(P("%s\\FrameBridge\\helper64.exe", g_game)) && exists(P("%s\\attila64\\unticked\\FrameBridge\\helper64.exe", g_game)))
        g_up = 0;   // unticked in 64-bit Attila: its loader moved the add-on out of the game folder (its plugins.inc)
    if (!g_addon_disk[AD_UPSCALE]) g_up = 0;
    g_crashed = last_game_crashed();
    g_crash_closed = 0;
}
static void host_switch_mode(int m) {
#ifdef ROME2
    if (m && !g_r64) { ui_toast(1, "64-bit Rome 2 (Sol Invictus) is not installed on this PC."); return; }
    g_play64 = m;   // the 32-bit / 64-bit switch: what Play starts
    settings_put("play64", g_play64 ? "1" : "0");
    return;
#endif
    if (m == g_mode) return;
    if (m && !g_have64) { ask_open(ASK_64); return; }   // not installed: offer to subscribe and install it
    set_mode(m);
    host_read_settings();
    g_io.want_version = 1;   // the engine fix's version for this version of the game
    SetEvent(g_io.wake);
    g_sel = g_nmods ? 0 : -1;
    g_scroll = g_filter = 0;
    changed();
    if (m && !g_sol_ok) ui_toast(1, "This 64-bit Attila is newer than this launcher knows: Play opens its own window, with the ticks made here.");
}
static void host_same_list(int on) {
    g_same_list = on;
    settings_put("same_list", on ? "1" : "0");
    strcpy(g_preset_of[!g_mode], g_preset);   // and this one's preset (both ways: both start from it)
    if (on) ticked(&g_snap[!g_mode]);   // the other version takes this one's list now
    ui_toast(0, on ? "One mod list for 32-bit and 64-bit: both start with these mods in this order." : "32-bit and 64-bit keep their own mod lists again (both start from this one).");
}
// Play (go = GO_GAME), CA's launcher (GO_CA) or 64-bit Attila's own window (GO_OWN_WINDOW): everything is saved, the
// window closes, and the start-up code starts it and waits.
static int g_result;
static void host_play(int go) {
    char v[16], on[PATHN], off[PATHN];
    save_list();
    if (g_mode) {   // 64-bit Attila's settings, in the order and form its own window writes them
        snprintf(v, sizeof v, "%d", g_sizes[g_set_size].percent);
        ini_put(g_sol_ini, "interface_size", g_set_size == SIZE_AUTO ? "like1080p" : v);
        snprintf(v, sizeof v, "%d", g_set_sharp - 1);
        ini_put(g_sol_ini, "texture_sharpness", g_set_sharp ? v : "game");
        snprintf(v, sizeof v, "%d", g_set_shadow + 1);
        ini_put(g_sol_ini, "shadow_refresh", v);
        ini_put(g_sol_ini, "show_fps", g_set_fps ? "1" : "0");
        if (g_addon_disk[AD_PERF]) {
            ini_put(g_sol_ini, "perf_fix", g_perf ? "1" : "0");
            plugin64_place();   // off: perffix64.dll out of attila64\plugins (again before the start itself)
            if (g_addon_disk[AD_UPSCALE]) ini_put(g_sol_ini, "upscaling", g_up ? "1" : "0");
        }
        if (g_set_gfx != g_gfx_was) ini_put(g_sol_ini, "graphics", g_set_gfx ? "opengl_chosen" : "dx11");   // only the player's own change
        if (go == GO_GAME && !g_sol_ok) go = GO_OWN_WINDOW;   // a newer 64-bit Attila than tested: its own window, safe
    } else {
        snprintf(on, sizeof on, "%s\\dinput8.dll", g_game);
        snprintf(off, sizeof off, "%s.off", on);
        if (g_perf && !exists(on) && exists(off)) file_move(off, on, 0);
        else if (!g_perf && exists(on)) file_move(on, off, MOVEFILE_REPLACE_EXISTING);
        snprintf(on, sizeof on, "%s\\FrameBridge", g_game);
        snprintf(off, sizeof off, "%s\\attila64\\unticked\\FrameBridge", g_game);
        if (HAS64 && g_up && !exists(on) && exists(off))   // switched on here after 64-bit Attila moved it out: back into the game folder
            lg(file_move(off, on, 0) ? "upscaling add-on on: FrameBridge back from attila64\\unticked" : "upscaling add-on on: FrameBridge could not be moved back from attila64\\unticked");
        if (g_addon_disk[AD_UPSCALE] && exists(on)) ini_put(P("%s\\settings.txt", on), "addon", g_up ? "on" : "off");
    }
    if (HAS64) { settings_put("same_list", g_same_list ? "1" : "0"); settings_put("mode", g_mode ? "64" : "32"); }
    g_go = go;
    g_result = 1;
    DestroyWindow(g_win);
}

// "Game files": the game's own files for the version in use. 32-bit / ROME II: %APPDATA%\The Creative Assembly\<game>;
// 64-bit Attila keeps its own in %USERPROFILE%\attila64_home\.Creative Assembly\Attila (its shim_libc.c). 0 = the
// preferences file (opens in the player's editor for .txt), 1 = the scripts folder, 2 = the save folder.
static void game_files(int which) {
    static const char *const sub[3] = {"scripts\\preferences.script.txt", "scripts", "save_games"};
    static const char *const none[3] = {"There is no preferences file yet: the game writes it the first time it runs.",
                                        "There is no scripts folder yet: the game makes it the first time it runs.", "There are no saves yet for this version of the game."};
    char base[PATHN], p[PATHN];
    snprintf(p, sizeof p, g_mode ? "%s\\attila64_home\\.Creative Assembly\\Attila\\%s" : "%s\\" APPDATA_FOLDER "\\%s", env(g_mode ? "USERPROFILE" : "APPDATA", base, sizeof base) ? base : "?", sub[which]);
    if (exists(p)) open_with_explorer(P("\"%s\"", p));
    else ui_toast(1, none[which]);
}
static void show_last_log(int copy) {   // the Log menu and the notes' buttons
    char *text = last_log_text();
    if (!text) ui_toast(1, "There is no log yet. One is written each time the game runs.");
    else if (copy) { copy_text(text); ui_toast(0, "The log of the last game is copied: paste it (Ctrl+V) where you report the problem."); }
    else open_with_explorer(P("/select,\"%s\"", last_log_path()));
    free(text);
}

#if HAS64
// ---- 64-bit Attila not installed: subscribe to it (Sol Invictus's Workshop item) and run its own installer, which copies
// its files into attila64 and gets Steam's 64-bit game file. Its installer asks on the keyboard (its installer.c); the
// answers are given from a file (cmd's <): "1" (update) when an attila64 folder is there already, then "n" to its
// question about Steam's Play button, which keeps opening this program. Everything else shows in the installer's own
// window (Steam's console download of the game file needs the player).
static int g_inst64;   // 1 = waiting for Steam's download of 64-bit Attila, 2 = its installer is running
static int sol_installer(char *out, size_t n) {   // its installer in its Workshop item (Install*.exe); 1 = there
    WIN32_FIND_DATAW f;
    char name[480];
    HANDLE h = FindFirstFileW(W(P("%s/%llu/Install*.exe", g_ws, SOL_ITEM)), &f);
    if (h == INVALID_HANDLE_VALUE) return 0;
    FindClose(h);
    snprintf(out, n, "%s/%llu/%s", g_ws, SOL_ITEM, U(f.cFileName, name, sizeof name));
    for (char *c = out; *c; c++) if (*c == '/') *c = '\\';
    return 1;
}
static DWORD WINAPI inst64_thread(void *arg) {
    wchar_t *cmd = arg, cmd_exe[MAX_PATH + 16], dir[MAX_PATH * 2];
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    DWORD code = 3;
    GetSystemDirectoryW(cmd_exe, MAX_PATH);
    wcscat(cmd_exe, L"\\cmd.exe");
    wcscpy(dir, W(P("%s\\%llu", g_ws, SOL_ITEM)));
    for (wchar_t *c = dir; *c; c++) if (*c == L'/') *c = L'\\';
    // its own window, so the player sees it work; the tests' runs get none (Windows Terminal would open it on the
    // person's desktop, whatever desktop the test runs on)
    if (CreateProcessW(cmd_exe, cmd, NULL, NULL, FALSE, env_on("ATTILA_PICKER_TEST") ? CREATE_NO_WINDOW : CREATE_NEW_CONSOLE, NULL, dir, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    lg("64-bit Attila's installer ended (code %lu)", code);
    DeleteFileW(W(P("%s\\installer_answers.txt", g_home)));
    free(cmd);
    PostMessageW(g_win, WM_P_INST64, 0, (LPARAM)code);
    return 0;
}
static void inst64_run(void) {
    char exe[PATHN], answers[PATHN];
    wchar_t *cmd = malloc(sizeof *cmd * 2048);
    g_inst64 = 0;
    if (!sol_installer(exe, sizeof exe)) { ui_toast(2, "64-bit Attila's installer is not in its Workshop folder. Its Workshop page opens in Steam."); open_page(SOL_ITEM); free(cmd); return; }
    snprintf(answers, sizeof answers, "%s\\installer_answers.txt", g_home);
    const char *a = exists(P("%s\\attila64", g_game)) ? "1\r\nn\r\n" : "n\r\n";
    if (cmd && file_write(answers, a, strlen(a))) {
        swprintf(cmd, 2048, L"cmd.exe /d /s /c \"\"%ls\" < \"%ls\"\"", W(exe), W(answers));
        lg("64-bit Attila's installer: %s", exe);
        HANDLE t = CreateThread(NULL, 0, inst64_thread, cmd, 0, NULL);
        if (t) { CloseHandle(t); g_inst64 = 2; ui_toast(1, "64-bit Attila's installer is open in its own window. Follow it there; this launcher switches to 64-bit when it is done."); return; }
    }
    free(cmd);
    ui_toast(2, "Could not start 64-bit Attila's installer.");
}
static void inst64_start(void) {
    char exe[PATHN];
    WsView v = ws_view(SOL_ITEM);
    if (g_inst64) ui_toast(1, "64-bit Attila is on its way: its download or its installer is still running.");
    else if (sol_installer(exe, sizeof exe) && (!v.known || (v.installed && !v.busy))) inst64_run();   // Steam has it already
    else {
        g_inst64 = 1;
        subscribe(SOL_ITEM);
        ui_toast(1, "Steam is downloading 64-bit Attila. Its installer opens by itself when the download is done.");
    }
}
static void inst64_done(int code) {
    g_inst64 = 0;
    have64_check();
    if (!g_have64) {
        ui_toast(2, code ? "64-bit Attila's installer stopped before the end. Press 64-bit to try again."
                         : "64-bit Attila is not in place yet. If its installer asked for administrator rights, finish in that window, then press 64-bit again.");
        return;
    }
    read_list(1, &g_snap[1]);   // its list: the 32-bit one to start with, as 64-bit Attila does
    host_switch_mode(1);
    ui_toast(0, "64-bit Attila is installed. Steam's Play still opens this launcher.");
}
#endif

// ---- the questions. Answer 0 = the first button, 1 = the second, 2 = Cancel / Esc.
static void ask_answer(int kind, int a) {
    sheet_close();
    if (kind == ASK_CA) {   // 0 = this time only (Enter), 1 = from now on
        if (a == 1) {
            if (launcher_choice_put(2, 0)) lg(FIX_INI ": launcher=2 (CA's launcher from now on)");
            else ui_toast(2, "Could not write " FIX_INI ": CA's launcher opens this time only.");
        }
        if (a <= 1) host_play(GO_CA);
    } else if (kind == ASK_BACK && a == 0) {
        int ok = launcher_choice_put(1, 0);
        ui_toast(ok ? 0 : 2, ok ? "Steam's Play opens " TITLE " again (" FIX_INI ": launcher=1)." : "Could not write " FIX_INI ". Set launcher=1 there by hand.");
    }
#if HAS64
    else if (kind == ASK_64 && a == 0) inst64_start();
#endif
}

// ---- menus and buttons
static void set_ui_size(int pct);
static void menu_choose(int i) {
    if (i < 0 || i >= g_menu.n || g_menu.value[i] < -100) return;
    int v = g_menu.value[i], owner = g_menu.owner;
    char path[PATHN];
    menu_close();
    if (owner == M_PRESET) {
        if (v == 1000) name_sheet(0);
        else if (v == 1001) { g_preset[0] = 0; ui_toast(0, "No preset in use. The ticks stay as they are."); }
        else if (v == 1002) host_same_list(!g_same_list);
        else switch_preset(v == 2000 ? NO_MODS : g_presets[v]);
    } else if (owner == M_IMPORT) {
        if (v == 0) open_import(clipboard_text(), "Pasted from the clipboard");
        else if (v == 2) open_import(file_read(list_file(0), 4 << 20, NULL), HAS64 ? "Normal Attila's mod list" : "The game's own list");
        else if (file_dialog(0, path, sizeof path)) open_import(file_read(path, 4 << 20, NULL), pool("From %s", strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path));
    } else if (owner == M_EXPORT) export_list(v);
    else if (owner == M_THEME) { if (v >= 1000) set_ui_size(v - 1000); else set_theme(v); }   // the Settings menu
    else if (owner == M_LOG) show_last_log(!v);
    else if (owner == M_FILES) game_files(v);
    else *(int *[]){&g_set_size, &g_set_sharp, &g_set_shadow, &g_set_gfx}[owner - M_SET0] = v;
    redraw();
}
static void open_menu_at(int owner, int id, int arg) {
    const Hit *h = find_hit(id, arg);
    if (g_menu.owner == owner) menu_close();
    else if (h) menu_open(owner, h->r.left, h->r.top, h->r.right - h->r.left, h->r.bottom - h->r.top);
}
static void activate(int id, int arg) {
    Mod *sel = g_sel >= 0 && g_sel < g_nmods ? &g_mods[g_sel] : NULL, *row = arg >= 0 && arg < g_nmods ? &g_mods[arg] : NULL;
    wchar_t full[MAX_PATH * 2];
    char u[PATHN];
    switch (id) {
    case W_PRESET: open_menu_at(M_PRESET, id, arg); break;
    case W_IMPORT: open_menu_at(M_IMPORT, id, arg); break;
    case W_EXPORT: open_menu_at(M_EXPORT, id, arg); break;
    case W_THEME: open_menu_at(M_THEME, id, arg); break;
    case W_LOG: open_menu_at(M_LOG, id, arg); break;
    case W_FILES: open_menu_at(M_FILES, id, arg); break;
    case W_SETTING: open_menu_at(M_SET0 + arg, id, arg); break;
    case W_MODE:
        host_switch_mode(arg);
        break;
    case W_LAUNCHER:   // 64-bit: its own window, this start only; else CA's launcher, it asks this time or from now on
        if (g_mode || g_play64) { host_play(GO_OWN_WINDOW); return; }
        ask_open(ASK_CA);
        break;
    case W_DISCORD: open_with_explorer("\"" DISCORD_URL "\""); break;
    case W_SAVE:
        if (!g_preset[0] || preset_builtin(g_preset)) name_sheet(0);   // "No mods" is built in: a new preset
        else if (preset_write(g_preset)) ui_toast(0, pool("Saved to the preset \"%s\".", g_preset));
        else ui_toast(2, "Could not save the preset.");
        break;
    case W_SAVEAS: name_sheet(0); break;
    case W_DELETE: if (g_preset[0] && !preset_builtin(g_preset)) { g_sheet = SH_CONFIRM; SetFocus(g_win); } break;
    case W_CODE: export_list(2); break;
    case W_NOTE:   // arg = band * 8 + button: 0 OpenGL, 1 crash, 2 missing mods, 3 the short message
        if (arg == 0) { ini_put(g_sol_ini, "graphics", "dx11"); g_dx11_note = g_set_gfx = g_gfx_was = 0; ui_toast(0, "The game uses DirectX 11 again from this Play."); }
        else if (arg == 1 || arg == 8) show_last_log(1);
        else if (arg == 8 + 1) show_last_log(0);
        else if (arg == 8 + 2) { host_play(GO_OWN_WINDOW); return; }   // its own window offers to send the crash report
        else if (arg == 8 + 7) g_crash_closed = 1;
        else if (arg == 16) { List l = {0}; ticked(&l); subscribe_missing(&l); free(l.e); }
        else if (arg == 16 + 1) { g_filter = 3; g_scroll = 0; view_build(); }
        else if (arg == 24) do_undo();
        else if (arg == 24 + 7) { g_toast[0] = 0; KillTimer(g_win, T_TOAST); }
        break;
    case W_SEARCH: SetFocus(g_search); break;
    case W_SEARCH_CLEAR: SetWindowTextW(g_search, L""); SetFocus(g_search); break;
    case W_FILTER: g_filter = arg; g_scroll = 0; view_build(); break;
    case W_CHECK: tick(arg); break;
    case W_ROW_SUB: if (row) subscribe(row->ws); break;
    case W_ROW_PAGE: if (row) open_page(row->ws); break;
    case W_SECT: set_all(arg == 1); break;
    case W_SEL_PAGE: if (sel) open_page(sel->ws); break;
    case W_SEL_SUB: if (sel) subscribe(sel->ws); break;
    case W_SEL_FOLDER: if (sel && GetFullPathNameW(W(mod_path(sel)), MAX_PATH * 2, full, NULL)) open_with_explorer(P("/select,\"%s\"", U(full, u, sizeof u))); break;
    case W_SEL_UP: move_sel(-1); break;
    case W_SEL_DOWN: move_sel(1); break;
    case W_ADDON_TOG: if (arg == 0) g_perf = !g_perf; else g_up = !g_up; break;
    case W_ADDON_SUB: subscribe(g_addon_ws[arg]); break;
    case W_ADDON_PAGE: open_page(g_addon_ws[arg]); break;
    case W_FPS: g_set_fps = !g_set_fps; break;
    case W_QUIT: DestroyWindow(g_win); return;
    case W_PLAY: host_play(GO_GAME); return;
    case W_MENU: if (arg < 0) menu_close(); else menu_choose(arg); break;
    case W_SHEET:
        if (arg < 0) { if (g_sheet == SH_ASK && g_ask == ASK_WELCOME) sheet_close(); }   // a click beside a question does nothing, except on the welcome note
        else if (g_sheet == SH_IMPORT) { if (arg == 0) import_use(); else if (arg == 1) name_sheet(1); else g_sheet = SH_NONE; }
        else if (g_sheet == SH_NAME) { if (arg == 0) name_save(); else sheet_close(); }
        else if (g_sheet == SH_CONFIRM) {
            if (arg == 0 && DeleteFileW(W(preset_path(g_preset)))) { ui_toast(0, pool("The preset \"%s\" is deleted. The ticks stay as they are.", g_preset)); g_preset[0] = 0; presets_scan(); }
            else if (arg == 0) ui_toast(2, "Could not delete the preset.");
            g_sheet = SH_NONE;
        } else if (g_sheet == SH_ASK) { ask_answer(g_ask, arg); return; }   // may close the window (CA's launcher)
        break;
    case W_SHEET_SUB: if (arg >= 0 && arg < g_imp.n) { if (ws_view(g_imp.e[arg].ws).known) subscribe(g_imp.e[arg].ws); else open_page(g_imp.e[arg].ws); } break;
    case W_EMPTY:
        if (arg == 0) open_with_explorer("steam://url/SteamWorkshopPage/" APP_ID);
        else { g_filter = 0; SetWindowTextW(g_search, L""); }
        break;
    }
    redraw();
}

// ---- keyboard
static void list_key(int vk) {   // the list has the focus
    int first = -1, last = -1, vi = view_index_of(g_sel), page = (g_rows_r.bottom - g_rows_r.top) / S(48), target;
    for (int i = 0; i < g_nview; i++) if (g_view[i].kind == 2) { if (first < 0) first = i; last = i; }
    if (first < 0) return;
    if (vk == VK_HOME || vi < 0) target = first;   // nothing selected yet: any key starts at the top
    else if (vk == VK_END) target = last;
    else {
        int step = vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : (vk == VK_PRIOR ? -1 : 1) * (page > 1 ? page : 1), dir = step > 0 ? 1 : -1;
        target = vi + step < first ? first : vi + step > last ? last : vi + step;
        while (g_view[target].kind != 2) target += dir;   // a section header: the next mod that way (first and last are mods)
    }
    select_mod(g_view[target].mod, 1);
}
static void focus_move(int back) {   // Tab: the next thing a key can press, in drawing order
    int from = (g_menu.owner || g_sheet) ? g_overlay_from : 0, fid = GetFocus() == g_search ? W_SEARCH : g_focus_id, farg = GetFocus() == g_search ? 0 : g_focus_arg, n = 0, cur = -1;
    const Hit *chain[400];
    for (int i = from; i < g_nhits && n < 400; i++) if (g_hits[i].focus) { if (g_hits[i].id == fid && g_hits[i].arg == farg) cur = n; chain[n++] = &g_hits[i]; }
    if (!n) return;
    const Hit *next = chain[cur < 0 ? (back ? n - 1 : 0) : (cur + (back ? n - 1 : 1)) % n];
    g_focus_id = next->id;
    g_focus_arg = next->arg;
    g_kbd = 1;
    SetFocus(g_focus_id == W_SEARCH ? g_search : g_win);
    redraw();
}
static void focus_list(void) {
    g_focus_id = W_LIST;
    g_focus_arg = 0;
    SetFocus(g_win);
    if (view_index_of(g_sel) < 0) list_key(VK_HOME);
    redraw();
}
static int g_fake_mods;   // tests: 1 ctrl, 2 shift, 4 alt held
static int key_down(int vk) {   // 1 = used
    int ctrl = GetKeyState(VK_CONTROL) < 0 || (g_fake_mods & 1), shift = GetKeyState(VK_SHIFT) < 0 || (g_fake_mods & 2), alt = GetKeyState(VK_MENU) < 0 || (g_fake_mods & 4);
    int press = vk == VK_RETURN || vk == VK_SPACE, arrow = vk == VK_UP || vk == VK_DOWN, paging = arrow || vk == VK_PRIOR || vk == VK_NEXT;
    if (g_menu.owner) {
        if (vk == VK_ESCAPE) menu_close();
        else if (press) menu_choose(g_menu.hover);
        else if (arrow) {
            int n = g_menu.n, h = g_menu.hover;
            for (int k = 0; k < n; k++) { h = (h + (vk == VK_DOWN ? 1 : n - 1) + (h < 0 && vk == VK_UP ? 1 : 0)) % n; if (g_menu.value[h] >= -100) break; }
            g_menu.hover = h;
            redraw();
        }
        return 1;
    }
    if (g_sheet) {
        if (vk == VK_ESCAPE) sheet_close();
        else if (vk == VK_TAB) focus_move(shift);
        else if (press && g_kbd && (g_focus_id == W_SHEET || g_focus_id == W_SHEET_SUB)) activate(g_focus_id, g_focus_arg);
        else if (vk == VK_RETURN) activate(W_SHEET, 0);
        else if (g_sheet == SH_IMPORT && paging) { g_sheet_scroll += (vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : vk == VK_PRIOR ? -6 : 6) * S(44); redraw(); }
        return 1;
    }
    if (ctrl && vk == 'F') { SetFocus(g_search); SendMessageW(g_search, EM_SETSEL, 0, -1); }
    else if (ctrl && vk == 'C') export_list(0);
    else if (ctrl && vk == 'V') open_import(clipboard_text(), "Pasted from the clipboard");
    else if (ctrl && vk == 'S') activate(shift ? W_SAVEAS : W_SAVE, 0);
    else if (ctrl && vk == 'Z') do_undo();
    else if (vk == VK_TAB) focus_move(shift);
    else if (vk == VK_ESCAPE) { if (g_search_text[0]) SetWindowTextW(g_search, L""); g_kbd = 0; redraw(); }
    else if (alt && arrow) move_sel(vk == VK_UP ? -1 : 1);
    else if ((g_focus_id == W_LIST || !g_kbd) && (paging || vk == VK_HOME || vk == VK_END)) { g_focus_id = W_LIST; list_key(vk); }
    else if ((g_focus_id == W_LIST || !g_kbd) && vk == VK_SPACE && g_sel >= 0) { tick(g_sel); ensure_visible(g_sel); }
    else if ((g_focus_id == W_LIST || g_focus_id == W_ROW || !g_kbd) && press) { if (vk == VK_RETURN) host_play(GO_GAME); }
    else if (g_kbd && press) activate(g_focus_id, g_focus_arg);
    else return 0;
    return 1;
}
static LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {   // the two edit boxes' keys, and the search box's grey hint
    if (msg == WM_KEYDOWN && h == g_name_edit) {
        if (wp == VK_RETURN) { name_save(); return 0; }
        if (wp == VK_ESCAPE) { sheet_close(); return 0; }
        if (wp == VK_TAB) { g_focus_id = W_SHEET; g_focus_arg = 0; g_kbd = 1; SetFocus(g_win); redraw(); return 0; }
    } else if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) { if (GetWindowTextLengthW(h)) SetWindowTextW(h, L""); else focus_list(); return 0; }
        if (wp == VK_DOWN || wp == VK_RETURN) { g_kbd = 1; focus_list(); return 0; }
        if (wp == VK_TAB) { g_focus_id = W_SEARCH; g_focus_arg = 0; focus_move(GetKeyState(VK_SHIFT) < 0); return 0; }
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) return 0;   // no beep
    LRESULT r = CallWindowProcW(g_edit_old, h, msg, wp, lp);
    if (msg == WM_PAINT && h == g_search && !GetWindowTextLengthW(h)) {
        HDC dc = GetDC(h);
        RECT rc;
        GetClientRect(h, &rc);
        rc.left += 2;
        HFONT o = SelectObject(dc, g_font[F_BODY]);
        SetTextColor(dc, cref(PAL->faint));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, W(g_nmods ? P("Search %d mods by name or Workshop number", g_nmods) : "Search"), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, o);
        ReleaseDC(h, dc);
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(g_win, &g_search_r, FALSE);
    return r;
}

// ---- results from the background threads
static void thumb_dropped(const char *name, int size) {   // the picture queue was full: this ask is gone, the row asks again when drawn
    Mod *m = find_mod(name);
    if (size == g_big.size && !_stricmp(name, g_big.name) && g_big.state == 1) g_big.name[0] = 0;
    else if (m && m->thumb_state == 1) m->thumb_state = 0;
}
static void on_thumb(Thumb *d) {
    Mod *m = find_mod(d->name);
    GpBitmap *img = NULL;
    if (d->px && GdipCreateBitmapFromScan0(d->size, d->size, d->size * 4, PixelFormat32bppPARGB, d->px, &img)) img = NULL;
    if (d->size == g_big.size && !_stricmp(d->name, g_big.name)) {
        if (g_big.img) GdipDisposeImage(g_big.img);
        free(g_big.px);
        g_big.img = img;
        g_big.px = d->px;
        g_big.state = img ? 2 : 3;
    } else if (m && m->thumb_state == 1) {
        free_thumb(m);
        m->thumb = img;
        m->thumb_px = d->px;
        m->thumb_size = d->size;
        m->thumb_state = img ? 2 : 3;
    } else { if (img) GdipDisposeImage(img); free(d->px); }
    free(d);
    redraw();
}
static void on_clash(ClashJob *d) {
    for (int i = 0; d->gen == g_clash_gen && i < g_nmods; i++) g_mods[i].under_n = g_mods[i].over_n = 0, g_mods[i].under_by = g_mods[i].over_of = -1;
    for (int k = 0; d->gen == g_clash_gen && k < d->k; k++) {
        Mod *m = find_mod(d->in[k].name), *a = d->c[k].under_by >= 0 ? find_mod(d->in[d->c[k].under_by].name) : NULL, *b = d->c[k].over_of >= 0 ? find_mod(d->in[d->c[k].over_of].name) : NULL;
        if (m) { m->under_n = d->c[k].under_n; m->over_n = d->c[k].over_n; m->under_by = a ? (int)(a - g_mods) : -1; m->over_of = b ? (int)(b - g_mods) : -1; }
    }
    free(d->in);
    free(d->c);
    free(d);
    redraw();
}
static void on_steam(int what, int code) {   // 0 = Steam's state changed, 1 = no Steam for a subscribe, 2 = a subscribe failed (code), 3 = titles came
    if (what == 3) { titles_sync(); view_build(); redraw(); return; }
#if HAS64
    if (what && g_inst64 == 1) g_inst64 = 0;   // 64-bit Attila's subscribe did not go through (the message below says why)
#endif
    if (what == 2 && code == 3) ui_toast(2, "Steam is offline (not connected to Steam's servers), so it cannot subscribe. In Steam: Steam menu > Go Online, or restart Steam; then press Subscribe again.");
    else if (what == 2) ui_toast(2, pool("Steam did not subscribe (its answer: error %d). The Workshop page opens in Steam instead.", code));
    else if (what) ui_toast(2, "Steam is not running, so nothing could be subscribed. Its Workshop page opens in Steam instead; or start Steam and press Subscribe again.");
    if (what && !(what == 2 && code == 3) && g_last_asked) open_page(g_last_asked);
    if (what == 2) { redraw(); return; }
    int any = 0;
    for (int i = 0; i < g_nmods; i++) {   // finished downloads: the pack joins the list in its place
        WsView v = ws_view(g_mods[i].missing ? g_mods[i].ws : 0);
        if (v.installed && !v.busy) { rescan_item(g_mods[i].ws); any = 1; }
    }
    for (int a = 0; a < N_ADDONS; a++) {
        WsView v = ws_view(g_addon_ws[a]);
        if (v.installed && !v.busy && !g_addon_disk[a] && (g_addon_disk[a] = addon_on_disk(a)) && a == AD_PERF) { g_io.want_version = 1; SetEvent(g_io.wake); }
    }
    if (any) changed();
#if HAS64
    WsView v = ws_view(SOL_ITEM);
    if (g_inst64 == 1 && v.installed && !v.busy) inst64_run();   // 64-bit Attila downloaded: its installer runs
#endif
    redraw();
}

// ---- mouse
static int g_scroll_drag = -1, g_scroll_from;   // the scroll bar's thumb is held: mouse y where it was taken, and the scroll then
static int scroll_thumb(int *th) {   // the scroll bar's thumb: its top and height
    int area = g_rows_r.bottom - g_rows_r.top, track = area - S(12);
    *th = track * area / (g_view_h ? g_view_h : 1);
    if (*th < S(30)) *th = S(30);
    return g_rows_r.top + S(6) + (g_view_h > area ? (track - *th) * g_scroll / (g_view_h - area) : 0);
}
static void drag_to(int y) {
    int t = ticked_count(), a = always_count(), first = view_index_of(0);
    if (g_drag < 0 || first < 0 || t < 1) return;
    int rel = y - g_rows_r.top + g_scroll - g_view[first].y, target = rel < 0 ? 0 : rel / S(48) >= t ? t - 1 : rel / S(48);
    if (target < a) target = a;   // never above the always-loaded ones
    if (target != g_drag) { move_row(g_drag, target); g_drag = g_sel = target; view_build(); redraw(); }
}
static void mouse_move(int x, int y, int buttons) {
    static const char *last_tip;
    int th, area = g_rows_r.bottom - g_rows_r.top;
    g_mouse = (POINT){x, y};
    if (!g_tracking) { TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, g_win, 0}; TrackMouseEvent(&t); g_tracking = 1; }
    if (g_scroll_drag >= 0) {
        scroll_thumb(&th);
        if (area - S(12) > th) g_scroll = g_scroll_from + (y - g_scroll_drag) * (g_view_h - area) / (area - S(12) - th);
        clamp_scroll();
        redraw();
        return;
    }
    if (g_drag_armed && (buttons & MK_LBUTTON) && abs(y - g_drag_y0) > S(5) && reorder_ok() && g_drag_armed <= g_nmods && !g_mods[g_drag_armed - 1].missing && !g_mods[g_drag_armed - 1].always) {
        int i = g_drag_armed - 1;
        g_drag_armed = 0;
        if (!g_mods[i].on) i = set_tick(i, 1);   // dragging a mod up from the others puts it in the load order
        g_drag = g_sel = i;
        view_build();
        SetTimer(g_win, T_DRAG, 40, NULL);
    }
    if (g_drag >= 0) { SetCursor(LoadCursorW(NULL, IDC_SIZENS)); drag_to(y); return; }
    const Hit *h = hit_test(g_mouse);
    int id = h ? h->id : W_NONE, arg = h ? h->arg : 0;
    const char *tip = NULL;
    for (int i = g_nhits - 1; i >= 0; i--) if (PtInRect(&g_hits[i].r, g_mouse)) { tip = g_hits[i].tip; if (tip || g_hits[i].id != W_TIP) break; }
    if (id == g_hover_id && arg == g_hover_arg && tip == last_tip) return;
    g_hover_id = id;
    g_hover_arg = arg;
    last_tip = tip;
    g_tip_ready = 0;
    if (tip) SetTimer(g_win, T_TIP, 550, NULL);
    if (g_menu.owner && id == W_MENU && arg >= 0) g_menu.hover = arg;
    redraw();
}
static void mouse_down(int x, int y, int dbl) {
    const Hit *h = hit_test((POINT){x, y});
    int th, ty, area = g_rows_r.bottom - g_rows_r.top;
    g_tip_ready = g_kbd = 0;
    if (GetFocus() != g_win && !(h && h->id == W_SEARCH)) SetFocus(g_win);
    if (!h) return;
    if (g_menu.owner && h->id != W_MENU) menu_close();
    g_press_id = h->id;
    g_press_arg = h->arg;
    SetCapture(g_win);
    if (h->id == W_ROW || h->id == W_CHECK) select_mod(h->arg, 0);
    if (h->id == W_ROW || h->id == W_LIST) g_focus_id = W_LIST;
    if (h->id == W_ROW && dbl) { tick(h->arg); g_press_id = W_NONE; }
    else if (h->id == W_ROW) { g_drag_armed = h->arg + 1; g_drag_y0 = y; }
    else if (h->id == W_SCROLL) {   // above or below the thumb: a page; on it: it follows the mouse
        ty = scroll_thumb(&th);
        if (y < ty) g_scroll -= area;
        else if (y > ty + th) g_scroll += area;
        else { g_scroll_drag = y; g_scroll_from = g_scroll; }
        clamp_scroll();
    }
    redraw();
}
static void drag_end(void) {
    g_scroll_drag = -1;
    g_drag_armed = 0;
    if (g_drag < 0) return;
    g_drag = -1;
    KillTimer(g_win, T_DRAG);
    changed();
    g_press_id = W_NONE;
}
static void mouse_up(int x, int y) {
    int id = g_press_id, arg = g_press_arg, was_drag = g_drag >= 0;
    ReleaseCapture();
    drag_end();
    g_press_id = W_NONE;
    const Hit *h = was_drag ? NULL : hit_test((POINT){x, y});
    if (h && h->id == id && h->arg == arg && id != W_ROW && id != W_LIST && id != W_SCROLL) activate(id, arg);
    redraw();
}

// ---- the window's size and scaling
static void make_back_buffer(void) {
    if (g_bb) { SelectObject(g_bb, g_bb_old); DeleteObject(g_bb_bmp); DeleteDC(g_bb); g_bb = NULL; }
    if (g_w <= 0 || g_h <= 0) return;
    HDC dc = GetDC(g_win);
    g_bb = CreateCompatibleDC(dc);
    g_bb_bmp = CreateCompatibleBitmap(dc, g_w, g_h);
    g_bb_old = SelectObject(g_bb, g_bb_bmp);
    ReleaseDC(g_win, dc);
}
static UINT monitor_dpi(HMONITOR m) {   // a monitor's scaling (96 = 100%)
    UINT x = 96, y = 96;
    return GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &x, &y) || !x ? 96 : x;
}
static float ui_fit(int dpi, HMONITOR mon) {   // the biggest scale whose whole layout (940 x 640 at 100%, plus the frame) fits on this monitor
    MONITORINFO mi = {sizeof mi};
    if (!mon || !GetMonitorInfoW(mon, &mi)) return 100.0f;
    float fw = (mi.rcWork.right - mi.rcWork.left - 16 * dpi / 96.0f) / 940.0f, fh = (mi.rcWork.bottom - mi.rcWork.top - 40 * dpi / 96.0f) / 640.0f;
    return fw < fh ? fw : fh;
}
static float ui_scale(int dpi, HMONITOR mon) {   // Windows' scaling x the interface size, never bigger than the screen
    float win = dpi / 96.0f, s = win * g_ui_pct / 100.0f, fit = ui_fit(dpi, mon);
    return g_force_scale > 0 ? g_force_scale : s <= fit ? s : fit > win ? fit : win;   // a smaller screen than when it was chosen: as big as fits (not below Windows' own)
}
static void set_scale_from_dpi(int dpi) {
    g_dpi = dpi ? dpi : 96;
    g_scale = ui_scale(g_dpi, MonitorFromWindow(g_win, MONITOR_DEFAULTTONEAREST));
    fonts_make();
    if (g_search) SendMessageW(g_search, WM_SETFONT, (WPARAM)g_font[F_BODY], TRUE);
    if (g_name_edit) SendMessageW(g_name_edit, WM_SETFONT, (WPARAM)g_font[F_BODY], TRUE);
    view_build();
    for (int i = 0; i < g_nmods; i++) if (g_mods[i].thumb_state == 3) g_mods[i].thumb_state = 0;
}
static void adjust_rect(RECT *r) {   // client size -> window size, with the frame of this monitor's scaling (Windows 10 1607 and later know it)
    static BOOL (WINAPI *for_dpi)(RECT *, DWORD, BOOL, DWORD, UINT);
    if (!for_dpi) for_dpi = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi");
    if (!for_dpi || !for_dpi(r, WS_OVERLAPPEDWINDOW, FALSE, 0, (UINT)g_dpi)) AdjustWindowRectEx(r, WS_OVERLAPPEDWINDOW, FALSE, 0);
}
// The window's place for a client area of uw x uh units at the present scale, kept on a work area: around a middle
// point, or with its corner where it is (at NULL).
static RECT window_place(float uw, float uh, const RECT *wa, const POINT *middle) {
    RECT r = {0, 0, S(uw), S(uh)}, now = {0};
    adjust_rect(&r);
    if (g_win) GetWindowRect(g_win, &now);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    if (ww > wa->right - wa->left) ww = wa->right - wa->left;
    if (wh > wa->bottom - wa->top) wh = wa->bottom - wa->top;
    int x = middle ? middle->x - ww / 2 : now.left, y = middle ? middle->y - wh / 2 : now.top;
    if (x + ww > wa->right) x = wa->right - ww;
    if (y + wh > wa->bottom) y = wa->bottom - wh;
    if (x < wa->left) x = wa->left;
    if (y < wa->top) y = wa->top;
    return (RECT){x, y, x + ww, y + wh};
}
static void resize_to(float uw, float uh, int keep_middle) {
    MONITORINFO mi = {sizeof mi};
    RECT now;
    GetWindowRect(g_win, &now);
    GetMonitorInfoW(MonitorFromWindow(g_win, MONITOR_DEFAULTTONEAREST), &mi);
    POINT mid = {(now.left + now.right) / 2, (now.top + now.bottom) / 2};
    RECT r = window_place(uw, uh, &mi.rcWork, keep_middle ? &mid : NULL), c;
    SetWindowPos(g_win, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    // Started with Steam's compatibility layer the window's frame is not the one Windows reports for this monitor (it
    // follows the monitor only with the next size change): the client area is measured, and the difference put right once.
    int ww = r.right - r.left, wh = r.bottom - r.top, maxw = mi.rcWork.right - mi.rcWork.left, maxh = mi.rcWork.bottom - mi.rcWork.top;
    if (!GetClientRect(g_win, &c) || (c.right == S(uw) && c.bottom == S(uh))) return;
    ww += S(uw) - c.right;
    wh += S(uh) - c.bottom;
    SetWindowPos(g_win, NULL, 0, 0, ww < maxw ? ww : maxw, wh < maxh ? wh : maxh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
static void client_changed(void) {   // the client area's size, read again: buffer and layout follow
    RECT c;
    GetClientRect(g_win, &c);
    if (c.right <= 0 || c.bottom <= 0) return;
    g_w = c.right;
    g_h = c.bottom;
    make_back_buffer();
    layout();
    clamp_scroll();
    redraw();
}
static void set_ui_size(int pct) {   // Settings > Interface size: everything bigger or smaller, the window with it (kept on the screen)
    float uw = g_w / g_scale, uh = g_h / g_scale;
    g_ui_pct = pct;
    settings_put("ui_size", P("%d", pct));
    set_scale_from_dpi(g_dpi);
    if (!IsZoomed(g_win)) resize_to(uw, uh, 1);
    client_changed();
}
// Windows does not always tell the window that its monitor's scaling changed: started by Steam with Steam's "HighDpiAware"
// compatibility layer (JG's PC, 2026-11-28), a window dragged from a 100% to a 150% monitor got no WM_DPICHANGED, and
// Windows made it 1.5 times bigger itself, at a moment of its own. So every move and size compares the monitor's scaling
// with the layout's and follows it, and the window's size is never worked out from what it is at that moment (1.02 did:
// 1468x710 ended as 3306x1602): the size it had at rest (g_keep, in 100% units) is put back at the new scale, at once,
// or at the end of the move while the mouse has the window.
static int g_sizemove;            // 0 at rest; from WM_ENTERSIZEMOVE: 1 the mouse has the window, 2 it sizes it, 3 it moved it to another scaling
static float g_keep_w, g_keep_h;  // the client size the person gave the window, in 100% units
static void dpi_follow(void) {
    if (!g_win || IsIconic(g_win)) return;
    int m = (int)monitor_dpi(MonitorFromWindow(g_win, MONITOR_DEFAULTTONEAREST)), was = g_dpi, zoomed = IsZoomed(g_win);
    if (m == g_dpi) {
        if (!(g_sizemove & 1) && !zoomed) { g_keep_w = g_w / g_scale; g_keep_h = g_h / g_scale; }   // at rest, or sized by the person
        return;
    }
    set_scale_from_dpi(m);
    if (g_sizemove == 1) g_sizemove = 3;
    if (!g_sizemove && !zoomed && g_keep_w) resize_to(g_keep_w, g_keep_h, 0);
    client_changed();
    lg("dpi follow (the monitor's scaling): %d -> %d, scale %.2f, client %dx%d", was, g_dpi, g_scale, g_w, g_h);
}

static void test_step(void);       // test.inc
static void crash_test_late(void);
static LRESULT CALLBACK window_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    static int scripted = -1;   // ATTILA_PICKER_TEST: the script moves the mouse, the person's own mouse is left out
    int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    if (scripted < 0) scripted = env_on("ATTILA_PICKER_TEST");
    if (scripted && ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_MOUSELEAVE)) return 0;
    g_step_msg = msg;   // for the crash line
    switch (msg) {
    case WM_CREATE:
        g_win = w;
        g_search = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, w, (HMENU)1, NULL, NULL);
        g_name_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, w, (HMENU)2, NULL, NULL);
        g_edit_old = (WNDPROC)SetWindowLongPtrW(g_search, GWLP_WNDPROC, (LONG_PTR)edit_proc);
        SetWindowLongPtrW(g_name_edit, GWLP_WNDPROC, (LONG_PTR)edit_proc);
        for (HWND e = g_search;; e = g_name_edit) {
            SendMessageW(e, EM_SETLIMITTEXT, 60, 0);
            SendMessageW(e, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
            if (e == g_name_edit) break;
        }
        set_scale_from_dpi(g_dpi);
        set_theme(g_theme);
        g_sel = g_nmods ? 0 : -1;
        work_start();
        changed();
        if (scripted) SetTimer(w, T_SCRIPT, 300, NULL);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint(BeginPaint(w, &ps));
        EndPaint(w, &ps);
        return 0;
    }
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) return 0;
        client_changed();
        dpi_follow();
        return 0;
    case WM_MOVE: dpi_follow(); return 0;
    case WM_GETMINMAXINFO: {   // never smaller than the layout needs
        RECT r = {0, 0, S(940), S(640)};
        adjust_rect(&r);
        ((MINMAXINFO *)lp)->ptMinTrackSize = (POINT){r.right - r.left, r.bottom - r.top};
        return 0;
    }
    case WM_ENTERSIZEMOVE: g_sizemove = 1; break;
    case WM_SIZING: g_sizemove = 2; break;
    case WM_EXITSIZEMOVE: {   // moved to another scaling: the size it had, whatever Windows made of it on the way
        int crossed = g_sizemove == 3;
        g_sizemove = 0;
        if (crossed && !IsZoomed(w) && g_keep_w) resize_to(g_keep_w, g_keep_h, 0);
        dpi_follow();
        lg("moved: monitor dpi %u, window dpi %d, scale %.2f, client %dx%d", monitor_dpi(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST)), g_dpi, g_scale, g_w, g_h);
        break;
    }
    case WM_DPICHANGED: {   // another monitor or another scaling
        const RECT *r = (const RECT *)lp;
        int was = g_dpi;
        if (HIWORD(wp) == g_dpi) return 0;   // dpi_follow (on a move just before) did it already
        if (g_sizemove == 1) g_sizemove = 3;
        set_scale_from_dpi(HIWORD(wp));
        SetWindowPos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        client_changed();   // a window Windows has sized already gets no WM_SIZE: the layout follows the new scale here either way
        lg("dpi change: %d -> %d, scale %.2f, suggested %ldx%ld at %ld,%ld, client now %dx%d", was, g_dpi, g_scale, r->right - r->left, r->bottom - r->top, r->left, r->top, g_w, g_h);
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, cref(PAL->text));
        SetBkColor((HDC)wp, cref(PAL->field));
        return (LRESULT)g_field_brush;
    case WM_COMMAND:
        if (LOWORD(wp) == 1 && HIWORD(wp) == EN_CHANGE) {
            wchar_t t[80];
            GetWindowTextW(g_search, t, 80);
            U(t, g_search_text, sizeof g_search_text);
            g_scroll = 0;
            view_build();
        } else if (LOWORD(wp) == 2 && HIWORD(wp) == EN_CHANGE) g_name_err[0] = 0, g_name_overwrite = 0;
        redraw();
        return 0;
    case WM_MOUSEMOVE: mouse_move(x, y, (int)wp); return 0;
    case WM_MOUSELEAVE:
        g_tracking = g_tip_ready = 0;
        g_hover_id = W_NONE;
        redraw();
        return 0;
    case WM_LBUTTONDOWN: mouse_down(x, y, 0); return 0;
    case WM_LBUTTONDBLCLK: mouse_down(x, y, 1); return 0;
    case WM_LBUTTONUP: mouse_up(x, y); return 0;
    case WM_CAPTURECHANGED: drag_end(); return 0;
    case WM_MOUSEWHEEL: {
        int d = -GET_WHEEL_DELTA_WPARAM(wp) * S(48) * 2 / WHEEL_DELTA;
        g_tip_ready = 0;
        if (g_sheet == SH_IMPORT) g_sheet_scroll += d;
        else if (!g_menu.owner && !g_sheet) { g_scroll += d; clamp_scroll(); }
        redraw();
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (key_down((int)wp)) { g_tip_ready = 0; return 0; }
        break;
    case WM_SYSCHAR: if (wp == VK_UP || wp == VK_DOWN) return 0; break;
    case WM_CHAR:   // typing in the list starts a search
        if (wp > 32 && wp != 127 && !g_sheet && !g_menu.owner && GetKeyState(VK_CONTROL) >= 0) { SetFocus(g_search); SendMessageW(g_search, WM_CHAR, wp, lp); }
        return 0;
    case WM_TIMER:
        if (wp == T_TOAST) { KillTimer(w, T_TOAST); g_toast[0] = 0; }
        else if (wp == T_TIP) { KillTimer(w, T_TIP); g_tip_ready = 1; }
        else if (wp == T_DRAG && g_drag >= 0) {   // a drag near the list's top or bottom scrolls it
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(w, &p);
            if (p.y >= g_rows_r.top + S(24) && p.y <= g_rows_r.bottom - S(24)) return 0;
            g_scroll += p.y < g_rows_r.top + S(24) ? -S(14) : S(14);
            clamp_scroll();
            drag_to(p.y);
        } else if (wp == T_SCRIPT) { test_step(); return 0; }
        else if (wp == T_QUICK) { KillTimer(w, T_QUICK); crash_test_late(); quick_done(); }   // up for 10 seconds: this start went well
        redraw();
        return 0;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE && g_menu.owner) menu_close(); break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS: redraw(); return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            const Hit *h = hit_test(g_mouse);
            int id = h ? h->id : W_NONE;
            SetCursor(LoadCursorW(NULL, g_drag >= 0 ? IDC_SIZENS : id == W_SEARCH ? IDC_IBEAM : id == W_NONE || id == W_LIST || id == W_ROW || id == W_SHEET || id == W_MENU ? IDC_ARROW : IDC_HAND));
            return TRUE;
        }
        break;
    case WM_P_STEAM: on_steam((int)wp, (int)lp); return 0;
    case WM_P_THUMB: on_thumb((Thumb *)lp); return 0;
    case WM_P_CLASH: on_clash((ClashJob *)lp); return 0;
    case WM_P_INFO: g_perf_version = (int)lp; redraw(); return 0;
#if HAS64
    case WM_P_INST64: inst64_done((int)lp); return 0;
#endif
    case WM_CLOSE: DestroyWindow(w); return 0;
    case WM_DESTROY: {
        WINDOWPLACEMENT wpl = {sizeof wpl};
        quick_done();   // closed or Play: a normal end
        g_step = "closing the window";
        settings_put("theme", g_theme_keys[g_theme]);
        if (g_result != 1) save_list();   // closed without Play: the ticks stay too, so the next start shows this preset and its mods
        strcpy(g_preset_of[g_mode], g_preset);
        if (g_same_list) strcpy(g_preset_of[!g_mode], g_preset);
        if (HAS64) { settings_put("preset32", g_preset_of[0]); settings_put("preset64", g_preset_of[1]); }
        else settings_put("preset", g_preset);   // ROME II: one version, the key its launcher.ini always had
        if (g_keep_w) settings_put("window", P("%dx%d", (int)(g_keep_w + 0.5f), (int)(g_keep_h + 0.5f)));   // the client area in 100% units: the frame is added again at the next start
        if (GetWindowPlacement(w, &wpl)) settings_put("window_max", wpl.showCmd == SW_SHOWMAXIMIZED ? "1" : "0");
        work_stop();
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(w, msg, wp, lp);
}
