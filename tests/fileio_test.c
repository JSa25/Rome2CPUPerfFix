// fileio.c on the real game DLL. The game's own file reader (its open, read, seek, tell and close routines) is run on a
// buffered file and on a twin handle Windows serves alone: values, bytes, error fields and the thread's last error must
// be the same after every call. Then the same through the game's imports directly, with random reads, seeks of every
// kind, writes, cuts and re-creations of the file, closes and re-opens, against the plain Windows calls; then 8 threads.
// Also: every hooked import exists, the hooks go in all or none, only the game's reader in the user folder is buffered, and
// only a .pack the reader opens unbuffered loses FILE_FLAG_NO_BUFFERING.
// usage: fileio_test <empire.retail.dll>
#include "t.h"
#include "../src/fileio.sites.h"
#include <stdlib.h>

int fileio_install(void);

// ---- the game's imports as the game calls them (after the fix is in: the hooks)
static const char *const g_names[7] = {"CreateFileW", "ReadFile", "SetFilePointer", "SetFilePointerEx", "CloseHandle", "WriteFile", "SetEndOfFile"};
static struct {
    HANDLE(WINAPI *CreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
    BOOL(WINAPI *ReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
    DWORD(WINAPI *SetFilePointer)(HANDLE, LONG, PLONG, DWORD);
    BOOL(WINAPI *SetFilePointerEx)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
    BOOL(WINAPI *CloseHandle)(HANDLE);
    BOOL(WINAPI *WriteFile)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
    BOOL(WINAPI *SetEndOfFile)(HANDLE);
} H;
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
static int ours(void *p) {
    HMODULE m = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, p, &m);
    return m == GetModuleHandleA(NULL);
}

// ---- the game's file reader: {handle, error, ..., +0x10: its own buffer is on (0 here, as after its first far seek)}
typedef struct { HANDLE h; DWORD err; DWORD rest[14]; } Reader;
static char(__thiscall *game_open_)(Reader *r, const wchar_t *path, char unbuffered);
static void(__thiscall *game_read)(Reader *r, void *to, unsigned size, unsigned count);
static unsigned(__thiscall *game_read32)(Reader *r);
static char(__thiscall *game_seek)(Reader *r, int to);
static unsigned(__thiscall *game_tell)(Reader *r);
static char(__thiscall *game_close)(Reader *r);

static HANDLE game_open(const wchar_t *path, char unbuffered) {   // the reader's handle (it closes the one it has first)
    Reader r = {INVALID_HANDLE_VALUE, 0, {0}};
    game_open_(&r, path, unbuffered);
    return r.h;
}

static unsigned rnd(unsigned *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static unsigned g_seed = 12345;
static unsigned R(void) { return rnd(&g_seed); }

enum { FSIZE = 3 * 1048576 + 1234, SENTINEL = 1234 };
static wchar_t g_root[MAX_PATH], g_file[MAX_PATH], g_outside[MAX_PATH], g_file2[MAX_PATH], g_file3[MAX_PATH], g_pack[MAX_PATH];
static unsigned char *g_data;

static void put(const wchar_t *path, const void *data, DWORD n) {
    HANDLE w = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD done = 0;
    CHECK(w != INVALID_HANDLE_VALUE && WriteFile(w, data, n, &done, NULL) && done == n, "could not write %ls (%lu)", path, GetLastError());
    CloseHandle(w);
}
static LONGLONG real_pos(HANDLE h) {   // Windows' own file position, asked past the hooks
    LARGE_INTEGER p = {.QuadPart = -1};
    SetFilePointerEx(h, (LARGE_INTEGER){.QuadPart = 0}, &p, FILE_CURRENT);
    return p.QuadPart;
}
// Is h buffered? A seek through the game's import that Windows' own position does not follow.
static int buffered(HANDLE h) {
    LONGLONG before = real_pos(h);
    H.SetFilePointer(h, 1000, NULL, FILE_BEGIN);
    int yes = real_pos(h) == before && before != 1000;
    H.SetFilePointer(h, 0, NULL, FILE_BEGIN);
    return yes;
}
static HANDLE plain_open(const wchar_t *path) { return CreateFileW(path, GENERIC_READ, 3, NULL, OPEN_EXISTING, 0x08000001, NULL); }

// ---- 1. the game's own reader on a buffered handle and on a plain twin
static double game_reader(int rounds, int timed) {
    Reader a = {0}, b = {0};
    a.h = game_open(g_file, 0), b.h = plain_open(g_file);
    CHECK(a.h != INVALID_HANDLE_VALUE && b.h != INVALID_HANDLE_VALUE && buffered(a.h) && !buffered(b.h), "the game's open is not buffered, or the twin is");
    static unsigned char ba[80000], bb[80000];
    LARGE_INTEGER f, t0, t1, t2;
    QueryPerformanceFrequency(&f);
    if (timed) {   // the load's pattern: where am I, 4 bytes, sometimes a short hop
        QueryPerformanceCounter(&t0);
        for (int i = 0; i < rounds; i++) { unsigned at = game_tell(&a); game_read32(&a); if (!(i & 7)) game_seek(&a, at < FSIZE - 100000 ? (int)(at + 64) : 0); }
        QueryPerformanceCounter(&t1);
        for (int i = 0; i < rounds; i++) { unsigned at = game_tell(&b); game_read32(&b); if (!(i & 7)) game_seek(&b, at < FSIZE - 100000 ? (int)(at + 64) : 0); }
        QueryPerformanceCounter(&t2);
        printf("the game's reader, %d x (tell, read 4 bytes, every 8th a seek): Windows %.0f ms, with the fix %.0f ms\n", rounds,
               (double)(t2.QuadPart - t1.QuadPart) * 1000 / (double)f.QuadPart, (double)(t1.QuadPart - t0.QuadPart) * 1000 / (double)f.QuadPart);
        CHECK((t1.QuadPart - t0.QuadPart) * 3 < t2.QuadPart - t1.QuadPart, "the buffered reader is not 3 times as fast as Windows");
    }
    int bad = 0;
    for (int i = 0; i < rounds && bad < 5; i++) {
        unsigned k = R() % 100, va = 0, vb = 0, n = 0;
        DWORD ea, eb;
        a.err = b.err = 777;
        SetLastError(SENTINEL);
        if (k < 55) va = game_read32(&a);
        else if (k < 70) {
            unsigned size = 1 + R() % 16, count = k < 68 ? 1 + R() % 40 : 70000 / size;
            n = size * count;
            memset(ba, 0xEE, n + 8), memset(bb, 0xEE, n + 8);
            game_read(&a, ba, size, count);
        } else if (k < 85) va = game_tell(&a);
        else n = R() % 3 ? R() % (FSIZE + 100) : (unsigned)-(int)(R() % 5000), va = (unsigned)game_seek(&a, (int)n);   // below zero: from the end
        ea = GetLastError();
        SetLastError(SENTINEL);
        if (k < 55) vb = game_read32(&b);
        else if (k < 70) game_read(&b, bb, n, 1);
        else if (k < 85) vb = game_tell(&b);
        else vb = (unsigned)game_seek(&b, (int)n);
        eb = GetLastError();
        if (va != vb || a.err != b.err || ea != eb || (k >= 55 && k < 70 && memcmp(ba, bb, n + 8))) {
            bad++;
            CHECK(0, "the game's reader, call %d (kind %u): value %u / %u, error field %lu / %lu, last error %lu / %lu", i, k, va, vb, a.err, b.err, ea, eb);
        }
    }
    CHECK(game_tell(&a) == game_tell(&b), "the positions differ at the end");
    CHECK(game_close(&a) && a.h == INVALID_HANDLE_VALUE && game_close(&b), "the game's close failed");
    return 0;
}

// ---- 2. the imports themselves against plain Windows, with the file changing underneath
static void imports(int rounds) {
    static unsigned char ba[300000], bb[300000], junk[4096];
    HANDLE a = game_open(g_file, 0), b = plain_open(g_file);
    HANDLE w = H.CreateFileW(g_file, GENERIC_WRITE, 3, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(a != INVALID_HANDLE_VALUE && b != INVALID_HANDLE_VALUE && w != INVALID_HANDLE_VALUE && buffered(a) && !buffered(w), "opens");
    int bad = 0, writes = 0, cuts = 0, remakes = 0, reopens = 0;
#define SAME(cond, ...) do { if (!(cond)) { bad++; CHECK(0, __VA_ARGS__); } } while (0)
    {   // the buffer holds the file's start; a read at the far end of what a position can be
        LARGE_INTEGER zero = {.QuadPart = 0}, far_ = {.QuadPart = 0x7FFFFFFFFFFFFFFEll};
        DWORD ga = 7, gb = 7, ea, eb;
        H.SetFilePointerEx(a, zero, NULL, FILE_BEGIN), H.ReadFile(a, ba, 4, &ga, NULL), H.SetFilePointerEx(a, far_, NULL, FILE_BEGIN);
        SetFilePointerEx(b, zero, NULL, FILE_BEGIN), ReadFile(b, bb, 4, &gb, NULL), SetFilePointerEx(b, far_, NULL, FILE_BEGIN);
        SetLastError(SENTINEL);
        BOOL oa = H.ReadFile(a, ba, 16, &ga, NULL);
        ea = GetLastError(), SetLastError(SENTINEL);
        BOOL ob = ReadFile(b, bb, 16, &gb, NULL);
        eb = GetLastError();
        SAME(oa == ob && ga == gb && ea == eb, "a read at the last possible position: %d / %d, %lu / %lu bytes, last error %lu / %lu", oa, ob, ga, gb, ea, eb);
    }
    for (int i = 0; i < rounds && bad < 5; i++) {
        unsigned k = R() % 1000;
        DWORD ea, eb;
        if (k < 600) {   // read: mostly tiny, some medium, a few large, some empty
            DWORD n = k < 450 ? 1 + R() % 16 : k < 560 ? 17 + R() % 3000 : k < 590 ? 60000 + R() % 200000 : 0, ga = 7, gb = 7;
            SetLastError(SENTINEL);
            BOOL oa = H.ReadFile(a, ba, n, &ga, NULL);
            ea = GetLastError(), SetLastError(SENTINEL);
            BOOL ob = ReadFile(b, bb, n, &gb, NULL);
            eb = GetLastError();
            SAME(oa == ob && ga == gb && ea == eb && !memcmp(ba, bb, ga), "call %d: read of %lu: %d / %d, %lu / %lu bytes, last error %lu / %lu", i, n, oa, ob, ga, gb, ea, eb);
        } else if (k < 720) {   // SetFilePointerEx: every method and one that is none, below zero, past the end, far out
            LARGE_INTEGER d, pa = {.QuadPart = -7}, pb = {.QuadPart = -7};
            DWORD m = R() % 16 ? R() % 3 : 3 + R() % 3;
            unsigned c = R() % 20;
            d.QuadPart = c == 0 ? (LONGLONG)1 << (33 + R() % 30) : c == 1 ? -((LONGLONG)1 << (33 + R() % 30)) : c == 2 ? 0x7FFFFFFFFFFFFFFFll - R() % 3 :
                         (LONGLONG)(R() % (FSIZE + 200000)) - (m ? (LONGLONG)(R() % (FSIZE + 100)) : R() % 9 ? 0 : 50);
            int out = R() % 4 != 0;
            SetLastError(SENTINEL);
            BOOL oa = H.SetFilePointerEx(a, d, out ? &pa : NULL, m);
            ea = GetLastError(), SetLastError(SENTINEL);
            BOOL ob = SetFilePointerEx(b, d, out ? &pb : NULL, m);
            eb = GetLastError();
            SAME(oa == ob && pa.QuadPart == pb.QuadPart && ea == eb, "call %d: SetFilePointerEx(%lld, %lu): %d / %d, to %lld / %lld, last error %lu / %lu", i, d.QuadPart, m,
                 oa, ob, pa.QuadPart, pb.QuadPart, ea, eb);
        } else if (k < 840) {   // SetFilePointer: with and without the high half, also across 4 GB
            unsigned c = R() % 12;
            LONG lo = c == 0 ? -1 : c == 1 ? (LONG)0x80000000 : c == 2 ? 0x7FFFFFFF : (LONG)(R() % (FSIZE + 1000)) - (LONG)(R() % 2000);
            LONG h0 = c == 3 ? 1 : c == 4 ? -1 : c == 5 ? 0x7FFFFFFF : 0, ha = h0, hb = h0;
            DWORD m = R() % 16 ? R() % 3 : 3 + R() % 3;
            int usehi = R() & 1;
            SetLastError(SENTINEL);
            DWORD va = H.SetFilePointer(a, lo, usehi ? &ha : NULL, m);
            ea = GetLastError(), SetLastError(SENTINEL);
            DWORD vb = SetFilePointer(b, lo, usehi ? &hb : NULL, m);
            eb = GetLastError();
            SAME(va == vb && ha == hb && ea == eb, "call %d: SetFilePointer(%ld, %s%ld, %lu): %lu / %lu, high %ld / %ld, last error %lu / %lu", i, lo, usehi ? "" : "no ", h0,
                 m, va, vb, ha, hb, ea, eb);
        } else if (k < 900) {   // a read at a given offset (the handle is synchronous: allowed, and it moves the position)
            OVERLAPPED oa = {0}, ob = {0};
            DWORD n = 1 + R() % 5000, ga = 0, gb = 0;
            oa.Offset = ob.Offset = R() % (FSIZE + 100);
            SetLastError(SENTINEL);
            BOOL ra = H.ReadFile(a, ba, n, &ga, &oa);
            ea = GetLastError(), SetLastError(SENTINEL);
            BOOL rb = ReadFile(b, bb, n, &gb, &ob);
            eb = GetLastError();
            SAME(ra == rb && ga == gb && ea == eb && !memcmp(ba, bb, ga), "call %d: read at offset %lu: %d / %d, %lu / %lu bytes, last error %lu / %lu", i, oa.Offset, ra,
                 rb, ga, gb, ea, eb);
        } else if (k < 960) {   // the game writes near where the reader is (its buffer holds these bytes)
            LARGE_INTEGER at, zero = {.QuadPart = 0};
            DWORD n = 1 + R() % sizeof junk, done = 0;
            H.SetFilePointerEx(a, zero, &at, FILE_CURRENT);
            at.QuadPart += (LONGLONG)(R() % 70000) - 2000;
            if (at.QuadPart < 0 || at.QuadPart > FSIZE) at.QuadPart = R() % FSIZE;
            for (DWORD j = 0; j < n; j++) junk[j] = (unsigned char)R();
            SetLastError(SENTINEL);
            SAME(H.SetFilePointerEx(w, at, NULL, FILE_BEGIN) && H.WriteFile(w, junk, n, &done, NULL) && done == n && GetLastError() == SENTINEL,
                 "call %d: the write failed or changed the last error (%lu)", i, GetLastError());
            writes++;
        } else if (k < 973) {   // the game cuts or stretches the file
            LARGE_INTEGER at = {.QuadPart = R() % 4 ? FSIZE - 200000 + R() % 400000 : R() % FSIZE};
            SetLastError(SENTINEL);
            SAME(H.SetFilePointerEx(w, at, NULL, FILE_BEGIN) && H.SetEndOfFile(w) && GetLastError() == SENTINEL, "call %d: SetEndOfFile failed (%lu)", i, GetLastError());
            cuts++;
        } else if (k < 976) {   // the game makes the file anew, as its C library's fopen "wb" does
            HANDLE c = H.CreateFileW(g_file, GENERIC_WRITE, 3, NULL, R() & 1 ? CREATE_ALWAYS : TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            DWORD ga = 7, gb = 7, done = 0;
            SAME(c != INVALID_HANDLE_VALUE, "call %d: re-creating the file failed (%lu)", i, GetLastError());
            BOOL oa = H.ReadFile(a, ba, 100, &ga, NULL), ob = ReadFile(b, bb, 100, &gb, NULL);
            SAME(oa == ob && ga == gb && !memcmp(ba, bb, ga), "call %d: after the file was made anew a read gave %lu bytes, Windows %lu", i, ga, gb);
            H.WriteFile(c, g_data, FSIZE, &done, NULL);
            H.CloseHandle(c);
            remakes++;
        } else if (k < 995) {   // where each side is
            LARGE_INTEGER pa, pb, zero = {.QuadPart = 0};
            H.SetFilePointerEx(a, zero, &pa, FILE_CURRENT), SetFilePointerEx(b, zero, &pb, FILE_CURRENT);
            SAME(pa.QuadPart == pb.QuadPart, "call %d: position %lld, Windows %lld", i, pa.QuadPart, pb.QuadPart);
        } else {   // closed and opened again: Windows hands the same handle value out again
            LARGE_INTEGER pa, pb, zero = {.QuadPart = 0};
            H.SetFilePointerEx(a, zero, &pa, FILE_CURRENT);
            SAME(H.CloseHandle(a) && CloseHandle(b), "call %d: close", i);
            a = game_open(g_file, 0), b = plain_open(g_file);
            H.SetFilePointerEx(a, zero, &pa, FILE_CURRENT), SetFilePointerEx(b, zero, &pb, FILE_CURRENT);
            SAME(a != INVALID_HANDLE_VALUE && b != INVALID_HANDLE_VALUE && !pa.QuadPart && !pb.QuadPart, "call %d: a re-opened file is not at its start", i);
            reopens++;
        }
    }
    printf("%d random calls through the game's imports (with %d writes, %d cuts, %d re-creations, %d re-opens of the file underneath): %s\n", rounds, writes, cuts,
           remakes, reopens, bad ? "DIFFERENCES" : "every result, byte, position and last error as plain Windows");
    H.CloseHandle(a), CloseHandle(b), H.CloseHandle(w);
    put(g_file, g_data, FSIZE);
}

// ---- 3. threads. Each has its own part of one file, its own buffered reader and its own writer handle, and knows what
// its part must hold; every other thread's write drops this thread's buffer meanwhile.
enum { THREADS = 8, PART = 256 << 10 };
static volatile LONG g_thread_errors;
static DWORD WINAPI own_part(LPVOID arg) {
    unsigned id = (unsigned)(uintptr_t)arg, s = id * 2654435761u + 1, base = id * PART;
    unsigned char *want = malloc(PART), buf[600];
    for (unsigned i = 0; i < PART; i++) want[i] = (unsigned char)(i * 31 + id);
    HANDLE r = game_open(g_file2, 0), w = H.CreateFileW(g_file2, GENERIC_WRITE, 3, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    unsigned pos = 0;   // the reader's position inside the part
    LARGE_INTEGER to = {.QuadPart = base};
    int errors = r == INVALID_HANDLE_VALUE || w == INVALID_HANDLE_VALUE || !H.SetFilePointerEx(r, to, NULL, FILE_BEGIN);
    for (int i = 0; i < 40000 && !errors; i++) {
        unsigned k = rnd(&s) % 10;
        DWORD n, done = 0;
        if (k < 6) {   // read on
            n = 1 + rnd(&s) % (k < 5 ? 16 : sizeof buf);
            if (pos + n > PART) n = PART - pos;
            errors += !H.ReadFile(r, buf, n, &done, NULL) || done != n || memcmp(buf, want + pos, n);
            pos += n;
        } else if (k < 8) {   // go somewhere else in the part
            pos = rnd(&s) % PART;
            errors += H.SetFilePointer(r, (LONG)(base + pos), NULL, FILE_BEGIN) != base + pos;
        } else if (k < 9) errors += H.SetFilePointer(r, 0, NULL, FILE_CURRENT) != base + pos;
        else {   // write into the part, often just ahead of the reader
            unsigned at = rnd(&s) & 1 ? (pos + rnd(&s) % 2000) % PART : rnd(&s) % PART;
            n = 1 + rnd(&s) % 300;
            if (at + n > PART) n = PART - at;
            for (DWORD j = 0; j < n; j++) want[at + j] = (unsigned char)rnd(&s);
            to.QuadPart = base + at;
            errors += !H.SetFilePointerEx(w, to, NULL, FILE_BEGIN) || !H.WriteFile(w, want + at, n, &done, NULL) || done != n;
        }
    }
    H.CloseHandle(r), H.CloseHandle(w);
    free(want);
    InterlockedExchangeAdd(&g_thread_errors, errors);
    return 0;
}
// One buffered handle read by all threads at once: every read must be a whole piece of the file (the file holds its own
// offsets), and the pieces together the whole file once.
static HANDLE g_shared;
static volatile LONG g_shared_bytes;
static DWORD WINAPI one_handle(LPVOID arg) {
    unsigned s = (unsigned)(uintptr_t)arg * 2654435761u + 1, buf[64];
    for (;;) {
        DWORD n = 4 * (1 + rnd(&s) % 16), got = 0;
        if (!H.ReadFile(g_shared, buf, n, &got, NULL) || (got & 3)) { InterlockedIncrement(&g_thread_errors); break; }
        if (!got) break;
        for (DWORD j = 1; j < got / 4; j++) if (buf[j] != buf[0] + j) { InterlockedIncrement(&g_thread_errors); break; }
        InterlockedExchangeAdd(&g_shared_bytes, (LONG)got);
        if (!(rnd(&s) & 31)) H.SetFilePointer(g_shared, 0, NULL, FILE_CURRENT);
    }
    return 0;
}
static void threads(void) {
    HANDLE t[THREADS];
    unsigned char *all = malloc(THREADS * PART);
    for (unsigned i = 0; i < THREADS * PART; i++) all[i] = (unsigned char)((i % PART) * 31 + i / PART);
    put(g_file2, all, THREADS * PART);
    for (int i = 0; i < THREADS; i++) t[i] = CreateThread(NULL, 0, own_part, (LPVOID)(uintptr_t)i, 0, NULL);
    WaitForMultipleObjects(THREADS, t, TRUE, INFINITE);
    for (int i = 0; i < THREADS; i++) CloseHandle(t[i]);
    CHECK(g_thread_errors == 0, "%ld threads read bytes that were not what they had written, or lost their position", g_thread_errors);

    enum { WORDS = 1 << 20 };
    unsigned *words = malloc(WORDS * 4);
    for (unsigned i = 0; i < WORDS; i++) words[i] = i;
    put(g_file3, words, WORDS * 4);
    g_shared = game_open(g_file3, 0);
    CHECK(g_shared != INVALID_HANDLE_VALUE && buffered(g_shared), "the shared handle is not buffered");
    for (int i = 0; i < THREADS; i++) t[i] = CreateThread(NULL, 0, one_handle, (LPVOID)(uintptr_t)(i + 1), 0, NULL);
    WaitForMultipleObjects(THREADS, t, TRUE, INFINITE);
    for (int i = 0; i < THREADS; i++) CloseHandle(t[i]);
    CHECK(g_thread_errors == 0 && g_shared_bytes == WORDS * 4 && H.SetFilePointer(g_shared, 0, NULL, FILE_CURRENT) == WORDS * 4,
          "8 threads on one handle: %ld broken reads, %ld bytes read of %d, position %lu", g_thread_errors, g_shared_bytes, WORDS * 4,
          H.SetFilePointer(g_shared, 0, NULL, FILE_CURRENT));
    H.CloseHandle(g_shared);
    free(all), free(words);
    printf("8 threads, each with its own part of one file (reads, seeks, writes), then all on one handle: no wrong byte, no lost position\n");
}

static void del_tree(const wchar_t *dir) {
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    _snwprintf(p, MAX_PATH, L"%ls\\*", dir);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) del_tree(p);
            else DeleteFileW(p);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}
static void rm_tree(void) { del_tree(g_root); }
// what earlier runs left in %TEMP% (a broken build that crashed): gone once the process that made it is
static void sweep(const wchar_t *tmp, const wchar_t *prefix) {
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    _snwprintf(p, MAX_PATH, L"%ls%ls*", tmp, prefix);
    HANDLE h = FindFirstFileW(p, &fd), alive;
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if ((alive = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(fd.cFileName + wcslen(prefix))))) {   // (a handle someone still holds keeps a dead one openable)
            int running = WaitForSingleObject(alive, 0) == WAIT_TIMEOUT;
            CloseHandle(alive);
            if (running) continue;
        }
        _snwprintf(p, MAX_PATH, L"%ls%ls", tmp, fd.cFileName);
        del_tree(p);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    uint8_t *s[7] = {site(&S_file_open), site(&S_file_open8), site(&S_file_read), site(&S_file_read32), site(&S_file_seek), site(&S_file_tell), site(&S_file_close)};
    for (int i = 0; i < 7; i++) CHECK(s[i] != NULL || (i == 1 && g_build == 1), "the game's file reader is not the known code (%d)", i);   // the beta opens UTF-8 paths with CreateFileA
    if (t_failed) return t_done("fileio");
    game_open_ = (void *)s[0], game_read = (void *)s[2], game_read32 = (void *)s[3], game_seek = (void *)s[4], game_tell = (void *)s[5], game_close = (void *)s[6];

    // the user folder for this test: %TEMP%\...\The Creative Assembly\Rome2\ (the fix asks the APPDATA variable)
    wchar_t p[MAX_PATH];
    GetTempPathW(MAX_PATH, g_root);
    sweep(g_root, L"enginefix32_fileio_");
    _snwprintf(g_root + wcslen(g_root), 40, L"enginefix32_fileio_%lu", GetCurrentProcessId());
    static const wchar_t *const dirs[4] = {L"", L"\\The Creative Assembly", L"\\The Creative Assembly\\Rome2", L"\\The Creative Assembly\\Rome2\\temp"};
    for (int i = 0; i < 4; i++) _snwprintf(p, MAX_PATH, L"%ls%ls", g_root, dirs[i]), CreateDirectoryW(p, NULL);
    SetEnvironmentVariableW(L"APPDATA", g_root);
    _snwprintf(g_file, MAX_PATH, L"%ls\\The Creative Assembly\\Rome2\\temp\\save.temp", g_root);
    _snwprintf(g_file2, MAX_PATH, L"%ls\\The Creative Assembly\\Rome2\\temp\\parts.temp", g_root);
    _snwprintf(g_file3, MAX_PATH, L"%ls\\The Creative Assembly\\Rome2\\temp\\words.temp", g_root);
    _snwprintf(g_outside, MAX_PATH, L"%ls\\outside.temp", g_root);
    _snwprintf(g_pack, MAX_PATH, L"%ls\\data_rome2.PACK", g_root);
    g_data = malloc(FSIZE);
    for (int i = 0; i < FSIZE; i++) g_data[i] = (unsigned char)R();
    put(g_file, g_data, FSIZE), put(g_outside, g_data, FSIZE), put(g_pack, g_data, FSIZE);

    // every import the fix hooks is in this build, and goes to Windows; with one of them gone none is hooked
    void *before[7], **now = (void **)&H;
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    for (int i = 0; i < 7; i++) {
        before[i] = slot(g_names[i]);
        CHECK(before[i] && before[i] == (void *)GetProcAddress(k32, g_names[i]), "the game's import %s is missing or not Windows' own", g_names[i]);
    }
    for (int gone = 1; gone < 7; gone += 5) {   // the second and the last
        char *name = import_name(g_names[gone]), c = name[0];
        poke(name, "~", 1);
        CHECK(fileio_install() == 0, "installed without %s", g_names[gone]);
        poke(name, &c, 1);
        for (int i = 0; i < 7; i++) CHECK(slot(g_names[i]) == before[i], "without %s: %s stayed hooked", g_names[gone], g_names[i]);
    }
    CHECK(fileio_install() == 1, "fileio_install");
    for (int i = 0; i < 7; i++) {
        now[i] = slot(g_names[i]);
        CHECK(now[i] != before[i] && ours(now[i]), "%s is not hooked", g_names[i]);
    }

    // which opens are buffered: the game's reader in the user folder, and nothing else
    HANDLE h = game_open(g_file, 0);
    CHECK(h != INVALID_HANDLE_VALUE && buffered(h), "the game's reader in the user folder is not buffered");
    H.CloseHandle(h);
    h = game_open(g_outside, 0);
    CHECK(h != INVALID_HANDLE_VALUE && !buffered(h), "a file outside the user folder is buffered");
    H.CloseHandle(h);
    h = game_open(g_file, 1);   // the reader's other way to open: no buffering, asynchronous
    CHECK(h != INVALID_HANDLE_VALUE && !buffered(h), "an asynchronous handle is buffered");
    H.CloseHandle(h);
    static const DWORD other[5][3] = {{GENERIC_READ, 1, 0x08000001}, {GENERIC_READ, 3, 0x08000000}, {GENERIC_READ, 3, 0x80},
                                      {GENERIC_READ | GENERIC_WRITE, 3, 0x08000001}, {FILE_READ_ATTRIBUTES, 7, 0x02000000}};
    for (int i = 0; i < 5; i++) {
        h = H.CreateFileW(g_file, other[i][0], other[i][1], NULL, OPEN_EXISTING, other[i][2], NULL);
        CHECK(h != INVALID_HANDLE_VALUE && !buffered(h), "an open that is not the game's reader's is buffered (%d)", i);
        H.CloseHandle(h);
    }
    SetLastError(SENTINEL);   // a failed open and its error pass through
    CHECK(game_open(L"C:\\no such folder here\\x.temp", 0) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PATH_NOT_FOUND, "a failed open");
    HANDLE many[20];
    int n_buffered = 0, n_right = 0;
    for (int i = 0; i < 20; i++) many[i] = game_open(g_file, 0), n_buffered += buffered(many[i]);
    for (int i = 0; i < 20; i++) {   // the 4 that found no place read as well as the others
        unsigned char b4[4];
        DWORD got = 0;
        n_right += H.SetFilePointer(many[i], 70000 * i, NULL, FILE_BEGIN) == 70000u * i && H.ReadFile(many[i], b4, 4, &got, NULL) && got == 4 && !memcmp(b4, g_data + 70000 * i, 4);
        H.CloseHandle(many[i]);
    }
    CHECK(n_buffered == 16 && n_right == 20, "20 readers open at once: %d buffered (16 expected), %d read right", n_buffered, n_right);
    h = game_open(g_file, 0);
    CHECK(buffered(h), "after 20 readers were closed a new one is not buffered");

    // packs: the reader's unbuffered open of a .pack goes through the cache (a read at an odd place and length works, as
    // without FILE_FLAG_NO_BUFFERING); of any other file it stays unbuffered (Windows refuses that read)
    // (the pack loader's own open, file_open8, takes a UTF-8 path and converts it with the game's allocator, which is not
    // started in a test: it crashes at +0xFF879. It ends in the same CreateFileW with the same arguments.)
    for (int i = 0; i < 3; i++) {
        HANDLE u = i == 0 ? game_open(g_pack, 1) : i == 1 ? game_open(g_outside, 1) : game_open(g_pack, 0);
        static unsigned char odd[64];
        OVERLAPPED ov = {.Offset = 3, .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
        DWORD got = 0;
        BOOL ok = u != INVALID_HANDLE_VALUE && (H.ReadFile(u, odd + 1, 5, &got, i == 2 ? NULL : &ov) || (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(u, &ov, &got, TRUE)));
        DWORD err = GetLastError();
        CHECK(i == 1 ? !ok && err == ERROR_INVALID_PARAMETER : ok && got == 5 && !memcmp(odd + 1, g_data + (i == 2 ? 0 : 3), 5),
              "unbuffered open %d (%ls): read %d, %lu bytes, last error %lu", i, i == 1 ? g_outside : g_pack, ok, got, err);
        CloseHandle(ov.hEvent);
        H.CloseHandle(u);
    }

    // single cases with a known answer
    unsigned char b[300], fresh[100];
    DWORD got = 0, done = 0;
    LONG high = 0;
    SetLastError(SENTINEL);
    CHECK(H.SetFilePointer(h, 5000, NULL, FILE_BEGIN) == 5000 && H.ReadFile(h, b, 4, &got, NULL) && got == 4 && !memcmp(b, g_data + 5000, 4) && GetLastError() == SENTINEL,
          "a small read (last error %lu)", GetLastError());
    // the game writes to ANOTHER file: this one's 64 KB stay (Windows' own position shows whether it was asked again)
    HANDLE w = H.CreateFileW(g_outside, GENERIC_WRITE, 3, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LONGLONG real = real_pos(h);
    CHECK(H.WriteFile(w, b, 4, &done, NULL) && H.ReadFile(h, b, 4, &got, NULL) && got == 4 && !memcmp(b, g_data + 5004, 4) && real_pos(h) == real && real == 5000 + 65536,
          "a write to another file emptied this file's buffer (Windows' position %lld, then %lld)", real, real_pos(h));
    H.CloseHandle(w);
    w = H.CreateFileW(g_file, GENERIC_WRITE, 3, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    memset(fresh, 0xA5, sizeof fresh);
    CHECK(SetFilePointer(w, 5010, NULL, FILE_BEGIN) == 5010 && H.WriteFile(w, fresh, 100, &done, NULL) && done == 100, "write");
    CHECK(H.SetFilePointer(h, 5000, NULL, FILE_BEGIN) == 5000 && H.ReadFile(h, b, 200, &got, NULL) && got == 200 && !memcmp(b, g_data + 5000, 10) &&
              !memcmp(b + 10, fresh, 100) && !memcmp(b + 110, g_data + 5110, 90), "after the game wrote 100 bytes the reader still gets the old ones");
    CHECK(SetFilePointer(w, 5100, NULL, FILE_BEGIN) == 5100 && H.SetEndOfFile(w), "cut");
    CHECK(H.SetFilePointer(h, 5090, NULL, FILE_BEGIN) == 5090 && H.ReadFile(h, b, 200, &got, NULL) && got == 10,
          "after the game cut the file a read near the new end gives %lu bytes, not 10", got);
    H.CloseHandle(w);
    CHECK(H.SetFilePointer(h, 0, NULL, FILE_BEGIN) == 0 && H.ReadFile(h, b, 4, &got, NULL) && got == 4, "read at the start");
    w = H.CreateFileW(g_file, GENERIC_WRITE, 3, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(w != INVALID_HANDLE_VALUE && H.SetFilePointer(h, 0, NULL, FILE_BEGIN) == 0 && H.ReadFile(h, b, 200, &got, NULL) && got == 0,
          "after the game made the file anew a read gives %lu bytes, not 0", got);
    CHECK(H.WriteFile(w, g_data, FSIZE, &done, NULL) && done == FSIZE && H.CloseHandle(w), "rewrite");
    // seeks: the 32-bit caller cannot be told a place past 4 GB; 0xFFFFFFFF as a place is not a failure
    SetLastError(SENTINEL);
    CHECK(H.SetFilePointer(h, -1, &high, FILE_BEGIN) == 0xFFFFFFFF && GetLastError() == NO_ERROR && high == 0, "a seek to 4 GB - 1 (last error %lu)", GetLastError());
    SetLastError(SENTINEL);
    CHECK(H.SetFilePointer(h, 16, NULL, FILE_CURRENT) == INVALID_SET_FILE_POINTER && GetLastError() == ERROR_INVALID_PARAMETER,
          "a seek across 4 GB without the high half (last error %lu)", GetLastError());
    SetLastError(SENTINEL);
    CHECK(H.SetFilePointer(h, 0, NULL, FILE_CURRENT) == 0xFFFFFFFF && GetLastError() == NO_ERROR, "the place after the refused seek (last error %lu)", GetLastError());
    SetLastError(SENTINEL);
    CHECK(H.SetFilePointer(h, -100, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() == ERROR_NEGATIVE_SEEK,
          "a seek below zero (last error %lu)", GetLastError());
    CHECK(H.SetFilePointer(h, -4, NULL, FILE_END) == FSIZE - 4 && H.ReadFile(h, b, 100, &got, NULL) && got == 4 && !memcmp(b, g_data + FSIZE - 4, 4) &&
              H.ReadFile(h, b, 100, &got, NULL) && got == 0, "the file's last 4 bytes, then its end");
    // closed by the game: the handle is Windows' alone again, and using it fails as it does in Windows
    CHECK(H.CloseHandle(h), "close");
    SetLastError(SENTINEL);
    CHECK(!H.ReadFile(h, b, 4, &got, NULL) && GetLastError() == ERROR_INVALID_HANDLE && !H.CloseHandle(h) && GetLastError() == ERROR_INVALID_HANDLE,
          "a closed handle (last error %lu)", GetLastError());
    put(g_file, g_data, FSIZE);

    game_reader(200000, 0);
    if (t_failed) return rm_tree(), t_done("fileio");   // a broken build: no need for the long runs
    game_reader(400000, 1);
    imports(300000);
    threads();
    rm_tree();
    return t_done("fileio");
}
