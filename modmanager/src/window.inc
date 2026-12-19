// ---- The window. One window, drawn by itself into a back buffer (no flicker). Two real edit boxes (the search, a
// preset's name); everything else is drawn here, and each drawing registers the rectangles that can be clicked (hits),
// which the mouse and the keyboard then use. Every size is in 100%-screen units and goes through S().

enum {   // what was clicked; arg tells which one. The tests press them by number (act:id,arg): new ones go at the end
    W_NONE, W_PRESET, W_SAVE, W_SAVEAS, W_DELETE, W_IMPORT, W_EXPORT, W_CODE, W_NOTE, W_SEARCH, W_SEARCH_CLEAR, W_FILTER,
    W_LIST, W_ROW, W_CHECK, W_ROW_SUB, W_ROW_PAGE, W_SECT, W_SCROLL, W_SEL_PAGE, W_SEL_FOLDER, W_SEL_UP, W_SEL_DOWN, W_SEL_SUB,
    W_ADDON_TOG, W_ADDON_SUB, W_ADDON_PAGE, W_SETTING, W_FPS, W_THEME, W_LOG, W_QUIT, W_PLAY, W_MENU, W_SHEET, W_SHEET_SUB,
    W_SHEET_SCROLL, W_EMPTY, W_TIP, W_NAME_EDIT, W_MODE, W_LAUNCHER, W_DISCORD, W_FILES
};
enum { T_TOAST = 1, T_DRAG, T_TIP, T_SCRIPT, T_QUICK };

typedef struct { RECT r; int id, arg, focus; const char *tip; } Hit;
static Hit g_hits[1200];
static int g_nhits, g_overlay_from;   // hits from g_overlay_from on belong to the open menu or question
static char g_pool[65536];            // texts made for this drawing (tooltips keep pointing at them until the next)
static int g_pool_at;
static const char *pool(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int room = (int)sizeof g_pool - g_pool_at, n = room > 1 ? vsnprintf(g_pool + g_pool_at, (size_t)room, fmt, ap) : -1;
    va_end(ap);
    if (n < 0 || n >= room) return "";
    g_pool_at += n + 1;
    return g_pool + g_pool_at - n - 1;
}

static int g_w, g_h;                    // client size, pixels
static int g_dpi = 96;
static float g_force_scale;             // ATTILA_PICKER_SCALE (tests)
static int g_ui_pct = 100;              // Settings > Interface size, on top of Windows' scaling (launcher.ini ui_size)
static const int g_ui_sizes[] = {80, 90, 100, 110, 125, 150, 175, 200};
enum { N_UI_SIZES = sizeof g_ui_sizes / sizeof g_ui_sizes[0] };
static HDC g_bb;                        // back buffer
static HBITMAP g_bb_bmp, g_bb_old;
static HWND g_search, g_name_edit;
static WNDPROC g_edit_old;
static HBRUSH g_field_brush;
static char g_search_text[128];
static int g_filter;                    // 0 all, 1 ticked, 2 not ticked, 3 missing
static int g_sel = -1;                  // selected row of g_mods
static int g_scroll;                    // list scroll, pixels
static int g_hover_id, g_hover_arg, g_press_id, g_press_arg, g_tracking;
static int g_focus_id = W_LIST, g_focus_arg, g_kbd;
static int g_set_size, g_set_sharp, g_set_shadow, g_set_fps, g_set_gfx, g_gfx_was;   // 64-bit Attila's settings, as shown
static int g_perf, g_up;                // the engine fix and the upscaling add-on: on
static int g_dx11_note, g_crashed, g_crash_closed;
static int g_addon_disk[N_ADDONS];
static char g_toast[300];
static int g_toast_kind, g_toast_undo;
static int g_drag = -1, g_drag_y0, g_drag_armed;
static POINT g_mouse;
static int g_tip_ready;
static RECT g_rows_r, g_list_r, g_side_r, g_search_r, g_name_r;
static int g_sheet_scroll;
static u64 g_last_asked;
static struct { char name[160]; GpBitmap *img; BYTE *px; int size, state; } g_big;   // the selected mod's bigger picture

typedef struct { int kind, mod, y, h; } ViewRow;   // kind 0 = load order header, 1 = not ticked header, 2 = a mod, 3 = "nothing ticked"
static ViewRow *g_view;                 // the rows the list shows now
static int g_nview, g_view_cap, g_view_h, g_nmatch_t, g_nmatch_r;

enum { M_PRESET = 1, M_IMPORT, M_EXPORT, M_THEME, M_LOG, M_FILES, M_SET0 };   // M_SET0 + n: the 64-bit card's nth box
static struct { int owner, n, hover, check, check2; RECT anchor; char text[MAX_PRESETS + 8][96]; int value[MAX_PRESETS + 8], line[MAX_PRESETS + 8]; } g_menu;

enum { SH_NONE, SH_IMPORT, SH_NAME, SH_CONFIRM, SH_ASK };
static int g_sheet;
// SH_ASK: CA's launcher this time or from now on / back from CA's launcher (launcher=2) / 64-bit Attila not installed /
// the first start (OK, Esc or a click beside it closes it)
enum { ASK_CA, ASK_BACK, ASK_64, ASK_WELCOME };
static int g_ask;
static void ask_open(int kind) { g_ask = kind; g_sheet = SH_ASK; g_focus_id = 0; if (g_win) { SetFocus(g_win); InvalidateRect(g_win, NULL, FALSE); } }
static List g_imp;                      // the list in the import box
static char g_imp_code[10], g_imp_from[80];
static int g_name_for;                  // 0 = save the ticked list, 1 = save the import as a preset
static char g_name_err[200];
static int g_name_overwrite;

static int reorder_ok(void) { return !g_search_text[0] && (g_filter == 0 || g_filter == 1); }
static int missing_count(void) { int n = 0; for (int i = 0; i < g_nmods && g_mods[i].on; i++) n += g_mods[i].missing; return n; }
static const char *plural(int n) { return n == 1 ? "" : "s"; }

static void ui_toast(int kind, const char *msg) {   // kind: 0 done, 1 info, 2 warning; shown for 8 seconds
    snprintf(g_toast, sizeof g_toast, "%s", msg);
    g_toast_kind = kind;
    g_toast_undo = 0;
    if (g_win) { SetTimer(g_win, T_TOAST, 8000, NULL); InvalidateRect(g_win, NULL, FALSE); }
}
static void copy_text(const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0), ok = 0;
    HGLOBAL mem = n > 0 ? GlobalAlloc(GMEM_MOVEABLE, (size_t)n * 2) : NULL;
    wchar_t *p = mem ? GlobalLock(mem) : NULL;
    if (p) {
        MultiByteToWideChar(CP_UTF8, 0, utf8, -1, p, n);
        GlobalUnlock(mem);
        if (OpenClipboard(g_win)) {
            EmptyClipboard();
            ok = SetClipboardData(CF_UNICODETEXT, mem) != NULL;   // the clipboard owns the memory once this succeeds
            CloseClipboard();
        }
    }
    if (!ok) { if (mem) GlobalFree(mem); ui_toast(2, "Could not use the clipboard. Try again."); }
}
static char *clipboard_text(void) {   // UTF-8, the caller frees it; NULL = no text
    char *out = NULL;
    if (!OpenClipboard(g_win)) return NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *p = h ? GlobalLock(h) : NULL;
    if (p) {
        int n = WideCharToMultiByte(CP_UTF8, 0, p, -1, NULL, 0, NULL, NULL);
        if (n > 0 && n < (4 << 20) && (out = malloc((size_t)n))) WideCharToMultiByte(CP_UTF8, 0, p, -1, out, n, NULL, NULL);
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}
static void open_page(u64 ws) { open_with_explorer(P("steam://url/CommunityFilePage/%llu", ws)); }   // the item's Workshop page in the Steam client

static void fmt_size(u64 b, char *out, size_t n) {
    if (b >= 1000000000ULL) snprintf(out, n, "%.1f GB", b / 1e9);
    else if (b >= 10000000ULL) snprintf(out, n, "%.0f MB", b / 1e6);
    else if (b >= 1000000ULL) snprintf(out, n, "%.1f MB", b / 1e6);
    else snprintf(out, n, "%.0f KB", b / 1e3 < 1 ? 1 : b / 1e3);
}
static void fmt_date(FILETIME t, char *out, size_t n) {
    static const char *const mon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    FILETIME l;
    SYSTEMTIME s;
    out[0] = 0;
    if (FileTimeToLocalFileTime(&t, &l) && FileTimeToSystemTime(&l, &s) && s.wMonth >= 1 && s.wMonth <= 12) snprintf(out, n, "%u %s %u", s.wDay, mon[s.wMonth - 1], s.wYear);
}

// ---- the rows shown
static wchar_t g_search_low[128];   // the search text in lower case
static int has_text(const char *hay) {   // upper and lower case the same, in any alphabet (Workshop titles come in all of them)
    wchar_t w[320];
    if (!MultiByteToWideChar(CP_UTF8, 0, hay, -1, w, 320)) return 0;
    CharLowerW(w);
    return wcsstr(w, g_search_low) != NULL;
}
static int matches(const Mod *m) {
    return !g_search_text[0] || has_text(m->name) || has_text(m->title) || (m->ws && strstr(P("%llu", m->ws), g_search_text));
}
static void view_add(int kind, int mod, int *y, float h) {
    if (g_nview == g_view_cap) {
        ViewRow *q = realloc(g_view, sizeof *q * (size_t)(g_view_cap = g_view_cap ? g_view_cap * 2 : 256));
        if (!q) return;
        g_view = q;
    }
    g_view[g_nview++] = (ViewRow){kind, mod, *y, S(h)};
    *y += S(h);
}
static void view_build(void) {
    int y = 0, t = ticked_count();
    g_nview = g_nmatch_t = g_nmatch_r = 0;
    MultiByteToWideChar(CP_UTF8, 0, g_search_text, -1, g_search_low, 128);
    CharLowerW(g_search_low);
    for (int pass = 0; pass < 2 && g_nmods; pass++) {
        if ((pass == 0 && g_filter == 2) || (pass == 1 && (g_filter == 1 || g_filter == 3))) continue;
        int from = pass ? t : 0, to = pass ? g_nmods : t, head = g_nview, head_y = y, any = 0;
        if (from == to && pass == 1) continue;
        view_add(pass, -1, &y, 34);
        for (int i = from; i < to; i++)
            if (matches(&g_mods[i]) && (g_filter != 3 || g_mods[i].missing)) { view_add(2, i, &y, 48); any++; }
        if (pass) g_nmatch_r = any; else g_nmatch_t = any;
        if (!any && (g_search_text[0] || g_filter)) { g_nview = head; y = head_y; }   // a header with nothing under it goes
        else if (!any && pass == 0) view_add(3, -1, &y, 44);
    }
    g_view_h = y + S(8);
}
static int view_index_of(int mod) { for (int i = 0; i < g_nview; i++) if (g_view[i].kind == 2 && g_view[i].mod == mod) return i; return -1; }
static void ensure_visible(int mod) {
    int i = view_index_of(mod), area = g_rows_r.bottom - g_rows_r.top;
    if (i < 0) return;
    if (g_view[i].y < g_scroll + S(34) && i > 0 && g_view[i - 1].kind < 2) g_scroll = g_view[i - 1].y;
    else if (g_view[i].y < g_scroll) g_scroll = g_view[i].y;
    else if (g_view[i].y + g_view[i].h > g_scroll + area) g_scroll = g_view[i].y + g_view[i].h - area;
}
static void clamp_scroll(void) {
    int top = g_view_h - (g_rows_r.bottom - g_rows_r.top);
    if (g_scroll > top) g_scroll = top;
    if (g_scroll < 0) g_scroll = 0;
}
static void changed(void) {   // the list changed: rows, hints and drawing
    for (int i = 0; i < g_nmods; i++) g_mods[i].under_n = g_mods[i].over_n = -1;   // old row numbers are wrong now; the new count follows in a moment
    titles_sync();
    view_build();
    clamp_scroll();
    io_clash_request();
    for (int i = 0; i < g_nmods && g_mods[i].on; i++) ws_watch(g_mods[i].ws);
    for (int a = 0; a < N_ADDONS; a++) ws_watch(g_addon_ws[a]);   // the add-on card shows Steam's state from the start
#if HAS64
    if (!g_have64) ws_watch(SOL_ITEM);   // 64-bit Attila: whether Steam has it already, for its install
#endif
    InvalidateRect(g_win, NULL, FALSE);
}

// ---- hits
static void hit(int x, int y, int w, int h, int id, int arg, int focus, const char *tip) {
    if (g_nhits == (int)(sizeof g_hits / sizeof g_hits[0])) return;
    g_hits[g_nhits++] = (Hit){{x, y, x + w, y + h}, id, arg, focus, tip};
}
static int is_hover(int id, int arg) { return g_hover_id == id && g_hover_arg == arg; }
static int is_press(int id, int arg) { return g_press_id == id && g_press_arg == arg && is_hover(id, arg); }
static int is_focus(int id, int arg) { return g_kbd && g_focus_id == id && g_focus_arg == arg && GetFocus() == g_win; }
static void focus_ring(int x, int y, int w, int h, float r) { stroke_rr((float)x - S(2), (float)y - S(2), (float)w + S(4), (float)h + S(4), r + S(2), argb(PAL->accent, 255), (float)S(2)); }
static void box(int x, int y, int w, int h, float r, unsigned fill, unsigned edge) {   // a filled box with a thin edge
    fill_rr((float)x, (float)y, (float)w, (float)h, r, argb(fill, 255));
    stroke_rr((float)x, (float)y, (float)w, (float)h, r, argb(edge, 255), (float)S(1));
}

// ---- controls
enum { B_NORMAL, B_GHOST, B_ACCENT, B_PLAY, B_OFF = 16, B_ICON_RIGHT = 32 };
static int button(int x, int y, int w, int h, const char *label, wchar_t ic, int id, int arg, int style, const char *tip) {
    int off = style & B_OFF, iright = style & B_ICON_RIGHT;
    style &= 15;
    int font = style == B_PLAY ? F_PLAY : h < S(30) ? F_SMALL : F_BODY;
    int tw = label[0] ? text_w(label, font) : 0, iw = ic ? S(style == B_PLAY ? 16 : 14) : 0, gap = ic && label[0] ? S(7) : 0;
    if (w <= 0) w = tw + iw + gap + S(h < S(30) ? 18 : 24);
    int hov = !off && is_hover(id, arg), pr = !off && is_press(id, arg), filled = style != B_GHOST || hov;
    unsigned bg = PAL->field, edge = PAL->line2, fg = off ? PAL->faint : PAL->text;
    if (style == B_GHOST) bg = mix(PAL->panel, PAL->text, 18);
    else if (style == B_ACCENT) { bg = mix(PAL->panel, PAL->accent, hov ? 60 : 34); edge = PAL->accent; fg = off ? PAL->faint : PAL->accent_text; }
    else if (style == B_PLAY) { bg = hov ? mix(PAL->play, 0xFFFFFF, 22) : PAL->play; edge = mix(PAL->play, 0, 90); fg = 0xFFFFFF; }
    else if (hov) bg = mix(PAL->field, PAL->text, 14);
    if (pr) bg = mix(bg, PAL->dark ? 0 : 0xFFFFFF, 60);
    float r = (float)S(6);
    if (filled) box(x, y, w, h, r, bg, edge);
    if (style == B_PLAY) stroke_rr((float)x - S(3), (float)y - S(3), (float)w + S(6), (float)h + S(6), r + S(3), argb(PAL->accent, hov ? 200 : 140), (float)S(2));
    int cx = x + (w - tw - iw - gap) / 2;
    if (ic) icon(iright ? cx + tw + gap : cx, y, iw, h, ic, style == B_PLAY ? F_ICON_L : F_ICON_S, fg);
    if (label[0]) text(iright ? cx : cx + iw + gap, y + (pr ? 1 : 0), tw + 2, h, label, font, fg, DT_LEFT);
    if (!off) hit(x, y, w, h, id, arg, 1, tip);
    if (!off && is_focus(id, arg)) focus_ring(x, y, w, h, r);
    return w;
}
// A button as wide as its label, with its right edge at *rx; *rx moves left past it and a gap.
static void button_left_of(int *rx, int y, int h, int gap, const char *label, wchar_t ic, int id, int arg, int style, const char *tip) {
    int w = text_w(label, h < S(30) ? F_SMALL : F_BODY) + (ic ? S(14) + S(7) : 0) + S(h < S(30) ? 18 : 24);
    button(*rx - w, y, w, h, label, ic, id, arg, style, tip);
    *rx -= w + gap;
}
static int dropdown(int x, int y, int w, int h, const char *label, const char *sub, int id, int arg, const char *tip) {
    int open = g_menu.owner && g_menu.anchor.left == x && g_menu.anchor.top == y, lw = text_w(label, h < S(30) ? F_SMALL : F_BOLD), room = w - S(40);
    box(x, y, w, h, (float)S(6), is_hover(id, arg) ? mix(PAL->field, PAL->text, 12) : PAL->field, open ? PAL->accent : PAL->line2);
    text(x + S(11), y, room, h, label, h < S(30) ? F_BODY : F_BOLD, PAL->text, DT_LEFT);
    if (sub && sub[0] && lw + S(18) < room) text(x + S(11) + lw + S(8), y, room - lw - S(8), h, sub, F_SMALL, PAL->faint, DT_LEFT);
    icon(x + w - S(28), y, S(20), h, IC_DOWN, F_ICON_S, PAL->dim);
    hit(x, y, w, h, id, arg, 1, tip);
    if (is_focus(id, arg)) focus_ring(x, y, w, h, (float)S(6));
    return w;
}
static void toggle(int x, int y, int on, int off, int id, int arg, const char *tip) {
    int w = S(36), h = S(20);
    fill_rr((float)x, (float)y, (float)w, (float)h, (float)h / 2, argb(on ? PAL->accent : PAL->dark ? 0x4A4C55 : 0xBDB8AF, off ? 90 : 255));
    fill_circle(on ? (float)(x + w - h / 2) : (float)(x + h / 2), (float)y + h / 2.0f, (float)S(7), argb(on && PAL->dark ? 0x1B1407 : 0xFFFFFF, off ? 140 : 255));
    if (!off) hit(x - S(4), y - S(6), w + S(8), h + S(12), id, arg, 1, tip);
    if (!off && is_focus(id, arg)) focus_ring(x, y, w, h, (float)h / 2);
}
static int pill(int x_right, int cy, const char *s, int st, const char *tip) {   // right-aligned at x_right; returns its width
    int w = text_w(s, F_SMALL) + S(16), h = S(22), x = x_right - w;
    unsigned c = st == ST_MUTE ? PAL->dim : st_col(st);
    fill_rr((float)x, (float)(cy - h / 2), (float)w, (float)h, (float)h / 2, argb(c, PAL->dark ? 40 : 30));
    text(x, cy - h / 2, w, h, s, F_SMALL, c, DT_CENTER);
    if (tip) hit(x, cy - h / 2, w, h, W_TIP, 0, 0, tip);
    return w;
}
static void panel(int x, int y, int w, int h, float r) { box(x, y, w, h, r, PAL->panel, PAL->line); }
static void bar(int x, int y, int w, int h, double frac, unsigned rgb) {
    fill_rr((float)x, (float)y, (float)w, (float)h, (float)h / 2, argb(PAL->line, 255));
    if (frac > 0) fill_rr((float)x, (float)y, (float)(w * (frac > 1 ? 1 : frac)), (float)h, (float)h / 2, argb(rgb, 255));
}
static void card_head(int x, int y, int w, const char *title, const char *right) {
    text(x, y, w, S(20), title, F_HEAD, PAL->dim, DT_LEFT);
    if (right) text(x, y, w, S(20), right, F_SMALL, PAL->faint, DT_RIGHT);
}
// A segmented switch: n labels side by side in one box, the chosen one filled. Each segment is a hit (id, its number).
static void segments(int x, int y, int h, int n, const char *const *labels, const int *widths, int chosen, unsigned fill, unsigned fill_text, int font, int id, const char *const *tips, const int *off, unsigned last_col) {
    int total = 0;
    for (int i = 0; i < n; i++) total += widths[i];
    box(x, y, total, h, (float)S(6), PAL->field, PAL->line2);
    for (int i = 0; i < n; x += widths[i++]) {
        if (i == chosen) fill_rr((float)x + S(3), (float)y + S(3), (float)widths[i] - S(6), (float)h - S(6), (float)S(4), argb(fill, 255));
        else if (is_hover(id, i)) fill_rr((float)x + S(3), (float)y + S(3), (float)widths[i] - S(6), (float)h - S(6), (float)S(4), argb(PAL->text, id == W_MODE ? 16 : 14));
        text(x, y, widths[i], h, labels[i], font, i == chosen ? fill_text : off && off[i] ? PAL->faint : i == n - 1 && last_col ? last_col : PAL->dim, DT_CENTER);
        hit(x, y, widths[i], h, id, i, 1, tips ? tips[i] : NULL);
        if (is_focus(id, i)) focus_ring(x, y, widths[i], h, (float)S(6));
    }
}

// ---- where things go
static int notes_list(int *kinds) {   // which bands show: 0 OpenGL, 1 crash, 2 missing mods (short messages float: draw_toast)
    int n = 0;
    if (g_dx11_note) kinds[n++] = 0;
    if (g_crashed && !g_crash_closed) kinds[n++] = 1;
    if (missing_count()) kinds[n++] = 2;
    return n;
}
static void layout(void) {
    int kinds[4], top = S(10) + S(34) + S(26) + notes_list(kinds) * S(46);   // the top bar and the line under the list code
    int side_w = S(372), gap = S(12), m = S(16), foot = S(68);
    SetRect(&g_side_r, g_w - m - side_w, top, g_w - m, g_h - foot);
    SetRect(&g_list_r, m, top, g_side_r.left - gap, g_h - foot);
    SetRect(&g_search_r, g_list_r.left + S(12), g_list_r.top + S(12), 0, g_list_r.top + S(12) + S(34));
    SetRect(&g_rows_r, g_list_r.left + S(1), g_list_r.top + S(58), g_list_r.right - S(1), g_list_r.bottom - S(1));
}

// ---- drawing
static void draw_top(void) {
    int x = S(16), y = S(10), h = S(34);
    if (HAS64) {   // 32-bit / 64-bit: which game Play starts, and whose list is shown
        static const char *const lab[2] = {"32-bit", "64-bit"};
        const int widths[2] = {S(76), S(76)}, off[2] = {0, !g_have64};
        const char *tips[2] = {g_same_list ? GAME_LONG " as it is, with the same mod list as 64-bit" : GAME_LONG " as it is, with its own mod list",
                               !g_have64 ? "64-bit Attila is not installed: click to subscribe and install it" :
                               g_same_list ? "64-bit Attila (Sol Invictus), with the same mod list as 32-bit" : "64-bit Attila (Sol Invictus), with its own mod list"};
        segments(x, y, h, 2, lab, widths, g_mode, PAL->accent, PAL->dark ? 0x1B1407 : 0xFFFFFF, F_BOLD, W_MODE, tips, off, 0);
        x += 2 * S(76) + S(16);
    }
#ifdef ROME2
    {   // the same 32-bit / 64-bit switch: which game Play starts (one mod list: 64-bit Rome 2's window takes used_mods.txt over)
        static const char *const lab[2] = {"32-bit", "64-bit"};
        const int widths[2] = {S(76), S(76)}, off[2] = {0, !g_r64};
        const char *tips[2] = {GAME_LONG " as it is",
                               !g_r64 ? "64-bit Rome 2 (Sol Invictus) is not installed on this PC" :
                               "64-bit Rome 2 (Sol Invictus), with the same mod list: its window opens, press its Play 64-bit there"};
        segments(x, y, h, 2, lab, widths, g_play64, PAL->accent, PAL->dark ? 0x1B1407 : 0xFFFFFF, F_BOLD, W_MODE, tips, off, 0);
        x += 2 * S(76) + S(16);
    }
#endif
    text(x, y, S(60), h, "Preset", F_SMALL, PAL->dim, DT_LEFT);
    x += text_w("Preset", F_SMALL) + S(10);
    int t = ticked_count(), own = g_preset[0] && !preset_builtin(g_preset);   // "No mods" is built in: never saved over or deleted
    dropdown(x, y, S(236), h, g_preset[0] ? g_preset : "No preset", pool("%d mod%s%s", t, plural(t), preset_changed() ? "  ● changed" : ""), W_PRESET, 0,
             g_have64 ? "Saved mod lists: pick one to tick its mods. 32-bit and 64-bit each keep the one they use. Ctrl+Z goes back." : "Saved mod lists: pick one to tick its mods. Ctrl+Z goes back.");
    x += S(236) + S(8);
    x += button(x, y, 0, h, "Save", IC_SAVE, W_SAVE, 0, B_NORMAL, own ? pool("Save the ticks and order to \"%s\" (Ctrl+S)", g_preset) : "Save the ticks and order as a new preset (Ctrl+S)") + S(6);
    x += button(x, y, 0, h, "Save as…", 0, W_SAVEAS, 0, B_GHOST, "Save the ticks and order as a new preset") + S(6);
    x += button(x, y, 0, h, "Delete", 0, W_DELETE, 0, B_GHOST | (own ? 0 : B_OFF), !own && g_preset[0] ? "\"No mods\" is built in: it cannot be deleted" : "Delete this preset (the mods stay)") + S(14);
    fill_rect(x - S(8), y + S(7), S(1), h - S(14), PAL->line2);
    x += button(x, y, 0, h, "Import", IC_DOWNLOAD, W_IMPORT, 0, B_NORMAL, "Use a mod list from a friend: paste it (Ctrl+V) or open a file") + S(6);
    x += button(x, y, 0, h, "Export", IC_UPLOAD, W_EXPORT, 0, B_NORMAL, "Copy the ticked list to send to friends (Ctrl+C)");
    // the list code, right
    static List l;
    char code[10];
    ticked(&l);
    list_code(&l, code);
    int cw = text_w(code, F_MONO) + text_w("List code", F_SMALL) + S(30), cx = g_w - S(16) - cw;
    if (cx > x + S(16)) {
        int hov = is_hover(W_CODE, 0);
        box(cx, y, cw, h, (float)S(6), hov ? PAL->field : PAL->panel, hov ? PAL->accent : PAL->line2);
        text(cx + S(10), y, cw, h, "List code", F_SMALL, PAL->dim, DT_LEFT);
        text(cx, y, cw - S(10), h, code, F_MONO, PAL->accent_text, DT_RIGHT);
        hit(cx, y, cw, h, W_CODE, 0, 1, "Players with the same code have the same mods, in the same order and the same versions. Click to copy it.");
        if (is_focus(W_CODE, 0)) focus_ring(cx, y, cw, h, (float)S(6));
    }
    // what the code means, under it (right-aligned: it fits whatever the window's width)
    text(S(16), y + h + S(3), g_w - S(32) - S(2), S(16), "Same list code as a friend = the same mods, order and versions", F_SMALL, PAL->faint, DT_RIGHT);
}

static void draw_notes(void) {
    int kinds[4], nn = notes_list(kinds), y = S(10) + S(34) + S(26);
    for (int i = 0; i < nn; i++, y += S(46)) {
        int k = kinds[i], x = S(16), w = g_w - S(32), h = S(38);
        unsigned c = st_col(k == 0 ? ST_INFO : k == 1 ? ST_WARN : ST_BAD);
        fill_rr((float)x, (float)y, (float)w, (float)h, (float)S(7), argb(PAL->panel, 255));
        fill_rr((float)x, (float)y, (float)w, (float)h, (float)S(7), argb(c, PAL->dark ? 34 : 26));
        stroke_rr((float)x, (float)y, (float)w, (float)h, (float)S(7), argb(c, 110), (float)S(1));
        icon(x + S(8), y, S(24), h, k == 0 ? IC_INFO : IC_WARN, F_ICON, c);
        int bx = x + w - S(8), bh = S(28), by = y + (h - bh) / 2;   // buttons from the right; W_NOTE's arg = band * 8 + button
        const char *msg;
        if (k == 0) {
            button_left_of(&bx, by, bh, S(6), "Copy last log", 0, W_NOTE, 1, B_GHOST, NULL);
            button_left_of(&bx, by, bh, S(6), "Use DirectX 11 again", 0, W_NOTE, 0, B_ACCENT, NULL);
            msg = "DirectX 11 did not start last time, so this PC uses OpenGL now. If something else stopped the game (no Steam?), use DirectX 11 again.";
        } else if (k == 1) {
            bx -= S(28);
            button(bx, by, S(28), bh, "", IC_CLOSE, W_NOTE, 8 + 7, B_GHOST, "Hide this note");
            bx -= S(6);
            button_left_of(&bx, by, bh, S(6), "Show log file", 0, W_NOTE, 8 + 1, B_GHOST, NULL);
            button_left_of(&bx, by, bh, S(6), "Copy last log", 0, W_NOTE, 8 + 0, B_NORMAL, NULL);
            button_left_of(&bx, by, bh, S(6), "Send crash report", 0, W_NOTE, 8 + 2, B_GHOST, "Opens 64-bit Attila's own window, which offers to send the crash report to its developer");
            msg = "The last game crashed. Please send its log on the Discord.";
        } else {
            int m = missing_count(), subs = 0;
            for (int j = 0; j < g_nmods && g_mods[j].on; j++) if (g_mods[j].missing && g_mods[j].ws && !ws_view(g_mods[j].ws).subscribed) subs++;
            if (g_filter != 3) button_left_of(&bx, by, bh, S(6), "Show them", 0, W_NOTE, 16 + 1, B_GHOST, NULL);
            if (subs) button_left_of(&bx, by, bh, S(6), pool("Subscribe to %d", subs), 0, W_NOTE, 16 + 0, B_ACCENT, NULL);
            msg = pool("%d ticked mod%s %s not on this PC. %s left out when you press Play.", m, plural(m), m == 1 ? "is" : "are", m == 1 ? "It is" : "They are");
        }
        text(x + S(38), y, bx - x - S(44), h, msg, F_BODY, PAL->text, DT_LEFT);
        hit(x + S(38), y, bx - x - S(44), h, W_TIP, 0, 0, text_w(msg, F_BODY) > bx - x - S(44) ? msg : NULL);
    }
}

// A short message (saved, copied, undo) floating over the bottom of the list for 8 seconds; it never moves the layout.
static void draw_toast(void) {
    if (!g_toast[0] || g_sheet) return;
    int st = g_toast_kind == 2 ? ST_WARN : g_toast_kind == 1 ? ST_INFO : ST_OK;
    int undo_w = g_toast_undo ? text_w("Undo", F_SMALL) + S(18) + S(6) : 0;
    int lw = g_list_r.right - g_list_r.left, maxw = lw - S(32);
    int w = S(40) + text_w(g_toast, F_BODY) + S(14) + undo_w + S(28) + S(10);
    if (w > maxw) w = maxw;
    int h = S(44), x = g_list_r.left + (lw - w) / 2, y = g_list_r.bottom - S(16) - h;
    unsigned c = st_col(st);
    fill_rr((float)x + S(1), (float)y + S(5), (float)w, (float)h, (float)S(9), argb(0, 80));
    fill_rr((float)x, (float)y, (float)w, (float)h, (float)S(9), argb(PAL->dark ? mix(PAL->panel, 0xFFFFFF, 16) : 0xFFFFFF, 255));
    stroke_rr((float)x, (float)y, (float)w, (float)h, (float)S(9), argb(c, 150), (float)S(1));
    icon(x + S(10), y, S(24), h, st == ST_OK ? IC_CHECK : st == ST_INFO ? IC_INFO : IC_WARN, F_ICON, c);
    int bx = x + w - S(8) - S(28), bh = S(28), by = y + (h - bh) / 2;
    button(bx, by, S(28), bh, "", IC_CLOSE, W_NOTE, 24 + 7, B_GHOST, "Hide");
    if (g_toast_undo) { bx -= undo_w; button(bx, by, 0, bh, "Undo", 0, W_NOTE, 24, B_NORMAL, "Ctrl+Z"); }
    text(x + S(40), y, bx - x - S(48), h, g_toast, F_BODY, PAL->text, DT_LEFT);
    hit(x + S(40), y, bx - x - S(48), h, W_TIP, 0, 0, text_w(g_toast, F_BODY) > bx - x - S(48) ? g_toast : NULL);
}

// Where a mod comes from, for the line under its name.
static const char *mod_source(const Mod *m) {
    if (m->missing) return m->ws ? pool("Not on this PC · Workshop %llu", m->ws) : "Not on this PC · no Workshop number";
    return m->ws ? pool("Workshop %llu", m->ws) : m->dir[0] ? "Own folder" : m->always ? "Game data folder · always loaded by the game" : "Game data folder";
}
static void draw_row(const ViewRow *v, int x, int y, int w) {
    Mod *m = &g_mods[v->mod];
    int i = v->mod, h = v->h, sel = i == g_sel, hov = is_hover(W_ROW, i) || is_hover(W_CHECK, i) || is_hover(W_ROW_SUB, i) || is_hover(W_ROW_PAGE, i);
    if (sel) {
        fill_rr((float)x + S(4), (float)y + S(1), (float)w - S(8), (float)h - S(2), (float)S(6), argb(PAL->sel, 255));
        fill_rr((float)x + S(4), (float)y + S(8), (float)S(3), (float)h - S(16), (float)S(1.5f), argb(PAL->accent, 255));
    } else if (hov || g_drag == i) fill_rr((float)x + S(4), (float)y + S(1), (float)w - S(8), (float)h - S(2), (float)S(6), argb(PAL->text, PAL->dark ? 12 : 14));
    hit(x, y, w, h, W_ROW, i, 0, NULL);
    int cy = y + h / 2;
    if (m->on) {   // the grip to drag it by, and its place in the load order
        if (reorder_ok() && !m->missing && !m->always) for (int a = 0; a < 3; a++) for (int b = 0; b < 2; b++)
            fill_circle((float)(x + S(14) + b * S(5)), (float)(cy - S(5) + a * S(5)), (float)S(1.3f), argb(PAL->faint, hov || sel ? 255 : 150));
        text(x + S(22), y, S(26), h, pool("%d", i + 1), F_SMALL, PAL->faint, DT_RIGHT);
    }
    int bx = x + S(56), bs = S(18);   // the tick box
    if (m->on) {
        fill_rr((float)bx, (float)(cy - bs / 2), (float)bs, (float)bs, (float)S(4), argb(m->missing ? st_col(ST_BAD) : m->always ? PAL->faint : PAL->accent, 255));
        check_mark((float)bx, (float)(cy - bs / 2), (float)bs, argb(PAL->dark ? 0x1B1407 : 0xFFFFFF, 255), (float)S(2));
    } else stroke_rr((float)bx, (float)(cy - bs / 2), (float)bs, (float)bs, (float)S(4), argb(is_hover(W_CHECK, i) ? PAL->accent : PAL->line2, 255), (float)S(1.5f));
    hit(bx - S(8), y, bs + S(16), h, W_CHECK, i, 0, m->always ? "Always on: the game loads a movie pack in its data folder by itself, ticked or not"
                                                  : m->on ? "Untick (Space)" : "Tick: add to the end of the load order (Space)");
    int px = x + S(86), ps = S(36), py = cy - ps / 2;   // its picture
    if (m->missing) {
        fill_rr((float)px, (float)py, (float)ps, (float)ps, (float)S(6), argb(st_col(ST_BAD), 40));
        icon(px, py, ps, ps, IC_DOWNLOAD, F_ICON, st_col(ST_BAD));
    } else if (m->thumb && m->thumb_size == ps) picture_cover(m->thumb, (float)px, (float)py, (float)ps, (float)ps, (float)S(6));
    else {   // its first letter until the picture comes
        fill_rr((float)px, (float)py, (float)ps, (float)ps, (float)S(6), argb(mix(PAL->field, PAL->accent, 30), 255));
        char ini[2] = {(char)toupper((unsigned char)(isalnum((unsigned char)m->name[0]) ? m->name[0] : m->name[1] ? m->name[1] : '?')), 0};
        if (!isalnum((unsigned char)ini[0])) ini[0] = '#';
        text(px, py, ps, ps, ini, F_BOLD, PAL->dim, DT_CENTER);
        if (m->thumb_state == 0 || (m->thumb_state == 2 && m->thumb_size != ps)) { m->thumb_state = 1; io_thumb(m, ps); }
    }
    int rx = x + w - S(14);   // right side: Steam's state, conflicts, buttons
    WsView sv = ws_view(m->ws);
    if (m->missing) {
        if (!m->ws) pill(rx, cy, "No download", ST_WARN, "No Workshop number is known for this pack, so it cannot be downloaded here. Get the file from whoever has it, or untick it.");
        else if (sv.busy) {
            int pw = pill(rx, cy, sv.text, sv.st, NULL);
            if (sv.frac > 0) bar(rx - pw, cy + S(14), pw, S(3), sv.frac, st_col(ST_INFO));
        } else if (sv.known && sv.installed) pill(rx, cy, "No such pack in the item", ST_BAD, "Steam has the Workshop item, but it has no pack of this name (the mod may have renamed it)");
        else if (sv.known && !sv.subscribed) button(rx - text_w("Subscribe", F_SMALL) - S(18), cy - S(14), 0, S(28), "Subscribe", 0, W_ROW_SUB, i, B_ACCENT, "Subscribe on the Steam Workshop; it is ticked here when Steam has downloaded it");
        else button(rx - text_w("Workshop page", F_SMALL) - S(18), cy - S(14), 0, S(28), "Workshop page", 0, W_ROW_PAGE, i, B_GHOST, "Open its Workshop page in Steam");
    } else {
        if (sv.known && (sv.busy || (sv.subscribed && sv.frac > 0))) rx -= pill(rx, cy, pool("Update: %s", sv.text), ST_INFO, "Steam is downloading a new version of this mod") + S(6);
        if (m->on && m->under_n > 0 && m->under_by >= 0 && m->under_by < g_nmods)
            pill(rx, cy, pool("%d file%s replaced by #%d", m->under_n, plural(m->under_n), m->under_by + 1), ST_WARN,
                 pool("%d file%s of this mod %s replaced by mods above it, most by #%d %s. Upper mods win: move this one up if its version should win.",
                      m->under_n, plural(m->under_n), m->under_n == 1 ? "is" : "are", m->under_by + 1, g_mods[m->under_by].name));
        else if (m->on && m->over_n > 0 && m->over_of >= 0 && m->over_of < g_nmods)
            pill(rx, cy, pool("replaces %d file%s of #%d", m->over_n, plural(m->over_n), m->over_of + 1), ST_MUTE,
                 pool("This mod replaces %d file%s of mods below it, most of #%d %s.", m->over_n, plural(m->over_n), m->over_of + 1, g_mods[m->over_of].name));
    }
    int tx = x + S(134), tw = w - S(134) - S(150);   // its name (the Workshop title when known) and the line under it
    char sz[32];
    fmt_size(m->size, sz, sizeof sz);
    text(tx, cy - S(19), tw, S(20), m->title[0] ? m->title : m->name, F_BOLD, m->missing ? PAL->dim : PAL->text, DT_LEFT);
    const char *line = m->missing ? (m->title[0] ? pool("%s · %s", m->name, mod_source(m)) : mod_source(m))
                                  : pool("%s · %s", m->title[0] ? m->name : mod_source(m), sz);
    text(tx, cy + S(1), tw, S(18), line, F_SMALL, m->missing ? st_col(ST_BAD) : PAL->faint, DT_LEFT);
}

static void draw_list(void) {
    int x = g_list_r.left, y = g_list_r.top, w = g_list_r.right - x, h = g_list_r.bottom - y;
    panel(x, y, w, h, (float)S(8));
    int fx = g_search_r.left, fy = g_search_r.top, fh = g_search_r.bottom - g_search_r.top;
    // the filters, right of the search box
    int t = ticked_count(), miss = missing_count(), nf = miss || g_filter == 3 ? 4 : 3, segw[4], total = 0;
    const char *lab[4] = {pool("All  %d", g_nmods), pool("Ticked  %d", t), pool("Not ticked  %d", g_nmods - t), pool("Missing  %d", miss)};
    static const char *const tips[4] = {NULL, NULL, NULL, "Ticked mods that are not on this PC"};
    for (int i = 0; i < nf; i++) total += segw[i] = text_w(lab[i], F_SMALL) + S(22);
    int sx = x + w - S(12) - total;
    if (sx < fx + S(200)) { nf = 0; sx = x + w - S(12); }   // too narrow: no filters
    if (nf) segments(sx, fy, fh, nf, lab, segw, g_filter, PAL->sel, PAL->text, F_SMALL, W_FILTER, tips, NULL, nf == 4 ? st_col(ST_BAD) : 0);
    // the search box (the edit control sits inside it)
    g_search_r.right = sx - S(10);
    int fw = g_search_r.right - fx, ef = GetFocus() == g_search;
    fill_rr((float)fx, (float)fy, (float)fw, (float)fh, (float)S(6), argb(PAL->field, 255));
    stroke_rr((float)fx, (float)fy, (float)fw, (float)fh, (float)S(6), argb(ef ? PAL->accent : PAL->line2, 255), ef ? (float)S(1.5f) : (float)S(1));
    icon(fx + S(6), fy, S(22), fh, IC_SEARCH, F_ICON_S, PAL->faint);
    if (g_search_text[0]) button(fx + fw - S(30), fy + S(4), S(26), fh - S(8), "", IC_CLOSE, W_SEARCH_CLEAR, 0, B_GHOST, "Clear the search (Esc)");
    else text(fx, fy, fw - S(10), fh, "Ctrl+F", F_SMALL, PAL->faint, DT_RIGHT);
    if (g_sheet || g_menu.owner)   // the edit box hides under menus and questions: its text (or hint) drawn in its place
        text(fx + S(30), fy, fw - S(70), fh, g_search_text[0] ? g_search_text : pool("Search %d mods by name or Workshop number", g_nmods), F_BODY, g_search_text[0] ? PAL->text : PAL->faint, DT_LEFT);
    hit(fx, fy, fw, fh, W_SEARCH, 0, 1, NULL);
    // the rows
    RECT R = g_rows_r;
    fill_rect(R.left + S(8), R.top - S(1), R.right - R.left - S(16), S(1), PAL->line);
    int area = R.bottom - R.top, rw = R.right - R.left - S(10);
    SaveDC(g_dc);
    IntersectClipRect(g_dc, R.left, R.top, R.right, R.bottom - S(4));
    GdipSetClipRectI(g_g, R.left, R.top, R.right - R.left, area - S(4), CombineModeReplace);
    hit(R.left, R.top, R.right - R.left, area, W_LIST, 0, 1, NULL);
    for (int i = 0; i < g_nview; i++) {
        ViewRow *v = &g_view[i];
        int vy = R.top + v->y - g_scroll;
        if (vy + v->h < R.top || vy > R.bottom) continue;
        if (v->kind == 2) { draw_row(v, R.left + S(4), vy, rw - S(4)); continue; }
        if (v->kind == 3) { text(R.left + S(26), vy, rw, v->h, "Nothing ticked: the game starts without mods. Tick mods below, or pick a preset.", F_BODY, PAL->faint, DT_LEFT); continue; }
        const char *cap = v->kind == 0 ? "LOAD ORDER" : "NOT TICKED", *bl = v->kind == 0 ? "Tick none" : "Tick all", *head;
        int cw = text_w(cap, F_HEAD), bw = text_w(bl, F_SMALL) + S(18);
        if (v->kind == 0) head = g_search_text[0] || g_filter ? pool("·  %d of %d", g_nmatch_t, t) : pool("·  %d ticked  ·  upper mods win when two change the same file  ·  drag or Alt+↑↓", t);
        else head = g_search_text[0] ? pool("·  %d of %d", g_nmatch_r, g_nmods - t) : pool("·  %d  ·  A to Z", g_nmods - t);
        text(R.left + S(18), vy + S(8), cw + 4, S(24), cap, F_HEAD, PAL->dim, DT_LEFT);
        text(R.left + S(18) + cw + S(8), vy + S(8), rw - cw - bw - S(40), S(24), head, F_SMALL, PAL->faint, DT_LEFT);
        if ((v->kind == 0 && t) || (v->kind == 1 && t < g_nmods)) button(R.left + rw - bw - S(6), vy + S(6), bw, S(26), bl, 0, W_SECT, v->kind, B_GHOST, NULL);
    }
    if (!g_nview || (!g_nmatch_t && !g_nmatch_r && (g_search_text[0] || g_filter))) {   // nothing to show: say why
        int cy = R.top + area / 2 - S(50), rcw = R.right - R.left;
        if (!g_nmods) {
            text(R.left, cy, rcw, S(26), "No mods found", F_TITLE, PAL->text, DT_CENTER);
            text(R.left + S(40), cy + S(30), rcw - S(80), S(44), "Subscribe to mods on the Steam Workshop, or put .pack files in the game's data folder. Playing without mods works as it is.", F_BODY, PAL->dim, DT_CENTER | DT_WORDBREAK);
            int bw = text_w("Open the " GAME_SHORT " Workshop", F_BODY) + S(24);
            button(R.left + (rcw - bw) / 2, cy + S(86), bw, S(34), "Open the " GAME_SHORT " Workshop", 0, W_EMPTY, 0, B_ACCENT, NULL);
        } else {
            text(R.left, cy, rcw, S(26), g_search_text[0] ? pool("No mod matches \"%s\"", g_search_text) : "Nothing here", F_TITLE, PAL->text, DT_CENTER);
            int bw = text_w("Show all mods", F_BODY) + S(24);
            button(R.left + (rcw - bw) / 2, cy + S(40), bw, S(34), "Show all mods", 0, W_EMPTY, 1, B_NORMAL, NULL);
        }
    }
    RestoreDC(g_dc, -1);
    GdipResetClip(g_g);
    if (g_view_h > area) {   // the scroll bar
        int track = area - S(12), th = track * area / g_view_h;
        if (th < S(30)) th = S(30);
        int ty = R.top + S(6) + (track - th) * g_scroll / (g_view_h - area);
        int hov = is_hover(W_SCROLL, 0) || g_press_id == W_SCROLL, bw = hov ? S(8) : S(5);
        fill_rr((float)(R.right - S(6) - bw), (float)ty, (float)bw, (float)th, (float)bw / 2, argb(PAL->faint, hov ? 200 : 120));
        hit(R.right - S(16), R.top, S(16), area, W_SCROLL, 0, 0, NULL);
    }
    if (is_focus(W_LIST, 0)) focus_ring(R.left + S(3), R.top + S(3), R.right - R.left - S(6), area - S(6), (float)S(6));
}

static void draw_selected(int x, int y, int w, int sel_h, int big) {   // the selected mod's card
    panel(x, y, w, sel_h, (float)S(8));
    if (g_sel < 0 || g_sel >= g_nmods) {
        card_head(x + S(14), y + S(12), w - S(28), "SELECTED MOD", NULL);
        text(x + S(14), y + S(40), w - S(28), S(40), g_nmods ? "Click a mod to see its picture and details." : "No mods yet.", F_BODY, PAL->faint, DT_LEFT | DT_WORDBREAK);
        return;
    }
    Mod *m = &g_mods[g_sel];
    card_head(x + S(14), y + S(12), w - S(28), "SELECTED MOD", m->on ? pool("#%d of %d", g_sel + 1, ticked_count()) : "not ticked");
    int ps = big ? S(104) : 0, px = x + S(14), py = y + S(40);
    if (big) {
        if (_stricmp(g_big.name, m->name) || g_big.size != ps) {   // ask for the bigger picture
            if (g_big.img) GdipDisposeImage(g_big.img);
            free(g_big.px);
            memset(&g_big, 0, sizeof g_big);
            strcpy(g_big.name, m->name);
            g_big.size = ps;
            g_big.state = 1;
            io_thumb(m, ps);
        }
        if (g_big.img) picture_cover(g_big.img, (float)px, (float)py, (float)ps, (float)ps, (float)S(7));
        else {
            fill_rr((float)px, (float)py, (float)ps, (float)ps, (float)S(7), argb(PAL->field, 255));
            text(px, py, ps, ps, g_big.state == 3 || m->missing ? "No picture" : "", F_SMALL, PAL->faint, DT_CENTER);
        }
    }
    int tx = px + ps + (big ? S(14) : 0), tw = x + w - S(14) - tx, ty = py - S(2);
    int by = y + sel_h - S(42), bx = big ? tx : x + S(14);   // the buttons' row; the text lines above stop where it starts
    char sz[32], dt[32];
    fmt_size(m->size, sz, sizeof sz);
    fmt_date(m->time, dt, sizeof dt);
    int nh = big ? S(40) : S(20), th = text(tx, ty, tw, nh, m->title[0] ? m->title : m->name, F_BOLD, PAL->text, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
    ty += (th > nh ? nh : th) + S(3);
    const char *src = m->missing && !m->ws ? "Not on this PC" : mod_source(m);
    if (m->title[0]) src = pool("%s · %s", m->name, src);   // the title above: the pack's file first
    if (!m->missing && !big) src = pool("%s · %s", src, sz);   // short card: number and size on one line
    text(tx, ty, tw, S(18), src, F_SMALL, m->missing ? st_col(ST_BAD) : PAL->dim, DT_LEFT);
    ty += S(18);
    if (!m->missing && big) { text(tx, ty, tw, S(18), pool("%s · changed %s", sz, dt), F_SMALL, PAL->dim, DT_LEFT); ty += S(18); }
    if (!m->missing && m->on && ty + S(18) <= by - S(2)) {
        if (m->under_n > 0) text(tx, ty, tw, S(18), pool("%d of its files replaced by #%d", m->under_n, m->under_by + 1), F_SMALL, st_col(ST_WARN), DT_LEFT);
        else if (m->over_n > 0) text(tx, ty, tw, S(18), pool("Replaces %d files of #%d", m->over_n, m->over_of + 1), F_SMALL, PAL->dim, DT_LEFT);
        else if (!m->under_n && !m->over_n) text(tx, ty, tw, S(18), "No file shared with other ticked mods", F_SMALL, PAL->faint, DT_LEFT);
    }
    if (m->ws) bx += button(bx, by, 0, S(28), "Workshop page", IC_GLOBE, W_SEL_PAGE, 0, B_NORMAL, "Open its page in Steam") + S(6);
    if (!m->missing) bx += button(bx, by, 0, S(28), "Folder", IC_FOLDER, W_SEL_FOLDER, 0, B_GHOST, "Show the pack in its folder") + S(6);
    if (m->missing && m->ws && ws_view(m->ws).known && !ws_view(m->ws).subscribed) bx += button(bx, by, 0, S(28), "Subscribe", 0, W_SEL_SUB, 0, B_ACCENT, NULL) + S(6);
    if (m->on && !m->always && reorder_ok() && bx + S(64) < x + w - S(10)) {
        bx += button(bx, by, S(30), S(28), "", IC_UP, W_SEL_UP, 0, g_sel > always_count() ? B_GHOST : B_GHOST | B_OFF, "Move up: wins over the mods below (Alt+↑)") + S(4);
        button(bx, by, S(30), S(28), "", IC_DOWN, W_SEL_DOWN, 0, g_sel + 1 < ticked_count() ? B_GHOST : B_GHOST | B_OFF, "Move down (Alt+↓)");
    }
}
static void draw_addon(int a, int x, int ry, int w, int rh, int first) {   // one row of the add-ons card
    static const char *const subs[3] = {"Faster battles, map and menus", "DLSS or FSR · F8 in the game", "On by itself on 4K screens at 150% and more"};
    int cy = ry + rh / 2, tx = x + S(14), nx = tx + S(46), rx = x + w - S(14), pw, inst = g_addon_disk[a];
    int on = a == AD_PERF ? g_perf : a == AD_UPSCALE ? g_up : 1;
    int can = a == AD_PERF ? inst : a == AD_UPSCALE ? inst && g_addon_disk[AD_PERF] && g_perf : 0;   // the upscaling add-on runs inside the engine fix
    WsView v = ws_view(g_addon_ws[a]);
    if (!first) fill_rect(tx, ry, w - S(28), S(1), mix(PAL->panel, PAL->line, 200));
    if (a <= AD_UPSCALE) toggle(tx, cy - S(10), on && can, !can, W_ADDON_TOG, a * 2,   // arg 0 = the engine fix, 2 = upscaling
                                a == AD_PERF ? "Load the engine performance fix" : "DLSS or FSR upscaling and frame generation; F8 in the game for its settings");
    if (v.busy) {   // Steam's state, right. Short: the name keeps its room
        pw = pill(rx, cy, v.frac > 0 ? pool("%d%%", (int)(v.frac * 100)) : v.text, v.st, v.text);
        if (v.frac > 0) bar(nx, cy + S(20), rx - pw - nx - S(10), S(3), v.frac, st_col(ST_INFO));
    } else if (!inst && v.known && v.subscribed) pw = pill(rx, cy, "Subscribed", ST_INFO, "Steam has it; it is used from the next Play");
    else if (!inst || (v.known && !v.subscribed)) {
        if (v.known || g_steam != -1) pw = button(rx - text_w("Subscribe", F_SMALL) - S(18), cy - S(14), 0, S(28), "Subscribe", 0, W_ADDON_SUB, a, B_ACCENT,
                                                  inst ? "This copy gets no updates: subscribe on the Workshop" : "Subscribe on the Steam Workshop; Steam downloads it");
        else pw = button(rx - text_w("Workshop page", F_SMALL) - S(18), cy - S(14), 0, S(28), "Workshop page", 0, W_ADDON_PAGE, a, B_GHOST, "Steam is not running: open the page in Steam");
    } else if (a == AD_PERF && !g_perf) pw = pill(rx, cy, "Off", ST_MUTE, NULL);
    else if (a == AD_UPSCALE && (!g_up || !g_perf)) pw = pill(rx, cy, g_perf ? "Off" : "Needs the engine fix", ST_MUTE, NULL);
    else {
        const char *t = "Installed";
#ifdef ROME2   // the engine fix's number is its version x 10 (ROME II) or x 100 (ATTILA): its version.h
        if (a == AD_PERF && g_perf_version > 0) t = pool("Installed %d.%d", g_perf_version / 10, g_perf_version % 10);
#else
        if (a == AD_PERF && g_perf_version > 0) t = pool(g_perf_version % 10 ? "Installed %d.%02d" : "Installed %d.%d", g_perf_version / 100, g_perf_version % 10 ? g_perf_version % 100 : g_perf_version % 100 / 10);
#endif
        pw = pill(rx, cy, t, ST_OK, NULL);
    }
    int nw = rx - pw - S(10) - nx;
    text(nx, cy - S(18), nw, S(20), g_addon_name[a], F_BOLD, a == AD_UPSCALE && !can ? PAL->dim : PAL->text, DT_LEFT);
    text(nx, cy + S(1), nw, S(18), !inst && !v.busy ? "Not installed" : inst && v.known && !v.subscribed ? "Copy without updates: not subscribed" : subs[a], F_SMALL, PAL->faint, DT_LEFT);
}
static void draw_side(void) {
    int x = g_side_r.left, w = g_side_r.right - x, y = g_side_r.top, avail = g_side_r.bottom - y, gap = S(12), k;
    // row heights shrink when the window is short (small window, several notes); the selected-mod card comes and goes:
    // full rows with the card, smaller rows with it, smallest rows with it, then without it
    static const int RA[3] = {46, 40, 36}, RG[3] = {38, 34, 30};
    int na = g_mode ? N_ADDONS : 2, ng = g_mode ? 5 : 0, ncards = ng ? 2 : 1;   // the game card: 64-bit Attila's settings only
#define SIDE_NEED(k) S((float)(40 + (na + 1) * RA[k] + 10 + (ng ? 40 + ng * RG[k] + 4 : 0)))   // + 1: the Discord row
    for (k = 0; k < 3; k++) if (avail - SIDE_NEED(k) - ncards * gap >= S(124)) break;
    if (k == 3) for (k = 0; k < 2; k++) if (avail - SIDE_NEED(k) - (ncards - 1) * gap >= 0) break;
#undef SIDE_NEED
    int ra = RA[k], rg = RG[k], addons_h = S((float)(40 + (na + 1) * ra + 10)), game_h = ng ? S((float)(40 + ng * rg + 4)) : 0;
    int sel_h = avail - addons_h - game_h - ncards * gap, big = sel_h >= S(190);
    if (sel_h > S(190)) sel_h = S(190);
    if (sel_h >= S(124)) { draw_selected(x, y, w, sel_h, big); y += sel_h + gap; }

    panel(x, y, w, addons_h, (float)S(8));
    card_head(x + S(14), y + S(12), w - S(28), "ADD-ONS", "by JGdaCaesar");
    int rh = S((float)ra), ry = y + S(40);
    for (int a = 0; a < na; a++, ry += rh) draw_addon(a, x, ry, w, rh, !a);
    {   // bug reports: JGdaCaesar's Discord
        int cy = ry + rh / 2, tx = x + S(14), rx = x + w - S(14);
        fill_rect(tx, ry, w - S(28), S(1), mix(PAL->panel, PAL->line, 200));
        int bw = button(rx - text_w("Join the Discord", F_SMALL) - S(18), cy - S(14), 0, S(28), "Join the Discord", 0, W_DISCORD, 0, B_NORMAL, "Opens JGdaCaesar's Discord in your browser");
        text(tx, cy - S(18), rx - bw - S(10) - tx, S(20), "Found a bug?", F_BOLD, PAL->text, DT_LEFT);
        text(tx, cy + S(1), rx - bw - S(10) - tx, S(18), "Report it on JGdaCaesar's Discord", F_SMALL, PAL->faint, DT_LEFT);
    }
    if (!ng) return;
    y += addons_h + gap;   // 64-bit Attila's settings (its settings.txt)
    panel(x, y, w, game_h, (float)S(8));
    card_head(x + S(14), y + S(12), w - S(28), "64-BIT ATTILA", g_sol_ok ? NULL : "its own window opens");
    static const char *const labels[5] = {"Interface size", "Texture sharpness", "Shadows redrawn", "Graphics", "Show frame rate"};
    static const char *const hints[5] = {"Auto looks like 1080p", "seen in battle", "less often = faster", "DirectX 11 is the normal one", "a small number in a corner"};
    const char *now[4] = {g_sizes[g_set_size].text, g_sharp_texts[g_set_sharp], g_shadow_texts[g_set_shadow], g_gfx_texts[g_set_gfx]};
    int gy = y + S(40), dw = S(172), hint = rg >= 34;   // short rows: the label only
    for (int i = 0; i < 5; i++, gy += S((float)rg)) {
        int cy = gy + S((float)rg) / 2 - S(2);
        text(x + S(14), hint ? cy - S(16) : cy - S(9), w - dw - S(30), S(18), labels[i], F_BODY, PAL->text, DT_LEFT);
        if (hint) text(x + S(14), cy + S(1), w - dw - S(30), S(16), hints[i], F_SMALL, PAL->faint, DT_LEFT);
        if (i < 4) dropdown(x + w - S(14) - dw, cy - S(15), dw, S(30), now[i], NULL, W_SETTING, i, NULL);
        else toggle(x + w - S(14) - S(36), cy - S(10), g_set_fps, 0, W_FPS, 0, NULL);
    }
}

static void draw_footer(void) {
    int y = g_h - S(52), h = S(40), x = S(16);
    x += dropdown(x, y + S(4), text_w("Settings", F_BOLD) + S(52), S(32), "Settings", NULL, W_THEME, 0, "Interface size and theme of this window") + S(8);
    x += button(x, y + S(4), 0, S(32), "Log", IC_DOWN, W_LOG, 0, B_GHOST | B_ICON_RIGHT, "The last game's log, to send with a bug report") + S(6);
    x += button(x, y + S(4), 0, S(32), "Game files", IC_DOWN, W_FILES, 0, B_GHOST | B_ICON_RIGHT, g_mode ? "64-bit Attila's preferences, scripts and saves" : GAME_SHORT "'s preferences, scripts and saves") + S(6);
    // the other launcher: 64-bit Attila's own window for this start only; CA's launcher this time or from now on (it asks)
    x += button(x, y + S(4), 0, S(32), g_mode ? "64-bit Attila's own window" : g_play64 ? "64-bit Rome 2's own window" : "CA's launcher", 0, W_LAUNCHER, 0, B_GHOST,
                g_mode ? "Start 64-bit Attila with its own window this time (the ticks made here are kept)" :
                g_play64 ? "Start 64-bit Rome 2 with its own window this time (the ticks made here are kept)" : "Open CA's launcher instead of this one: this time, or from now on") + S(18);
    int pw = S(188), qw = text_w("Quit", F_BODY) + S(34), px = g_w - S(16) - pw - S(3), qx = px - S(12) - qw;
    const char *keys = "Space  tick    Alt+↑↓  move    Ctrl+F  search    Ctrl+Z  undo    Enter  Play";
    if (text_w(keys, F_SMALL) < qx - x - S(16)) text(x, y, qx - x, h, keys, F_SMALL, PAL->faint, DT_LEFT);
    button(qx, y + S(2), qw, h - S(4), "Quit", 0, W_QUIT, 0, B_NORMAL, "Close without starting the game");
    button(px, y, pw, h, !TWO_VERSIONS ? "Play" : g_mode || g_play64 ? "Play 64-bit" : "Play 32-bit", IC_PLAY, W_PLAY, 0, B_PLAY,
           g_mode ? "Start 64-bit Attila with the ticked mods (Enter)" : g_play64 ? "Start 64-bit Rome 2 with the ticked mods (Enter)" :
           "Start " GAME_LONG " with the ticked mods (Enter)");
}

// ---- menus. An item's value: what choosing it means to its owner (input.inc menu_choose); under -100 = a caption.
static void overlay_frame(int x, int y, int w, int h, float r, int shadow, unsigned lift) {   // a box floating over the window, with its shadow
    fill_rr((float)x + S(2), (float)y + S(shadow), (float)w, (float)h, r, argb(0, shadow == 4 ? 60 : 80));
    box(x, y, w, h, r, PAL->dark ? mix(PAL->panel, 0xFFFFFF, (int)lift) : 0xFFFFFF, PAL->line2);
}
static void menu_draw(void) {
    if (!g_menu.owner) return;
    int iw = S(220), ih = S(32), h = S(8) + g_menu.n * ih;
    for (int i = 0; i < g_menu.n; i++) {
        int tw = text_w(g_menu.text[i], F_BODY) + S(52);
        if (tw > iw) iw = tw;
        if (g_menu.line[i]) h += S(9);
    }
    if (iw < g_menu.anchor.right - g_menu.anchor.left) iw = g_menu.anchor.right - g_menu.anchor.left;
    int x = g_menu.anchor.left, y = g_menu.anchor.bottom + S(4);
    if (y + h > g_h - S(8)) y = g_menu.anchor.top - S(4) - h;
    if (y < S(8)) y = S(8);
    if (x + iw > g_w - S(8)) x = g_w - S(8) - iw;
    g_overlay_from = g_nhits;
    hit(0, 0, g_w, g_h, W_MENU, -1, 0, NULL);   // a click outside closes it
    overlay_frame(x, y, iw, h, (float)S(8), 4, 10);
    int cy = y + S(4);
    for (int i = 0; i < g_menu.n; i++, cy += ih) {
        if (g_menu.line[i]) { fill_rect(x + S(10), cy + S(4), iw - S(20), S(1), PAL->line); cy += S(9); }
        int v = g_menu.value[i];
        if (g_menu.hover == i) fill_rr((float)x + S(4), (float)cy, (float)iw - S(8), (float)ih, (float)S(5), argb(PAL->sel, 255));
        if ((v == g_menu.check && v >= 0) || (v == g_menu.check2 && v >= 0)) icon(x + S(8), cy, S(22), ih, IC_CHECK, F_ICON_S, PAL->accent_text);
        text(x + S(34), cy, iw - S(44), ih, g_menu.text[i], F_BODY, v < -100 ? PAL->faint : PAL->text, DT_LEFT);
        if (v >= -100) hit(x, cy, iw, ih, W_MENU, i, 0, NULL);
    }
}
static float ui_fit(int dpi, HMONITOR mon);   // input.inc
static void menu_item(const char *t, int v, int line) {
    if (g_menu.n == (int)(sizeof g_menu.value / sizeof g_menu.value[0])) return;
    snprintf(g_menu.text[g_menu.n], sizeof g_menu.text[0], "%s", t);
    g_menu.value[g_menu.n] = v;
    g_menu.line[g_menu.n++] = line;
}
static void menu_open(int owner, int x, int y, int w, int h) {
    g_menu.owner = owner; g_menu.n = 0; g_menu.hover = -1; g_menu.check = g_menu.check2 = -1;
    SetRect(&g_menu.anchor, x, y, x + w, y + h);
    if (owner == M_PRESET) {
        presets_scan();
        menu_item(NO_MODS, 2000, 0);   // built in: unticks everything, never saved over or deleted
        if (preset_builtin(g_preset)) g_menu.check = 2000;
        if (!g_npresets) menu_item("No presets of your own yet: tick mods and press Save", -200, 1);
        for (int i = 0; i < g_npresets; i++) { menu_item(g_presets[i], i, i == 0); if (!_stricmp(g_presets[i], g_preset)) g_menu.check = i; }
        menu_item("New preset from the ticked mods…", 1000, 1);
        if (g_preset[0]) menu_item("Stop using a preset (keep the ticks)", 1001, 0);
        if (g_have64) menu_item(g_same_list ? "✓ One mod list for 32-bit and 64-bit" : "One mod list for 32-bit and 64-bit", 1002, 1);
    } else if (owner == M_IMPORT) {
        menu_item("Paste a list from the clipboard   Ctrl+V", 0, 0);
        menu_item("Open a list file…", 1, 0);
        menu_item(HAS64 ? "Normal Attila's mod list (its launcher)" : "The game's own list (used_mods.txt)", 2, 1);
    } else if (owner == M_EXPORT) {
        menu_item("Copy the list to the clipboard   Ctrl+C", 0, 0);
        menu_item("Save the list to a file…", 1, 0);
        menu_item("Copy only the list code", 2, 1);
    } else if (owner == M_THEME) {   // the Settings menu: interface size (1000 + percent), theme (its number)
        float fit = ui_fit(g_dpi, MonitorFromWindow(g_win, MONITOR_DEFAULTTONEAREST));
        menu_item("Interface size (text, buttons, pictures)", -201, 0);
        for (int i = 0; i < N_UI_SIZES; i++) {
            int p = g_ui_sizes[i], fits = p <= 100 || g_dpi / 96.0f * p / 100.0f <= fit + 0.001f;
            menu_item(pool(fits ? "%d%%%s" : "%d%%  (bigger than this screen)", p, p == 100 ? "  (normal)" : ""), fits ? 1000 + p : -300 - p, 0);
        }
        g_menu.check = 1000 + g_ui_pct;
        menu_item("Theme", -202, 1);
        for (int i = 0; i < N_THEMES; i++) menu_item(g_theme_names[i], i, 0);
        g_menu.check2 = g_theme;
    } else if (owner == M_LOG) {
        menu_item("Copy last log", 0, 0);
        menu_item("Show log file", 1, 0);
    } else if (owner == M_FILES) {   // the version in use (input.inc game_files)
        menu_item("Edit preferences (preferences.script.txt)", 0, 0);
        menu_item("Open the scripts folder", 1, 0);
        menu_item("Open the save folder", 2, 0);
    } else {   // one of the 64-bit card's boxes
        int which = owner - M_SET0, n = which == 0 ? N_SIZES : which == 1 ? 6 : which == 2 ? 4 : 2;
        for (int i = 0; i < n; i++) menu_item(which == 0 ? g_sizes[i].text : which == 1 ? g_sharp_texts[i] : which == 2 ? g_shadow_texts[i] : g_gfx_texts[i], i, 0);
        g_menu.check = which == 0 ? g_set_size : which == 1 ? g_set_sharp : which == 2 ? g_set_shadow : g_set_gfx;
    }
    if (g_kbd) for (g_menu.hover = 0; g_menu.hover < g_menu.n && g_menu.value[g_menu.hover] < -100; g_menu.hover++) {}
    if (g_kbd && g_menu.check >= 0) for (int i = 0; i < g_menu.n; i++) if (g_menu.value[i] == g_menu.check) g_menu.hover = i;
    InvalidateRect(g_win, NULL, FALSE);
}
static void menu_close(void) { g_menu.owner = 0; InvalidateRect(g_win, NULL, FALSE); }

// ---- the boxes that ask (sheets). Their buttons are W_SHEET hits: 0 = the first, 1 = the second, 2 = Cancel.
static void sheet_frame(int w, int h, int *x, int *y) {
    fill_rr(0, 0, (float)g_w, (float)g_h, 0, argb(0, PAL->dark ? 150 : 90));
    *x = (g_w - w) / 2;
    *y = (g_h - h) / 2;
    g_overlay_from = g_nhits;
    hit(0, 0, g_w, g_h, W_SHEET, -1, 0, NULL);
    overlay_frame(*x, *y, w, h, (float)S(10), 6, 6);
}
// A question: title, text, and up to three buttons from the right (first = Enter, last = Esc; NULL = none).
static void sheet_ask(int w, int h, const char *title, const char *body, const char *first, wchar_t first_ic, const char *second, const char *last) {
    int x, y;
    sheet_frame(w, h, &x, &y);
    text(x + S(20), y + S(16), w - S(40), S(26), title, F_TITLE, PAL->text, DT_LEFT);
    if (body) text(x + S(20), y + S(50), w - S(40), h - S(120), body, F_BODY, PAL->dim, DT_LEFT | DT_WORDBREAK);
    int by = y + h - S(52), rx = x + w - S(20);
    button_left_of(&rx, by, S(34), S(8), first, first_ic, W_SHEET, 0, B_ACCENT, "Enter");
    if (second) button_left_of(&rx, by, S(34), S(8), second, 0, W_SHEET, 1, B_NORMAL, NULL);
    if (last) button_left_of(&rx, by, S(34), S(8), last, 0, W_SHEET, 2, B_GHOST, "Esc");
    g_name_r = (RECT){x + S(20), y + S(68), x + w - S(20), y + S(68) + S(34)};   // where the name box goes (SH_NAME)
}
static void draw_import(void) {
    int x, y, w = S(680), rows = g_imp.n < 8 ? (g_imp.n ? g_imp.n : 1) : 8, rh = S(44);
    if (w > g_w - S(40)) w = g_w - S(40);
    int list_h = rows * rh, h = S(126) + list_h + S(64);
    if (h > g_h - S(40)) { list_h -= h - (g_h - S(40)); h = g_h - S(40); }
    sheet_frame(w, h, &x, &y);
    text(x + S(20), y + S(16), w - S(40), S(26), "Import a mod list", F_TITLE, PAL->text, DT_LEFT);
    char code[10];
    list_code(&g_imp, code);   // the code here (the mods' versions on this PC) against the sender's
    text(x + S(20), y + S(44), w - S(40), S(18), g_imp_code[0] && strcmp(g_imp_code, code)
             ? pool("%s · %d mod%s · list code %s here, %s for the sender: not the same mods or versions yet", g_imp_from, g_imp.n, plural(g_imp.n), code, g_imp_code)
             : pool("%s · %d mod%s · list code %s%s", g_imp_from, g_imp.n, plural(g_imp.n), code, g_imp_code[0] ? ", the same as the sender's" : ""),
         F_SMALL, PAL->dim, DT_LEFT);
    int found = 0, notsub = 0, busy = 0, local = 0, subs = 0, px = x + S(20);
    for (int i = 0; i < g_imp.n; i++) {
        Mod *m = find_mod(g_imp.e[i].name);
        WsView v = ws_view(g_imp.e[i].ws);
        if (m && !m->missing) found++;
        else if (!g_imp.e[i].ws) local++;
        else if (v.busy) busy++;
        else { notsub++; subs += v.known && !v.subscribed; }
    }
    const struct { int n, st; const char *what; } counts[4] = {{found, ST_OK, "on this PC"}, {notsub, ST_BAD, "not subscribed"}, {busy, ST_INFO, "downloading"}, {local, ST_WARN, "not on the Workshop"}};
    for (int i = 0; i < 4; i++)
        if (!i || counts[i].n) { const char *s = pool("%d %s", counts[i].n, counts[i].what); px += pill(px + text_w(s, F_SMALL) + S(16), y + S(80), s, counts[i].st, NULL) + S(8); }
    int ly = y + S(100), maxs = g_imp.n * rh - list_h;
    fill_rect(x, ly, w, S(1), PAL->line);
    SaveDC(g_dc);
    IntersectClipRect(g_dc, x, ly + S(1), x + w, ly + S(1) + list_h);
    GdipSetClipRectI(g_g, x, ly + S(1), w, list_h, CombineModeReplace);
    if (g_sheet_scroll > maxs) g_sheet_scroll = maxs;
    if (g_sheet_scroll < 0) g_sheet_scroll = 0;
    if (!g_imp.n) text(x + S(20), ly + S(1), w - S(40), rh, "No mod list found in it. A list has one line per mod: the pack's name and its Workshop link.", F_BODY, PAL->dim, DT_LEFT);
    for (int i = 0; i < g_imp.n; i++) {
        int ry = ly + S(1) + i * rh - g_sheet_scroll, cy = ry + rh / 2, rx = x + w - S(20), st;
        if (ry + rh < ly || ry > ly + list_h) continue;
        if (i) fill_rect(x + S(20), ry, w - S(40), S(1), mix(PAL->panel, PAL->line, 160));
        text(x + S(14), ry, S(26), rh, pool("%d", i + 1), F_SMALL, PAL->faint, DT_RIGHT);
        u64 ws = g_imp.e[i].ws;
        Mod *m = find_mod(g_imp.e[i].name);
        WsView v = ws_view(ws);
        wchar_t ic;
        const char *sub;
        char title[129];
        if (m && !m->missing) { st = ST_OK; ic = IC_CHECK; sub = m->ws ? pool("On this PC · Workshop %llu", m->ws) : "On this PC"; }
        else if (!ws) { st = ST_WARN; ic = IC_WARN; sub = "Not on the Workshop: ask the player who sent the list for the file"; }
        else if (v.busy) { st = ST_INFO; ic = IC_DOWNLOAD; sub = pool("Workshop %llu", ws); }
        else { st = ST_BAD; ic = IC_CLOSE; sub = pool(v.known && v.installed ? "Workshop %llu · subscribed, but it has no pack of this name" : "Workshop %llu · not subscribed", ws); }
        fill_circle((float)(x + S(58)), (float)cy, (float)S(11), argb(st_col(st), 46));
        icon(x + S(47), cy - S(11), S(22), S(22), ic, F_ICON_S, st_col(st));
        if (st == ST_BAD && v.known && !v.subscribed) rx -= button(rx - text_w("Subscribe", F_SMALL) - S(18), cy - S(14), 0, S(28), "Subscribe", 0, W_SHEET_SUB, i, B_ACCENT, NULL) + S(8);
        else if (st == ST_BAD && !v.known) rx -= button(rx - text_w("Workshop page", F_SMALL) - S(18), cy - S(14), 0, S(28), "Workshop page", 0, W_SHEET_SUB, i, B_GHOST, NULL) + S(8);
        else if (st == ST_INFO) { int pw = pill(rx, cy, v.text, ST_INFO, NULL); if (v.frac > 0) bar(rx - pw, cy + S(14), pw, S(3), v.frac, st_col(ST_INFO)); rx -= pw + S(8); }
        text(x + S(80), cy - S(18), rx - x - S(88), S(20), ws_title(ws, title, sizeof title) ? title : g_imp.e[i].name, F_BOLD, PAL->text, DT_LEFT);
        text(x + S(80), cy + S(1), rx - x - S(88), S(18), sub, F_SMALL, st == ST_OK ? PAL->faint : st_col(st), DT_LEFT);
    }
    RestoreDC(g_dc, -1);
    GdipResetClip(g_g);
    if (maxs > 0) {
        int th = list_h * list_h / (g_imp.n * rh), ty = ly + S(1) + (list_h - th) * g_sheet_scroll / maxs;
        fill_rr((float)(x + w - S(9)), (float)ty, (float)S(5), (float)th, (float)S(2.5f), argb(PAL->faint, 140));
        hit(x, ly, w, list_h, W_SHEET_SCROLL, 0, 0, NULL);
    }
    fill_rect(x, ly + S(1) + list_h, w, S(1), PAL->line);
    // using the list subscribes to the missing ones (Steam downloads them; each is ticked in its place when it arrives)
    int by = y + h - S(50), rx = x + w - S(20);
    button_left_of(&rx, by, S(34), S(8), subs ? "Subscribe and use" : "Use this list", 0, W_SHEET, 0, B_ACCENT,
                   subs ? "Subscribe to the missing mods and tick exactly these mods in this order (Enter)" : "Tick exactly these mods in this order (Enter)");
    button_left_of(&rx, by, S(34), S(8), "Save as preset…", 0, W_SHEET, 1, B_NORMAL, "Keep it as a preset, and use it");
    button_left_of(&rx, by, S(34), S(8), "Cancel", 0, W_SHEET, 2, B_GHOST, "Esc");
}
static void draw_sheet(void) {
    if (g_sheet == SH_IMPORT) draw_import();
    else if (g_sheet == SH_NAME) {
        sheet_ask(S(460), S(212), g_name_for ? "Save the imported list as a preset" : "Save the ticked mods as a new preset", NULL, g_name_overwrite ? "Replace it" : "Save", 0, NULL, "Cancel");
        int x = g_name_r.left, y = g_name_r.top - S(68), w = g_name_r.right - x;
        text(x, y + S(46), w, S(18), "Its name", F_SMALL, PAL->dim, DT_LEFT);
        fill_rr((float)x, (float)g_name_r.top, (float)w, (float)S(34), (float)S(6), argb(PAL->field, 255));
        stroke_rr((float)x, (float)g_name_r.top, (float)w, (float)S(34), (float)S(6), argb(PAL->accent, 255), (float)S(1.5f));
        text(x, y + S(106), w, S(36), g_name_err[0] ? g_name_err : "Letters, numbers, spaces and - _ ( ) , . ' & + !", F_SMALL, g_name_err[0] ? st_col(g_name_overwrite ? ST_WARN : ST_BAD) : PAL->faint, DT_LEFT | DT_WORDBREAK);
    } else if (g_sheet == SH_CONFIRM)
        sheet_ask(S(440), S(170), pool("Delete the preset \"%s\"?", g_preset), "Only the saved list goes. The ticks and the mods stay as they are.", "Delete", IC_DELETE, NULL, "Cancel");
    else if (g_sheet == SH_ASK) {
        static const char *const title[4] = {"Open CA's launcher", "Steam's Play opens CA's launcher", "64-bit Attila is not installed", ("Welcome to " TITLE)};
        static const char *const body[4] = {
            "From now on, or only this time? From now on, Steam's Play button opens CA's launcher. To come back, hold Shift "
            "while pressing Play, or set launcher=1 in " FIX_INI " in " GAME_SHORT "'s folder.",
            FIX_INI " in " GAME_SHORT "'s folder says launcher=2. Make " TITLE " what Steam's Play button opens again?",
            "64-bit Attila is a free mod by Sol Invictus on the Steam Workshop. Subscribe and install it now? Its installer opens "
            "in its own window. If Steam's 64-bit game file is not on this PC yet, the installer shows how to download it.",
#if HAS64
            "From the " FIX_NAME ": 32-bit and 64-bit Attila in one window, with your mod lists, presets and "
            "sharing. Prefer CA's launcher? Press \"CA's launcher\" at the bottom (in 32-bit)."};
#else
            "From the " FIX_NAME ": your mod lists, presets and sharing with friends in one window. Prefer "
            "CA's launcher? Press \"CA's launcher\" at the bottom."};
#endif
        static const char *const first[4] = {"This time only", ("Use " TITLE), "Subscribe and install", "OK"};
        int k = g_ask < 0 || g_ask > 3 ? 0 : g_ask;
        sheet_ask(S(500), S(200), title[k], body[k], first[k], 0, k == ASK_CA ? "From now on" : NULL, k == ASK_CA ? "Cancel" : k == ASK_WELCOME ? NULL : "Not now");
    }
}

static void draw_tip(void) {
    const char *tip = NULL;
    if (!g_tip_ready) return;
    for (int i = g_nhits - 1; i >= 0; i--)
        if (PtInRect(&g_hits[i].r, g_mouse)) { tip = g_hits[i].tip; if (tip || g_hits[i].id != W_TIP) break; }
    if (!tip || !tip[0]) return;
    RECT r = {0, 0, S(340), 0};
    HFONT o = SelectObject(g_dc, g_font[F_SMALL]);
    DrawTextW(g_dc, W(tip), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(g_dc, o);
    int w = r.right + S(20), h = r.bottom + S(14), x = g_mouse.x + S(12), y = g_mouse.y + S(20);
    if (x + w > g_w - S(6)) x = g_w - S(6) - w;
    if (y + h > g_h - S(6)) y = g_mouse.y - S(10) - h;
    fill_rr((float)x, (float)y, (float)w, (float)h, (float)S(6), argb(PAL->dark ? 0x2A2B31 : 0x2A2926, 245));
    text(x + S(10), y + S(7), w - S(20), h - S(14), tip, F_SMALL, 0xF0EEE8, DT_LEFT | DT_WORDBREAK);
}

static void place_edits(void) {   // the two real edit boxes, where the drawing left room for them
    int eh = S(20), show = !g_sheet && !g_menu.owner;
    RECT r = g_search_r, now;
    int ex = r.left + S(30), ew = r.right - r.left - S(30) - (g_search_text[0] ? S(34) : S(60)), ey = r.top + (r.bottom - r.top - eh) / 2;
    GetWindowRect(g_search, &now);
    MapWindowPoints(NULL, g_win, (POINT *)&now, 2);
    if (now.left != ex || now.top != ey || now.right - now.left != ew || now.bottom - now.top != eh)
        SetWindowPos(g_search, NULL, ex, ey, ew > 10 ? ew : 10, eh, SWP_NOZORDER | SWP_NOACTIVATE);
    if (!!IsWindowVisible(g_search) != show) ShowWindow(g_search, show ? SW_SHOWNA : SW_HIDE);
    show = g_sheet == SH_NAME;
    if (show) SetWindowPos(g_name_edit, HWND_TOP, g_name_r.left + S(10), g_name_r.top + (S(34) - eh) / 2, g_name_r.right - g_name_r.left - S(20), eh, SWP_NOACTIVATE);
    if (!!IsWindowVisible(g_name_edit) != show) ShowWindow(g_name_edit, show ? SW_SHOWNA : SW_HIDE);
}

static void paint(HDC dc) {
    if (!g_bb || g_w <= 0 || g_h <= 0) return;
    g_dc = g_bb;
    GdipCreateFromHDC(g_bb, &g_g);
    GdipSetSmoothingMode(g_g, SmoothingModeAntiAlias);
    GdipSetPixelOffsetMode(g_g, PixelOffsetModeHalf);
    g_nhits = g_overlay_from = g_pool_at = 0;
    layout();
    fill_rect(0, 0, g_w, g_h, PAL->bg);
    draw_top();
    draw_notes();
    draw_list();
    draw_side();
    draw_footer();
    draw_toast();
    draw_sheet();
    menu_draw();
    draw_tip();
    GdipDeleteGraphics(g_g);
    g_g = NULL;
    BitBlt(dc, 0, 0, g_w, g_h, g_bb, 0, 0, SRCCOPY);
    place_edits();
}
