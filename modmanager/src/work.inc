// ---- The two background threads. The window opens and stays quick; these report back with window messages and never
// touch g_mods themselves.
//   Steam thread: connects to Steam quietly through the game's own steam_api.dll, watches the Workshop items the window
//                 shows (state, download progress), subscribes when asked, and asks for the items' titles.
//   File thread:  mod pictures, the file lists of the ticked packs (conflict hints), the engine fix's version.
enum { WM_P_STEAM = WM_APP + 20, WM_P_THUMB, WM_P_CLASH, WM_P_INFO, WM_P_INST64 };
// what each thread is doing, for the crash line (crash.inc)
static const char *volatile g_step = "start", *volatile g_step_steam = "not started", *volatile g_step_files = "not started";
static volatile UINT g_step_msg;
static char g_step_path[PATHN];
static void crash_catch(void);
static void crash_test_quiet(void);
static volatile int g_test_crash_files;
static volatile LONG g_quit_work;

// ---- Steam
enum { WS_SUBSCRIBED = 1, WS_INSTALLED = 4, WS_NEEDS_UPDATE = 8, WS_DOWNLOADING = 16, WS_PENDING = 32 };   // Steam's EItemState
typedef struct {
    u64 id, done, total;
    unsigned state;
    int watch, asked, want;       // state shown in the window / a subscribe was asked for / it waits to be sent to Steam
    u64 call;                     // Steam's answer to that subscribe is still to come
    char title[129];              // the item's title on its Workshop page
    int titled, title_asked;      // a mod's row shows the title / Steam was asked for it
} WsItem;
static WsItem *g_ws_items;
static int g_ws_n, g_ws_cap;
static SRWLOCK g_ws_lock = SRWLOCK_INIT;
static volatile LONG g_steam;        // 0 = trying, 1 = connected, -1 = no Steam
static volatile LONG g_titles_new;   // titles came from Steam since titles.txt was read
static HANDLE g_steam_wake, g_steam_thread;
static HMODULE g_steam_dll;
static const char *g_fake_steam;     // ATTILA_PICKER_FAKE_STEAM (tests): "id:state:done:total,..." instead of Steam

static WsItem *ws_item(u64 id, int add) {   // under the lock (exclusive to add)
    for (int i = 0; i < g_ws_n; i++) if (g_ws_items[i].id == id) return &g_ws_items[i];
    if (!add || !id) return NULL;
    if (g_ws_n == g_ws_cap) {
        WsItem *q = realloc(g_ws_items, sizeof *q * (size_t)(g_ws_cap = g_ws_cap ? g_ws_cap * 2 : 256));
        if (!q) return NULL;
        g_ws_items = q;
    }
    WsItem *w = &g_ws_items[g_ws_n++];
    memset(w, 0, sizeof *w);
    w->id = id;
    return w;
}
enum { WS_TITLE = 1, WS_WATCH = 2, WS_SUBSCRIBE = 4 };
static void ws_mark(u64 id, int what) {   // main thread: this item's title is wanted / its state is shown / subscribe to it
    AcquireSRWLockExclusive(&g_ws_lock);
    WsItem *w = ws_item(id, 1);
    if (w && (what & WS_TITLE)) w->titled = 1;
    if (w && (what & (WS_WATCH | WS_SUBSCRIBE))) w->watch = 1;
    if (w && (what & WS_SUBSCRIBE)) w->asked = w->want = 1;
    ReleaseSRWLockExclusive(&g_ws_lock);
    if (what & WS_SUBSCRIBE) SetEvent(g_steam_wake);
}
static void ws_watch(u64 id) { ws_mark(id, WS_WATCH); }
// Steam's word on an item for the window: what to show and whether a Subscribe button belongs there.
typedef struct { int known, subscribed, busy, installed, st; double frac; char text[64]; } WsView;
enum { ST_OK, ST_WARN, ST_BAD, ST_INFO, ST_MUTE };
static WsView ws_view(u64 id) {
    WsView v = {0};
    AcquireSRWLockShared(&g_ws_lock);
    WsItem *w = ws_item(id, 0);
    if (w && w->watch && g_steam > 0) {
        v.known = 1;
        v.subscribed = (w->state & WS_SUBSCRIBED) != 0;
        v.installed = (w->state & WS_INSTALLED) != 0;
        v.busy = (w->state & (WS_DOWNLOADING | WS_PENDING)) != 0 || (v.subscribed && !v.installed);
        v.frac = w->total ? (double)w->done / (double)w->total : 0;
        v.st = ST_INFO;
        if (w->state & WS_DOWNLOADING) snprintf(v.text, sizeof v.text, w->total ? "Downloading %d%%" : "Downloading", (int)(v.frac * 100));
        else if (v.busy) strcpy(v.text, "Waiting for Steam");
    }
    ReleaseSRWLockShared(&g_ws_lock);
    return v;
}
static int ws_title(u64 id, char *out, size_t size) {   // main thread: 1 = the item's title is known
    AcquireSRWLockShared(&g_ws_lock);
    WsItem *w = ws_item(id, 0);
    int ok = w && w->title[0];
    if (ok) snprintf(out, size, "%s", w->title);
    ReleaseSRWLockShared(&g_ws_lock);
    return ok;
}
static void title_set(WsItem *w, const char *s) {   // one line, at most 128 bytes (Steam's own limit)
    snprintf(w->title, sizeof w->title, "%.128s", s);
    for (char *c = w->title; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
}
// TotalWarModManager\titles.txt keeps the titles for the next start (shown at once, and without Steam): "<item>\t<title>" lines
static void titles_load(void) {   // before the Steam thread starts
    char *t = file_read(P("%s\\titles.txt", g_home), 8 << 20, NULL), *at = t, *l;
    while ((l = next_line(&at))) {
        char *tab = strchr(l, '\t');
        WsItem *w = tab && tab[1] ? ws_item(strtoull(l, NULL, 10), 1) : NULL;
        if (w) { w->titled = 1; title_set(w, tab + 1); }
    }
    free(t);
}
static void titles_save(void) {   // after the Steam thread has stopped
    Buf b = {0};
    if (!g_titles_new) return;
    AcquireSRWLockShared(&g_ws_lock);   // a Steam thread that did not stop in time may still be in Steam's connect
    for (int i = 0; i < g_ws_n; i++) if (g_ws_items[i].title[0]) put(&b, "%llu\t%s\n", g_ws_items[i].id, g_ws_items[i].title);
    ReleaseSRWLockShared(&g_ws_lock);
    if (b.p) file_write(P("%s\\titles.txt", g_home), b.p, b.n);
    free(b.p);
}
static void titles_sync(void) {   // main thread: each Workshop mod's title onto its row; items not asked about yet get asked
    for (int i = 0; i < g_nmods; i++)
        if (g_mods[i].ws) { ws_mark(g_mods[i].ws, WS_TITLE); ws_title(g_mods[i].ws, g_mods[i].title, sizeof g_mods[i].title); }
}

static void *steam_fn(const char *name) { return g_steam_dll ? (void *)GetProcAddress(g_steam_dll, name) : NULL; }
static int steam_connect(void) {   // one try, no box; the game connects by itself later
    static int done;
    if (done) return 1;
    if (env_on("ATTILA_TEST_NO_STEAM")) return 0;
    if (!g_steam_dll && !(g_steam_dll = LoadLibraryW(W(P("%s\\steam_api.dll", g_game))))) return 0;
    unsigned char (*init)(void) = steam_fn("SteamAPI_Init");
    steam_ids();   // a start by hand has none, and Steam asks which game this is
    return done = init && init();
}
static void fake_state(WsItem *w) {   // tests: the state given in ATTILA_PICKER_FAKE_STEAM
    for (const char *p = g_fake_steam; p && *p; p = strchr(p, ','), p += p != NULL) {
        u64 id = 0, d = 0, t = 0;
        unsigned s = 0;
        if (sscanf(p, "%llu:%u:%llu:%llu", &id, &s, &d, &t) >= 2 && id == w->id) { w->state = s; w->done = d; w->total = t; return; }
    }
    w->state = w->asked ? WS_SUBSCRIBED | WS_DOWNLOADING : 0;
    w->total = 100;
    w->done = w->asked ? 37 : 0;
}
static DWORD WINAPI steam_thread(void *unused) {
    void *ugc = NULL, *user = NULL, *utils = NULL;
    u64 (*subscribe)(void *, u64) = NULL;
    unsigned (*get_state)(void *, u64) = NULL;
    BOOL (*get_dl)(void *, u64, u64 *, u64 *) = NULL;
    // Steam's answer to a subscribe is read here (SteamAPI_RunCallbacks belongs to the game), and whether the Steam client
    // is online: a client logged off by Steam's servers takes the call and silently drops it
    unsigned char (*logged_on)(void *) = NULL, (*call_done)(void *, u64, unsigned char *) = NULL;
    unsigned char (*call_result)(void *, u64, void *, int, int, unsigned char *) = NULL;
    // the titles: one details query at a time (up to 50 items, Steam's page size), read once it has finished
    u64 (*q_create)(void *, u64 *, unsigned) = NULL, (*q_send)(void *, u64) = NULL;
    unsigned char (*q_result)(void *, u64, unsigned, void *) = NULL, (*q_release)(void *, u64) = NULL;
    u64 q_handle = 0, q_call = 0, q_ids[50];
    int q_n = 0, fake_offline = g_fake_steam && strstr(g_fake_steam, "offline");
    while (!g_quit_work && !g_fake_steam) {
        g_step_steam = "connecting to Steam";
        if (steam_connect()) {
            crash_catch();   // Steam's overlay, loaded just now, sets its own crash handler: ours first again
            g_step_steam = "connected, reading the Workshop items";
            void *(*get)(void) = steam_fn("SteamAPI_SteamUGC_v017");
            ugc = get ? get() : NULL;
            user = (get = steam_fn("SteamAPI_SteamUser_v023")) ? get() : NULL;
            utils = (get = steam_fn("SteamAPI_SteamUtils_v010")) ? get() : NULL;
            subscribe = steam_fn("SteamAPI_ISteamUGC_SubscribeItem");
            get_state = steam_fn("SteamAPI_ISteamUGC_GetItemState");
            get_dl = steam_fn("SteamAPI_ISteamUGC_GetItemDownloadInfo");
            logged_on = steam_fn("SteamAPI_ISteamUser_BLoggedOn");
            call_done = steam_fn("SteamAPI_ISteamUtils_IsAPICallCompleted");
            call_result = steam_fn("SteamAPI_ISteamUtils_GetAPICallResult");
            q_create = steam_fn("SteamAPI_ISteamUGC_CreateQueryUGCDetailsRequest");
            q_send = steam_fn("SteamAPI_ISteamUGC_SendQueryUGCRequest");
            q_result = steam_fn("SteamAPI_ISteamUGC_GetQueryUGCResult");
            q_release = steam_fn("SteamAPI_ISteamUGC_ReleaseQueryUGCRequest");
            break;
        }
        g_steam = -1;
        g_step_steam = "no Steam, waiting";
        PostMessageW(g_win, WM_P_STEAM, 0, 0);
        WaitForSingleObject(g_steam_wake, INFINITE);   // a Subscribe press tries again (Steam may have been started since)
        g_steam = 0;
        int asked = 0;
        AcquireSRWLockShared(&g_ws_lock);
        for (int i = 0; i < g_ws_n; i++) asked |= g_ws_items[i].want;
        ReleaseSRWLockShared(&g_ws_lock);
        if (!asked || g_quit_work || steam_connect()) continue;
        AcquireSRWLockExclusive(&g_ws_lock);   // still no Steam: the window opens the Workshop page instead
        for (int i = 0; i < g_ws_n; i++) g_ws_items[i].want = 0;
        ReleaseSRWLockExclusive(&g_ws_lock);
        g_steam = -1;
        PostMessageW(g_win, WM_P_STEAM, 1, 0);
    }
    g_steam = g_fake_steam || (ugc && subscribe && get_state && get_dl) ? 1 : -1;
    PostMessageW(g_win, WM_P_STEAM, 0, 0);
    while (!g_quit_work && g_steam > 0) {
        int changed = 0, got_titles = 0;
        if (!g_fake_steam && !q_call && q_create && q_send && q_result && q_release && utils && call_done) {   // the next titles
            q_n = 0;
            AcquireSRWLockExclusive(&g_ws_lock);
            for (int i = 0; i < g_ws_n && q_n < 50; i++)
                if (g_ws_items[i].titled && !g_ws_items[i].title_asked) { g_ws_items[i].title_asked = 1; q_ids[q_n++] = g_ws_items[i].id; }
            ReleaseSRWLockExclusive(&g_ws_lock);
            if (q_n) g_step_steam = "asking Steam for the mods' names";
            if (q_n && (q_handle = q_create(ugc, q_ids, (unsigned)q_n)) != ~0ULL && !(q_call = q_send(ugc, q_handle))) q_release(ugc, q_handle);
        }
        unsigned char failed = 0;
        if (q_call && call_done(utils, q_call, &failed)) {
            g_step_steam = "reading the mods' names";
            // SteamUGCDetails_t (about 9.8 KB in this SDK; room for more): the item at 0, its result at 8, the title at 24
            static u64 det[2048];
            for (unsigned i = 0; !failed && i < (unsigned)q_n; i++) {
                memset(det, 0, sizeof det);
                if (!q_result(ugc, q_handle, i, det)) break;
                const char *t = (const char *)det + 24;
                if (*(int *)(det + 1) != 1 /* k_EResultOK */ || !t[0]) continue;
                AcquireSRWLockExclusive(&g_ws_lock);
                WsItem *w = ws_item(det[0], 0);
                if (w && strncmp(w->title, t, 128)) { title_set(w, t); got_titles = 1; }
                ReleaseSRWLockExclusive(&g_ws_lock);
            }
            q_release(ugc, q_handle);
            q_call = 0;
            g_step_steam = "connected, reading the Workshop items";
            if (got_titles) { InterlockedExchange(&g_titles_new, 1); PostMessageW(g_win, WM_P_STEAM, 3, 0); }
        }
        for (int i = 0; !g_quit_work; i++) {
            AcquireSRWLockShared(&g_ws_lock);
            int more = i < g_ws_n;
            WsItem it = more ? g_ws_items[i] : (WsItem){0}, was = it;
            ReleaseSRWLockShared(&g_ws_lock);
            if (!more) break;
            int fail = 0;   // a subscribe that did not go through: Steam's error number, -1 = no answer
            if (it.want) {
                it.want = 0;
                if (g_fake_steam ? fake_offline : user && logged_on && !logged_on(user)) fail = 3;   // k_EResultNoConnection: Steam would drop it, the window says why
                else if (!g_fake_steam) it.call = subscribe(ugc, it.id);
            }
            failed = 0;
            if (it.call && utils && call_done && call_result && call_done(utils, it.call, &failed)) {   // Steam's answer
                struct { int result; u64 id; } r = {0, 0};   // RemoteStorageSubscribePublishedFileResult_t (1313)
                int ok = !failed && call_result(utils, it.call, &r, (int)sizeof r, 1313, &failed) && !failed;
                if (!ok || r.result != 1 /* k_EResultOK */) fail = ok ? r.result : -1;
                it.call = 0;
            }
            if (fail) it.asked = 0;
            if (g_fake_steam) fake_state(&it);
            else if (it.watch) {
                it.state = get_state(ugc, it.id);
                it.done = it.total = 0;
                if (it.state & (WS_DOWNLOADING | WS_PENDING | WS_NEEDS_UPDATE)) get_dl(ugc, it.id, &it.done, &it.total);
            }
            if (it.state != was.state || it.done != was.done || it.total != was.total || it.call != was.call || it.want != was.want || it.asked != was.asked) {
                AcquireSRWLockExclusive(&g_ws_lock);   // only this thread's fields: the window may have asked again meanwhile
                WsItem *w = &g_ws_items[i];
                w->state = it.state; w->done = it.done; w->total = it.total; w->call = it.call;
                if (was.want) w->want = 0;
                if (fail) w->asked = 0;
                ReleaseSRWLockExclusive(&g_ws_lock);
                changed |= it.watch;
            }
            if (fail) PostMessageW(g_win, WM_P_STEAM, 2, fail);
        }
        if (changed) PostMessageW(g_win, WM_P_STEAM, 0, 0);
        WaitForSingleObject(g_steam_wake, 500);
    }
    return 0;
}

// ---- Files
typedef struct { char name[160], dir[PATHN]; u64 ws; int size; BYTE *px; } Thumb;   // dir "" = no picture to look for; px: size x size, 32-bit premultiplied, NULL = none
typedef struct { char name[160], path[PATHN]; u64 bytes; FILETIME time; } ClashIn;
typedef struct { int gen, k; ClashIn *in; Clash *c; } ClashJob;
static struct {
    SRWLOCK lock;
    HANDLE wake, thread;
    Thumb thumbs[96];   // newest asks go first; the oldest makes room and asks again when its row is drawn
    int nthumbs, want_version;
    ClashJob *clash;    // the ticked packs, in order (NULL = no new request)
} g_io = {SRWLOCK_INIT};
static int g_clash_gen;      // main thread: the newest request
static int g_perf_version;   // the engine fix's version number, 0 = unknown

// The picture next to a mod's pack (<name>.png / .jpg / .jpeg), or the first picture in its Workshop folder. Looked for
// on the file thread: a slow disk never holds the window up.
static int picture_path(const Thumb *j, char *out, size_t size) {
    static const char *const exts[] = {".png", ".jpg", ".jpeg"};
    WIN32_FIND_DATAW f;
    char name[480];
    if (!j->dir[0]) return 0;
    for (int i = 0; i < 3; i++) {
        snprintf(out, size, "%s/%.*s%s", j->dir, (int)strlen(j->name) - 5, j->name, exts[i]);
        if (exists(out)) return 1;
    }
    for (int i = 0; j->ws && i < 3; i++) {   // only a Workshop item's own folder holds just that mod's files
        HANDLE h = FindFirstFileW(W(P("%s/*%s", j->dir, exts[i])), &f);
        if (h == INVALID_HANDLE_VALUE) continue;
        FindClose(h);
        snprintf(out, size, "%s/%s", j->dir, U(f.cFileName, name, sizeof name));
        return 1;
    }
    return 0;
}
static void thumb_dropped(const char *name, int size);   // input.inc
static void io_thumb(const Mod *m, int size) {   // main thread: asks for the mod's picture; it arrives as WM_P_THUMB
    Thumb j = {.ws = m->ws, .size = size}, dropped = {.size = 0};
    strcpy(j.name, m->name);
    if (!m->missing) strcpy(j.dir, m->dir[0] ? m->dir : "data");
    AcquireSRWLockExclusive(&g_io.lock);
    int i = 0;
    while (i < g_io.nthumbs && (_stricmp(g_io.thumbs[i].name, j.name) || g_io.thumbs[i].size != size)) i++;
    if (i == g_io.nthumbs) {
        if (i == 96) { dropped = g_io.thumbs[0]; memmove(&g_io.thumbs[0], &g_io.thumbs[1], sizeof j * 95); g_io.nthumbs--; }
        g_io.thumbs[g_io.nthumbs++] = j;
    }
    ReleaseSRWLockExclusive(&g_io.lock);
    if (dropped.size) thumb_dropped(dropped.name, dropped.size);
    SetEvent(g_io.wake);
}
// The picture scaled to fill size x size (the rest cropped), as premultiplied pixels; NULL when it cannot be read.
static BYTE *thumb_make(const char *path, int size) {
    wchar_t full[MAX_PATH * 2];
    GpImage *img = NULL;
    GpBitmap *bmp = NULL;
    GpGraphics *g = NULL;
    UINT iw = 0, ih = 0;
    BYTE *px = NULL;
    if (!GetFullPathNameW(W(path), MAX_PATH * 2, full, NULL) || GdipLoadImageFromFile(full, &img) || !img) return NULL;
    if (!GdipGetImageWidth(img, &iw) && !GdipGetImageHeight(img, &ih) && iw && ih && (px = calloc((size_t)size * size, 4)) &&
        !GdipCreateBitmapFromScan0(size, size, size * 4, PixelFormat32bppPARGB, px, &bmp) && !GdipGetImageGraphicsContext(bmp, &g)) {
        double sc = (double)size / iw > (double)size / ih ? (double)size / iw : (double)size / ih;
        int dw = (int)(iw * sc + 1), dh = (int)(ih * sc + 1);
        GdipSetInterpolationMode(g, InterpolationModeHighQualityBicubic);
        GdipSetPixelOffsetMode(g, PixelOffsetModeHalf);
        GdipDrawImageRectI(g, img, (size - dw) / 2, (size - dh) / 2, dw, dh);
    }
    if (g) GdipDeleteGraphics(g);
    if (bmp) GdipDisposeImage(bmp);
    GdipDisposeImage(img);
    if (!g) { free(px); px = NULL; }
    return px;
}
static DWORD WINAPI io_thread(void *unused) {
    // pack file lists already read, by file, size and time (a pack Steam updates is read again)
    struct Cached { char path[PATHN]; u64 bytes; FILETIME time; u64 *h; int n, type; } *cache = NULL;
    int ncache = 0, capcache = 0;
    while (!g_quit_work) {
        Thumb job;
        int have_thumb = 0, version = 0;
        ClashJob *cj = NULL;
        AcquireSRWLockExclusive(&g_io.lock);
        if (g_io.nthumbs) { job = g_io.thumbs[--g_io.nthumbs]; have_thumb = 1; }
        else if (g_io.want_version) { g_io.want_version = 0; version = 1; }
        else { cj = g_io.clash; g_io.clash = NULL; }
        ReleaseSRWLockExclusive(&g_io.lock);
        if (have_thumb) {
            Thumb *d = malloc(sizeof *d);
            if (!d) continue;
            *d = job;
            g_step_files = "reading the picture";
            if (!picture_path(&job, g_step_path, sizeof g_step_path)) g_step_path[0] = 0;
            if (g_test_crash_files && g_step_path[0]) { crash_test_quiet(); *(volatile int *)(uintptr_t)4 = 1; }
            d->px = g_step_path[0] ? thumb_make(g_step_path, job.size) : NULL;
            if (!PostMessageW(g_win, WM_P_THUMB, 0, (LPARAM)d)) { free(d->px); free(d); }
        } else if (version) {
            g_step_files = "reading the engine fix's version";
            int v = marker_version(perffix_path(0), FIX_MARK);
            PostMessageW(g_win, WM_P_INFO, 0, v ? v : marker_version(perffix_path(1), FIX_MARK));
        } else if (cj) {
            int k = cj->k, i = 0, no = 0;
            u64 **h = calloc((size_t)k + 1, sizeof *h);
            int *n = calloc((size_t)k * 3 + 1, sizeof *n), *ci = n + k, *ord = ci + k;   // per pack: files, its cache entry; the game's order
            Clash *c = calloc((size_t)k + 1, sizeof *c);
            for (; h && n && c && i < k && !g_quit_work; i++) {
                ClashIn *in = &cj->in[i];
                int j = 0;
                while (j < ncache && (_stricmp(cache[j].path, in->path) || cache[j].bytes != in->bytes || CompareFileTime(&cache[j].time, &in->time))) j++;
                if (j == ncache) {
                    if (ncache == capcache) {
                        void *q = realloc(cache, sizeof *cache * (size_t)(capcache = capcache ? capcache * 2 : 32));
                        if (!q) break;
                        cache = q;
                    }
                    strcpy(cache[j].path, in->path);
                    cache[j].bytes = in->bytes;
                    cache[j].time = in->time;
                    cache[j].type = 3;
                    strcpy(g_step_path, in->path);
                    g_step_files = "reading the file list of";
                    cache[j].n = pack_files(in->path, &cache[j].h, &cache[j].type);
                    ncache++;
                }
                ci[i] = j;
            }
            int done = h && n && c && i == k;
            if (done) {   // the winner of a shared file first: movie packs before mod packs (the higher type), then the list's order
                for (int t = 15; t >= 0; t--) for (i = 0; i < k; i++) if (cache[ci[i]].type == t) ord[no++] = i;
                for (i = 0; i < k; i++) { h[i] = cache[ci[ord[i]]].h; n[i] = cache[ci[ord[i]]].n; }
                clashes(h, n, k, c);
                for (i = 0; i < k; i++) cj->c[ord[i]] = (Clash){c[i].under_n, c[i].under_by < 0 ? -1 : ord[c[i].under_by], c[i].over_n, c[i].over_of < 0 ? -1 : ord[c[i].over_of]};
            }
            free(h);
            free(n);
            free(c);
            if (!done || !PostMessageW(g_win, WM_P_CLASH, 0, (LPARAM)cj)) { free(cj->in); free(cj->c); free(cj); }
        } else {
            g_step_files = "waiting";
            g_step_path[0] = 0;
            WaitForSingleObject(g_io.wake, INFINITE);
        }
    }
    for (int i = 0; i < ncache; i++) free(cache[i].h);
    free(cache);
    return 0;
}
// Main thread: work out the conflict hints again for the ticked packs (after a tick, a move or a download).
static void io_clash_request(void) {
    int t = ticked_count();
    ClashJob *cj = calloc(1, sizeof *cj);
    if (!cj || !(cj->in = calloc((size_t)t + 1, sizeof *cj->in)) || !(cj->c = calloc((size_t)t + 1, sizeof *cj->c))) { if (cj) free(cj->in); free(cj); return; }
    for (int i = 0; i < t; i++) {
        if (g_mods[i].missing) continue;
        ClashIn *in = &cj->in[cj->k++];
        strcpy(in->name, g_mods[i].name);
        strcpy(in->path, mod_path(&g_mods[i]));
        in->bytes = g_mods[i].size;
        in->time = g_mods[i].time;
    }
    cj->gen = ++g_clash_gen;
    AcquireSRWLockExclusive(&g_io.lock);
    ClashJob *old = g_io.clash;
    g_io.clash = cj;
    ReleaseSRWLockExclusive(&g_io.lock);
    if (old) { free(old->in); free(old->c); free(old); }
    SetEvent(g_io.wake);
}

static void work_start(void) {
    static char fake[2048];
    g_fake_steam = env("ATTILA_PICKER_FAKE_STEAM", fake, sizeof fake);
    g_steam_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_io.wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_io.want_version = 1;
    titles_load();
    g_steam_thread = CreateThread(NULL, 1 << 20, steam_thread, NULL, 0, NULL);
    g_io.thread = CreateThread(NULL, 1 << 20, io_thread, NULL, 0, NULL);
}
static void work_stop(void) {
    InterlockedExchange(&g_quit_work, 1);
    SetEvent(g_steam_wake);
    SetEvent(g_io.wake);
    // a pack list being read finishes first; Steam's first connect can take a moment
    if (g_io.thread) { WaitForSingleObject(g_io.thread, 5000); CloseHandle(g_io.thread); }
    if (g_steam_thread) { WaitForSingleObject(g_steam_thread, 5000); CloseHandle(g_steam_thread); }
    titles_save();
    MSG m;   // results that came too late
    while (PeekMessageW(&m, g_win, WM_P_THUMB, WM_P_CLASH, PM_REMOVE)) {
        if (m.message == WM_P_THUMB) { Thumb *d = (Thumb *)m.lParam; free(d->px); free(d); }
        else { ClashJob *d = (ClashJob *)m.lParam; free(d->in); free(d->c); free(d); }
    }
}
