// ---- The start: where the game is, which launcher is wanted, updates, then the window, then what Play started.
static int find_game(void) {
    char p[PATHN];
    strcpy(p, g_exe);
    for (int up = 0; up < 2; up++) {   // <game>\launcher\launcher.exe, or next to the game's exe
        char *s = strrchr(p, '\\');
        if (!s) break;
        *s = 0;
        if (exists(P("%s\\" GAME_EXE, p))) { strcpy(g_game, p); return 1; }
    }
    // the copy in the engine fix's Workshop item, started by hand: <steamapps>\workshop\content\<game's number>\<item>\this exe
    strcpy(p, g_exe);
    for (int up = 0; up < 5; up++) { char *s = strrchr(p, '\\'); if (!s) return 0; *s = 0; }
    snprintf(g_game, sizeof g_game, "%s\\common\\" GAME_FOLDER, p);
    return exists(P("%s\\" GAME_EXE, g_game));
}
#if HAS64
// The program that started this one has that file name, and was running before this one (its number is not one a later
// program got). Asked of Windows for this process alone: a list of every process costs 15 ms and more on a busy PC.
static int started_by(const wchar_t *program) {
    struct { void *status, *peb, *affinity, *priority; ULONG_PTR id, parent; } info = {0};   // PROCESS_BASIC_INFORMATION
    LONG (WINAPI *query)(HANDLE, int, void *, ULONG, ULONG *) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    wchar_t path[MAX_PATH * 2], *name;
    DWORD n = MAX_PATH * 2;
    FILETIME theirs, mine, x;
    if (!query || query(GetCurrentProcess(), 0, &info, sizeof info, NULL)) return 0;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)info.parent);
    int is = p && QueryFullProcessImageNameW(p, 0, path, &n) && (name = wcsrchr(path, L'\\')) && !_wcsicmp(name + 1, program) &&
             GetProcessTimes(p, &theirs, &x, &x, &x) && GetProcessTimes(GetCurrentProcess(), &mine, &x, &x, &x) && CompareFileTime(&theirs, &mine) < 0;
    if (p) CloseHandle(p);
    return is;
}
#endif
// Scaling. The manifest asks for "per-monitor v2", but Steam starts this program with its HighDpiAware compatibility
// layer, which takes the manifest's place: so the window's thread asks again itself (Windows 10 1607 and later have the
// call). The mode Windows really gave the window goes into the log, for scaling reports.
#define PER_MONITOR_V2 ((void *)(intptr_t)-4)
static void *user32_fn(const char *name) { return (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), name); }
static void dpi_per_monitor(void) {
    void *(WINAPI *set)(void *) = user32_fn("SetThreadDpiAwarenessContext");
    if (set) set(PER_MONITOR_V2);
}
static const char *dpi_mode(HWND w) {
    static const char *const names[3] = {"unaware", "system", "per-monitor"};
    void *(WINAPI *context)(HWND) = user32_fn("GetWindowDpiAwarenessContext");
    int (WINAPI *awareness)(void *) = user32_fn("GetAwarenessFromDpiAwarenessContext");
    BOOL (WINAPI *same)(void *, void *) = user32_fn("AreDpiAwarenessContextsEqual");
    int a = context && awareness ? awareness(context(w)) : -1;
    return a == 2 && same && same(context(w), PER_MONITOR_V2) ? "per-monitor v2" : a >= 0 && a <= 2 ? names[a] : "unknown";
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR unused, int show) {
    static char args[4096];
    DWORD t0 = GetTickCount();
    wchar_t wexe[MAX_PATH * 2], *cl = GetCommandLineW();
    char v[PATHN];
    g_main_tid = GetCurrentThreadId();
    winver_read();
    crash_catch();   // a crash from here on writes a CRASH line into launcher.log (once the game folder is known)
    GetModuleFileNameW(NULL, wexe, MAX_PATH * 2);
    U(wexe, g_exe, sizeof g_exe);
    for (int quote = 0; *cl && (quote || (*cl != ' ' && *cl != '\t')); cl++) if (*cl == '"') quote = !quote;   // past this exe's own name
    g_args = trim(U(cl, args, sizeof args));

    // install.bat / uninstall.bat and the engine fix DLL: <this exe in the Workshop item> --install|--uninstall "<game>"
    int do_inst = !strncmp(g_args, "--install ", 10), do_uninst = !strncmp(g_args, "--uninstall ", 12);
    if (do_inst || do_uninst) {
        if (!quoted(g_args, g_game, sizeof g_game)) snprintf(g_game, sizeof g_game, "%s", trim((char *)g_args + (do_inst ? 10 : 12)));
        CreateDirectoryW(W(P("%s\\TotalWarModManager", g_game)), NULL);
        return do_uninst ? !launcher_restore_ca(g_game) : launcher_swap(g_game, g_exe) < 0;
    }
    if (!find_game()) {
        MessageBoxW(NULL, L"" TITLE ": " GAME_EXE " was not found next to this launcher.", L"" TITLE, MB_ICONERROR);
        return 1;
    }
    SetCurrentDirectoryW(W(g_game));
    snprintf(g_home, sizeof g_home, "%s\\TotalWarModManager", g_game);
    snprintf(g_ini, sizeof g_ini, "%s\\launcher.ini", g_home);
    snprintf(g_sol_ini, sizeof g_sol_ini, "%s\\attila64\\settings.txt", g_game);
    CreateDirectoryW(W(g_home), NULL);
    wcscpy(g_log_w, W(P("%s\\launcher.log", g_home)));
    if (!GetFullPathNameW(L"..\\..\\workshop\\content\\" L"" APP_ID, MAX_PATH * 2, wexe, NULL)) wexe[0] = 0;
    for (char *c = U(wexe, g_ws, sizeof g_ws); *c; c++) if (*c == '\\') *c = '/';
    log_trim();
    // Steam's Play or a start by hand (a double-click on this exe, a shortcut): Steam sets these for what it starts
    int by_steam = env_on("SteamClientLaunch") || env_on("SteamGameId"), test = env_on("ATTILA_PICKER_TEST");
    {
        char names[400] = "", one[64];
        wchar_t *block = GetEnvironmentStringsW();
        for (wchar_t *e = block; e && *e; e += wcslen(e) + 1)
            if (!_wcsnicmp(e, L"Steam", 5) && strlen(names) + 66 < sizeof names) { U(e, one, sizeof one); one[strcspn(one, "=")] = 0; strcat(strcat(names, one), " "); }
        if (block) FreeEnvironmentStringsW(block);
        lg("start: %s, version %s, Windows %s; Steam's variables: %s", by_steam ? "by Steam" : "by hand", g_launcher_marker + sizeof LMARK - 1, g_winver, names[0] ? names : "none");
    }
    bat_to_game();
    { int q = quick_check(); if (q >= 0) return q; }   // the last starts ended by themselves: offer CA's launcher
#if HAS64
    // 64-bit Attila's own window has a "Normal Attila launcher" button, made to reach CA's launcher (Workshop upload). It
    // starts launcher\launcher.exe (its picker.c start_ca_launcher), which is this program: so it gets what it asked for
    if (started_by(L"attila64.exe") && exists(P("%s\\launcher\\launcher_ca.exe", g_game))) {
        lg("started by 64-bit Attila's \"Normal Attila launcher\" button: CA's launcher");
        quick_done();
        return run_ca_launcher(g_args);
    }
#endif
    int shown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;   // Shift held while pressing Play: this window
    // launcher=2 in the engine fix's ini: Steam's Play opens CA's launcher. Started by hand (or with Shift), this window
    // opens and offers to switch back.
    g_step = "reading which launcher to use";
    int choice = launcher_choice();
    launcher_choice_note();
    if (choice == 2 && by_steam && !shown && !test && exists(P("%s\\launcher\\launcher_ca.exe", g_game))) {
        lg("CA's launcher (" FIX_INI ": launcher=2)");
        quick_done();
        return run_ca_launcher(g_args);
    }
    g_step = "looking for a newer Mod Manager on the Workshop";
    if (!env_on("ATTILA_LAUNCHER_NO_UPDATE")) { int r = self_update(); if (r >= 0) return r; }   // tests switch it off

    g_step = "looking for 64-bit Attila";
    have64_check();
#if HAS64
    g_mode = g_have64 && settings_get("mode", v, sizeof v) && !strcmp(v, "64");
#endif
#ifdef ROME2
    g_play64 = g_r64 && settings_get("play64", v, sizeof v) && v[0] == '1';
#endif
    g_same_list = settings_get("same_list", v, sizeof v) && v[0] == '1';
    g_step = "starting GDI+ (pictures)";
    GdiplusStartupInput gsi = {1, NULL, FALSE, FALSE};
    ULONG_PTR gdiplus = 0;
    GdiplusStartup(&gdiplus, &gsi, NULL);
    g_step = "reading the mod lists and the mods";
    load_all();
    g_step = "reading the presets";
    presets_scan();
    g_step = "reading the settings";
    if (settings_get("theme", v, sizeof v)) g_theme = !_stricmp(v, g_theme_keys[TH_LIGHT]) ? TH_LIGHT : TH_DARK;
    host_read_settings();
    for (int k = 0; k < 2; k++)   // preset= before 1.02: one for both versions
        if (settings_get(k ? "preset64" : "preset32", v, sizeof v) || settings_get("preset", v, sizeof v)) snprintf(g_preset_of[k], sizeof g_preset_of[0], "%s", v);
    preset_use(g_preset_of[g_mode]);
    if (env("ATTILA_PICKER_SCALE", v, sizeof v)) g_force_scale = (float)atof(v) / 100.0f;
    if (settings_get("ui_size", v, sizeof v)) for (int i = 0; i < N_UI_SIZES; i++) if (atoi(v) == g_ui_sizes[i]) g_ui_pct = g_ui_sizes[i];

    g_step = "opening the window";
    crash_test_read();
    dpi_per_monitor();
    POINT cur = {0, 0};
    MONITORINFO mi = {sizeof mi};
    GetCursorPos(&cur);   // it opens on the monitor the mouse is on
    if (env("ATTILA_PICKER_AT", v, sizeof v)) sscanf(v, "%ld,%ld", &cur.x, &cur.y);   // the tests: on this monitor
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(mon, &mi);
    g_dpi = (int)monitor_dpi(mon);
    g_scale = ui_scale(g_dpi, mon);
    WNDCLASSW wc = {.style = CS_DBLCLKS, .lpfnWndProc = window_proc, .hInstance = inst, .hCursor = LoadCursorW(NULL, IDC_ARROW), .hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)), .lpszClassName = L"TotalWarModManager"};
    RegisterClassW(&wc);
    int cw = 1180, ch = 780, maxed = settings_get("window_max", v, sizeof v) && v[0] == '1';
    if (settings_get("window", v, sizeof v)) sscanf(v, "%dx%d", &cw, &ch);
    POINT mid = {(mi.rcWork.left + mi.rcWork.right) / 2, (mi.rcWork.top + mi.rcWork.bottom) / 2};
    RECT r = window_place((float)(cw < 940 ? 940 : cw), (float)(ch < 640 ? 640 : ch), &mi.rcWork, &mid);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"" TITLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, r.left, r.top, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    if (!w) return 1;
    ShowWindow(w, maxed ? SW_SHOWMAXIMIZED : test ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!test) SetForegroundWindow(w);
    SetFocus(w);
    UpdateWindow(w);
    g_open_ms = GetTickCount() - t0;
    lg("window open (%lu ms); DPI mode %s, dpi %d, scale %.2f, client %dx%d; compatibility layer: %s", (unsigned long)g_open_ms, dpi_mode(w), g_dpi, g_scale, g_w, g_h,
       env("__COMPAT_LAYER", v, sizeof v) ? v : "none");
    g_step = "window open";
    SetTimer(w, T_QUICK, 10000, NULL);   // up for 10 seconds: this start counts as a good one (crash.inc)
    crash_test();
    if (choice == 2) ask_open(ASK_BACK);   // Steam's Play opens CA's launcher: offer to switch back
    else if (!settings_get("welcomed", v, sizeof v)) {   // the first start: what this is, and where CA's launcher is (once)
        ask_open(ASK_WELCOME);
        settings_put("welcomed", "1");
    }
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    g_step = "after the window";
    for (int i = 0; i < g_nmods; i++) free_thumb(&g_mods[i]);
    if (g_big.img) GdipDisposeImage(g_big.img);
    GdiplusShutdown(gdiplus);
    if (g_result != 1 || g_go < 0) return 0;
    if (env_on("ATTILA_PICKER_ONLY")) { lg("test: would start %s (%s)", g_go == GO_CA ? "CA's launcher" : g_mode || g_play64 ? "64-bit" : "the game", g_go == GO_OWN_WINDOW ? "its own window" : "-"); return 0; }
    return start_after_window();
}
