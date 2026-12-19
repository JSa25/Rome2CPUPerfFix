// update.c on made-up Steam libraries in %TEMP%: each scene is a fresh folder tree (a game folder, the engine fix's and
// the add-on's Workshop items, with stand-in files), one game start (update_check, then launcher_check, with the game's
// dinput8.dll held open as Windows holds a loaded DLL), and then the log lines, the whole tree and g_update_state must be
// exactly the ones written here. The Mod Manager's stand-in is this program itself, started with --install.
// The scenes' last column says where Rome II 2.4.1 (src/update.c, src/launcher_hook.c) did otherwise, and why.
// usage: update_test <empire.retail.dll>   (the game file is only mapped: update.c uses nothing of it)
#include "t.h"
#include "version.h"
#include <stdlib.h>

extern int g_update_state;
void update_check(void);
void launcher_check(void);

// Windows takes a program with "update" in its name for an installer and wants administrator rights to start it, unless
// the program says how it wants to be run: this is that statement (a manifest resource, "as invoker").
__asm__(".section .rsrc,\"dr\"\n"
        "0: .long 0, 0, 0\n .short 0, 1\n .long 24, 0x80000000 + 1f - 0b\n"   // type 24: a manifest
        "1: .long 0, 0, 0\n .short 0, 1\n .long 1, 0x80000000 + 2f - 0b\n"    // name 1: the program's own
        "2: .long 0, 0, 0\n .short 0, 1\n .long 0x409, 3f - 0b\n"
        "3: .rva t_manifest\n .long 4f - t_manifest, 0, 0\n"
        "t_manifest: .ascii \"<assembly xmlns='urn:schemas-microsoft-com:asm.v1' manifestVersion='1.0'><trustInfo xmlns='urn:schemas-microsoft-com:asm.v3'>"
        "<security><requestedPrivileges><requestedExecutionLevel level='asInvoker' uiAccess='false'/></requestedPrivileges></security></trustInfo></assembly>\"\n"
        "4: .text\n");

#define STR_(x) #x
#define STR(x) STR_(x)
#define NUM STR(MOD_VERSION_NUM)
#define ADDON_ID "3830000001"   // the add-on's item: any id, as install.bat writes it into FrameBridge\source.txt
static const char FIX[] = "Rome2CPUPerfFix-version:", MANAGER[] = "AttilaLauncher-version:";
__attribute__((used)) static const char g_standin_marker[] = "AttilaLauncher-version:102";   // this program is the Mod Manager's stand-in

// A scene's files: "name=kind | name=kind ...". Names: G/ the game folder, W/ the engine fix's Workshop item, A/ the
// add-on's FrameBridge folder in its item, R/ the tree's root. Kinds: dir (an empty folder); dll:N (a program file with
// the fix's marker N, 0: without one); cut:N (the same, but its section table says it is 64 KB longer: a download Steam
// has not finished); locked:N (dll:N that cannot be renamed); mm:N (a program with the Mod Manager's marker); me (a copy of
// this program); txt:... (that text; # in it stands for the fix's marker, so that this program's own file has it once only).
struct scene {
    const char *what, *files, *log, *after;   // after NULL: the tree as made
    int state, elsewhere;                     // g_update_state; 1: the folders are not named steamapps
    const char *old;                          // NULL: 2.4.1 did the same; else what it did, and why that changed
};
#define INSTALLED(n) "update: installed version " n " from the Steam Workshop; it takes effect the next time the game starts"
#define SRC "G/FrameBridge/source.txt=txt:workshop_item=" ADDON_ID "\r\n"
#define ADDON(n, helper) "A/helper64.exe=txt:" helper " | A/licenses/a.txt=txt:license | A/version.txt=txt:addon_version=" n "\r\n"
#define MINE(n, helper) "G/FrameBridge/helper64.exe=txt:" helper " | G/FrameBridge/settings.txt=txt:my settings | " SRC " | G/FrameBridge/version.txt=txt:addon_version=" n "\r\n"
#define CA "G/Rome2.exe=dll:0 | G/launcher/launcher.exe=dll:0"
#define RAN "G/standin.txt=txt:\"R\\steamapps\\workshop\\content\\214950\\3826423359\\TotalWarModManager.exe\" --install \"R\\steamapps\\common\\Total War Rome II\"" \
            " in R\\steamapps\\common\\Total War Rome II"
#define PLAY_OPENS "launcher: Steam's Play button now opens Total War Mod Manager (CA's launcher kept as launcher\\launcher_ca.exe)"
static const struct scene scenes[] = {
    // ---- this DLL
    {"not subscribed on the Workshop", "G/dinput8.dll=dll:4", "", NULL, 0, 0, NULL},
    {"the same version", "G/dinput8.dll=dll:4 | W/dinput8.dll=dll:4", "", NULL, 0, 0, NULL},
    {"an older version: never a step back", "G/dinput8.dll=dll:4 | W/dinput8.dll=dll:3", "", NULL, 0, 0, NULL},
    {"a program without the marker", "G/dinput8.dll=dll:4 | W/dinput8.dll=dll:0", "", NULL, 0, 0, NULL},
    {"the marker in a file that is no program", "G/dinput8.dll=dll:4 | W/dinput8.dll=txt:#9 but not a PE file", "", NULL, 0, 0, NULL},
    {"newer, but Steam has not finished the file", "G/dinput8.dll=dll:4 | W/dinput8.dll=cut:5",
     "update: the Workshop has version 5, but its file is not complete yet (Steam still downloading?) - next start", NULL, 0, 0, NULL},
    {"newer: in place for the next start while this one is loaded, and saved in small letters", "G/DINPUT8.dll=dll:4 | W/dinput8.dll=dll:5", INSTALLED("5"),
     "G/dinput8.dll=dll:5 | G/dinput8.dll.old=dll:4 | W/dinput8.dll=dll:5", 1, 0, NULL},
    {"the start after: the old copy goes", "G/dinput8.dll=dll:5 | G/dinput8.dll.old=dll:4 | W/dinput8.dll=dll:5", "", "G/dinput8.dll=dll:5 | W/dinput8.dll=dll:5", 0, 0, NULL},
    {"this DLL's file has no marker: the build's number stands in", "G/dinput8.dll=dll:0 | W/dinput8.dll=dll:" NUM, "", NULL, 0, 0, NULL},
    {"... and a higher one is taken", "G/dinput8.dll=dll:0 | W/dinput8.dll=dll:99999", INSTALLED("99999"),
     "G/dinput8.dll=dll:99999 | G/dinput8.dll.old=dll:0 | W/dinput8.dll=dll:99999", 1, 0, NULL},
    {"a real program file (this one) as the Workshop copy: the build's own marker is found in it", "G/dinput8.dll=dll:4 | W/dinput8.dll=me", INSTALLED(NUM),
     "G/dinput8.dll=me | G/dinput8.dll.old=dll:4 | W/dinput8.dll=me", 1, 0, NULL},
    {"the copy cannot be written", "G/dinput8.dll=dll:4 | G/dinput8.dll.new=dir | W/dinput8.dll=dll:5",
     "update: the Workshop has version 5, but copying it failed (error 5) - run install.bat in the Workshop folder to update", NULL, 2, 0, NULL},
    {"this DLL cannot be renamed", "G/dinput8.dll=locked:4 | W/dinput8.dll=dll:5",
     "update: the Workshop has version 5, but this DLL could not be renamed (error 32) - run install.bat", NULL, 2, 0, NULL},
    {"update_off.txt is the Mod Manager's: this DLL updates itself as 2.4.1 did", "G/update_off.txt=txt: | G/dinput8.dll=dll:4 | W/dinput8.dll=dll:5", INSTALLED("5"),
     "G/update_off.txt=txt: | G/dinput8.dll=dll:5 | G/dinput8.dll.old=dll:4 | W/dinput8.dll=dll:5", 1, 0, NULL},
    {"a game that is not in a Steam library: what lies two folders up is not the Workshop",
     CA " | G/dinput8.dll=dll:4 | W/dinput8.dll=dll:9 | W/TotalWarModManager.exe=me | " MINE("1", "helper v0") " | " ADDON("2", "helper v1"), "", NULL, 0, 1,
     "it took all of it: two folders up from a game kept in C:\\Games\\Rome2 is C:\\workshop, where every user of the PC may put files"},
    // ---- the add-on
    {"the add-on is not installed: it stays so", ADDON("2", "helper v1"), "", NULL, 0, 0, NULL},
    {"installed without source.txt: no item to follow", "G/FrameBridge/helper64.exe=txt:helper v0 | G/FrameBridge/version.txt=txt:addon_version=1\r\n | " ADDON("2", "helper v1"),
     "", NULL, 0, 0, NULL},
    {"installed before version.txt existed: every file, the player's own kept",
     "G/FrameBridge/helper64.exe=txt:helper v0 | G/FrameBridge/settings.txt=txt:my settings | " SRC " | " ADDON("2", "helper v1"),
     "update: DLSS add-on version 2 installed from the Steam Workshop (was 0, 3 files)", "G/FrameBridge/licenses/a.txt=txt:license | " MINE("2", "helper v1") " | " ADDON("2", "helper v1"),
     0, 0, NULL},
    {"the same add-on version: nothing is copied", MINE("2", "my test helper") " | " ADDON("2", "helper v1"), "", NULL, 0, 0, NULL},
    {"a newer add-on installed: it stays", MINE("5", "my test helper") " | " ADDON("3", "helper v3"), "", NULL, 0, 0, NULL},
    {"an older add-on installed: replaced", MINE("2", "helper v1") " | " ADDON("3", "helper v3"), "update: DLSS add-on version 3 installed from the Steam Workshop (was 2, 3 files)",
     "G/FrameBridge/licenses/a.txt=txt:license | " MINE("3", "helper v3") " | " ADDON("3", "helper v3"), 0, 0, NULL},
    {"source.txt names an item that is not there (unsubscribed)",
     "G/FrameBridge/helper64.exe=txt:helper v1 | G/FrameBridge/source.txt=txt:workshop_item=3830000002\r\n | G/FrameBridge/version.txt=txt:addon_version=2\r\n | " ADDON("3", "helper v3"),
     "", NULL, 0, 0, NULL},
    {"source.txt's id is not digits only", "G/FrameBridge/source.txt=txt:workshop_item=" ADDON_ID "\\..\\x\r\n | " ADDON("3", "helper v3"), "", NULL, 0, 0, NULL},
    {"source.txt's id is longer than 20 digits (2.4.1's limit), even with an item of that name",
     "G/FrameBridge/source.txt=txt:workshop_item=123456789012345678901 | R/steamapps/workshop/content/214950/123456789012345678901/FrameBridge/version.txt=txt:addon_version=3\r\n",
     "", NULL, 0, 0, NULL},
    {"source.txt's id with nothing after it", "G/FrameBridge/source.txt=txt:workshop_item=" ADDON_ID " | " ADDON("3", "helper v3"),
     "update: DLSS add-on version 3 installed from the Steam Workshop (was 0, 3 files)",
     "G/FrameBridge/source.txt=txt:workshop_item=" ADDON_ID " | G/FrameBridge/helper64.exe=txt:helper v3 | G/FrameBridge/licenses/a.txt=txt:license | "
     "G/FrameBridge/version.txt=txt:addon_version=3\r\n | " ADDON("3", "helper v3"), 0, 0, NULL},
    {"an add-on item without version.txt (the packages before it had none)", MINE("3", "helper v3") " | A/helper64.exe=txt:helper v1", "", NULL, 0, 0, NULL},
    {"a file of the add-on cannot be written: version.txt stays, so the next start tries again",
     "G/FrameBridge/helper64.exe=dir | " SRC " | G/FrameBridge/version.txt=txt:addon_version=1\r\n | " ADDON("2", "helper v1"),
     "update: DLSS add-on version 2 from the Steam Workshop: 1 file(s) could not be copied into FrameBridge - run the add-on's install.bat",
     "G/FrameBridge/helper64.exe=dir | G/FrameBridge/licenses/a.txt=txt:license | " SRC " | G/FrameBridge/version.txt=txt:addon_version=1\r\n | " ADDON("2", "helper v1"), 0, 0, NULL},
    {"a new DLL and a new add-on: the DLL now, the add-on at the next start (its files may need the new DLL)",
     "G/dinput8.dll=dll:4 | W/dinput8.dll=dll:5 | " MINE("1", "helper v0") " | " ADDON("2", "helper v1"), INSTALLED("5"),
     "G/dinput8.dll=dll:5 | G/dinput8.dll.old=dll:4 | W/dinput8.dll=dll:5 | " MINE("1", "helper v0") " | " ADDON("2", "helper v1"), 1, 0, NULL},
    // ---- Steam's Play button
    {"CA's launcher is in its place: the Mod Manager is started to put itself there", CA " | W/TotalWarModManager.exe=me", PLAY_OPENS,
     "G/Rome2.exe=dll:0 | G/launcher/launcher.exe=me | G/launcher/launcher_ca.exe=dll:0 | " RAN " | W/TotalWarModManager.exe=me", 0, 0, NULL},
    {"the Mod Manager is in its place", "G/Rome2.exe=dll:0 | G/launcher/launcher.exe=mm:102 | W/TotalWarModManager.exe=me", "", NULL, 0, 0, NULL},
    {"launcher=2: the player chose CA's launcher", "G/rome2fix.ini=txt:[mod]\r\ncrash_logging=1\r\nlauncher=2\r\nself_update=1\r\n | " CA " | W/TotalWarModManager.exe=me", "", NULL, 0, 0,
     NULL},
    {"launcher=1", "G/rome2fix.ini=txt:[mod]\r\nlauncher=1\r\n | " CA " | W/TotalWarModManager.exe=me", PLAY_OPENS,
     "G/rome2fix.ini=txt:[mod]\r\nlauncher=1\r\n | G/Rome2.exe=dll:0 | G/launcher/launcher.exe=me | G/launcher/launcher_ca.exe=dll:0 | " RAN " | W/TotalWarModManager.exe=me", 0, 0, NULL},
    {"installed by hand (Nexus, GitHub): no Workshop item", CA, "", NULL, 0, 0, NULL},
    {"a Workshop item without the Mod Manager", CA " | W/dinput8.dll=dll:4 | G/dinput8.dll=dll:4", "launcher: the Workshop copy has no TotalWarModManager.exe (yet)", NULL, 0, 0, NULL},
    {"the Mod Manager's install fails", CA " | G/standin_fail.txt=txt: | W/TotalWarModManager.exe=me",
     "launcher: putting Total War Mod Manager in CA's launcher's place failed (code 1); CA's launcher stays", CA " | G/standin_fail.txt=txt: | " RAN " | W/TotalWarModManager.exe=me", 0, 0, NULL},
    {"the Mod Manager cannot be started (a folder of its name)", CA " | W/TotalWarModManager.exe/x=txt:", "launcher: could not run Total War Mod Manager's install (error 5)", NULL, 0, 0, NULL},
    {"a game without a launcher folder", "G/Rome2.exe=dll:0 | W/TotalWarModManager.exe=me", "", NULL, 0, 0, NULL},
    {"update_off.txt does not stop the launcher check", "G/update_off.txt=txt: | " CA " | W/TotalWarModManager.exe=me", PLAY_OPENS,
     "G/update_off.txt=txt: | G/Rome2.exe=dll:0 | G/launcher/launcher.exe=me | G/launcher/launcher_ca.exe=dll:0 | " RAN " | W/TotalWarModManager.exe=me", 0, 0, NULL},
    {"no Rome2.exe beside the DLL: nothing is started", "G/launcher/launcher.exe=dll:0 | W/TotalWarModManager.exe=me", "", NULL, 0, 0, NULL},
    {"a launcher.exe that is no program, with the Mod Manager's marker in it", "G/Rome2.exe=dll:0 | G/launcher/launcher.exe=txt:AttilaLauncher-version:102 | W/TotalWarModManager.exe=me",
     PLAY_OPENS, "G/Rome2.exe=dll:0 | G/launcher/launcher.exe=me | G/launcher/launcher_ca.exe=txt:AttilaLauncher-version:102 | " RAN " | W/TotalWarModManager.exe=me", 0, 0,
     "it took any file with the marker's text for the Mod Manager; the Mod Manager itself only takes a program file, and both must agree on which file is which"},
};

static wchar_t g_root[MAX_PATH], g_me[MAX_PATH];
static const wchar_t *g_lib;
static uint8_t g_me_bytes[4 << 20], g_file[4 << 20];
static DWORD g_me_size;
static HANDLE g_locked = INVALID_HANDLE_VALUE;

static const wchar_t *full(const char *name) {
    static const wchar_t *const at[4] = {L"\\%ls\\common\\Total War Rome II", L"\\%ls\\workshop\\content\\214950\\3826423359",
                                         L"\\%ls\\workshop\\content\\214950\\" ADDON_ID "\\FrameBridge", L""};
    static wchar_t out[8][MAX_PATH];
    static unsigned turn;
    static const char letters[] = "GWAR";
    wchar_t *p = out[turn++ & 7], *end = p + wcslen(wcscpy(p, g_root));
    end += _snwprintf(end, 80, at[strchr(letters, name[0]) - letters], g_lib);
    for (const char *c = name + 1; *c; c++) *end++ = *c == '/' ? L'\\' : (wchar_t)*c;
    *end = 0;
    return p;
}
static DWORD read_file(const wchar_t *p, uint8_t *to, DWORD size) {
    DWORD n = 0;
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, to, size, &n, NULL), CloseHandle(f);
    return n;
}
static void write_file(const wchar_t *p, const void *bytes, DWORD n) {
    DWORD w = 0;
    HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, bytes, n, &w, NULL) && w == n, "could not write %ls", p);
    CloseHandle(f);
}
static char *with_marker(const char *text) {   // # -> the fix's marker
    static char out[8192];
    char *o = out;
    for (; *text; text++) o += *text == '#' ? (int)strlen(strcpy(o, FIX)) : (*o = *text, 1);
    *o = 0;
    return out;
}
static void make_one(char *item) {
    char *kind = strchr(item, '=');
    *kind++ = 0;
    const wchar_t *p = full(item);
    for (wchar_t *c = (wchar_t *)p + wcslen(g_root) + 1; *c; c++)   // the folders above it
        if (*c == L'\\') *c = 0, CreateDirectoryW(p, NULL), *c = L'\\';
    if (!strcmp(kind, "dir")) CreateDirectoryW(p, NULL);
    else if (!strcmp(kind, "me")) CHECK(CopyFileW(g_me, p, FALSE), "could not copy this program to %ls", p);
    else if (!strncmp(kind, "txt:", 4)) write_file(p, with_marker(kind + 4), (DWORD)strlen(with_marker(kind + 4)));
    else {
        char b[0x440] = {'M', 'Z'};
        int v = atoi(strchr(kind, ':') + 1);
        IMAGE_NT_HEADERS32 *nt = (void *)(b + 0x80);
        *(DWORD *)(b + 0x3C) = 0x80;
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->FileHeader.NumberOfSections = 1;
        nt->FileHeader.SizeOfOptionalHeader = sizeof nt->OptionalHeader;
        IMAGE_FIRST_SECTION(nt)->PointerToRawData = 0x200;
        IMAGE_FIRST_SECTION(nt)->SizeOfRawData = kind[0] == 'c' ? 0x10000 : 0x200;
        write_file(p, b, 0x400 + (v ? (DWORD)_snprintf(b + 0x400, 0x40, "%s%d", kind[0] == 'm' ? MANAGER : FIX, v) : 0));
        if (kind[0] == 'l') g_locked = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    }
}

// a list "a | b | c": each item handed to f, or the items in order of their text
static int by_text(const void *a, const void *b) { return strcmp(a, b); }
static char g_items[64][1024];
static int split(const char *list) {
    int n = 0;
    for (const char *s = list, *e; *s; s = *e ? e + 3 : e) {
        e = strstr(s, " | ") ? strstr(s, " | ") : s + strlen(s);
        _snprintf(g_items[n++], sizeof g_items[0], "%.*s", (int)(e - s), s);
    }
    return n;
}
static const char *sorted(const char *list) {
    static char out[2][16384];
    static unsigned turn;
    char *o = out[turn++ & 1];
    int n = split(list);
    qsort(g_items, (size_t)n, sizeof g_items[0], by_text);
    o[0] = 0;
    for (int i = 0; i < n; i++) strcat(strcat(o, i ? " | " : ""), g_items[i]);
    return o;
}

// The tree as it is, in the scenes' own words.
static void walk(const wchar_t *dir, const char *shown, char *out) {
    wchar_t p[MAX_PATH];
    char name[600], root[MAX_PATH];
    WIN32_FIND_DATAW fd;
    int found = 0;
    _snwprintf(p, MAX_PATH, L"%ls\\*", dir);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        found = 1;
        _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
        _snprintf(name, sizeof name, "%s/%ls", shown, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { walk(p, name, out); continue; }
        DWORD n = read_file(p, g_file, sizeof g_file - 1);
        g_file[n] = 0;
        out += strlen(out);
        out += sprintf(out, "%s%s=", out[-1] ? " | " : "", name);
        if (n == g_me_size && !memcmp(g_file, g_me_bytes, n)) strcpy(out, "me");
        else if (n >= 0x400 && g_file[0] == 'M') {
            int mm = !memcmp(g_file + 0x400, MANAGER, sizeof MANAGER - 1);
            sprintf(out, "%s:%d", mm ? "mm" : IMAGE_FIRST_SECTION((IMAGE_NT_HEADERS32 *)(g_file + 0x80))->SizeOfRawData > 0x200 ? "cut" : "dll",
                    n > 0x400 ? atoi((char *)g_file + 0x400 + (mm ? sizeof MANAGER : sizeof FIX) - 1) : 0);
        } else {   // the text, with the tree's root as R
            WideCharToMultiByte(CP_UTF8, 0, g_root, -1, root, MAX_PATH, NULL, NULL);
            strcpy(out, "txt:");
            for (char *c = (char *)g_file; *c;) {
                if (!strncmp(c, root, strlen(root))) strcat(out, "R"), c += strlen(root);
                else strncat(out, c++, 1);
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (!found) sprintf(out + strlen(out), "%s%s=dir", out[strlen(out) - 1] ? " | " : "", shown);
}
static const char *tree(void) {
    static char out[16384], named[16384];
    static const char *const at[3][2] = {
        {"R/%ls/common/Total War Rome II", "G"}, {"R/%ls/workshop/content/214950/3826423359", "W"}, {"R/%ls/workshop/content/214950/" ADDON_ID "/FrameBridge", "A"}};
    memset(out, 0, sizeof out);
    walk(g_root, "R", out + 1);
    char *o = named;
    for (const char *c = out + 1; *c;) {   // the three folders by their letters
        char long_name[128];
        int i = 0;
        for (; i < 3; i++) {
            _snprintf(long_name, sizeof long_name, at[i][0], g_lib);
            if (!strncmp(c, long_name, strlen(long_name)) && (c == out + 1 || c[-1] == ' ')) break;
        }
        if (i < 3) *o++ = at[i][1][0], c += strlen(long_name);
        else *o++ = *c++;
    }
    *o = 0;
    return sorted(named);
}
static void wipe(const wchar_t *dir) {
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    _snwprintf(p, MAX_PATH, L"%ls\\*", dir);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) wipe(p), RemoveDirectoryW(p);
        else DeleteFileW(p);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// what say() wrote since the last look, without the times
static const char *logged(void) {
    static char text[8192], lines[8192];
    DWORD n = 0;
    SetFilePointer(g_log, 0, NULL, FILE_BEGIN);
    ReadFile(g_log, text, sizeof text - 1, &n, NULL);
    text[n] = 0;
    SetFilePointer(g_log, 0, NULL, FILE_BEGIN);
    SetEndOfFile(g_log);
    char *o = lines;
    for (char *line = text, *end; (end = strstr(line, "\r\n")) != NULL; line = end + 2)   // "[hh:mm:ss.mmm] text"
        o += sprintf(o, "%s%.*s", o > lines ? "\n" : "", (int)(end - line) - 15, line + 15);
    *o = 0;
    return lines;
}

// One game start in the scene's tree.
static void play(const struct scene *s, char *log, char *after) {
    wipe(g_root);
    g_lib = s->elsewhere ? L"elsewhere" : L"steamapps";
    for (int i = 0, n = split(s->files); i < n; i++) make_one(g_items[i]);
    wcscpy(g_dir, full("G"));
    CreateDirectoryW(g_dir, NULL);
    HANDLE held = CreateFileW(full("G/dinput8.dll"), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    g_update_state = 0;
    update_check();
    launcher_check();
    CloseHandle(held);
    CloseHandle(g_locked);
    g_locked = INVALID_HANDLE_VALUE;
    strcpy(log, logged());
    strcpy(after, tree());
}
static const char *expected_tree(const struct scene *s) {
    static char text[16384];
    char *o = text;
    for (const char *c = with_marker(s->after ? s->after : s->files); *c;)   // a locked file is a dll afterwards
        if (!strncmp(c, "=locked:", 8)) o += sprintf(o, "=dll:"), c += 8;
        else *o++ = *c++;
    *o = 0;
    return sorted(text);
}

// As the Mod Manager is started: "<this program in the Workshop item>" --install "<game folder>", in the game folder.
// It notes how it was started, and (unless standin_fail.txt is there) does what the Mod Manager does.
static int stand_in(void) {
    wchar_t cwd[MAX_PATH], me[MAX_PATH];
    char text[2048];
    GetCurrentDirectoryW(MAX_PATH, cwd);
    GetModuleFileNameW(NULL, me, MAX_PATH);
    write_file(L"standin.txt", text, (DWORD)_snprintf(text, sizeof text, "%ls in %ls", GetCommandLineW(), cwd));
    if (GetFileAttributesW(L"standin_fail.txt") != INVALID_FILE_ATTRIBUTES) return 1;
    return MoveFileExW(L"launcher\\launcher.exe", L"launcher\\launcher_ca.exe", MOVEFILE_REPLACE_EXISTING) && CopyFileW(me, L"launcher\\launcher.exe", FALSE) ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--install")) return stand_in();
    t_game(argc, argv);
    GetModuleFileNameW(NULL, g_me, MAX_PATH);
    g_me_size = read_file(g_me, g_me_bytes, sizeof g_me_bytes);
    GetTempPathW(MAX_PATH, g_root);
    _snwprintf(g_root + wcslen(g_root), 48, L"enginefix32_update_test_%lu", GetCurrentProcessId());
    CreateDirectoryW(g_root, NULL);
    wchar_t logfile[MAX_PATH];
    GetTempPathW(MAX_PATH, logfile);
    _snwprintf(logfile + wcslen(logfile), 48, L"enginefix32_update_test_%lu.log", GetCurrentProcessId());
    g_log = CreateFileW(logfile, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);

    static char log[8192], after[16384];
    for (unsigned i = 0; i < sizeof scenes / sizeof *scenes; i++) {
        const struct scene *s = &scenes[i];
        play(s, log, after);
        CHECK(!strcmp(log, s->log), "%s:\n  logged:   %s\n  expected: %s", s->what, log, s->log);
        CHECK(!strcmp(after, expected_tree(s)), "%s:\n  the tree: %s\n  expected: %s", s->what, after, expected_tree(s));
        CHECK(g_update_state == s->state, "%s: g_update_state %d, expected %d", s->what, g_update_state, s->state);
    }
    wipe(g_root);
    CloseHandle(g_log);
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    CHECK(RemoveDirectoryW(g_root), "the test's folder could not be removed");
    printf("%u scenes\n", (unsigned)(sizeof scenes / sizeof *scenes));
    return t_done("update");
}
