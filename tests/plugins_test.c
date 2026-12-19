// plugins.c on a made-up game folder in %TEMP%: plugins\ with two plugins (made in reverse name order, and named so that
// the file system lists them the other way round), a file that is not a DLL, a renamed plugin (b.dll_old) and a folder
// named z.dll. They must load by name, each once, on the calling thread; the bad one is logged with its Windows error;
// the renamed one and the folder are never touched; no plugins folder, or none in it: not a line.
// usage: plugins_test <empire.retail.dll>   (the game file is only mapped: plugins.c uses nothing of it)
#include "t.h"

void plugins_load(void);

// A plugin for this test is a copy of this program, marked as a DLL whose entry point is this function (only Windows
// calls in it: the copy's C library is never started). It appends its file name and its thread to the file PLUGIN_TRACE names.
static BOOL WINAPI plugin_main(HINSTANCE self, DWORD reason, LPVOID reserved) {
    char trace[MAX_PATH], path[MAX_PATH], line[MAX_PATH + 16];
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH || !GetEnvironmentVariableA("PLUGIN_TRACE", trace, MAX_PATH) || !GetModuleFileNameA(self, path, MAX_PATH)) return TRUE;
    const char *name = path;
    for (const char *c = path; *c; c++) if (*c == '\\') name = c + 1;
    HANDLE f = CreateFileA(trace, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
    DWORD w, n = (DWORD)wsprintfA(line, "%s %lu\n", name, GetCurrentThreadId());
    WriteFile(f, line, n, &w, NULL);
    CloseHandle(f);
    return TRUE;
}

static wchar_t g_plugins[MAX_PATH];
static const wchar_t *in(const wchar_t *name) {
    static wchar_t p[MAX_PATH];
    _snwprintf(p, MAX_PATH, L"%ls\\%ls", g_plugins, name);
    return p;
}
static void put(const wchar_t *name, const void *bytes, DWORD n) {
    DWORD w;
    HANDLE f = CreateFileW(in(name), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, bytes, n, &w, NULL) && w == n, "could not write %ls", name);
    CloseHandle(f);
}
static void put_plugin(const wchar_t *name) {
    static uint8_t image[4 << 20];
    wchar_t me[MAX_PATH];
    DWORD n = 0;
    GetModuleFileNameW(NULL, me, MAX_PATH);
    HANDLE f = CreateFileW(me, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(f != INVALID_HANDLE_VALUE && ReadFile(f, image, sizeof image, &n, NULL) && n > 0x400 && n < sizeof image, "could not read this program");
    CloseHandle(f);
    IMAGE_NT_HEADERS32 *nt = (void *)(image + ((IMAGE_DOS_HEADER *)image)->e_lfanew);
    nt->FileHeader.Characteristics |= IMAGE_FILE_DLL;
    nt->OptionalHeader.AddressOfEntryPoint = (DWORD)((uintptr_t)plugin_main - (uintptr_t)GetModuleHandleW(NULL));
    put(name, image, n);
}

// what say() wrote since the last look (shown too)
static const char *logged(void) {
    static char text[8192];
    DWORD n = 0;
    SetFilePointer(g_log, 0, NULL, FILE_BEGIN);
    ReadFile(g_log, text, sizeof text - 1, &n, NULL);
    text[n] = 0;
    SetFilePointer(g_log, 0, NULL, FILE_BEGIN);
    SetEndOfFile(g_log);
    printf("%s", text);
    return text;
}

int main(int argc, char **argv) {
    t_game(argc, argv);
    wchar_t log[MAX_PATH];
    char trace[MAX_PATH], text[1024] = "", want[128];
    GetTempPathW(MAX_PATH, g_dir);
    _snwprintf(g_dir + wcslen(g_dir), 48, L"enginefix32_plugins_test_%lu", GetCurrentProcessId());
    CreateDirectoryW(g_dir, NULL);
    _snwprintf(g_plugins, MAX_PATH, L"%ls\\plugins", g_dir);
    _snwprintf(log, MAX_PATH, L"%ls\\log.txt", g_dir);
    _snprintf(trace, MAX_PATH, "%ls\\trace.txt", g_dir);
    g_log = CreateFileW(log, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    SetEnvironmentVariableA("PLUGIN_TRACE", trace);

    plugins_load();
    CHECK(!logged()[0], "no plugins folder, but something was logged");
    CreateDirectoryW(g_plugins, NULL);
    put(L"readme.txt", "x", 1);
    plugins_load();
    CHECK(!logged()[0], "no DLL in the plugins folder, but something was logged");

    // NTFS lists by the names in capitals ("AB_SECOND" before "A_FIRST": 'B' is below '_'); the load order is the
    // names' order without regard to case, as the old loader sorted them ("a_first" before "ab_second": '_' is below 'b')
    put_plugin(L"ab_second.dll");
    put_plugin(L"a_first.dll");
    put_plugin(L"b.dll_old");
    put(L"bad.dll", "not a DLL", 9);
    CreateDirectoryW(in(L"z.dll"), NULL);
    if (t_failed) return t_done("plugins");
    plugins_load();
    const char *t = logged();
    HANDLE f = CreateFileA(trace, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD n = 0, me = GetCurrentThreadId();
    if (f != INVALID_HANDLE_VALUE) ReadFile(f, text, sizeof text - 1, &n, NULL), CloseHandle(f);
    _snprintf(want, sizeof want, "a_first.dll %lu\nab_second.dll %lu\n", me, me);
    CHECK(!strcmp(text, want), "the plugins that ran, in order, with their thread (this one is %lu):\n%s", me, text);
    const char *a = strstr(t, "plugin loaded: plugins\\a_first.dll\r\n"), *b = strstr(t, "plugin loaded: plugins\\ab_second.dll\r\n");
    CHECK(a && b && a < b, "the two 'plugin loaded' lines, in name order");
    CHECK(strstr(t, "plugin NOT loaded: plugins\\bad.dll (Windows error 193)\r\n") != NULL, "the line for the file that is not a DLL");
    CHECK(strstr(t, "plugins: 2 of 3 loaded (rome2fix.ini [mod] plugins=0 switches them off)\r\n") != NULL, "the summary line");
    CHECK(!strstr(t, "dll_old") && !strstr(t, "z.dll"), "the renamed plugin or the folder was touched");
    CHECK(GetModuleHandleW(in(L"a_first.dll")) && GetModuleHandleW(in(L"ab_second.dll")) && !GetModuleHandleW(in(L"b.dll_old")), "which plugins are in memory");

    static const wchar_t *const made[] = {L"a_first.dll", L"ab_second.dll", L"b.dll_old", L"bad.dll", L"readme.txt"};
    for (int i = 0; i < 5; i++) {
        HMODULE m = GetModuleHandleW(in(made[i]));
        if (m) FreeLibrary(m);
        DeleteFileW(in(made[i]));
    }
    RemoveDirectoryW(in(L"z.dll"));
    RemoveDirectoryW(g_plugins);
    DeleteFileA(trace);
    CloseHandle(g_log);
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    CHECK(RemoveDirectoryW(g_dir), "the test folder is not empty at the end");
    return t_done("plugins");
}
