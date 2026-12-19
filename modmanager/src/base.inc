// ---- Text, files and folders. Text is UTF-8 in here and in every file written; Windows gets UTF-16 at the call (W), so
// a game, Steam library or user folder with any letters works on every Windows 10 and 11.
typedef unsigned long long u64;
enum { PATHN = 780 };   // a path in UTF-8: MAX_PATH letters of up to 3 bytes

// Each thread's own small ring of buffers for W and P, made at its first call: a few calls at a time share it.
static void *ring(void **mem, int *at, size_t each) {
    static char none[4];
    if (!*mem && !(*mem = malloc(each * 8))) return none;
    return (char *)*mem + each * (size_t)((*at)++ & 7);
}
static wchar_t *W(const char *s) {
    static _Thread_local void *mem;
    static _Thread_local int at;
    wchar_t *w = ring(&mem, &at, sizeof(wchar_t) * 1024);
    if (!mem || !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 1024)) w[0] = 0;
    return w;
}
static char *U(const wchar_t *w, char *out, int size) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, size, NULL, NULL)) out[0] = 0;
    return out;
}
// A path made in place, for a call that uses it at once: exists(P("%s\\data", g_game)). Never kept, never handed to a
// function that calls P itself.
static const char *P(const char *fmt, ...) {
    static _Thread_local void *mem;
    static _Thread_local int at;
    char *p = ring(&mem, &at, PATHN);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p, mem ? PATHN : 1, fmt, ap);
    va_end(ap);
    return p;
}
static char *env(const char *name, char *out, int size) {   // NULL = not set
    wchar_t w[PATHN];
    DWORD n = GetEnvironmentVariableW(W(name), w, PATHN);
    return n && n < PATHN ? U(w, out, size) : NULL;
}
static int env_on(const char *name) { return GetEnvironmentVariableW(W(name), NULL, 0) != 0; }   // the tests' switches

static int exists(const char *p) { return GetFileAttributesW(W(p)) != INVALID_FILE_ATTRIBUTES; }
static int file_move(const char *from, const char *to, DWORD flags) { return MoveFileExW(W(from), W(to), flags) != 0; }

// The whole file (at most max bytes) with a 0 after it; the caller frees it. NULL = it cannot be read.
static char *file_read(const char *path, size_t max, size_t *len) {
    HANDLE f = CreateFileW(W(path), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER z = {0};
    DWORD n = 0;
    GetFileSizeEx(f, &z);
    size_t want = (u64)z.QuadPart > max ? max : (size_t)z.QuadPart;
    char *t = malloc(want + 1);
    if (t && !ReadFile(f, t, (DWORD)want, &n, NULL)) n = 0;
    CloseHandle(f);
    if (t) t[n] = 0;
    if (len) *len = n;
    return t;
}
// Written through a temporary file, so a failed write never leaves half a file. 1 = written.
static int file_write(const char *path, const void *data, size_t n) {
    char tmp[PATHN + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    HANDLE f = CreateFileW(W(tmp), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD w = 0;
    int ok = f != INVALID_HANDLE_VALUE && WriteFile(f, data, (DWORD)n, &w, NULL) && w == n;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (ok && file_move(tmp, path, MOVEFILE_REPLACE_EXISTING)) return 1;
    DeleteFileW(W(tmp));
    return 0;
}
static wchar_t g_log_w[MAX_PATH * 2];   // launcher.log's path, set once the game folder is known
static void log_write(const char *data, size_t n) {   // nothing but Windows' own calls in it: the crash line uses it too
    HANDLE f = CreateFileW(g_log_w, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    DWORD w;
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, data, (DWORD)n, &w, NULL); CloseHandle(f); }
}
// Every file a pattern matches: FILES(P("%s/*.pack", dir), fd) { ... }. No break inside (the search would stay open).
#define FILES(pattern, fd) \
    for (HANDLE h_ = FindFirstFileW(W(pattern), &fd); h_ != INVALID_HANDLE_VALUE; h_ = FindNextFileW(h_, &fd) ? h_ : (FindClose(h_), INVALID_HANDLE_VALUE))

// Text that grows as it is written.
typedef struct { char *p; size_t n, cap; } Buf;
static void put(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (k < 0) return;
    if (b->n + (size_t)k + 1 > b->cap) {
        size_t c = (b->n + (size_t)k + 1) * 2;
        char *q = realloc(b->p, c);
        if (!q) return;
        b->p = q;
        b->cap = c;
    }
    va_start(ap, fmt);
    vsnprintf(b->p + b->n, (size_t)k + 1, fmt, ap);
    va_end(ap);
    b->n += (size_t)k;
}
// Cuts the text at *at into lines (CRLF or LF), one per call; NULL = no more.
static char *next_line(char **at) {
    char *s = *at;
    if (!s || !*s) return NULL;
    char *e = s + strcspn(s, "\r\n");
    *at = *e ? e + 1 + (e[0] == '\r' && e[1] == '\n') : e;
    *e = 0;
    return s;
}
static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    return s;
}
static u64 fnv(u64 h, const void *data, size_t n) {   // FNV-1a, 64 bits; start with FNV0
    for (const unsigned char *p = data; n--; p++) { h ^= *p; h *= 1099511628211ULL; }
    return h;
}
#define FNV0 1469598103934665603ULL

// ---- name=value files: this program's launcher.ini, 64-bit Attila's settings.txt, the upscaling add-on's settings.txt.
// The last line of a name counts; a write keeps every other line, drops empty ones and ends lines with CRLF (the same
// bytes 64-bit Attila's own window writes: its picker.c settings_put).
static int ini_get(const char *path, const char *name, char *out, size_t size) {
    char *t = file_read(path, 1 << 20, NULL), *at = t, *l;
    size_t nl = strlen(name);
    int found = 0;
    while ((l = next_line(&at)))
        if (!_strnicmp(l, name, nl) && l[nl] == '=') { snprintf(out, size, "%s", l + nl + 1); found = 1; }
    free(t);
    return found;
}
static void ini_put(const char *path, const char *name, const char *value) {   // writes only on a change
    char old[512];
    if (ini_get(path, name, old, sizeof old) && !strcmp(old, value)) return;
    char *t = file_read(path, 1 << 20, NULL), *at = t, *l;
    size_t nl = strlen(name);
    Buf b = {0};
    while ((l = next_line(&at)))
        if (l[0] && !(!_strnicmp(l, name, nl) && l[nl] == '=')) put(&b, "%s\r\n", l);
    put(&b, "%s=%s\r\n", name, value);
    file_write(path, b.p, b.n);
    free(t);
    free(b.p);
}

// ---- Folders. The game folder is the working folder while this runs (the list files name packs relative to it).
static char g_exe[PATHN];    // this exe
static char g_game[PATHN];   // the game folder
static char g_home[PATHN];   // <game>\TotalWarModManager: settings, presets and the log
static char g_ini[PATHN];    // <home>\launcher.ini
static char g_ws[PATHN];     // <steamapps>/workshop/content/<game's number>, with / as the list files have it
static int settings_get(const char *name, char *out, size_t size) { return ini_get(g_ini, name, out, size); }
static void settings_put(const char *name, const char *value) { ini_put(g_ini, name, value); }

// ---- launcher.log: a line per start and per thing started, for players' reports
static void lg(const char *fmt, ...) {
    char line[1200];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = snprintf(line, 32, "%04u-%02u-%02u %02u:%02u:%02u ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
    va_end(ap);
    n += k < 0 ? 0 : k > (int)sizeof line - n - 3 ? (int)sizeof line - n - 3 : k;
    line[n++] = '\r';
    line[n++] = '\n';
    if (g_log_w[0]) log_write(line, (size_t)n);
}
static void log_trim(void) {   // it only ever grew: past 256 KB the newest 128 KB stay, from a whole line on
    WIN32_FILE_ATTRIBUTE_DATA a;
    size_t n = 0;
    const char *path = P("%s\\launcher.log", g_home);
    if (!GetFileAttributesExW(g_log_w, GetFileExInfoStandard, &a) || (!a.nFileSizeHigh && a.nFileSizeLow <= (256 << 10))) return;   // the usual start: nothing is read
    char *t = file_read(path, 64 << 20, &n), *half = t && n > (128 << 10) ? strchr(t + n - (128 << 10), '\n') : NULL;
    if (half) file_write(path, half + 1, n - (size_t)(half + 1 - t));
    free(t);
}

// "<mark><number>" in the first 2 MB of a program file: the engine fix's version, or this program's. 0 = none.
static int marker_version(const char *path, const char *mark) {
    size_t n = 0, ml = strlen(mark);
    char *buf = file_read(path, 2 << 20, &n);
    int v = 0;
    if (buf && n >= 0x400 && buf[0] == 'M' && buf[1] == 'Z')
        for (size_t i = 0; !v && i + ml < n; i++)
            if (buf[i] == mark[0] && !memcmp(buf + i, mark, ml))
                for (size_t j = i + ml; j < n && buf[j] >= '0' && buf[j] <= '9' && v < 100000; j++) v = v * 10 + (buf[j] - '0');
    free(buf);
    return v;
}
static int launcher_version(const char *path) { return marker_version(path, LMARK); }

static void open_with_explorer(const char *args) {   // a folder, a file (its own program), a link or a steam:// address
    wchar_t exe[MAX_PATH + 16], cmd[2048];
    GetWindowsDirectoryW(exe, MAX_PATH);
    wcscat(exe, L"\\explorer.exe");   // Windows' own, never one in the game folder
    swprintf(cmd, 2048, L"\"%ls\" %ls", exe, W(args));
    lg("open: %s", args);
    if (env_on("ATTILA_PICKER_TEST")) return;   // the tests read the line above
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
}
