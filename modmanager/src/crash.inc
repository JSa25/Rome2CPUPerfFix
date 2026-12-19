// ---- Crash log and the quick-end question (players' Mod Manager closed by itself about a second after it started, and
// launcher.log showed nothing).
//   What each thread is doing: g_step (main thread, plus the window message), g_step_steam, g_step_files (with the picture
//   or pack it reads: g_step_path), set along the way. A crash writes one "CRASH ..." line to launcher.log: the exception,
//   where (module+offset), those steps, Windows' version, and this exe's return addresses on the crashing thread's stack
//   (offsets into this exe; tests/crash_where.py turns them into functions and lines with the build's _syms twin).
//   Two catchers: Windows' unhandled-exception filter (taken back after Steam's overlay loads, which sets its own), and a
//   vectored handler for faults in this exe's own code (Windows can swallow those in window callbacks of a 32-bit program).
//   Quick ends: TotalWarModManager\start_check.txt counts the starts in a row that ended by themselves (no close, no Play)
//   in their first 10 seconds; after 2, the next start asks whether to go back to CA's launcher.
static DWORD g_main_tid;
static char g_winver[48] = "?";
static volatile LONG g_crash_written;
static LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter;

static void winver_read(void) {   // Windows' real version (GetVersionEx answers for the manifest)
    OSVERSIONINFOW vi = {sizeof vi};
    LONG (WINAPI *get)(OSVERSIONINFOW *) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (get && !get(&vi)) snprintf(g_winver, sizeof g_winver, "%lu.%lu.%lu", vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber);
}
static HMODULE module_of(const void *a) {
    HMODULE m = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, a, &m);
    return m;
}
static void crash_write(EXCEPTION_POINTERS *e, const char *kind) {
    if (InterlockedExchange(&g_crash_written, 1) || !g_log_w[0]) return;
    static char line[3072];
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    DWORD t = GetCurrentThreadId();
    const char *who = t == g_main_tid ? "main thread" : g_steam_thread && t == GetThreadId(g_steam_thread) ? "Steam thread" :
                      g_io.thread && t == GetThreadId(g_io.thread) ? "file thread" : "another thread";
    SYSTEMTIME st;
    HMODULE m = module_of(r->ExceptionAddress), me = GetModuleHandleW(NULL);
    char path[MAX_PATH] = "?";
    if (m) GetModuleFileNameA(m, path, sizeof path);
    GetLocalTime(&st);
    int n = snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u CRASH (%s): exception 0x%08lX at %s+0x%lx", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, kind,
                     r->ExceptionCode, strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path, (unsigned long)((const char *)r->ExceptionAddress - (const char *)m));
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        n += snprintf(line + n, sizeof line - n, " (%s 0x%08lX)", r->ExceptionInformation[0] == 1 ? "writing" : r->ExceptionInformation[0] == 8 ? "running" : "reading", (unsigned long)r->ExceptionInformation[1]);
    n += snprintf(line + n, sizeof line - n, " in the %s; main thread: %s (window message 0x%04X); Steam thread: %s; file thread: %s%s%s; Windows %s; " TITLE " " STR(LAUNCHER_VERSION) "; stack:",
                  who, g_step, g_step_msg, g_step_steam, g_step_files, g_step_path[0] ? " " : "", g_step_path, g_winver);
    // values on the crashing thread's stack that point into this exe's code (return addresses: the calls that led here,
    // nearest first; the image also holds the big tables, so only the code section counts)
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)((const char *)me + ((const IMAGE_DOS_HEADER *)me)->e_lfanew);
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    DWORD base = (DWORD)(uintptr_t)me, lo = 0, hi = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections && !hi; i++)
        if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) { lo = base + sec[i].VirtualAddress; hi = lo + sec[i].Misc.VirtualSize; }
    const DWORD *sp = (const DWORD *)(uintptr_t)e->ContextRecord->Esp, *top = (const DWORD *)((NT_TIB *)NtCurrentTeb())->StackBase;
    for (int k = 0, got = 0; n < (int)sizeof line - 16 && sp + k < top && k < 4096 && got < 20; k++)
        if (sp[k] > lo && sp[k] < hi) { n += snprintf(line + n, sizeof line - n, " +0x%lx", (unsigned long)(sp[k] - base)); got++; }
    if (n > (int)sizeof line - 3) n = (int)sizeof line - 3;
    line[n++] = '\r';
    line[n++] = '\n';
    log_write(line, (size_t)n);   // no C library file in it: its heap may be the trouble
}
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *e) {
    crash_write(e, "unhandled");
    return g_prev_filter ? g_prev_filter(e) : EXCEPTION_CONTINUE_SEARCH;   // Windows (or Steam's overlay) ends the program as before
}
static LONG CALLBACK crash_veh(EXCEPTION_POINTERS *e) {   // a fault in this exe's own code is always a crash (no __try in it)
    DWORD c = e->ExceptionRecord->ExceptionCode;
    if ((c == EXCEPTION_ACCESS_VIOLATION || c == EXCEPTION_INT_DIVIDE_BY_ZERO || c == EXCEPTION_ILLEGAL_INSTRUCTION || c == EXCEPTION_PRIV_INSTRUCTION ||
         c == EXCEPTION_ARRAY_BOUNDS_EXCEEDED || c == EXCEPTION_STACK_OVERFLOW) && module_of(e->ExceptionRecord->ExceptionAddress) == GetModuleHandleW(NULL))
        crash_write(e, "in the Mod Manager's code");
    return EXCEPTION_CONTINUE_SEARCH;
}
static void crash_catch(void) {   // at the start, and again after Steam's overlay has loaded
    static int veh;
    LPTOP_LEVEL_EXCEPTION_FILTER p = SetUnhandledExceptionFilter(crash_filter);
    if (p != crash_filter) g_prev_filter = p;
    if (!veh) { veh = 1; AddVectoredExceptionHandler(1, crash_veh); }
}

// ---- Quick ends
static char g_quick_file[PATHN];
static void quick_done(void) {   // this start went well (10 seconds up, closed, or Play), or it hands over at once
    if (g_quick_file[0]) DeleteFileW(W(g_quick_file));
    g_quick_file[0] = 0;
}
static int quick_check(void) {   // -1 = go on; else the exit code (the player went back to CA's launcher, which ran)
    char answer[8];
    snprintf(g_quick_file, sizeof g_quick_file, "%s\\start_check.txt", g_home);
    char *t = file_read(g_quick_file, 64, NULL);
    int n = t ? atoi(t) : 0, yes = 0;
    free(t);
    if (n >= 2) {
        lg("quick ends: the last %d starts ended by themselves in their first seconds; asking about CA's launcher", n);
        if (env("ATTILA_TEST_QUICK_ANSWER", answer, sizeof answer)) yes = !strcmp(answer, "yes");
        else if (!env_on("ATTILA_PICKER_TEST")) {   // the window tests never wait on a box
            wchar_t msg[700];
            swprintf(msg, 700, L"" TITLE " closed by itself right after starting, the last %d times.\n\nDo you want to go back to CA's launcher?\n\n"
                     L"Yes: CA's launcher opens now, and Steam's Play button opens it from now on.\nNo: try " TITLE " again.\n\n"
                     L"What went wrong is written in TotalWarModManager\\launcher.log in the game folder. Posting that file on JGdaCaesar's Discord helps get it fixed.", n);
            yes = MessageBoxW(NULL, msg, L"" TITLE, MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST) == IDYES;
        }
        n = 0;   // No: counted again from this start
    }
    if (!yes) {
        snprintf(answer, sizeof answer, "%d", n + 1);
        file_write(g_quick_file, answer, strlen(answer));
        return -1;
    }
    char dir[PATHN], ca[PATHN];
    quick_done();
    steam_ids();
    launcher_choice_put(2, 0);   // the engine fix leaves CA's launcher in place from now on
    int back = launcher_restore_ca(g_game);   // CA's launcher.exe where Steam looks; this exe moves aside as launcher.exe.old
    snprintf(dir, sizeof dir, "%s\\launcher", g_game);
    snprintf(ca, sizeof ca, "%s\\launcher.exe", dir);
    if (!back || !exists(ca) || launcher_version(ca)) snprintf(ca, sizeof ca, "%s\\launcher_ca.exe", dir);
    lg(back ? "quick ends: CA's launcher is back on Steam's Play button (launcher=2)" : "quick ends: CA's launcher could not be put back; launcher=2 written");
    if (exists(ca)) return (int)run_and_wait(ca, g_args, dir, 0);
    MessageBoxW(NULL, L"CA's launcher file is missing. In Steam: right-click the game > Properties > Installed Files > \"Verify integrity of game files\". That puts CA's launcher back.", L"" TITLE, MB_ICONWARNING);
    return 1;
}

// ---- Tests: ATTILA_TEST_CRASH=ours (main thread, in this exe), other (main thread, in another module), files (file
// thread, in this exe, while it reads a picture), late (main thread, in another module, 10 seconds in: Steam connected by
// then). Never Windows' "Application Error" box for these: it shows on the user's own desktop even when the test runs on
// a hidden one, and Steam's code resets the error mode inherited from the test, so it is set right before each crash.
// Players never get here (ATTILA_TEST_CRASH unset).
static char g_test_crash[8];
static void crash_test_quiet(void) { SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX); }
static void crash_in_other_module(void) { void *(*volatile mc)(void *, const void *, size_t) = memcpy; crash_test_quiet(); mc((void *)(uintptr_t)8, "x", 1); }
static void crash_test_read(void) {   // before the window: the file thread's crash must be armed before its first picture
    if (env("ATTILA_TEST_CRASH", g_test_crash, sizeof g_test_crash)) g_test_crash_files = !strcmp(g_test_crash, "files");
}
static void crash_test(void) {   // once the window is open
    if (!strcmp(g_test_crash, "ours")) { crash_test_quiet(); *(volatile int *)(uintptr_t)4 = 1; }
    if (!strcmp(g_test_crash, "other")) crash_in_other_module();
}
static void crash_test_late(void) { if (!strcmp(g_test_crash, "late")) crash_in_other_module(); }
