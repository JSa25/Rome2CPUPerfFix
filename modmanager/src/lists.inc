// ---- Mod lists as text: export, import, presets and the list code. One format for all of them, readable on Discord:
//   Attila mod list, code 7F3K-92D1, 2 mods (upper mods win). Total War Mod Manager's Import subscribes to the links.
//   1. some_mod.pack  https://steamcommunity.com/sharedfiles/filedetails/?id=1234567890
//   2. my_local_tweaks.pack  (not on the Workshop)
// The reader also takes the game's own list lines (mod "x.pack";) and bare pack names, with or without numbers or
// bullets. An imported text comes from another player: only Workshop numbers and plain pack file names are taken from
// it, never folders or paths.
typedef struct { char name[160]; u64 ws; } Entry;   // ws: Workshop item number, 0 = not from the Workshop
typedef struct { Entry *e; int n, cap; } List;

static Entry *list_add(List *l, const char *name, u64 ws) {
    if (l->n == l->cap) {
        Entry *q = realloc(l->e, sizeof *q * (size_t)(l->cap = l->cap ? l->cap * 2 : 64));
        if (!q) return NULL;
        l->e = q;
    }
    Entry *e = &l->e[l->n++];
    snprintf(e->name, sizeof e->name, "%s", name);
    e->ws = ws;
    return e;
}
static void list_copy(List *to, const List *from) {
    to->n = 0;
    for (int i = 0; i < from->n; i++) list_add(to, from->e[i].name, from->e[i].ws);
}
static int list_has(const List *l, const char *name) {
    for (int i = 0; i < l->n; i++) if (!_stricmp(l->e[i].name, name)) return 1;
    return 0;
}

// A plain pack file name: ends in .pack, no folder, nothing Windows refuses in a file name, shorter than 160 bytes.
static int pack_name_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 6 || n >= 160 || _stricmp(s + n - 5, ".pack") || s[0] == ' ' || s[0] == '.') return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (*p < 32 || strchr("\\/:*?\"<>|", *p)) return 0;
    return 1;
}
// The Workshop item number in a folder path ".../workshop/content/<game's number>/<number>", 0 when it is not one.
static u64 ws_from_dir(const char *dir) {
    for (const char *p = strstr(dir, APP_ID); p; p = strstr(p + 1, APP_ID)) {
        const char *q = p + sizeof APP_ID - 1, *d = q + 1;
        if ((*q != '/' && *q != '\\') || (p != dir && p[-1] != '/' && p[-1] != '\\') || *d < '0' || *d > '9') continue;
        char *end;
        u64 v = strtoull(d, &end, 10);
        if (end - d <= 20 && (!*end || *end == '/' || *end == '\\')) return v;
    }
    return 0;
}
// Text between the first pair of double quotes, into out; 0 = none, or too long.
static int quoted(const char *line, char *out, size_t size) {
    const char *a = strchr(line, '"'), *b = a ? strchr(a + 1, '"') : NULL;
    if (!b || (size_t)(b - a - 1) >= size) return 0;
    memcpy(out, a + 1, (size_t)(b - a - 1));
    out[b - a - 1] = 0;
    return 1;
}

// One line of a list. 1 = a mod (in *e); the header line's code goes to code (may be NULL).
static int list_parse_line(char *line, Entry *e, char *code) {
    char *s = trim(line);
    memset(e, 0, sizeof *e);
    if (!_strnicmp(s, GAME_SHORT " mod list", sizeof GAME_SHORT " mod list" - 1)) {
        const char *c = strstr(s, "code ");
        if (code && c && strlen(c + 5) >= 9 && c[9] == '-') { memcpy(code, c + 5, 9); code[9] = 0; }
        return 0;
    }
    if (!strncmp(s, "mod ", 4)) return quoted(s, e->name, sizeof e->name) && pack_name_ok(e->name);   // the game's own list line
    // a list marker: "12." "12)" "-" "*" or the bullet Discord copies
    char *p = s + strspn(s, "0123456789");
    if (p > s && (*p == '.' || *p == ')') && (p[1] == ' ' || p[1] == '\t')) s = trim(p + 1);
    else if ((*s == '-' || *s == '*') && (s[1] == ' ' || s[1] == '\t')) s = trim(s + 1);
    else if (!strncmp(s, "\xE2\x80\xA2", 3)) s = trim(s + 3);
    // "<pack>  https://steamcommunity.com/sharedfiles/filedetails/?id=<number>" (the link may come first, or sit in <> as
    // Discord copies it): the number from the link, the rest is the pack's name
    char *u = strstr(s, "steamcommunity.com/");
    if (u) {
        char *id = strstr(u, "id="), *a = u, *b = u + strcspn(u, " \t");
        if (id) e->ws = strtoull(id + 3, NULL, 10);
        while (a > s && a[-1] != ' ' && a[-1] != '\t') a--;   // the whole link, cut out
        memmove(a, b, strlen(b) + 1);
        s = trim(s);
        if (!e->ws) return 0;
    } else {
        char *nw = strstr(s, "(not on the Workshop)");
        if (nw) { *nw = 0; s = trim(s); }
    }
    if (strlen(s) >= sizeof e->name) { e->ws = 0; return 0; }
    strcpy(e->name, s);
    return pack_name_ok(e->name);
}
// Reads a mod list from text (a pack named twice counts once). code gets the header's list code ("" when none; may be NULL).
static void list_parse(const char *text, List *out, char *code) {
    char *t = _strdup(text ? text : ""), *at = t, *l;
    Entry e;
    out->n = 0;
    if (code) code[0] = 0;
    while (t && (l = next_line(&at)))
        if (list_parse_line(l, &e, code) && !list_has(out, e.name)) list_add(out, e.name, e.ws);
    free(t);
}

// 8 letters from the pack names in their order and each pack's version (pack_version: its size and 28-byte header; 0 for
// a pack not on this PC). Two players with the same code have the same mods, in the same order, in the same versions.
// Upper and lower case the same. The same result as every shipped version gives.
static u64 pack_version(const char *name);
static void list_code(const List *l, char out[10]) {
    u64 h = FNV0;
    for (int i = 0; i < l->n; i++) {
        for (const unsigned char *p = (const unsigned char *)l->e[i].name; *p; p++) { unsigned char c = (unsigned char)tolower(*p); h = fnv(h, &c, 1); }
        h = fnv(h, "\n", 1);
        u64 v = pack_version(l->e[i].name);
        h = fnv(h, &v, 8);
    }
    static const char abc[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";   // no I, L, O, U: nothing to misread when said aloud
    for (int i = 0, k = 0; i < 9; i++) out[i] = i == 4 ? '-' : abc[(h >> (59 - 5 * k++)) & 31];
    out[9] = 0;
}
// The list as text (the caller frees it), CRLF line ends.
static char *list_format(const List *l) {
    char code[10];
    Buf b = {0};
    list_code(l, code);
    put(&b, GAME_SHORT " mod list, code %s, %d mod%s (upper mods win). " TITLE "'s Import subscribes to the links.\r\n", code, l->n, l->n == 1 ? "" : "s");
    for (int i = 0; i < l->n; i++) {   // Discord shows the links as links
        if (l->e[i].ws) put(&b, "%d. %s  https://steamcommunity.com/sharedfiles/filedetails/?id=%llu\r\n", i + 1, l->e[i].name, l->e[i].ws);
        else put(&b, "%d. %s  (not on the Workshop)\r\n", i + 1, l->e[i].name);
    }
    return b.p;
}

// A preset name the player typed, usable as a file name: 1 to 60 bytes, letters (any language), digits, spaces and
// - _ ( ) , . ' & + !; no leading or trailing space or dot; not a name Windows keeps for devices.
static int preset_name_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 60 || s[0] == ' ' || s[0] == '.' || s[n - 1] == ' ' || s[n - 1] == '.') return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (!(*p >= 0x80 || isalnum(*p) || strchr(" -_(),.'&+!", *p))) return 0;
    size_t d = 0;   // CON, PRN, AUX, NUL, COM1 to COM9, LPT1 to LPT9, with or without an ending
    if (!_strnicmp(s, "CON", 3) || !_strnicmp(s, "PRN", 3) || !_strnicmp(s, "AUX", 3) || !_strnicmp(s, "NUL", 3)) d = 3;
    else if ((!_strnicmp(s, "COM", 3) || !_strnicmp(s, "LPT", 3)) && s[3] >= '1' && s[3] <= '9') d = 4;
    if (d && (!s[d] || s[d] == '.')) return 0;
    return 1;
}
