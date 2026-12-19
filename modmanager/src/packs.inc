// ---- Which ticked mods change the same files. Only each pack's file index is read (the names of the files in it, never
// their data): one 64-bit number per file path, upper and lower case and / \ the same. The layout is the one the game's
// own reader uses (FORMATS.md; checked on every pack of JG's install, PFH4 and PFH5 alike):
//   header 28 bytes: 4 letters the game does not look at, u32 type, u32 pack refs count, u32 pack refs size, u32 file
//   count, u32 file index size, u32 time; then the pack refs; then per file: u32 size, u32 time (only when type has
//   0x40), any zero bytes, the name and a 0 byte.
// A file whose index does not fit that exactly gives no file list: it takes no part in the hints.
static int cmp_u64(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y;
}
static unsigned u32_at(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

// The sorted file numbers of a pack, each once (the caller frees *out), and its type (0 boot, 1 release, 2 patch, 3 mod,
// 4 movie). Returns how many files, -1 when there is no readable list.
static int pack_files(const char *path, u64 **out, int *pack_type) {
    *out = NULL;
    HANDLE f = CreateFileW(W(path), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    unsigned char h[28], *ix = NULL;
    u64 *hs = NULL;
    DWORD got = 0;
    int n = -1;
    if (ReadFile(f, h, 28, &got, NULL) && got == 28 && !memcmp(h, "PFH", 3)) {
        unsigned type = u32_at(h + 4), count = u32_at(h + 16), isize = u32_at(h + 20), stamp = (type & 0x40) ? 4 : 0, i = 0;
        LARGE_INTEGER at = {.QuadPart = 28 + (LONGLONG)u32_at(h + 12)};
        size_t p = 0;
        *pack_type = (int)(type & 15);
        if (isize <= (256u << 20) && count <= isize / (5 + stamp) && SetFilePointerEx(f, at, NULL, FILE_BEGIN) &&
            (ix = malloc((size_t)isize + 1)) && (hs = malloc(sizeof *hs * (count + 1))) && ReadFile(f, ix, isize, &got, NULL) && got == isize) {
            ix[isize] = 1;   // the walk below stops here at the latest
            for (; i < count && p + 4 + stamp < isize; i++) {
                u64 v = FNV0;
                for (p += 4 + stamp; !ix[p]; p++) {}
                for (; p < isize && ix[p]; p++) {
                    unsigned char c = ix[p] == '\\' ? '/' : ix[p] >= 'A' && ix[p] <= 'Z' ? ix[p] + 32 : ix[p];
                    v = fnv(v, &c, 1);
                }
                p++;
                hs[i] = v;
            }
            if (i == count && p == isize) {
                qsort(hs, count, sizeof *hs, cmp_u64);
                n = 0;   // names that differ only in case are one file
                for (unsigned j = 0; j < count; j++) if (!n || hs[j] != hs[n - 1]) hs[n++] = hs[j];
                *out = hs;
                hs = NULL;
            }
        }
    }
    free(ix);
    free(hs);
    CloseHandle(f);
    return n;
}

// For each pack, by its place in the order given (the winner of a shared file first): how many of its files an upper
// pack replaces (under_n) and which upper pack replaces most of them (under_by, -1 = none); how many files of lower
// packs it replaces (over_n) and the lower pack it replaces most of (over_of). Packs without a file list (n[i] < 0) take
// no part. The game's order: a movie pack before a mod pack, and among mods the earlier line of the list (its
// supersedes and load_pack_file: FORMATS.md).
typedef struct { int under_n, under_by, over_n, over_of; } Clash;
static void clashes(u64 *const *h, const int *n, int k, Clash *out) {
    for (int i = 0; i < k; i++) out[i] = (Clash){0, -1, 0, -1};
    if (k < 2) return;
    enum { PAIRS = 512 };   // shortcut: who-replaces-whom is kept for the first 512 ticked packs (1 MB), counts cover all; a list beyond that shows counts with no pack named
    int kp = k < PAIRS ? k : PAIRS, hn = 0;
    int *pair = calloc((size_t)kp * kp, sizeof *pair);   // pair[i * kp + j] = files of j that i replaces
    int *pos = calloc((size_t)k, sizeof *pos), *heap = malloc(sizeof *heap * (size_t)k);
    if (!pair || !pos || !heap) { free(pair); free(pos); free(heap); return; }
    // all the sorted lists merged, smallest number first (the same number: the upper pack first)
#define KEY(p) h[p][pos[p]]
#define LESS(a, b) (KEY(a) < KEY(b) || (KEY(a) == KEY(b) && (a) < (b)))
#define SWAP(a, b) { int t_ = heap[a]; heap[a] = heap[b]; heap[b] = t_; }
    for (int p = 0; p < k; p++) {
        if (n[p] <= 0) continue;
        heap[hn] = p;
        for (int c = hn++; c && LESS(heap[c], heap[(c - 1) / 2]); c = (c - 1) / 2) SWAP(c, (c - 1) / 2);
    }
    u64 cur = 0;
    for (int winner = -1; hn;) {
        int p = heap[0];
        if (winner < 0 || KEY(p) != cur) { cur = KEY(p); winner = p; }   // the first pack with this file is the upper one
        else {
            out[p].under_n++;
            out[winner].over_n++;
            if (p < kp && winner < kp) pair[winner * kp + p]++;
        }
        if (++pos[p] >= n[p]) heap[0] = heap[--hn];
        for (int c = 0;;) {
            int l = 2 * c + 1, r = l + 1, m = c;
            if (l < hn && LESS(heap[l], heap[m])) m = l;
            if (r < hn && LESS(heap[r], heap[m])) m = r;
            if (m == c) break;
            SWAP(c, m);
            c = m;
        }
    }
#undef SWAP
#undef LESS
#undef KEY
    for (int i = 0; i < kp; i++)
        for (int j = 0; j < kp; j++) {
            int c = pair[i * kp + j];
            if (c && (out[j].under_by < 0 || c > pair[out[j].under_by * kp + j])) out[j].under_by = i;
            if (c && (out[i].over_of < 0 || c > pair[i * kp + out[i].over_of])) out[i].over_of = j;
        }
    free(pair);
    free(pos);
    free(heap);
}
