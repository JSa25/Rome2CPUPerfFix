// Total War Mod Manager (JGdaCaesar). One window for a Total War game's mods, opened by Steam's Play button: it sits where
// Steam looks (<game>\launcher\launcher.exe; CA's launcher is kept beside it as launcher_ca.exe), so Play opens it with
// no Launch Options. Built for Total War: ATTILA (32-bit and Sol Invictus's 64-bit Attila) and, with -DROME2, for
// Total War: ROME II (game.h). Every file it reads or writes is the game's or the loader's own format: FORMATS.md.
//   32-bit / ROME II: the list is <game>\used_mods.txt; Play starts the game with "used_mods.txt;".
//   64-bit Attila:    the list is attila64\mod_list.txt, the settings attila64\settings.txt; Play starts attila64.exe
//                     with ATTILA_NO_PICKER=1 (its switch for "no window of my own").
// Command line: --install "<game>" puts this exe in CA's launcher's place, --uninstall "<game>" undoes it (the engine
// fix's install.bat, uninstall.bat and DLL run them).
#define UNICODE          // only for Windows' own names of cursors and icons: every call here names its wide form itself
#define _WIN32_WINNT 0x0A00   // Windows 10: Steam itself needs it
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <gdiplus.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
#include "game.h"

#ifndef LAUNCHER_VERSION
#define LAUNCHER_VERSION 104   // shipped: 100 (engine fix 7.6), 101 (7.6.1), 103 (ROME II 2.5); 102 never shipped. It only grows
#endif
#define STR_(x) #x
#define STR(x) STR_(x)
// The marker the engine fix's DLL and this program's own update look for in the exe. The start line of the log reads its
// number from it, so the linker never drops it as unused.
static const char g_launcher_marker[] = LMARK STR(LAUNCHER_VERSION);

#include "base.inc"
#include "lists.inc"
#include "packs.inc"

#if HAS64
static int g_mode;     // 0 = 32-bit, 1 = 64-bit: whose list is shown and what Play starts
static int g_have64;   // 64-bit Attila is installed (attila64\attila64.exe)
#else
enum { g_mode = 0, g_have64 = 0 };   // ROME II has one version: every 64-bit branch compiles away
#endif
#ifdef ROME2
#define TWO_VERSIONS 1   // the 32-bit / 64-bit switch at the top, as in Attila
// Sol Invictus's 64-bit Rome 2, installed by its own setup: the switch on 64-bit makes Play start its starter
// ("<install>\64-bit Rome 2.exe") after used_mods.txt is written. Its window never reads that file, it keeps a list of its
// own (write_list_r64), and is told to press its Play 64-bit itself (R2_PICKER_PLAY, host.inc).
static int g_r64, g_play64;   // installed / the switch (launcher.ini play64=1)
static char g_r64dir[PATHN];
#else
enum { g_play64 = 0 };
#define TWO_VERSIONS HAS64
#endif
static int g_sol_ok;      // its version is one this window drives; a newer one opens its own window
static int g_same_list;   // one mod list for both versions

// ---- The mods on this PC. The ticked ones come first, in load order (upper mods win); the rest A to Z.
typedef struct {
    char name[160], dir[PATHN];   // the pack's file name and its folder ("" = the game's data folder)
    char title[129];              // the Workshop item's title, "" = not known: the pack's name shows
    u64 ws, size, fp;             // Workshop item (0 = none), bytes, its version for the list code
    FILETIME time;
    int on, missing, fp_done;     // missing: ticked in a list but not on this PC, a row that waits for the Workshop
    int always;                   // a movie pack in data: the game loads it ticked or not, so it stays on, first, out of every list
    int under_n, under_by, over_n, over_of;   // conflict hints, by row; -1 = not known yet
    GpBitmap *thumb;              // small picture over thumb_px
    BYTE *thumb_px;
    int thumb_size, thumb_state;  // 0 not asked, 1 asked, 2 have, 3 none
} Mod;
static Mod *g_mods;
static int g_nmods, g_mods_cap;

static Mod *find_mod(const char *name) {
    for (int i = 0; i < g_nmods; i++) if (!_stricmp(g_mods[i].name, name)) return &g_mods[i];
    return NULL;
}
static Mod *add_mod(const char *name, const char *dir, const WIN32_FIND_DATAW *fd) {   // NULL = not a pack name, or there already
    if (!pack_name_ok(name) || find_mod(name)) return NULL;
    if (g_nmods == g_mods_cap) {
        Mod *q = realloc(g_mods, sizeof *q * (size_t)(g_mods_cap = g_mods_cap ? g_mods_cap * 2 : 256));
        if (!q) return NULL;
        g_mods = q;
    }
    Mod *m = &g_mods[g_nmods++];
    memset(m, 0, sizeof *m);
    snprintf(m->name, sizeof m->name, "%s", name);
    snprintf(m->dir, sizeof m->dir, "%s", dir);
    m->ws = ws_from_dir(dir);
    if (fd) { m->size = (u64)fd->nFileSizeHigh << 32 | fd->nFileSizeLow; m->time = fd->ftLastWriteTime; }
    m->under_n = m->over_n = m->under_by = m->over_of = -1;
    return m;
}
static const char *mod_path(const Mod *m) { return P("%s/%s", m->dir[0] ? m->dir : "data", m->name); }
// A pack's version for the list code: its size and its 28-byte header (the pack's own save time, file count and index
// sizes), the same bytes on every PC that has that version. 0 = not on this PC. (1.00 to 1.02 read no header for a pack
// in data, so a code with one ticked differs from theirs: JG's call, 2026-11-28.)
static u64 pack_version(const char *name) {
    static int next;   // the list code asks for the ticked packs in their order, which is the order of g_mods
    Mod *m = next < g_nmods && !_stricmp(g_mods[next].name, name) ? &g_mods[next] : find_mod(name);
    if (!m || m->missing) return 0;
    next = (int)(m - g_mods) + 1;
    if (!m->fp_done) {
        unsigned char hdr[28] = {0};
        size_t n = 0;
        char *h = file_read(mod_path(m), 28, &n);
        if (h && n == 28) memcpy(hdr, h, 28);
        free(h);
        m->fp = fnv(fnv(FNV0, &m->size, 8), hdr, 28);
        m->fp_done = 1;
    }
    return m->fp;
}
static void add_packs_in(const char *folder) {   // every .pack in a folder
    char dir[PATHN], name[480];
    WIN32_FIND_DATAW f;
    snprintf(dir, sizeof dir, "%s", folder);
    FILES(P("%s/*.pack", dir), f) if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) add_mod(U(f.cFileName, name, sizeof name), dir, &f);
}
// A pack in data is a mod when the game's manifest.txt does not name it and its header says mod (3) or movie (4).
static void add_data_mods(void) {
    char *manifest = file_read("data/manifest.txt", 8 << 20, NULL), name[480];
    WIN32_FIND_DATAW f;
    FILES("data/*.pack", f) {
        size_t nl = strlen(U(f.cFileName, name, sizeof name)), n = 0;
        int ours = 0;
#ifdef OWN_MOVIE_PACK
        ours = !_stricmp(name, OWN_MOVIE_PACK);
#endif
        for (const char *p = manifest; !ours && p && (p = strstr(p, name)); p++) ours = (p == manifest || p[-1] == '\n') && p[nl] == '\t';
        unsigned char *h = ours ? NULL : (unsigned char *)file_read(P("data/%s", name), 8, &n);
        Mod *m = h && n == 8 && !memcmp(h, "PFH", 3) && ((h[4] & 15) == 3 || (h[4] & 15) == 4) ? add_mod(name, "", &f) : NULL;
        if (m) m->always = (h[4] & 15) == 4;   // the game's load_release loads a movie pack in data by itself (FORMATS.md)
        free(h);
    }
    free(manifest);
}
static void add_workshop_mods(void) {
    char name[480];
    WIN32_FIND_DATAW f;
    FILES(P("%s/*", g_ws), f) if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && f.cFileName[0] != '.') add_packs_in(P("%s/%s", g_ws, U(f.cFileName, name, sizeof name)));
}

static int ticked_count(void) { int n = 0; while (n < g_nmods && g_mods[n].on) n++; return n; }
static int always_count(void) { int n = 0; while (n < g_nmods && g_mods[n].always) n++; return n; }   // they are the first rows
static void free_thumb(Mod *m) {
    if (m->thumb) GdipDisposeImage(m->thumb);
    free(m->thumb_px);
    m->thumb = NULL; m->thumb_px = NULL; m->thumb_state = 0;
}
static int by_name(const void *a, const void *b) { return _stricmp(((const Mod *)a)->name, ((const Mod *)b)->name); }
static void sort_rest(void) { int t = ticked_count(); qsort(g_mods + t, (size_t)(g_nmods - t), sizeof(Mod), by_name); }
static void move_row(int from, int to) {
    if (from < 0 || to < 0 || from >= g_nmods || to >= g_nmods || from == to) return;
    Mod t = g_mods[from];
    if (from < to) memmove(&g_mods[from], &g_mods[from + 1], (size_t)(to - from) * sizeof(Mod));
    else memmove(&g_mods[to + 1], &g_mods[to], (size_t)(from - to) * sizeof(Mod));
    g_mods[to] = t;
}
static void drop_row(int i) { free_thumb(&g_mods[i]); memmove(&g_mods[i], &g_mods[i + 1], (size_t)(g_nmods - i - 1) * sizeof(Mod)); g_nmods--; }
static int set_tick(int i, int on) {   // returns the mod's new row (-1: a missing one was dropped)
    if (i < 0 || i >= g_nmods || g_mods[i].on == on || g_mods[i].always) return i;
    int t = ticked_count();
    if (on) { g_mods[i].on = 1; move_row(i, t); return t; }
    if (g_mods[i].missing) { drop_row(i); return -1; }
    char name[160];
    strcpy(name, g_mods[i].name);
    g_mods[i].on = 0;
    move_row(i, t - 1);
    sort_rest();
    return (int)(find_mod(name) - g_mods);
}
static void ticked(List *out) {
    out->n = 0;
    for (int i = always_count(); i < g_nmods && g_mods[i].on; i++) list_add(out, g_mods[i].name, g_mods[i].ws);
}
static int apply_list(const List *l) {   // these mods ticked in this order; returns how many are not on this PC
    for (int i = g_nmods - 1; i >= 0; i--) { g_mods[i].on = 0; if (g_mods[i].missing) drop_row(i); }
    int t = 0, missing = 0;
    for (int i = 0; i < g_nmods; i++) if (g_mods[i].always) { g_mods[i].on = 1; move_row(i, t++); }
    for (int k = 0; k < l->n; k++) {
        Mod *m = find_mod(l->e[k].name);
        if (m && m->on) continue;
        if (!m) {
            if (!(m = add_mod(l->e[k].name, "", NULL))) continue;
            m->missing = 1;
            m->ws = l->e[k].ws;
            missing++;
        }
        m->on = 1;
        move_row((int)(m - g_mods), t++);
    }
    sort_rest();
    return missing;
}
static void rescan_item(u64 ws) {   // Steam finished an item: its packs join, a missing row becomes the mod
    char dir[PATHN], name[480];
    WIN32_FIND_DATAW f;
    snprintf(dir, sizeof dir, "%s/%llu", g_ws, ws);
    FILES(P("%s/*.pack", dir), f) {
        Mod *m = find_mod(U(f.cFileName, name, sizeof name));
        if (!m) { add_mod(name, dir, &f); continue; }
        if (!m->missing) continue;
        strcpy(m->dir, dir);
        m->ws = ws;
        m->size = (u64)f.nFileSizeHigh << 32 | f.nFileSizeLow;
        m->time = f.ftLastWriteTime;
        m->missing = m->fp_done = 0;
        free_thumb(m);
    }
    sort_rest();
}

// ---- The list files, both in the game's own form: add_working_directory "<folder>"; lines, then mod "<pack>"; lines;
// anything else in the file is kept as it is. 32-bit / ROME II: <game>\used_mods.txt. 64-bit: attila64\mod_list.txt.
static char *g_other[2];   // the other lines of each file
static List g_snap[2];     // each version's ticked list while the window shows the other one
static const char *list_file(int mode) { return P(mode ? "%s\\attila64\\mod_list.txt" : "%s\\used_mods.txt", g_game); }
static void read_list(int mode, List *out) {
    char *t = file_read(list_file(mode), 8 << 20, NULL), *at, *l, q[1024];
    // no 64-bit list yet: it starts as the 32-bit one, as 64-bit Attila does (its picker.c mod_list_path)
    if (!t && mode) t = file_read(list_file(0), 8 << 20, NULL);
    Buf other = {0};
    out->n = 0;
    for (at = t; (l = next_line(&at));) {
        if (!strncmp(l, "add_working_directory", 21)) { if (quoted(l, q, sizeof q)) add_packs_in(q); }
        else if (!strncmp(l, "mod ", 4)) { if (quoted(l, q, sizeof q) && pack_name_ok(q)) list_add(out, q, 0); }
        else if (l[0]) put(&other, "%s\r\n", l);
    }
    free(g_other[mode]);
    g_other[mode] = other.p;
    free(t);
}
static Buf list_text(void) {   // the ticked mods that are on this PC
    Buf b = {0};
    for (int i = 0; i < g_nmods && g_mods[i].on; i++) {
        int seen = g_mods[i].missing || !g_mods[i].dir[0];
        for (int j = 0; j < i && !seen; j++) seen = !g_mods[j].missing && !_stricmp(g_mods[j].dir, g_mods[i].dir);
        if (!seen) put(&b, "add_working_directory \"%s\";\r\n", g_mods[i].dir);
    }
    for (int i = always_count(); i < g_nmods && g_mods[i].on; i++) if (!g_mods[i].missing) put(&b, "mod \"%s\";\r\n", g_mods[i].name);
    return b;
}
static int write_list(int mode) {   // 1 = written
    Buf b = list_text();
    if (g_other[mode]) put(&b, "%s", g_other[mode]);
    int ok = file_write(list_file(mode), b.p ? b.p : "", b.n);
    free(b.p);
    return ok;
}
#ifdef ROME2
// 64-bit Rome 2's own list, <install>\mod_list.txt: UTF-8 with a byte order mark (seen in a file it wrote), the lines as in
// 64-bit Attila's mod_list.txt, which is by the same author. The player's list from before is kept once beside it.
static int write_list_r64(void) {
    char path[PATHN];
    snprintf(path, sizeof path, "%s\\mod_list.txt", g_r64dir);
    wchar_t *from = _wcsdup(W(path)), *to = _wcsdup(W(P("%s\\mod_list_before_mod_manager.txt", g_r64dir)));
    if (from && to) CopyFileW(from, to, TRUE);
    free(from);
    free(to);
    Buf b = {0}, l = list_text();
    put(&b, "\xEF\xBB\xBF%s", l.p ? l.p : "");
    int ok = file_write(path, b.p, b.n);
    free(l.p);
    free(b.p);
    return ok;
}
#endif
static void save_list(void) {
    if (!write_list(g_mode) || (g_same_list && g_have64 && !write_list(!g_mode)))
        MessageBoxW(NULL, L"Could not save the mod list. The game starts with the previous list.", L"" TITLE, MB_ICONWARNING);
}
static void load_all(void) {
    List now = {0};
    read_list(g_mode, &now);
    if (g_have64) read_list(!g_mode, &g_snap[!g_mode]);
    add_data_mods();
    add_workshop_mods();
    apply_list(&now);
    free(now.e);
}

// ---- Presets: TotalWarModManager\presets\<name>.txt, in the export's form. preset32= / preset64= in launcher.ini: the one
// each version uses. "No mods" is built in (no file): it unticks everything and is never saved over or deleted.
static const char NO_MODS[] = "No mods";
enum { MAX_PRESETS = 64 };   // shortcut: the Presets menu has no scrolling, so it lists the first 64 by name; more files than that stay on disk unlisted
static char g_presets[MAX_PRESETS][64];
static int g_npresets;
static char g_preset[64], g_preset_of[2][64];   // the one in use: shown, and each version's
static List g_preset_list;                      // its mods as saved, to show "changed"
static int g_preset_ok;
static int preset_builtin(const char *name) { return !_stricmp(name, NO_MODS); }
static const char *preset_path(const char *name) { return P("%s\\presets\\%s.txt", g_home, name); }
static int by_text(const void *a, const void *b) { return _stricmp(a, b); }
static void presets_scan(void) {
    WIN32_FIND_DATAW f;
    char name[480];
    g_npresets = 0;
    FILES(P("%s\\presets\\*.txt", g_home), f) {
        size_t n = strlen(U(f.cFileName, name, sizeof name));
        if (n < 5 || g_npresets == MAX_PRESETS) continue;
        name[n - 4] = 0;
        if (preset_name_ok(name) && !preset_builtin(name)) strcpy(g_presets[g_npresets++], name);
    }
    qsort(g_presets, (size_t)g_npresets, sizeof g_presets[0], by_text);
}
static int preset_read(const char *name, List *out) {   // 0 = it cannot be read
    out->n = 0;
    if (preset_builtin(name)) return 1;
    char *t = file_read(preset_path(name), 4 << 20, NULL);
    if (t) list_parse(t, out, NULL);
    free(t);
    return t != NULL;
}
static void preset_use(const char *name) {   // shows this preset as the one in use; its ticks are set by whoever calls
    g_preset_ok = name[0] && preset_name_ok(name) && preset_read(name, &g_preset_list);
    snprintf(g_preset, sizeof g_preset, "%s", g_preset_ok ? name : "");
}
static int preset_write(const char *name) {
    if (preset_builtin(name)) return 0;
    CreateDirectoryW(W(P("%s\\presets", g_home)), NULL);
    List l = {0};
    ticked(&l);
    char *t = list_format(&l);
    int ok = t && file_write(preset_path(name), t, strlen(t));
    free(t);
    if (ok) { list_copy(&g_preset_list, &l); snprintf(g_preset, sizeof g_preset, "%s", name); g_preset_ok = 1; presets_scan(); }
    free(l.e);
    return ok;
}
static int preset_changed(void) {
    int a = always_count(), t = ticked_count() - a;
    if (!g_preset[0] || !g_preset_ok) return 0;
    if (t != g_preset_list.n) return 1;
    for (int i = 0; i < t; i++) if (_stricmp(g_mods[a + i].name, g_preset_list.e[i].name)) return 1;
    return 0;
}
// Switches the window between the versions; their ticked lists and presets are kept apart (or one of each for both). The
// list of the version left is saved now, so each version's file and preset agree.
static void set_mode(int m) {
#if HAS64
    if (m == g_mode || (m && !g_have64)) return;
    ticked(&g_snap[g_mode]);
    strcpy(g_preset_of[g_mode], g_preset);
    if (!g_same_list && !write_list(g_mode)) lg("could not save the %s mod list", g_mode ? "64-bit" : "32-bit");
    g_mode = m;
    if (!g_same_list) { apply_list(&g_snap[m]); preset_use(g_preset_of[m]); }
    settings_put("mode", m ? "64" : "32");
#endif
}
static List g_undo;   // the list before the last big change (Ctrl+Z)
static int g_undo_ok;
static char g_undo_preset[64];
static void undo_keep(void) { ticked(&g_undo); g_undo_ok = 1; strcpy(g_undo_preset, g_preset); }

#include "host.inc"
#include "work.inc"
#include "draw.inc"
#include "window.inc"
#include "input.inc"
#include "crash.inc"
#include "test.inc"
#include "main.inc"
