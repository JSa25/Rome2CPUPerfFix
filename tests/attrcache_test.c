// attrcache.c on the real game DLL. Every question is asked twice: through the game (its own "is this file there"
// routine, its file reader's open, and its imports with the argument sets of its other opens) and of Windows directly;
// the answer and the thread's last error must be the same, in a tree of 15 search roots that stays as it is, that changes
// every 50 questions, before every question, from another thread, and under 7 asking threads. The imports the fix was
// given are counting ones, so the test sees which questions were answered without Windows (and that the fix passes on
// to whatever was hooked before it).
// usage: attrcache_test <empire.retail.dll>
#include "t.h"
#include "../src/attrcache.sites.h"
#include "../src/fileio.sites.h"
#include <stdlib.h>
#include <wctype.h>

int attrcache_install(void);

enum { SENTINEL = 1234, ROOTS = 15 };
typedef HANDLE(WINAPI *open_fn)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static volatile LONG g_asked;   // questions that reached what the game's imports pointed at before the fix
static DWORD WINAPI before_check(LPCWSTR p) { InterlockedIncrement(&g_asked); return GetFileAttributesW(p); }
static HANDLE WINAPI before_open(LPCWSTR p, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags, HANDLE tmpl) {
    InterlockedIncrement(&g_asked);
    return CreateFileW(p, access, share, sa, how, flags, tmpl);
}
static DWORD(WINAPI *hooked_check)(LPCWSTR);
static open_fn hooked_open;
static char(__cdecl *game_exists)(const wchar_t *path);
typedef struct { HANDLE h; DWORD err; DWORD rest[14]; } Reader;   // the game's file reader: +0 handle, +4 error
static char(__thiscall *game_open_)(Reader *r, const wchar_t *path, char unbuffered);
static HANDLE game_open(const wchar_t *path, char unbuffered) {
    Reader r = {INVALID_HANDLE_VALUE, 0, {0}};
    game_open_(&r, path, unbuffered);
    return r.h;
}

static void *slot(const char *name) {   // where the game's import goes now
    void *p = import_hook(name, (void *)t_trap);
    if (p) import_hook(name, p);
    return p;
}
static char *import_name(const char *name) {   // the name's own bytes in the game's import table
    const IMAGE_NT_HEADERS32 *nt = (const void *)(g_game + ((const IMAGE_DOS_HEADER *)g_game)->e_lfanew);
    const IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (const IMAGE_IMPORT_DESCRIPTOR *d = (const void *)(g_game + dd->VirtualAddress); d->Name; d++)
        for (const IMAGE_THUNK_DATA32 *t = (const void *)(g_game + d->OriginalFirstThunk); t->u1.AddressOfData; t++) {
            char *s = (char *)((IMAGE_IMPORT_BY_NAME *)(g_game + t->u1.AddressOfData))->Name;
            if (!IMAGE_SNAP_BY_ORDINAL32(t->u1.Ordinal) && !strcmp(s, name)) return s;
        }
    return NULL;
}

static wchar_t g_base[MAX_PATH], g_raw[MAX_PATH];   // the tree; the same as a \\?\ path (for names like "nul" and "m ")
static unsigned rnd(unsigned *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static unsigned g_seed = 2463534242u;

// names a mod has, and names Windows reads as something else than they say
static const wchar_t *const g_usual[] = {L"vfx", L"Textures", L"fx", L"VariantMeshes", L"rigidmodels", L"data", L"a", L"b", L"ui", L"x.txt", L"y.dds",
                                         L"Readme", L"unit", L"a b", L"\xe9t\xe9", L"\xc9T\xc9"};
static const wchar_t *const g_odd[] = {L"z.", L"..", L".", L"nul", L"Com1.txt", L"m ", L"t..", L"con", L"aux.h", L"LPT9", L"s*", L"q?", L"c:d", L"CONIN$"};
enum { USUAL = sizeof g_usual / sizeof *g_usual, ODD = sizeof g_odd / sizeof *g_odd };

static void rel_path(unsigned *s, wchar_t *out) {
    int depth = 1 + rnd(s) % 4;
    out[0] = 0;
    for (int i = 0; i < depth; i++) {
        if (i) wcscat(out, rnd(s) % 40 ? L"\\" : rnd(s) % 2 ? L"/" : L"\\\\");
        wcscat(out, rnd(s) % 8 ? g_usual[rnd(s) % USUAL] : g_odd[rnd(s) % ODD]);
    }
    if (rnd(s) % 300 == 0) {   // too long for Windows
        size_t n = wcslen(out);
        out[n] = L'\\';
        for (int i = 1; i <= 240; i++) out[n + i] = L'k';
        out[n + 241] = 0;
    }
    if (rnd(s) % 10 == 0) wcscat(out, L"\\");
}
static void full_path(unsigned *s, wchar_t *out) {
    wchar_t rel[600];
    rel_path(s, rel);
    _snwprintf(out, 900, L"%ls\\r%u\\%ls", g_base, rnd(s) % ROOTS, rel);
    if (rnd(s) % 8 == 0) for (wchar_t *c = out; *c; c++) *c = (wchar_t)towupper(*c);
}

// One question both ways. 1: the answers or the last errors differ.
static int ask(const wchar_t *p, unsigned kind, int show) {
    static const DWORD set[5][3] = {{GENERIC_READ, 3, 0x08000001}, {GENERIC_READ, 3, 0x68000001},            // the game's file reader (run from its code)
                                    {GENERIC_READ, 1, 0x08000000}, {GENERIC_READ, 0, 0x80}, {FILE_READ_ATTRIBUTES, 7, 0x02000000}};   // pack mapping, plain, C library stat
    DWORD a1, a2, e1, e2;
    kind %= 7;
    SetLastError(SENTINEL);
    if (kind == 0) a1 = game_exists(p) ? 1 : 0;
    else if (kind == 1) a1 = hooked_check(p);
    else {
        HANDLE h = kind < 4 ? game_open(p, (char)(kind - 2)) : hooked_open(p, set[kind - 2][0], set[kind - 2][1], NULL, OPEN_EXISTING, set[kind - 2][2], NULL);
        a1 = h != INVALID_HANDLE_VALUE;
        e1 = GetLastError();
        if (a1) CloseHandle(h);
        SetLastError(e1);
    }
    e1 = GetLastError(), SetLastError(SENTINEL);
    if (kind < 2) a2 = GetFileAttributesW(p), a2 = kind ? a2 : a2 != INVALID_FILE_ATTRIBUTES;
    else {
        HANDLE h = CreateFileW(p, set[kind - 2][0], set[kind - 2][1], NULL, OPEN_EXISTING, set[kind - 2][2], NULL);
        a2 = h != INVALID_HANDLE_VALUE;
        e2 = GetLastError();
        if (a2) CloseHandle(h);
        SetLastError(e2);
    }
    e2 = GetLastError();
    if (a1 == a2 && e1 == e2) return 0;
    if (show) printf("  differs (kind %u): %ls -> game %08lX / last error %lu, Windows %08lX / %lu\n", kind, p, a1, e1, a2, e2);
    return 1;
}

static void change(unsigned *s) {   // something is created, deleted or renamed under a root
    wchar_t rel[600], p[900], p2[900];
    rel_path(s, rel);
    _snwprintf(p, 900, L"%ls\\r%u\\%ls", rnd(s) % 3 ? g_base : g_raw, rnd(s) % ROOTS, rel);
    switch (rnd(s) % 6) {
    case 0: CreateDirectoryW(p, NULL); break;
    case 1: { HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL); if (h != INVALID_HANDLE_VALUE) CloseHandle(h); break; }
    case 2: RemoveDirectoryW(p); break;
    case 3: DeleteFileW(p); break;
    case 4: _snwprintf(p2, 900, L"%ls\\r%u\\%ls", g_base, rnd(s) % ROOTS, g_usual[rnd(s) % USUAL]); MoveFileW(p, p2); break;
    case 5: { HANDLE h = hooked_open(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL); if (h != INVALID_HANDLE_VALUE) CloseHandle(h); break; }   // by the game itself
    }
}

// alone: 0, or 5 in the threads' run, where the one open that shares nothing (kind 5) would fail on another thread's handle
static long run(unsigned *s, int questions, int change_every, unsigned alone) {
    long bad = 0;
    for (int i = 0; i < questions; i++) {
        wchar_t p[900];
        unsigned kind = rnd(s) % 7;
        if (change_every && i % change_every == 0) change(s);
        full_path(s, p);
        bad += ask(p, kind == alone ? 0 : kind, bad < 5);
    }
    return bad;
}

static void del_tree(const wchar_t *dir) {   // dir: a \\?\ path
    wchar_t p[900];
    WIN32_FIND_DATAW fd;
    _snwprintf(p, 900, L"%ls\\*", dir);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            _snwprintf(p, 900, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) del_tree(p);
            else DeleteFileW(p);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}
// what earlier runs left in %TEMP% (a broken build that crashed): gone once the process that made it is
static void sweep(const wchar_t *tmp, const wchar_t *prefix) {
    wchar_t p[900];
    WIN32_FIND_DATAW fd;
    _snwprintf(p, 900, L"%ls%ls*", tmp, prefix);
    HANDLE h = FindFirstFileW(p, &fd), alive;
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if ((alive = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(fd.cFileName + wcslen(prefix))))) {   // (a handle someone still holds keeps a dead one openable)
            int running = WaitForSingleObject(alive, 0) == WAIT_TIMEOUT;
            CloseHandle(alive);
            if (running) continue;
        }
        _snwprintf(p, 900, L"\\\\?\\%ls%ls", tmp, fd.cFileName);
        del_tree(p);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
static void make(const wchar_t *rel, int file) {   // under the tree, by its \\?\ path: any name can be made
    wchar_t p[900];
    _snwprintf(p, 900, L"%ls\\%ls", g_raw, rel);
    if (file) CloseHandle(CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    else CreateDirectoryW(p, NULL);
}
static void let_go(void) {   // the fix closes its watches: a change, then a question about a folder that is there
    wchar_t p[900];
    _snwprintf(p, 900, L"%ls\\let_go.tmp", g_base);
    CloseHandle(CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    DeleteFileW(p);
    if (hooked_check) hooked_check(g_base);
}
static void make_tree(void) {
    wchar_t p[100];
    let_go();
    del_tree(g_raw);
    CreateDirectoryW(g_base, NULL);
    for (int r = 0; r < ROOTS; r++) {
        _snwprintf(p, 100, L"r%d", r), make(p, 0);
        if (r % 4 == 0) _snwprintf(p, 100, L"r%d\\vfx", r), make(p, 0), _snwprintf(p, 100, L"r%d\\vfx\\textures", r), make(p, 0);
        if (r % 5 == 1) _snwprintf(p, 100, L"r%d\\x.txt", r), make(p, 1);
        if (r % 7 == 3) _snwprintf(p, 100, L"r%d\\m ", r), make(p, 0), _snwprintf(p, 100, L"r%d\\m \\x.txt", r), make(p, 1);   // names only \\?\ can make
        if (r % 7 == 5) _snwprintf(p, 100, L"r%d\\t..", r), make(p, 0), _snwprintf(p, 100, L"r%d\\t..\\a", r), make(p, 0);
    }
}

// ---- another thread makes the changes
static HANDLE g_go, g_done;
static unsigned g_change_seed = 77;
static DWORD WINAPI changer(LPVOID a) {
    (void)a;
    for (;;) {
        WaitForSingleObject(g_go, INFINITE);
        change(&g_change_seed);
        SetEvent(g_done);
    }
}
// ---- 7 threads ask while the folder above all roots keeps changing (every change makes the fix forget everything)
static volatile LONG g_thread_bad, g_running;
static DWORD WINAPI asker(LPVOID a) {
    unsigned s = (unsigned)(uintptr_t)a * 2654435761u + 1;
    InterlockedExchangeAdd(&g_thread_bad, run(&s, 30000, 0, 5));
    InterlockedDecrement(&g_running);
    return 0;
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *exists = site(&S_exists_wide), *exists8 = site(&S_exists_utf8), *open_ = site(&S_file_open);
    CHECK(exists && (exists8 || g_build == 1) && open_, "the game's file checks are not the known code");   // the beta's UTF-8 check is GetFileAttributesA
    if (t_failed) return t_done("attrcache");
    game_exists = (void *)exists, game_open_ = (void *)open_;

    wchar_t tmp[MAX_PATH], p[900], q[900];
    GetTempPathW(MAX_PATH, tmp);
    GetLongPathNameW(tmp, tmp, MAX_PATH);
    sweep(tmp, L"enginefix32_attrcache_");
    _snwprintf(g_base, MAX_PATH, L"%lsenginefix32_attrcache_%lu", tmp, GetCurrentProcessId());
    _snwprintf(g_raw, MAX_PATH, L"\\\\?\\%ls", g_base);
    make_tree();

    // both imports are in this build and go to Windows; something else is hooked there first (as fileio.c is in the game);
    // with one of the two gone the other is left alone
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    CHECK(slot("GetFileAttributesW") == (void *)GetProcAddress(k32, "GetFileAttributesW") && slot("CreateFileW") == (void *)GetProcAddress(k32, "CreateFileW"),
          "the game's imports GetFileAttributesW / CreateFileW are missing or not Windows' own");
    import_hook("GetFileAttributesW", (void *)before_check), import_hook("CreateFileW", (void *)before_open);
    char *name = import_name("CreateFileW"), c = name[0];
    poke(name, "~", 1);
    CHECK(attrcache_install() == 0, "installed without CreateFileW");
    poke(name, &c, 1);
    CHECK(slot("GetFileAttributesW") == (void *)before_check && slot("CreateFileW") == (void *)before_open, "without CreateFileW: GetFileAttributesW stayed hooked");
    CHECK(attrcache_install() == 1, "attrcache_install");
    hooked_check = slot("GetFileAttributesW"), hooked_open = slot("CreateFileW");
    CHECK((void *)hooked_check != (void *)before_check && (void *)hooked_open != (void *)before_open, "the imports are not hooked");

    // ---- single cases with a known answer
    make(L"d", 0), make(L"d\\sub", 0);
    LONG asked = g_asked;
    _snwprintf(p, 900, L"%ls\\d\\gone\\deeper\\file.txt", g_base);
    _snwprintf(q, 900, L"%ls\\D\\Gone", g_base);
    CHECK(!ask(p, 1, 1) && g_asked > asked, "the first question goes to Windows");
    // (up to 5 rounds: the tree is in %TEMP%, a folder above it, where any other program's new file makes the fix forget)
    for (int round = 0; round < 5 && (!round || g_asked != asked); round++) {
        ask(p, 1, 1);
        asked = g_asked;
        for (unsigned k = 0; k < 7; k++) CHECK(!ask(p, k, 1) && !ask(q, k, 1), "a missing folder, question kind %u", k);
    }
    CHECK(g_asked == asked, "14 questions about a folder known to be missing: %ld went to Windows", g_asked - asked);
    SetLastError(SENTINEL);
    CHECK(hooked_check(p) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_PATH_NOT_FOUND && hooked_check(q) == INVALID_FILE_ATTRIBUTES &&
              GetLastError() == ERROR_FILE_NOT_FOUND, "below a missing folder: path not found; the folder itself: file not found");
    // opens the game does not make for reading are Windows' to answer, also for a name known to be missing
    HANDLE h = hooked_open(p, GENERIC_READ | GENERIC_WRITE, 3, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(h == INVALID_HANDLE_VALUE && g_asked == asked + 1, "an open for writing was answered without Windows");
    h = hooked_open(p, GENERIC_READ, 3, NULL, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    CHECK(h == INVALID_HANDLE_VALUE && g_asked == asked + 2, "an open with a flag the game does not use was answered without Windows");
    // the folder appears: found at once, by a check and by the game's open of a file in it
    make(L"d\\gone", 0), make(L"d\\gone\\deeper", 0), make(L"d\\gone\\deeper\\file.txt", 1);
    CHECK(hooked_check(q) != INVALID_FILE_ATTRIBUTES && (hooked_check(q) & FILE_ATTRIBUTE_DIRECTORY),
          "a folder that was missing and has been created is still 'missing'");
    for (unsigned k = 0; k < 7; k++) CHECK(!ask(p, k, 1), "a file that has been created, question kind %u", k);
    SetLastError(SENTINEL);
    CHECK(game_exists(p) && GetLastError() == SENTINEL, "a file that is there leaves the last error alone (%lu)", GetLastError());
    // a folder ABOVE the missing name is renamed away: the name is now "path not found", and found once a folder with it comes
    _snwprintf(p, 900, L"%ls\\d\\sub\\absent.dds", g_base);
    CHECK(!ask(p, 1, 1) && !ask(p, 1, 1) && hooked_check(p) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND,
          "a missing file in a folder that is there");
    _snwprintf(q, 900, L"%ls\\d\\sub", g_base), _snwprintf(tmp, MAX_PATH, L"%ls\\d\\sub2", g_base);
    CHECK(MoveFileW(q, tmp), "rename");
    SetLastError(SENTINEL);
    CHECK(hooked_check(p) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_PATH_NOT_FOUND,
          "after its folder was renamed away a missing file is still 'file not found' (%lu)", GetLastError());
    make(L"d\\sub3", 0), make(L"d\\sub3\\absent.dds", 1);
    _snwprintf(tmp, MAX_PATH, L"%ls\\d\\sub3", g_base);
    CHECK(MoveFileW(tmp, q) && hooked_check(p) != INVALID_FILE_ATTRIBUTES, "after another folder took its folder's name the file in it is still 'missing'");
    // a name that ends in a space: asked alone Windows drops the space, in the middle of a path it does not
    make(L"d\\m ", 0), make(L"d\\m \\x.txt", 1);
    _snwprintf(p, 900, L"%ls\\d\\m ", g_base), _snwprintf(q, 900, L"%ls\\d\\m \\x.txt", g_base);
    CHECK(!ask(p, 1, 1) && !ask(p, 1, 1) && !ask(q, 1, 1) && !ask(q, 2, 1), "a folder whose name ends in a space");
    printf("  (Windows: \"d\\m \" %s, \"d\\m \\x.txt\" %s)\n", GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES ? "missing" : "there",
           GetFileAttributesW(q) == INVALID_FILE_ATTRIBUTES ? "missing" : "there");

    if (t_failed) return let_go(), del_tree(g_raw), t_done("attrcache");   // a broken build: no need for the long runs
    // ---- random questions
    make_tree();
    asked = g_asked;
    long bad = run(&g_seed, 200000, 0, 7);
    printf("200,000 questions, the tree as it is: %ld differences; %ld went to Windows\n", bad, g_asked - asked);
    CHECK(bad == 0 && g_asked - asked < 180000, "differences, or next to nothing answered from the cache");   // how much: %TEMP%'s other users decide
    bad = run(&g_seed, 200000, 50, 7);
    printf("200,000 questions, a change every 50: %ld differences\n", bad);
    CHECK(bad == 0, "differences");
    bad = run(&g_seed, 20000, 1, 7);
    printf("20,000 questions, a change before each: %ld differences\n", bad);
    CHECK(bad == 0, "differences");
    g_go = CreateEventW(NULL, FALSE, FALSE, NULL), g_done = CreateEventW(NULL, FALSE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, changer, NULL, 0, NULL));
    bad = 0;
    for (int i = 0; i < 5000; i++) {
        SetEvent(g_go), WaitForSingleObject(g_done, INFINITE);
        bad += run(&g_seed, 4, 0, 7);
    }
    printf("20,000 questions, another thread makes a change before every 4: %ld differences\n", bad);
    CHECK(bad == 0, "differences");

    make_tree();
    HANDLE t[7];
    _snwprintf(p, 900, L"%ls\\churn.tmp", g_base);
    g_running = 7;
    for (int i = 0; i < 7; i++) t[i] = CreateThread(NULL, 0, asker, (LPVOID)(uintptr_t)(i + 1), 0, NULL);
    long churns = 0;
    for (; g_running; churns++, Sleep(2)) CloseHandle(CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL)), DeleteFileW(p);
    WaitForMultipleObjects(7, t, TRUE, INFINITE);
    for (int i = 0; i < 7; i++) CloseHandle(t[i]);
    printf("7 threads, 30,000 questions each, while the folder above the roots changed %ld times: %ld differences\n", churns * 2, g_thread_bad);
    CHECK(g_thread_bad == 0, "differences");

    // ---- speed: files below a folder that is missing in every root, as in a load
    make_tree();
    LARGE_INTEGER f, t0, t1, t2;
    QueryPerformanceFrequency(&f);
    enum { N = 200000 };
    static wchar_t path[1000][300];
    for (int i = 0; i < 1000; i++) _snwprintf(path[i], 300, L"%ls\\r%d\\variantmeshes\\unit\\m%d.variantmeshdefinition", g_base, i % ROOTS, i);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < N; i++) game_exists(path[i % 1000]);
    QueryPerformanceCounter(&t1);
    for (int i = 0; i < N; i++) GetFileAttributesW(path[i % 1000]);
    QueryPerformanceCounter(&t2);
    double fix = 1e6 * (double)(t1.QuadPart - t0.QuadPart) / (double)f.QuadPart / N, win = 1e6 * (double)(t2.QuadPart - t1.QuadPart) / (double)f.QuadPart / N;
    printf("a check for a file in a missing folder: %.2f us through the game with the fix, %.2f us in Windows\n", fix, win);
    CHECK(fix * 3 < win, "the cache is not 3 times as fast as Windows");

    let_go();
    del_tree(g_raw);
    CHECK(GetFileAttributesW(g_base) == INVALID_FILE_ATTRIBUTES, "the tree could not be deleted: a folder in it is still held open");
    return t_done("attrcache");
}
