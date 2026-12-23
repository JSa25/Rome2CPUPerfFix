// ---- What this program does outside its window: the engine fix and its add-ons, which launcher Steam's Play opens,
// its place on the Play button, updates from the Workshop, and starting the game.

// The engine fix's own update code, unchanged (heapfix/update.c; ROME II's is its own update.c): the same rules for the
// same files, so the two never disagree. It brings update_from, addon_update_from, pe_complete, file_version, and for
// Attila plugin64_update_from; for ROME II addon_item.
#include "update.c"

// ---- 64-bit Attila's settings.txt (its picker.c writes the same keys)
static char g_sol_ini[PATHN];
static int sol_get(const char *name, char *out, size_t size) { return ini_get(g_sol_ini, name, out, size); }
static int sol_flag(const char *name, int dflt) { char v[16]; return sol_get(name, v, sizeof v) ? v[0] != '0' : dflt; }
static const struct { const char *text; int percent; } g_sizes[] = {   // interface_size: a percentage, or like1080p
    {"100%", 100}, {"Auto (like 1080p)", 0}, {"125%", 125}, {"150%", 150}, {"175%", 175}, {"200%", 200}, {"250%", 250}};
enum { N_SIZES = sizeof g_sizes / sizeof g_sizes[0], SIZE_AUTO = 1 };
static const char *const g_sharp_texts[] = {"Game setting", "Off", "2x", "4x", "8x", "16x"};   // texture_sharpness: game, 0..4
static const char *const g_shadow_texts[] = {"Every frame", "Every 2nd frame", "Every 3rd frame", "Every 4th frame"};   // shadow_refresh: 1..4
static const char *const g_gfx_texts[] = {"DirectX 11", "OpenGL"};   // graphics: dx11 / opengl_chosen (opengl_fallback: its own safety net)

// ---- The engine fix and its add-ons on disk
// which = 0: the installed copy (32-bit / ROME II: <game>\dinput8.dll; 64-bit: attila64\plugins\perffix64.dll), 1: the Workshop copy
static const char *perffix_path(int which) {
    if (which) return P("%s/" ENGINE_ITEM "/%s", g_ws, g_mode ? "perffix64.dll" : "dinput8.dll");
    return P(g_mode ? "%s\\attila64\\plugins\\perffix64.dll" : "%s\\dinput8.dll", g_game);
}
static int addon_on_disk(int a) {
    if (a == AD_PERF)   // in use, on the Workshop, or switched off: here (plugins_off, dinput8.dll.off) or in 64-bit Attila's window (unticked)
        return exists(perffix_path(0)) || exists(perffix_path(1)) || exists(P(g_mode ? "%s\\attila64\\plugins_off\\perffix64.dll" : "%s\\dinput8.dll.off", g_game)) ||
               (g_mode && exists(P("%s\\attila64\\unticked\\perffix64.dll", g_game)));
    if (a == AD_UPSCALE)
        return exists(P("%s\\FrameBridge\\helper64.exe", g_game)) || exists(P("%s/%llu/FrameBridge/helper64.exe", g_ws, g_addon_ws[a])) ||
               (HAS64 && exists(P("%s\\attila64\\unticked\\FrameBridge\\helper64.exe", g_game)));
    return exists(P("%s\\attila64\\ui4k", g_game)) || exists(P("%s/%llu/ui4k/attila64_sharp_ui.txt", g_ws, g_addon_ws[a]));
}
static int addon_upscale_on(void) {   // the add-on's own switch: addon=on|off in <game>\FrameBridge\settings.txt
    char v[32];
    return !(ini_get(P("%s\\FrameBridge\\settings.txt", g_game), "addon", v, sizeof v) && !_stricmp(v, "off"));
}

// ---- The last game's log, for the crash note and the Log menu: 64-bit Attila's attila64_log.txt, else the engine fix's
static const char *last_log_path(void) { return P(g_mode ? "%s\\attila64\\attila64_log.txt" : "%s\\" FIX_LOG, g_game); }
static char *last_log_text(void) {
    size_t n = 0;
    char *t = file_read(last_log_path(), 8 << 20, &n);
    if (t && !n) { free(t); t = NULL; }
    return t;
}
static int last_game_crashed(void) {   // 64-bit Attila writes "CRASH ..." lines into its log
    char *t = g_mode ? last_log_text() : NULL;
    int c = t && (!strncmp(t, "CRASH ", 6) || strstr(t, "\nCRASH "));
    free(t);
    return c;
}

// ---- Which launcher Steam's Play opens: [mod] launcher= in the engine fix's ini in the game folder. 1 = this program
// (also when the line is missing), 2 = CA's launcher. The engine fix DLL reads the same line (its launcher_hook.c): with
// 2 it leaves launcher\launcher.exe alone. A player can always change it by hand.
static const char LAUNCHER_NOTE[] = "; which launcher Steam's Play button opens: 1 = " TITLE ", 2 = CA's launcher";
static int launcher_choice(void) { return GetPrivateProfileIntW(L"mod", L"launcher", 1, W(P("%s\\" FIX_INI, g_game))) == 2 ? 2 : 1; }
// Writes launcher=<v>. An ini without the line gets it, with its note, at the top of [mod] (the section, or the file, is
// made when missing; only_if_file: not when there is no ini). 1 = written.
static int launcher_choice_put(int v, int only_if_file) {
    char ini[PATHN];
    wchar_t have[8], val[8];
    size_t len = 0;
    snprintf(ini, sizeof ini, "%s\\" FIX_INI, g_game);
    swprintf(val, 8, L"%d", v);
    if (GetPrivateProfileStringW(L"mod", L"launcher", L"", have, 8, W(ini))) return WritePrivateProfileStringW(L"mod", L"launcher", val, W(ini)) != 0;
    char *t = file_read(ini, 4 << 20, &len), *sec = NULL;
    if (!t && only_if_file) return 0;
    for (char *l = t; l && *l && !sec; l += strcspn(l, "\n"), l += *l == '\n') {
        char *s = l + strspn(l, " \t");
        if (!_strnicmp(s, "[mod]", 5)) { sec = l + strcspn(l, "\n"); sec += *sec == '\n'; }
    }
    Buf o = {0};
    if (sec) put(&o, "%.*s%s\r\nlauncher=%d\r\n%s", (int)(sec - t), t, LAUNCHER_NOTE, v, sec);
    else put(&o, "%s%s[mod]\r\n%s\r\nlauncher=%d\r\n", t ? t : "", len && t[len - 1] != '\n' ? "\r\n\r\n" : len ? "\r\n" : "", LAUNCHER_NOTE, v);
    int ok = o.p && file_write(ini, o.p, o.n);
    free(o.p);
    free(t);
    return ok;
}
static void launcher_choice_note(void) {   // the line in the ini, so players see the setting (only when the file is there and has no such line yet)
    wchar_t have[8];
    if (!GetPrivateProfileStringW(L"mod", L"launcher", L"", have, 8, W(P("%s\\" FIX_INI, g_game)))) launcher_choice_put(1, 1);
}

// ---- Steam's Play button runs <game>\launcher\launcher.exe. This program goes there and CA's launcher stays beside it
// as launcher_ca.exe. Used by --install and by the engine fix DLL at each game start, which also repairs it after
// Steam's "Verify files" or a CA update wrote CA's launcher.exe again. Which file is which: this program carries LMARK.
// src = a complete copy of this program. 1 = put in place, 0 = nothing to do, -1 = failed (CA's launcher stays usable).
static int launcher_swap(const char *game, const char *src) {
    char cur[PATHN], ca[PATHN], old[PATHN];
    if (!exists(P("%s\\launcher", game))) return 0;
    snprintf(cur, sizeof cur, "%s\\launcher\\launcher.exe", game);
    snprintf(ca, sizeof ca, "%s\\launcher\\launcher_ca.exe", game);
    snprintf(old, sizeof old, "%s.old", cur);
    int theirs = launcher_version(src), mine = launcher_version(cur);
    if (!theirs || !pe_complete(W(src))) return -1;   // not this program, or Steam is still downloading it
    if (mine >= theirs) return 0;                    // in place and as new (it also updates itself from the Workshop)
    if (exists(cur)) {
        if (!mine) { if (!file_move(cur, ca, MOVEFILE_REPLACE_EXISTING)) return -1; }   // CA's (maybe a newer one of CA's)
        else {   // an older copy of this program, maybe running: moved aside (deleted the next time)
            DeleteFileW(W(old));
            if (!file_move(cur, old, MOVEFILE_REPLACE_EXISTING)) return -1;
        }
    }
    if (CopyFileW(W(src), W(cur), FALSE) && launcher_version(cur) == theirs) return 1;
    DeleteFileW(W(cur));
    if (!mine && exists(ca)) file_move(ca, cur, 0);   // CA's launcher back where Steam looks
    return -1;
}
// The way back: CA's launcher where Steam looks, this program's exe gone (its settings and presets stay). 1 = done, or
// nothing to do; 0 = failed.
static int launcher_restore_ca(const char *game) {
    char cur[PATHN], ca[PATHN], old[PATHN];
    snprintf(cur, sizeof cur, "%s\\launcher\\launcher.exe", game);
    snprintf(ca, sizeof ca, "%s\\launcher\\launcher_ca.exe", game);
    snprintf(old, sizeof old, "%s.old", cur);
    DeleteFileW(W(old));
    if (exists(cur) && !launcher_version(cur)) {   // CA's launcher is in place already (Steam's "Verify files"): a stale copy beside it
        DeleteFileW(W(ca));
        return 1;
    }
    if (!exists(ca)) return !exists(cur);   // this program without CA's beside it: nothing to put back (Steam's "Verify files" does)
    if (exists(cur) && !file_move(cur, old, MOVEFILE_REPLACE_EXISTING)) return 0;   // a running exe can be renamed
    if (!file_move(ca, cur, 0)) { file_move(old, cur, 0); return 0; }
    DeleteFileW(W(old));   // still running: it stays as launcher.exe.old, which the next install deletes
    return 1;
}

// ---- 64-bit Attila: installed, and a version this window drives (its exe's own version number)
static void have64_check(void) {
#if HAS64
    wchar_t *exe = W(P("%s\\attila64\\attila64.exe", g_game));
    DWORD h = 0, n = GetFileVersionInfoSizeW(exe, &h);
    void *buf = n ? malloc(n) : NULL;
    VS_FIXEDFILEINFO *fi = NULL;
    UINT len = 0;
    g_have64 = GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
    g_sol_ok = 0;
    if (buf && GetFileVersionInfoW(exe, 0, n, buf) && VerQueryValueW(buf, L"\\", (void **)&fi, &len) && fi) {
        int major = HIWORD(fi->dwFileVersionMS), minor = LOWORD(fi->dwFileVersionMS);
        g_sol_ok = g_have64 && (major || minor) && (major < SOL_TESTED_MAJOR || (major == SOL_TESTED_MAJOR && minor <= SOL_TESTED_MINOR));
    }
    free(buf);
#endif
#ifdef ROME2
    // where its setup puts it (its per-user uninstall entry); ATTILA_TEST_64_DIR: the tests' own folder
    DWORD n = sizeof g_r64dir;
    if (!env("ATTILA_TEST_64_DIR", g_r64dir, sizeof g_r64dir) &&
        RegGetValueA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\64-bit Rome 2", "InstallLocation",
                     RRF_RT_REG_SZ, NULL, g_r64dir, &n))
        g_r64dir[0] = 0;
    if (!g_r64dir[0] && !env_on("ATTILA_TEST_64_DIR") && exists("C:\\Games\\64-bit Rome 2\\64-bit Rome 2.exe"))
        strcpy(g_r64dir, "C:\\Games\\64-bit Rome 2");   // no uninstall entry (a setup run in a sandbox writes none): its setup's default folder
    g_r64 = g_r64dir[0] && exists(P("%s\\64-bit Rome 2.exe", g_r64dir));
    lg("64-bit Rome 2: %s%s", g_r64dir[0] ? g_r64dir : "no install entry", g_r64 ? "" : g_r64dir[0] ? " (its exe is missing)" : "");
#endif
}

// ---- Starting things
static HWND g_win;
// Starts a program and waits for it (Steam sees one game session from Play to the end). Returns its exit code.
static DWORD run_and_wait(const char *exe, const char *args, const char *dir, int hide_window) {
    wchar_t cmd[4096];
    char line[2000];
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    snprintf(line, sizeof line, "\"%s\" %s", exe, args ? args : "");
    MultiByteToWideChar(CP_UTF8, 0, line, -1, cmd, 4096);
    if (!CreateProcessW(W(exe), cmd, NULL, NULL, FALSE, 0, NULL, dir ? W(dir) : NULL, &si, &pi)) { lg("could not start %s (error %lu)", exe, GetLastError()); return 2; }
    lg("started: %s", line);
    CloseHandle(pi.hThread);
    if (hide_window && g_win) ShowWindow(g_win, SW_HIDE);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return code;
}
// Steam sets these for what it starts. Set here too: a start by hand has none, and then CA's launcher cannot tell Steam
// which game it is (a player's "no license"), and the game would restart itself through Steam, back into this program.
static void steam_ids(void) {
    SetEnvironmentVariableW(L"SteamAppId", L"" APP_ID);
    SetEnvironmentVariableW(L"SteamGameId", L"" APP_ID);
}
static int run_ca_launcher(const char *args) {   // CA's own launcher, kept beside this program
    char exe[PATHN], dir[PATHN];
    snprintf(dir, sizeof dir, "%s\\launcher", g_game);
    snprintf(exe, sizeof exe, "%s\\launcher_ca.exe", dir);
    steam_ids();
    return (int)run_and_wait(exe, args, dir, 1);
}

// 64-bit: the engine fix off (perf_fix=0 in attila64\settings.txt) = perffix64.dll moved out of attila64\plugins into
// attila64\plugins_off, so 64-bit Attila does not load it at all; on = moved back. Before every 64-bit start: the 32-bit
// engine fix puts a missing plugin back when 32-bit Attila runs.
static void plugin64_place(void) {
    char on[PATHN], off[PATHN];
    snprintf(on, sizeof on, "%s\\attila64\\plugins\\perffix64.dll", g_game);
    snprintf(off, sizeof off, "%s\\attila64\\plugins_off\\perffix64.dll", g_game);
    if (!sol_flag("perf_fix", 1)) {
        if (!exists(on)) return;
        CreateDirectoryW(W(P("%s\\attila64\\plugins_off", g_game)), NULL);
        if (file_move(on, off, MOVEFILE_REPLACE_EXISTING)) lg("engine fix off: perffix64.dll moved to attila64\\plugins_off");
        else lg("engine fix off: moving perffix64.dll out of attila64\\plugins failed (error %lu)", GetLastError());
    } else if (!exists(on) && exists(off)) {
        if (file_move(off, on, 0)) lg("engine fix on: perffix64.dll back in attila64\\plugins");
        else lg("engine fix on: moving perffix64.dll back into attila64\\plugins failed (error %lu)", GetLastError());
    }
}

// ---- Updates before the game starts: the engine fix (and its 64-bit plugin) and the upscaling add-on, from the Workshop.
// Nothing is loaded yet, so a newer file takes effect on this Play. update_off.txt in the game folder stops all of it.
static void update_before_play(void) {
    wchar_t game[MAX_PATH], ws[MAX_PATH], a[MAX_PATH * 2], b[MAX_PATH * 2];
    if (exists(P("%s\\update_off.txt", g_game))) { lg("update: update_off.txt found, nothing taken from the Workshop"); return; }
    wcscpy(game, W(g_game));
    wcscpy(ws, W(g_ws));
    for (wchar_t *c = ws; *c; c++) if (*c == L'/') *c = L'\\';
#if HAS64
    swprintf(a, MAX_PATH * 2, L"%ls\\attila64\\plugins", game);
    swprintf(b, MAX_PATH * 2, L"%ls\\" WORKSHOP_ITEM L"\\perffix64.dll", ws);
    if (sol_flag("perf_fix", 1)) plugin64_update_from(a, b, lg);   // switched off: it would put the plugin back
#endif
    swprintf(a, MAX_PATH * 2, L"%ls\\dinput8.dll", game);   // switched off (dinput8.dll.off): left as it is
    swprintf(b, MAX_PATH * 2, L"%ls\\" WORKSHOP_ITEM L"\\dinput8.dll", ws);
    if (GetFileAttributesW(a) != INVALID_FILE_ATTRIBUTES) update_from(a, b, file_version(a), lg);
    swprintf(a, MAX_PATH * 2, L"%ls\\FrameBridge", game);
#ifdef ROME2
    wchar_t id[24];   // the add-on follows the Workshop item its install.bat wrote into FrameBridge\source.txt
    if (!addon_item(a, id, 24)) return;
    swprintf(b, MAX_PATH * 2, L"%ls\\%ls\\FrameBridge", ws, id);
#else
    swprintf(b, MAX_PATH * 2, L"%ls\\" ADDON_ITEM L"\\FrameBridge", ws);
#endif
    addon_update_from(a, b, lg);
}

static void quick_done(void);   // crash.inc
static const char *g_args = "";   // this program's command line after the exe (Steam's own arguments): handed to CA's launcher
// This program updates itself before anything else: a newer copy in the engine fix's Workshop item (complete, as the fix
// checks its own) takes this exe's place (this one renamed to .old, deleted next time) and runs with the same command
// line; this one waits. -1 = no update.
static int self_update(void) {
    char old[PATHN], ws[PATHN];
    snprintf(old, sizeof old, "%s.old", g_exe);
    snprintf(ws, sizeof ws, "%s/" ENGINE_ITEM "/TotalWarModManager.exe", g_ws);
    DeleteFileW(W(old));
    if (exists(P("%s\\update_off.txt", g_game))) return -1;
    int theirs = launcher_version(ws);
    if (theirs <= LAUNCHER_VERSION) return -1;
    if (!pe_complete(W(ws))) { lg("self-update: version %d not fully downloaded yet", theirs); return -1; }
    if (!file_move(g_exe, old, MOVEFILE_REPLACE_EXISTING)) return -1;
    if (!CopyFileW(W(ws), W(g_exe), FALSE) || launcher_version(g_exe) != theirs) {
        DeleteFileW(W(g_exe));
        file_move(old, g_exe, MOVEFILE_REPLACE_EXISTING);
        lg("self-update: copying version %d failed, this one runs", theirs);
        return -1;
    }
    lg("self-update: %d -> %d", LAUNCHER_VERSION, theirs);
    quick_done();   // the new version counts its own start
    return (int)run_and_wait(g_exe, g_args, NULL, 0);
}
// use_CA_launcher.bat, the way back to CA's launcher from outside this window: from the engine fix's Workshop item into
// the game folder too, where players look first. At each start, before anything that could fail; a changed one replaces it.
static void bat_to_game(void) {
    char from[PATHN], to[PATHN];
    snprintf(from, sizeof from, "%s/" ENGINE_ITEM "/use_CA_launcher.bat", g_ws);
    snprintf(to, sizeof to, "%s\\use_CA_launcher.bat", g_game);
    size_t na = 0, nb = 0;
    char *a = file_read(from, 4 << 20, &na), *b = a ? file_read(to, 4 << 20, &nb) : NULL;
    if (a && (!b || na != nb || memcmp(a, b, na))) {
        if (CopyFileW(W(from), W(to), FALSE)) lg("use_CA_launcher.bat put into the game folder");
        else lg("use_CA_launcher.bat: copying it into the game folder failed (error %lu)", GetLastError());
    }
    free(a);
    free(b);
}

// ---- What Play does, after the window has saved everything
enum { GO_GAME, GO_OWN_WINDOW, GO_CA };   // the game / 64-bit Attila's own window / CA's launcher
static int g_go = -1;
#ifdef ROME2
// The game's "out-of-date mods" question comes up at a start when a ticked mod has no up-to-date record of CA's AND
// last_game_version is not 0x20004 under the game's key (HKCU; the Launcher\<number> key when it exists, else Rome2: the
// game's own rule). The game deletes that value at each start and writes it back only when it ends through its own quit,
// so after a crash the next start with mods asks, whichever launcher started it. The mods are picked in this window: a
// missing value is put back. Another number (the first start after a game update) and everything else is left alone.
static void clean_exit_marker(void) {
    wchar_t key[160] = L"Software\\The Creative Assembly\\Launcher\\" L"" APP_ID;
    HKEY k;
    DWORD v = 0x20004, n = sizeof v;
    if (env_on("ATTILA_TEST_REG_KEY")) GetEnvironmentVariableW(L"ATTILA_TEST_REG_KEY", key, 160);   // the tests' own key
    else if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE, &k)) wcscpy(key, L"Software\\The Creative Assembly\\Rome2");
    else RegCloseKey(k);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k)) return;   // the game never ran: nothing to ask about
    if (RegQueryValueExW(k, L"last_game_version", NULL, NULL, NULL, &n) == ERROR_FILE_NOT_FOUND) {
        LONG r = RegSetValueExW(k, L"last_game_version", 0, REG_DWORD, (const BYTE *)&v, sizeof v);
        lg("last_game_version was missing (the last game did not end through its own quit): %s", r ? "could not put it back" : "put back, so no out-of-date mods question");
    }
    RegCloseKey(k);
}
#endif
static int start_after_window(void) {
    char exe[PATHN], dir[PATHN];
    if (g_go == GO_CA) return run_ca_launcher(g_args);
    if (g_mode) plugin64_place();   // first: on again, the update below then finds the plugin in its place
    update_before_play();
    steam_ids();
    if (g_mode) {
        snprintf(dir, sizeof dir, "%s\\attila64", g_game);
        snprintf(exe, sizeof exe, "%s\\attila64.exe", dir);
        if (g_go == GO_GAME) SetEnvironmentVariableW(L"ATTILA_NO_PICKER", L"1");   // its switch: no window of its own (its loader.c)
        return (int)run_and_wait(exe, "", dir, 1);
    }
#ifdef ROME2
    clean_exit_marker();
    if (g_play64 && g_r64) {
        snprintf(exe, sizeof exe, "%s\\64-bit Rome 2.exe", g_r64dir);
        // shortcut: R2_PICKER_PLAY is its own switch for pressing Play in its window (undocumented): with it the game starts
        // at once with the mods ticked here; its own window (GO_OWN_WINDOW) shows as before, with the ticks made there
        if (g_go == GO_GAME) {
            SetEnvironmentVariableW(L"R2_PICKER_PLAY", L"1");
            int ok = write_list_r64();
            lg("64-bit Rome 2's mod_list.txt: %s", ok ? "written" : "could not be written");
            if (!ok) MessageBoxW(NULL, L"Could not save 64-bit Rome 2's mod list. It starts with its previous list.", L"" TITLE, MB_ICONWARNING);
        }
        return (int)run_and_wait(exe, "", g_r64dir, 1);
    }
#endif
    snprintf(exe, sizeof exe, "%s\\" GAME_EXE, g_game);
    // as CA's launcher does: its own arguments (Steam's Launch Options) first, then the list (FORMATS.md)
    return (int)run_and_wait(exe, P("%s%sused_mods.txt;", g_args, g_args[0] ? " " : ""), g_game, 1);
}
