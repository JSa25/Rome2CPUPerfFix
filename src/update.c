// New versions arrive by themselves, and Steam's Play button opens the Total War Mod Manager: two checks at game start.
// They work on files only: nothing of the game is read or changed, and there is no network.
//
// update_check: Steam keeps the Workshop items up to date, but nobody runs install.bat again. A dinput8.dll in the engine
// fix's item with a higher number after "Rome2CPUPerfFix-version:" than this one replaces it for the next start (a loaded
// DLL can be renamed: this one becomes dinput8.dll.old, deleted at the start after). The upscaling add-on's FrameBridge
// folder is brought up to the version.txt of the Workshop item its install.bat wrote into FrameBridge\source.txt. Never a
// lower version, never a file Steam has not finished, never a folder that was not there. [mod] self_update=0 (the loader
// reads it) stops all of it; update_off.txt is the Mod Manager's alone, as in 2.4.1 (notes/update.md).
//
// launcher_check: when <game>\launcher\launcher.exe is CA's again (a new install of the fix, Steam's "Verify files", a CA
// update), the Mod Manager in the engine fix's item is started with --install to put itself there; it keeps CA's as
// launcher_ca.exe. [mod] launcher=2 (the player chose CA's launcher, in the Mod Manager or by hand) leaves it alone.
#include "base.h"
#include "version.h"
#include <stdio.h>
#include <stdlib.h>

#define STR_(x) #x
#define STR(x) STR_(x)
#define FIX "Rome2CPUPerfFix-version:"
#define MANAGER "AttilaLauncher-version:"            // the Mod Manager's marker (it began as Attila's launcher)
#define WORKSHOP L"workshop\\content\\214950\\"      // 214950: the game
#define FIX_ITEM WORKSHOP L"3826423359\\"            // the engine fix
__attribute__((used)) static const char g_marker[] = FIX STR(MOD_VERSION_NUM);   // what this check (and the Mod Manager) reads in another copy of this DLL

// For the panel's pop-up: 1 a newer version was installed for the next start, 2 the Workshop has one that could not be installed.
int g_update_state;

// <dir>\<name>. Without a dir, or when that is longer than Windows takes, out is empty, which no file is: every step after
// fails as "not there" (and a path made from an empty one is empty again, never "\<name>" on the current drive).
static const wchar_t *path(wchar_t *out, const wchar_t *dir, const wchar_t *name) {
    int n = _snwprintf(out, MAX_PATH, L"%ls\\%ls", dir, name);
    if (!dir[0] || n < 0 || n >= MAX_PATH) out[0] = 0;
    return out;
}
static int there(const wchar_t *file) { return GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES; }

// The game is <Steam library>\steamapps\common\<game>, the Workshop's files are in <Steam library>\steamapps\workshop.
// Only a folder named steamapps counts: two folders up from a game kept elsewhere (C:\Games\Rome2: C:\workshop) can be a
// place every user of the PC may write to, and what these checks find there is loaded into the game or run.
static const wchar_t *workshop(wchar_t *out, const wchar_t *name) {
    wchar_t up[MAX_PATH], steamapps[MAX_PATH], *last = NULL;
    DWORD n = *path(up, g_dir, L"..\\..") ? GetFullPathNameW(up, MAX_PATH, steamapps, &last) : 0;
    out[0] = 0;
    return n && n < MAX_PATH && last && !_wcsicmp(last, L"steamapps") ? path(out, steamapps, name) : out;
}

// The number after `mark` in a program file (0: no such file, not a program, no marker), as every copy of this check and
// the Mod Manager read it: in the file's first 2 MB. *whole, if asked for: 1 when the file is as long as its own section
// table says. A Workshop download Steam has not finished has the marker already, which sits early in the file.
static int version_in(const wchar_t *file, const char *mark, int *whole) {
    enum { HEAD = 2 << 20 };
    int v = 0, all = 0;
    DWORD n = 0;
    LARGE_INTEGER size;
    uint8_t *b = HeapAlloc(GetProcessHeap(), 0, HEAD);
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (b && f != INVALID_HANDLE_VALUE && ReadFile(f, b, HEAD, &n, NULL) && GetFileSizeEx(f, &size) && n >= 0x400 && b[0] == 'M' && b[1] == 'Z') {
        size_t len = strlen(mark);
        for (DWORD i = 0; !v && i + len < n; i++)   // the marker's text without a number is in this DLL too: passed over
            if (b[i] == mark[0] && !memcmp(b + i, mark, len))
                for (DWORD j = i + len; j < n && b[j] >= '0' && b[j] <= '9' && v < 100000; j++) v = v * 10 + (b[j] - '0');
        DWORD pe;
        memcpy(&pe, b + 0x3C, 4);
        if (pe <= n - sizeof(IMAGE_NT_HEADERS32)) {
            const IMAGE_NT_HEADERS32 *nt = (const void *)(b + pe);
            const IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
            ULONGLONG end = 0;
            unsigned i = 0, count = nt->FileHeader.NumberOfSections;
            for (; i < count && (const uint8_t *)(s + i + 1) <= b + n; i++)
                if ((ULONGLONG)s[i].PointerToRawData + s[i].SizeOfRawData > end) end = (ULONGLONG)s[i].PointerToRawData + s[i].SizeOfRawData;
            all = i == count && end && (ULONGLONG)size.QuadPart >= end;
        }
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (b) HeapFree(GetProcessHeap(), 0, b);
    if (whole) *whole = all;
    return v;
}

// 1 when the game folder now holds a newer DLL for the next start. ws: the Workshop copy, copied to dinput8.dll.new and
// checked there (Steam may be writing ws).
static int self_update(const wchar_t *ws) {
    wchar_t self[MAX_PATH], old[MAX_PATH], tmp[MAX_PATH];
    // not this module's own name: Windows gives that as the game imports it ("DINPUT8.dll"), and the update would be saved so
    if (!*path(self, g_dir, L"dinput8.dll") || !*path(old, g_dir, L"dinput8.dll.old") || !*path(tmp, g_dir, L"dinput8.dll.new")) return 0;
    DeleteFileW(old);   // left by the last update; not loaded any more
    // This DLL's number is read from its file as the Workshop copy's is, not taken from MOD_VERSION_NUM: so the two can
    // never disagree with the markers and install the same file again at every start.
    int whole, mine = version_in(self, FIX, NULL), theirs = version_in(ws, FIX, &whole);
    if (theirs <= (mine ? mine : MOD_VERSION_NUM)) return 0;
    if (!whole) {
        say("update: the Workshop has version %d, but its file is not complete yet (Steam still downloading?) - next start", theirs);
        return 0;
    }
    if (!CopyFileW(ws, tmp, FALSE) || version_in(tmp, FIX, &whole) != theirs || !whole)
        say("update: the Workshop has version %d, but copying it failed (error %lu) - run install.bat in the Workshop folder to update", theirs, GetLastError());
    else if (!MoveFileExW(self, old, MOVEFILE_REPLACE_EXISTING))
        say("update: the Workshop has version %d, but this DLL could not be renamed (error %lu) - run install.bat", theirs, GetLastError());
    else if (!MoveFileExW(tmp, self, MOVEFILE_REPLACE_EXISTING)) {
        DWORD e = GetLastError();
        MoveFileExW(old, self, MOVEFILE_REPLACE_EXISTING);   // this one back in its place
        say("update: installing version %d failed (error %lu) - run install.bat", theirs, e);
    } else {
        say("update: installed version %d from the Steam Workshop; it takes effect the next time the game starts", theirs);
        g_update_state = 1;
        return 1;
    }
    DeleteFileW(tmp);
    g_update_state = 2;
    return 0;
}

// The first 63 bytes of <folder>\<name>, as text ("" without the file).
static char *head_of(const wchar_t *folder, const wchar_t *name, char text[64]) {
    wchar_t file[MAX_PATH];
    DWORD n = 0;
    HANDLE f = CreateFileW(path(file, folder, name), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, text, 63, &n, NULL), CloseHandle(f);
    text[n] = 0;
    return text;
}
static int addon_version(const wchar_t *folder) {   // the N of "addon_version=N" in its version.txt; 0 without one
    char text[64];
    const char *v = strstr(head_of(folder, L"version.txt", text), "addon_version=");
    return v ? atoi(v + 14) : 0;
}

// The add-on's Workshop item: install.bat writes "workshop_item=<id>" into FrameBridge\source.txt. Only that item is
// followed: no other Workshop item can put files in the game folder. Digits only, at most 20, ending the line.
static const wchar_t *addon_item(wchar_t *out, const wchar_t *mine) {
    char text[64];
    wchar_t name[80] = WORKSHOP, *o = name + wcslen(name);
    const char *v = strstr(head_of(mine, L"source.txt", text), "workshop_item=");
    int k = 0;
    out[0] = 0;
    if (!v) return out;
    for (v += 14; k < 20 && v[k] >= '0' && v[k] <= '9'; k++) *o++ = (wchar_t)v[k];
    if (!k || (v[k] && !strchr("\r\n \t", v[k]))) return out;
    wcscpy(o, L"\\FrameBridge");
    return workshop(out, name);
}

// Every file of src into dst, folders in it too; version.txt is left for the end. Returns how many could not be copied.
static int copy_folder(const wchar_t *dst, const wchar_t *src, int *copied) {
    wchar_t s[MAX_PATH], d[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(path(s, src, L"*"), &fd);
    if (h == INVALID_HANDLE_VALUE) return 1;
    int failed = 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..") || !_wcsicmp(fd.cFileName, L"version.txt")) continue;
        if (!*path(s, src, fd.cFileName) || !*path(d, dst, fd.cFileName)) failed++;
        else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) CreateDirectoryW(d, NULL), failed += copy_folder(d, s, copied);
        else if (CopyFileW(s, d, FALSE)) ++*copied;
        else failed++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return failed;
}

// Where install.bat was run (the game's FrameBridge folder, with source.txt) and the item's version.txt has a higher
// number, all its files are copied over, version.txt last: an update that failed is tried again at the next start. Files
// only in the game folder (settings.txt, source.txt, the logs) stay.
static void addon_update(void) {
    wchar_t mine_in[MAX_PATH], theirs_in[MAX_PATH], s[MAX_PATH], d[MAX_PATH];
    if (!there(path(mine_in, g_dir, L"FrameBridge")) || !there(addon_item(theirs_in, mine_in))) return;   // not installed: never installed from here
    int mine = addon_version(mine_in), theirs = addon_version(theirs_in);
    if (theirs <= mine) return;
    int copied = 0, failed = copy_folder(mine_in, theirs_in, &copied);
    if (!failed && !CopyFileW(path(s, theirs_in, L"version.txt"), path(d, mine_in, L"version.txt"), FALSE)) failed++;
    if (failed)
        say("update: DLSS add-on version %d from the Steam Workshop: %d file(s) could not be copied into FrameBridge - run the add-on's install.bat", theirs, failed);
    else say("update: DLSS add-on version %d installed from the Steam Workshop (was %d, %d files)", theirs, mine, copied + 1);
}

void update_check(void) {
    wchar_t ws[MAX_PATH];
    // a new DLL first: the add-on's new files may need it, so they follow at the next start, when it runs
    if (!self_update(workshop(ws, FIX_ITEM L"dinput8.dll"))) addon_update();
}

void launcher_check(void) {
    wchar_t ca[MAX_PATH], manager[MAX_PATH], cmd[MAX_PATH * 3];
    if (!in_game_dir(L"Rome2.exe") || ini_int(L"mod", L"launcher", 1) == 2) return;
    if (!there(path(ca, g_dir, L"launcher\\launcher.exe")) || version_in(ca, MANAGER, NULL)) return;   // no launcher here, or the Mod Manager already
    if (!there(workshop(manager, FIX_ITEM L"."))) return;   // installed by hand (Nexus, GitHub): no Workshop copy
    if (!there(workshop(manager, FIX_ITEM L"TotalWarModManager.exe"))) {
        say("launcher: the Workshop copy has no TotalWarModManager.exe (yet)");
        return;
    }
    _snwprintf(cmd, MAX_PATH * 3, L"\"%ls\" --install \"%ls\"", manager, g_dir);
    STARTUPINFOW si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(manager, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi)) {
        say("launcher: could not run Total War Mod Manager's install (error %lu)", GetLastError());
        return;
    }
    DWORD code = 1;
    if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    say(code ? "launcher: putting Total War Mod Manager in CA's launcher's place failed (code %lu); CA's launcher stays"
             : "launcher: Steam's Play button now opens Total War Mod Manager (CA's launcher kept as launcher\\launcher_ca.exe)", code);
}
