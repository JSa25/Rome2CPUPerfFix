// ---- Drawing: smooth shapes and pictures with GDI+, sharp text with GDI (ClearType), every size in units of a 100%
// screen (96 dpi) and through S().
enum { TH_LIGHT, TH_DARK, N_THEMES };
static const char *const g_theme_names[N_THEMES] = {"Light", "Dark"};
static const char *const g_theme_keys[N_THEMES] = {"plain", "dark"};   // theme= in launcher.ini
typedef struct { int dark; unsigned bg, panel, field, line, line2, text, dim, faint, accent, accent_text, sel, play; } Pal;
static const Pal g_pals[N_THEMES] = {
    {0, 0xECEAE6, 0xF8F7F4, 0xFFFFFF, 0xDCD9D3, 0xC6C2BA, 0x22211F, 0x5F5D58, 0x8C8982, 0x9A7425, 0x7E5C14, 0xE7E2D7, 0xA8342A},
    {1, 0x141518, 0x1C1D21, 0x24252A, 0x2E3036, 0x3F414A, 0xE8E5DE, 0xA6A6AC, 0x7A7B82, 0xC9A14A, 0xE2BD68, 0x2B2D35, 0xA8342A},
};
static int g_theme = TH_DARK;
#define PAL (&g_pals[g_theme])
static unsigned st_col(int which) {   // state colours: ok, warn, bad, info (ST_*)
    static const unsigned dark[4] = {0x66BB80, 0xDDA845, 0xE57F72, 0x72ACDF}, light[4] = {0x2F7D4A, 0x92640C, 0xB2453A, 0x2C6EA8};
    return (PAL->dark ? dark : light)[which & 3];
}
static COLORREF cref(unsigned rgb) { return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }
static ARGB argb(unsigned rgb, int a) { return ((ARGB)(a & 255) << 24) | (rgb & 0xFFFFFF); }
static unsigned mix(unsigned a, unsigned b, int t) {   // t/255 of b over a
    unsigned out = 0;
    for (int s = 16; s >= 0; s -= 8) { int x = (a >> s) & 255, y = (b >> s) & 255; out |= (unsigned)(x + (y - x) * t / 255) << s; }
    return out;
}

static float g_scale = 1.0f;
static int S(float v) { return (int)(v * g_scale + (v >= 0 ? 0.5f : -0.5f)); }

// ---- Fonts, made again for each scale
enum { F_BODY, F_BOLD, F_SMALL, F_HEAD, F_TITLE, F_MONO, F_ICON, F_ICON_S, F_PLAY, F_BIG, F_ICON_L, N_FONTS };
static HFONT g_font[N_FONTS];
static int face_exists(HDC dc, const wchar_t *face) {
    HFONT f = CreateFontW(-12, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, face), o = SelectObject(dc, f);
    wchar_t got[LF_FACESIZE] = L"";
    GetTextFaceW(dc, LF_FACESIZE, got);
    SelectObject(dc, o);
    DeleteObject(f);
    return !_wcsicmp(got, face);
}
static void fonts_make(void) {
    static const wchar_t *face, *icons;
    if (!face) {   // Windows 11's faces when they are there
        HDC dc = GetDC(NULL);
        face = face_exists(dc, L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
        icons = face_exists(dc, L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        ReleaseDC(NULL, dc);
    }
    static const struct { float px; int weight, which; } spec[N_FONTS] = {
        {13.5f, 400, 0}, {13.5f, 600, 0}, {12, 400, 0}, {11.5f, 600, 0}, {17, 600, 0}, {13.5f, 600, 2}, {14, 400, 1}, {11, 400, 1}, {15.5f, 600, 0}, {15, 600, 0}, {15, 400, 1}};
    for (int i = 0; i < N_FONTS; i++) {
        if (g_font[i]) DeleteObject(g_font[i]);
        g_font[i] = CreateFontW(-S(spec[i].px), 0, 0, 0, spec[i].weight, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH, spec[i].which == 1 ? icons : spec[i].which == 2 ? L"Cascadia Mono" : face);
    }
}
// icon glyphs (Segoe Fluent Icons and Segoe MDL2 Assets share these)
enum { IC_SEARCH = 0xE721, IC_DOWN = 0xE70D, IC_UP = 0xE70E, IC_PLAY = 0xE768, IC_DOWNLOAD = 0xE896, IC_UPLOAD = 0xE898, IC_FOLDER = 0xED25, IC_GLOBE = 0xE774,
       IC_CLOSE = 0xE711, IC_WARN = 0xE7BA, IC_INFO = 0xE946, IC_SAVE = 0xE74E, IC_DELETE = 0xE74D, IC_CHECK = 0xE73E };

// ---- The frame being drawn
static HDC g_dc;          // the back buffer
static GpGraphics *g_g;   // GDI+ on it

static GpPath *round_path(float x, float y, float w, float h, float r) {   // a box with rounded corners (r under half a pixel: square)
    GpPath *p = NULL;
    GdipCreatePath(FillModeAlternate, &p);
    if (r < 0.5f) {
        GdipAddPathLine(p, x, y, x + w, y); GdipAddPathLine(p, x + w, y, x + w, y + h); GdipAddPathLine(p, x + w, y + h, x, y + h);
    } else {
        float d = r * 2;
        GdipAddPathArc(p, x, y, d, d, 180, 90);
        GdipAddPathArc(p, x + w - d, y, d, d, 270, 90);
        GdipAddPathArc(p, x + w - d, y + h - d, d, d, 0, 90);
        GdipAddPathArc(p, x, y + h - d, d, d, 90, 90);
    }
    GdipClosePathFigure(p);
    return p;
}
static void fill_rr(float x, float y, float w, float h, float r, ARGB c) {
    GpSolidFill *b = NULL;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    GpPath *p = round_path(x, y, w, h, r);
    GdipCreateSolidFill(c, &b);
    GdipFillPath(g_g, b, p);
    GdipDeleteBrush(b);
    GdipDeletePath(p);
}
static void stroke_rr(float x, float y, float w, float h, float r, ARGB c, float width) {
    GpPen *pen = NULL;
    x += width / 2; y += width / 2; w -= width; h -= width; r -= width / 2;
    if (r * 2 > h) r = h / 2;
    GpPath *p = round_path(x, y, w, h, r < 0.5f ? 0.5f : r);
    GdipCreatePen1(c, width, UnitPixel, &pen);
    GdipDrawPath(g_g, pen, p);
    GdipDeletePen(pen);
    GdipDeletePath(p);
}
static void fill_circle(float cx, float cy, float r, ARGB c) {
    GpSolidFill *b = NULL;
    GdipCreateSolidFill(c, &b);
    GdipFillEllipse(g_g, b, cx - r, cy - r, r * 2, r * 2);
    GdipDeleteBrush(b);
}
static void fill_rect(int x, int y, int w, int h, unsigned rgb) {
    HBRUSH b = CreateSolidBrush(cref(rgb));
    RECT q = {x, y, x + w, y + h};
    FillRect(g_dc, &q, b);
    DeleteObject(b);
}
static void check_mark(float x, float y, float s, ARGB c, float width) {   // a tick inside an s x s box at x, y
    GpPointF pt[3] = {{x + s * 0.24f, y + s * 0.53f}, {x + s * 0.42f, y + s * 0.71f}, {x + s * 0.77f, y + s * 0.31f}};
    GpPen *pen = NULL;
    GdipCreatePen1(c, width, UnitPixel, &pen);
    GdipDrawLines(g_g, pen, pt, 3);
    GdipDeletePen(pen);
}
// Text in a box. flags: DT_* (one line, middle, "..." at the end unless DT_WORDBREAK is given). Returns the height drawn.
static int text(int x, int y, int w, int h, const char *s, int font, unsigned rgb, UINT flags) {
    RECT r = {x, y, x + w, y + h};
    HFONT o = SelectObject(g_dc, g_font[font]);
    SetTextColor(g_dc, cref(rgb));
    SetBkMode(g_dc, TRANSPARENT);
    if (!(flags & DT_WORDBREAK)) flags |= DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
    int th = DrawTextW(g_dc, W(s), -1, &r, flags | DT_NOPREFIX);
    SelectObject(g_dc, o);
    return th;
}
static int text_w(const char *s, int font) {
    SIZE z = {0, 0};
    HDC dc = g_dc ? g_dc : GetDC(NULL);
    HFONT o = SelectObject(dc, g_font[font]);
    const wchar_t *t = W(s);
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &z);
    SelectObject(dc, o);
    if (!g_dc) ReleaseDC(NULL, dc);
    return z.cx;
}
static void icon(int x, int y, int w, int h, wchar_t glyph, int font, unsigned rgb) {
    RECT r = {x, y, x + w, y + h};
    HFONT o = SelectObject(g_dc, g_font[font]);
    SetTextColor(g_dc, cref(rgb));
    SetBkMode(g_dc, TRANSPARENT);
    DrawTextW(g_dc, &glyph, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(g_dc, o);
}
// A picture drawn to fill a box (the rest cropped), with rounded corners.
static void picture_cover(GpBitmap *img, float x, float y, float w, float h, float r) {
    UINT iw = 0, ih = 0;
    if (!img || GdipGetImageWidth(img, &iw) || GdipGetImageHeight(img, &ih) || !iw || !ih) return;
    GpPath *p = round_path(x, y, w, h, r);
    GdipSetClipPath(g_g, p, CombineModeReplace);
    double sc = w / iw > h / ih ? w / iw : h / ih;
    int dw = (int)(iw * sc + 1), dh = (int)(ih * sc + 1);
    GdipSetInterpolationMode(g_g, InterpolationModeHighQualityBicubic);
    GdipDrawImageRectI(g_g, img, (int)(x + (w - dw) / 2), (int)(y + (h - dh) / 2), dw, dh);
    GdipResetClip(g_g);
    GdipDeletePath(p);
}
