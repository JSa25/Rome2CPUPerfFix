// cull.c on the real game DLL: the game's own RIGID_SCENE_NODE_V2::add_instance (with its get_lod, fade and filter
// functions) runs on made-up models, unpatched and then with the fix in it. Every call it makes to a part's
// add_instance is recorded with all its arguments.
//   1. unpatched: the calls are what this file's own reading of the function says (detail level, fading level, filter,
//      the squared camera distance it leaves in the parameters) - so the models are faithful and the reading is right;
//   2. fix in, culling off: the calls are the unpatched ones, byte for byte;
//   3. culling on (light, normal, strong): the calls are the unpatched ones without exactly the parts the rule names
//      (written out again here, in double precision), every other part with the same bytes; the panel's counters match;
//   4. the same from 8 threads at once;
//   5. the old test's cases by hand (belt, pouch, helmet, spear, a given distance, no pose, switched off ...).
// The made-up objects hold only what the function reads (Rome II's offsets, notes/cull.md): node +0x1C/+0x20 models,
// +0x30 scene (-> camera position), +0x90/+0x9EC attach points, +0x9F0 filter, +0xA58 scale, +0xA5C bias; model
// +0x28/+0x2C levels, +0x30 box; level +0x20/+0x24 parts, +0x2C/+0x30 attach points, +0x38 threshold, +0x44..46 flags;
// part vtable +0xD4 (bone), +0x118 (add_instance), +0x18 box flag, +0x1C box, +0x6C flags, +0xB0 filter, +0xE0 offset,
// +0xEC flag; RIGID_PARAMS 0xC8 bytes (+0x1C pose, +0x34 attach points wanted, +0x80 flags, +0xA8 given distance, the
// squared camera distance handed on at +0xC0).
// usage: cull_test <empire.retail.dll>
#include "t.h"
#include "../src/cull.sites.h"
#include <math.h>

extern volatile LONG g_partcull_on;
extern float g_partcull_px;
void partcull_counts(unsigned *parts, unsigned *skipped);
unsigned partcull_forced(void);
int cull_install(void);

#define F32(p, o) (*(float *)((uint8_t *)(p) + (o)))
#define U32(p, o) (*(uint32_t *)((uint8_t *)(p) + (o)))
#define PTR(p, o) (*(void **)((uint8_t *)(p) + (o)))
#define U8(p, o) (*((uint8_t *)(p) + (o)))
// The game DLL is mapped without its thread-local storage, so its "is the default RIGID_PARAMS built" check reads this
// program's block at +0x314 (the beta: +4): it must be there, in every thread.
static __thread volatile char t_tls[0x400];

// ---- what the function calls, recorded per model (the handle is the model's number)
enum { NCASE = 2000, MAXCALL = 28, PARAMS = 0xC8 };
struct call { const uint8_t *part; uint32_t handle, flag; const void *clip; float m[12]; uint8_t params[PARAMS]; };
static struct call *g_rec;   // [NCASE][MAXCALL], the run in progress
static int g_n[NCASE];
static void *g_vt_part[0x150 / 4], *g_vt_scene[16], *g_vt_view[20], *g_vt_attach[32], *g_vt_engine[40];

static int __thiscall part_bone(uint8_t *part) { return (int)U32(part, 0x104); }   // (+0x104: the test's own field)
static void __thiscall part_add(uint8_t *part, uint32_t handle, const float *m, const void *clip, const uint8_t *params, uint32_t flag) {
    if (g_n[handle] >= MAXCALL) { g_n[handle]++; return; }
    struct call *c = &g_rec[handle * MAXCALL + g_n[handle]++];
    c->part = part, c->handle = handle, c->flag = flag, c->clip = clip;
    memcpy(c->m, m, sizeof c->m);
    memcpy(c->params, params, PARAMS);
}
static void __thiscall attach_add(uint8_t *self, uint32_t id, const float *pos, float size, float other, uint32_t flag) {
    uint32_t handle = U32(self, 4);   // the test's: which model this attach node belongs to
    if (g_n[handle] >= MAXCALL) { g_n[handle]++; return; }
    struct call *c = &g_rec[handle * MAXCALL + g_n[handle]++];
    memset(c, 0, sizeof *c);
    c->part = NULL, c->handle = id, c->flag = flag;
    memcpy(c->m, pos, 12), c->m[3] = size, c->m[4] = other;
}
static void *__thiscall scene_view(uint8_t *scene) { return scene + 0x10; }
static void __thiscall view_position(uint8_t *view, float *out) { memcpy(out, view + 4, 12); }
static int __thiscall engine_forced_lod(void *engine) { (void)engine; return 0; }

// ---- models
static uint32_t g_seed = 0x1234567;
static uint32_t rnd(void) { g_seed ^= g_seed << 13, g_seed ^= g_seed >> 17, g_seed ^= g_seed << 5; return g_seed; }
static float frand(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) * (1.0f / 16777216.0f); }
static void *mem(size_t n) {
    static uint8_t *at, *end;
    n = (n + 15) & ~(size_t)15;
    if (at + n > end) at = VirtualAlloc(NULL, 4 << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), end = at + (4 << 20);
    void *p = at;
    at += n;
    return p;
}

struct model {
    uint8_t *node, *entry, *params, *lod[3];
    int nlods, clip;
    uint32_t filter, has_filter;
    float matrix[12], given;
    // what this file expects of the function
    int pick, next;          // the level drawn (-1 none) and the one fading in (-1 none)
    float d2, metric;
};
static struct model g_m[NCASE];
static void **g_entries;
static uint32_t g_none;

static uint8_t *new_part(float cx, float cy, float cz, float ex, float ey, float ez) {
    uint8_t *p = mem(0x110);
    PTR(p, 0) = g_vt_part;
    U8(p, 0x18) = 1;
    F32(p, 0x1C) = cx - ex / 2, F32(p, 0x20) = cy - ey / 2, F32(p, 0x24) = cz - ez / 2;
    F32(p, 0x28) = cx + ex / 2, F32(p, 0x2C) = cy + ey / 2, F32(p, 0x30) = cz + ez / 2;
    U32(p, 0x104) = (uint32_t)-1;   // the test's: the bone the part hangs on
    return p;
}
static uint8_t *new_lod(int nparts, float threshold) {
    uint8_t *l = mem(0x48);
    U32(l, 0x20) = (uint32_t)nparts, PTR(l, 0x24) = mem(4 * (size_t)(nparts ? nparts : 1));
    F32(l, 0x38) = threshold, U8(l, 0x44) = 1;
    return l;
}
// the squared distance the function leaves at +0xC0 of the parameters it hands on, by its own steps in its own order
static float game_d2(const struct model *m, const float *cam) {
    const uint8_t *e = m->entry;
    const float *w = m->matrix;
    volatile float x = (F32(e, 0x3C) + F32(e, 0x30)) * 0.5f, y = (F32(e, 0x40) + F32(e, 0x34)) * 0.5f, z = (F32(e, 0x44) + F32(e, 0x38)) * 0.5f;
    volatile float a, b, c, t;
    a = w[1] * y, t = w[0] * x, a = a + t, t = w[2] * z, a = a + t, a = a + w[3], a = a - cam[0], a = a * a;
    b = w[5] * y, t = x * w[4], b = b + t, t = w[6] * z, b = b + t, b = b + w[7], b = b - cam[1], b = b * b;
    c = w[9] * y, t = w[8] * x, c = c + t, t = w[10] * z, c = c + t, c = c + w[11], c = c - cam[2], c = c * c;
    volatile float sum = a + b;
    sum = sum + c;
    int32_t bits;
    float s = sum, d;
    memcpy(&bits, &s, 4);
    bits = ((bits - 0x3F800000) >> 1) + 0x3F800000;   // the function's quick square root
    memcpy(&d, &bits, 4);
    volatile float d2 = d * d;
    return d2;
}
static int filter_passes(uint32_t part_mask, uint32_t mask) {   // the fading loop's own test (inline at +0xA7B)
    uint32_t u = mask & 0x600 ? mask & ~0x800u : mask | 0x800;
    if ((u & 0x600) == 0x600) u &= ~0x400u;
    return (part_mask & u) != 0;
}

static void build(int i, int by_hand) {
    struct model *m = &g_m[i];
    uint8_t *node = m->node = mem(0xD40), *entry = m->entry = mem(0x48), *params = m->params = mem(PARAMS);
    g_entries[i] = entry;
    U32(node, 0x1C) = NCASE, PTR(node, 0x20) = g_entries;
    uint8_t *scene = mem(0x20);   // +0 scene vtable, +0x10 the view: vtable, camera xyz
    PTR(scene, 0) = g_vt_scene, PTR(scene, 0x10) = g_vt_view;
    PTR(node, 0x30) = scene;
    F32(node, 0xA58) = 1.0f;
    for (int k = 0; k < 12; k++) m->matrix[k] = k % 5 == 0;
    // RIGID_PARAMS as the game's constructor leaves it (the fields the function or the fix reads), with a pose
    F32(params, 0) = 1.0f, U8(params, 0x34) = 1, F32(params, 0xA8) = 3.4028235e38f, F32(params, 0x30) = 0.5f, F32(params, 0x68) = 0.2f;
    uint8_t *pose = mem(12);
    U32(pose, 4) = 4, PTR(pose, 8) = mem(4 * 0x30);
    for (int k = 0; k < 4 * 12; k++) ((float *)PTR(pose, 8))[k] = by_hand ? (k % 12) % 5 == 0 : frand(-1, 1);
    PTR(params, 0x1C) = pose;
    m->given = 3.4028235e38f;
    if (by_hand) return;

    // the model's own box, the camera, where the model stands
    for (int k = 0; k < 3; k++) F32(entry, 0x30 + 4 * k) = frand(-1.5f, 0), F32(entry, 0x3C + 4 * k) = frand(0.2f, 2.5f);
    float cam[3] = {frand(-500, 500), frand(0, 80), frand(-500, 500)};
    memcpy(scene + 0x14, cam, 12);
    float ang = frand(0, 6.2831853f), dist = expf(frand(0.7f, 6.5f)), dir = frand(0, 6.2831853f);   // 2 m .. 665 m
    m->matrix[0] = cosf(ang), m->matrix[2] = sinf(ang), m->matrix[8] = -sinf(ang), m->matrix[10] = cosf(ang);
    m->matrix[3] = cam[0] + dist * cosf(dir), m->matrix[7] = cam[1] + frand(-0.2f, 0.2f) * dist, m->matrix[11] = cam[2] + dist * sinf(dir);
    if (rnd() % 10 < 3) F32(node, 0xA58) = frand(0.25f, 2.5f);
    if (rnd() % 10 < 2) F32(node, 0xA5C) = frand(-30, 30) * 10;
    if (rnd() % 10 < 4) U32(node, 0x9F0) = (rnd() & 0xE00) | (rnd() & 1);
    if (rnd() % 10 < 3) m->has_filter = 1, m->filter = rnd() & 0xE01;
    if (rnd() % 4 == 0) PTR(params, 0x1C) = NULL;
    if (rnd() % 5 == 0) m->given = (float[]){0, 500, 100, 30}[rnd() % 4];
    F32(params, 0xA8) = m->given;
    U32(params, 0x80) = (rnd() % 20 == 0 ? 0x20 : 0) | (rnd() & 0x40001);
    if (rnd() % 10 == 0) F32(params, 0x10) = frand(-200, 200);
    U8(params, 0x34) = rnd() & 1;
    m->clip = rnd() % 40 == 0;
    if (i % 50 == 49) {   // drawn with the game's own default RIGID_PARAMS (NULL given): this copy says what that holds
        memset(params, 0, PARAMS);
        F32(params, 0) = 1.0f, U8(params, 0x34) = 1, F32(params, 0x68) = 0.2f, m->given = F32(params, 0xA8) = 3.4028235e38f;
        for (int k = 0x38; k < 0x48; k += 4) F32(params, k) = 1.0f;
        for (int k = 0x5C; k < 0x68; k += 4) F32(params, k) = 1.0f;
        U32(params, 0x48) = (uint32_t)-1;
    }

    m->nlods = 1 + (int)(rnd() % 3);
    float reach = 0;
    for (int l = 0; l < m->nlods; l++) {
        reach += frand(30, 250);
        uint8_t *lod = m->lod[l] = new_lod((int)(rnd() % 11), reach * reach);
        U8(lod, 0x44) = rnd() % 12 != 0, U8(lod, 0x45) = rnd() & 1, U8(lod, 0x46) = rnd() & 1;
        for (uint32_t p = 0; p < U32(lod, 0x20); p++) {
            int kind = (int)(rnd() % 4);   // 0, 1 somewhere on the body, 2 over the body at head height, 3 off to the side
            float across = expf(frand(-3.5f, 1.0f));   // 0.03 m .. 2.7 m
            float ex = across * frand(0.2f, 0.7f), ey = across * frand(0.2f, 0.7f), ez = across * frand(0.2f, 0.7f);
            uint8_t *part = kind == 2   ? new_part(frand(-0.2f, 0.2f), frand(1.45f, 2.05f), frand(-0.25f, 0.25f), ex, ey, ez)
                            : kind == 3 ? new_part(frand(0.3f, 0.9f), frand(1.45f, 2.05f), frand(-0.25f, 0.25f), ex, ey, ez)
                                        : new_part(frand(-0.2f, 0.2f), frand(0.1f, 1.35f), frand(-0.25f, 0.25f), ex, ey, ez);
            if (rnd() % 20 == 0) U8(part, 0x18) = 0;
            U32(part, 0x6C) = rnd() & 0x30300, U32(part, 0xB0) = rnd() % 3 ? rnd() & 0xE01 : 0;
            F32(part, 0xE0) = frand(-1, 1), F32(part, 0xE4) = frand(-1, 1), F32(part, 0xE8) = frand(-1, 1);
            U8(part, 0xEC) = rnd() % 4 == 0;
            U32(part, 0x104) = rnd() % 3 ? (uint32_t)-1 : rnd() % 6;   // none, or a bone in or past the pose's 4
            ((void **)PTR(lod, 0x24))[p] = part;
        }
        if (rnd() % 3 == 0) {   // attach points: the function's third loop must see the same after a skipped part
            U32(lod, 0x2C) = 1 + rnd() % 2, PTR(lod, 0x30) = mem(8);
            ((uint32_t *)PTR(lod, 0x30))[0] = rnd() % 3, ((uint32_t *)PTR(lod, 0x30))[1] = rnd() % 3;
        }
    }
    U32(entry, 0x28) = (uint32_t)m->nlods, PTR(entry, 0x2C) = mem(12);
    memcpy(PTR(entry, 0x2C), m->lod, sizeof m->lod);
    if (rnd() & 1) {
        uint8_t *attach = mem(8);
        PTR(attach, 0) = g_vt_attach, U32(attach, 4) = (uint32_t)i;
        PTR(node, 0x9EC) = attach, PTR(node, 0x90) = mem(12);
        for (int k = 0; k < 3; k++) {
            float *pt = mem(16);
            U32(pt, 0) = 100 + (uint32_t)k, pt[1] = frand(-1, 1), pt[2] = frand(0, 2), pt[3] = frand(-1, 1);
            ((void **)PTR(node, 0x90))[k] = pt;
        }
    }
}
// what the function will do with model i, by this file's reading of it; 0: too close to one of its thresholds to say
static int expect(int i) {
    struct model *m = &g_m[i];
    const uint8_t *scene = PTR(m->node, 0x30);
    float scale = F32(m->node, 0xA58);
    m->pick = m->next = -1, m->d2 = 0, m->metric = 0;
    if (m->clip) return 1;
    if (m->given != 3.4028235e38f) m->metric = m->d2 = (scale * m->given) * (scale * m->given);
    else if (!(U32(m->params, 0x80) & 0x20)) {
        m->d2 = game_d2(m, (const float *)(scene + 0x14));
        volatile float sd = scale * sqrtf(m->d2), rest = F32(m->params, 0x10) + F32(m->node, 0xA5C);
        m->metric = rest + sd * sd;
    }
    if (m->nlods == 1 && !U32(m->lod[0], 0x20) && U32(m->lod[0], 0x2C)) return m->pick = 0, 1;
    for (int l = 0; l < m->nlods; l++) {
        float thr = F32(m->lod[l], 0x38);
        if (fabsf(m->metric - thr) < 1e-3f * thr) return 0;
        if (m->metric < thr && U8(m->lod[l], 0x44)) {
            m->pick = l;
            if (U8(m->lod[l], 0x45) && l < m->nlods - 1) m->next = l + 1;
            break;
        }
    }
    return 1;
}
// The rule, from its definition: 1 this part is left out, 0 it is drawn, -1 within rounding of the threshold.
static int rule(const struct model *m, const uint8_t *part, float px) {
    if (!g_partcull_on || !PTR(m->params, 0x1C) || m->given != 3.4028235e38f || !U8(part, 0x18)) return 0;
    double dx = (double)F32(part, 0x28) - F32(part, 0x1C), dy = (double)F32(part, 0x2C) - F32(part, 0x20), dz = (double)F32(part, 0x30) - F32(part, 0x24);
    double across2 = dx * dx + dy * dy + dz * dz;
    if (across2 != 1.0 && fabs(across2 - 1.0) < 1e-6) return -1;
    if (across2 >= 1.0) return 0;
    double cx = ((double)F32(part, 0x1C) + F32(part, 0x28)) / 2, cy = ((double)F32(part, 0x20) + F32(part, 0x2C)) / 2;
    double cz = ((double)F32(part, 0x24) + F32(part, 0x30)) / 2;
    int head = fabs(cx) < 0.25 && fabs(cz) < 0.3 && cy > 1.4 && cy < 2.1;
    if (fabs(fabs(cx) - 0.25) < 1e-4 || fabs(fabs(cz) - 0.3) < 1e-4 || fabs(cy - 1.4) < 1e-4 || fabs(cy - 2.1) < 1e-4) return -1;
    double t = (head ? 9.0 : px) * F32(m->node, 0xA58) / 2607.0, limit = t * t * m->d2;
    if (fabs(across2 - limit) <= 1e-4 * limit) return -1;
    return across2 < limit;
}

static void(__thiscall *g_add)(void *node, uint32_t handle, const float *matrix, const void *clip, const uint32_t *filter, const uint8_t *params, uint32_t flag);
static void run(int i) {
    static const uint32_t shown[2] = {0, 1};
    struct model *m = &g_m[i];
    g_n[i] = 0;
    g_add(m->node, (uint32_t)i, m->matrix, &shown[m->clip], m->has_filter ? &m->filter : NULL, i % 50 == 49 ? NULL : m->params, (uint32_t)i & 1);
}
// the bytes of a RIGID_PARAMS its copy constructor (0x10DD150) copies and the fading loop writes field by field (the
// rest of the function's copies is whatever the stack held)
static int same_params(const uint8_t *a, const uint8_t *b) {
    static const struct { unsigned from, to; } r[] = {{0, 0x35}, {0x38, 0xB9}, {0xBC, 0xC4}};
    for (unsigned k = 0; k < 3; k++)
        if (memcmp(a + r[k].from, b + r[k].from, r[k].to - r[k].from)) return 0;
    return 1;
}
static int same_call(const struct call *a, const struct call *b) {
    return a->part == b->part && a->handle == b->handle && a->flag == b->flag && a->clip == b->clip && !memcmp(a->m, b->m, sizeof a->m) &&
           same_params(a->params, b->params);
}

static struct call *g_ref;   // the unpatched function's calls
static int g_ref_n[NCASE], g_sure[NCASE];
static int g_first, g_last;  // the models a pass covers
static volatile LONG g_next;
static DWORD WINAPI worker(void *arg) {
    (void)arg;
    t_tls[0x314] = 0;
    for (LONG i; (i = InterlockedIncrement(&g_next) - 1) < g_last;)
        if (g_sure[i]) run((int)i);
    return 0;
}
// one pass over the models with culling as set; returns the number of parts left out; counts what the panel will show
static unsigned g_maybe;     // parts within rounding of the threshold that the game's filter leaves out anyway: skipped or not, nothing shows
static unsigned g_fading;    // parts left out in the fading level's loop
static unsigned pass(const char *what, float px, int threads, unsigned *want_parts, unsigned *want_forced, unsigned *unsure) {
    unsigned skipped = 0;
    *want_parts = *want_forced = *unsure = g_maybe = g_fading = 0;
    g_next = g_first;
    if (threads > 1) {
        HANDLE th[8];
        for (int t = 0; t < threads; t++) th[t] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        WaitForMultipleObjects((DWORD)threads, th, TRUE, INFINITE);
        for (int t = 0; t < threads; t++) CloseHandle(th[t]);
    } else worker(NULL);
    for (int i = g_first; i < g_last; i++) {
        struct model *m = &g_m[i];
        const struct call *ref = &g_ref[i * MAXCALL], *got = &g_rec[i * MAXCALL];
        if (!g_sure[i]) continue;   // too close to a detail threshold to predict: not run again
        int r = 0, g = 0, bad = 0;
        for (int loop = 0; loop < 2 && !bad; loop++) {
            int l = loop ? m->next : m->pick;
            if (l < 0) continue;
            uint32_t mask = U32(m->node, 0x9F0) | (m->has_filter ? m->filter : 0);
            for (uint32_t p = 0; p < U32(m->lod[l], 0x20) && !bad; p++) {
                const uint8_t *part = ((void **)PTR(m->lod[l], 0x24))[p];
                int drawn_unpatched = !loop || !mask || !U32(part, 0xB0) || filter_passes(U32(part, 0xB0), mask);
                int out = rule(m, part, px);
                ++*want_parts;
                if (g_partcull_on && PTR(m->params, 0x1C) && m->given != 3.4028235e38f) ++*want_forced;
                if (out < 0) {   // either answer: follow what the function did
                    ++*unsure;
                    out = drawn_unpatched && !(g < g_n[i] && got[g].part == part);
                    g_maybe += !drawn_unpatched;
                }
                skipped += (unsigned)out, g_fading += (unsigned)(out && loop);
                if (!drawn_unpatched) continue;
                if (r >= g_ref_n[i] || ref[r].part != part) { bad = 1; break; }   // (pass 1 has checked the unpatched run)
                if (!out) {
                    if (g >= g_n[i] || !same_call(&got[g], &ref[r])) bad = 2;
                    g++;
                }
                r++;
            }
        }
        for (; !bad && r < g_ref_n[i]; r++, g++)   // the attach points after the two loops
            if (g >= g_n[i] || !same_call(&got[g], &ref[r])) bad = 3;
        if (!bad && g != g_n[i]) bad = 4;
        CHECK(!bad, "%s: model %d (level %d, fading %d, %d calls unpatched, %d now): %s", what, i, m->pick, m->next, g_ref_n[i], g_n[i],
              bad == 1 ? "the unpatched calls are not the expected ones" : bad == 2 ? "a part that must be drawn is missing or its arguments differ"
              : bad == 3 ? "the attach points differ" : "more calls than expected");
        if (t_failed > 20) return skipped;
    }
    return skipped;
}

static DWORD WINAPI watchdog(void *arg) {   // a stub that sends the function to the wrong place can make it loop for ever
    (void)arg;
    Sleep(60000);
    printf("FAIL: the game's function did not come back within a minute\n");
    ExitProcess(5);
}
struct by_hand { const char *what; float across[3], centre[3], dist, scale, given, px; int pose, on, flag20, boxed, drawn; };
int main(int argc, char **argv) {
    t_game(argc, argv);
    t_tls[0x314] = 0;
    CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    uint8_t *f = site(&S_add_instance);
    CHECK(f && site(&S_part_box), "the game's code is not the known one");
    if (t_failed) return t_done("cull");
    g_add = (void *)f;
    // what the function needs around it: its default RIGID_PARAMS counts as built (the game's own constructor builds it
    // here), and the engine object get_lod asks for a forced detail level says "none"
    uint8_t *get_lod = call_target(f + 0x29B);
    static void *engine = g_vt_engine;
    void **engine_global = *(void ***)(get_lod + 0x34);   // mov ecx, [engine] at get_lod +0x32
    *engine_global = &engine;
    **(int32_t **)(f + 0x49) = INT32_MIN;
    ((void(__thiscall *)(void *))call_target(f + 0x12B3))(*(void **)(f + 0x3A));
    g_none = **(uint32_t **)(f + 0xEC);
    CHECK(g_none == 0x7F7FFFFF, "the function's \"no distance given\" value is %08X", g_none);
    g_vt_part[0xD4 / 4] = part_bone, g_vt_part[0x118 / 4] = part_add;
    g_vt_scene[0x28 / 4] = scene_view, g_vt_view[0x3C / 4] = view_position, g_vt_attach[0x60 / 4] = attach_add, g_vt_engine[0x7C / 4] = engine_forced_lod;
    g_entries = mem(4 * NCASE);
    g_ref = VirtualAlloc(NULL, 2 * NCASE * MAXCALL * sizeof *g_ref, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_rec = g_ref;
    enum { HAND = 24 };   // the first models are the cases by hand, the rest random
    for (int i = 0; i < NCASE; i++) build(i, i < HAND);

    // 5 (set up first: they run with the others). One part each; a model with one level that reaches 2 km.
    static const struct by_hand hand[HAND] = {
        // a belt 0.33 m across: on screen 0.3317 * 2607 / distance = 27.0 px at 32 m, 13.5 px at 64 m
        {"belt 32 m, light: 27 px", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 32, 1, -1, 16, 1, 1, 0, 1, 1},
        {"belt 32 m, normal: 27 px", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 32, 1, -1, 22, 1, 1, 0, 1, 1},
        {"belt 32 m, strong: 27 px < 28", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 32, 1, -1, 28, 1, 1, 0, 1, 0},
        {"belt 64 m, light: 13.5 px < 16", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 64, 1, -1, 16, 1, 1, 0, 1, 0},
        // a pouch 0.2 m across: 16.3 px at 32 m
        {"pouch 32 m, light: 16.3 px", {0.11547f, 0.11547f, 0.11547f}, {0.2f, 1.0f, 0.1f}, 32, 1, -1, 16, 1, 1, 0, 1, 1},
        {"pouch 32 m, normal: 16.3 px < 22", {0.11547f, 0.11547f, 0.11547f}, {0.2f, 1.0f, 0.1f}, 32, 1, -1, 22, 1, 1, 0, 1, 0},
        // a helmet 0.4455 m across, over the body at head height: 18.1 px at 64 m, 4.5 px at 256 m; its own 9 px
        {"helmet 64 m, strong: 18 px, a head", {0.24f, 0.25f, 0.28f}, {0, 1.725f, 0}, 64, 1, -1, 28, 1, 1, 0, 1, 1},
        {"helmet 256 m, light: 4.5 px < 9", {0.24f, 0.25f, 0.28f}, {0, 1.725f, 0}, 256, 1, -1, 16, 1, 1, 0, 1, 0},
        {"the same box off to the side 64 m, normal: 18 px < 22", {0.24f, 0.25f, 0.28f}, {0.42f, 1.725f, 0}, 64, 1, -1, 22, 1, 1, 0, 1, 0},
        {"the same box at hip height 64 m, normal", {0.24f, 0.25f, 0.28f}, {0, 1.0f, 0}, 64, 1, -1, 22, 1, 1, 0, 1, 0},
        // 1 m and more across: always drawn
        {"spear 2.4 m, 1024 m away", {0.04f, 2.4f, 0.04f}, {0, 1.2f, 0}, 1024, 1, -1, 28, 1, 1, 0, 1, 1},
        {"a part exactly 1 m across, 1024 m away", {1.0f, 0, 0}, {0, 1.0f, 0}, 1024, 1, -1, 28, 1, 1, 0, 1, 1},
        // what is never left out
        {"belt 64 m, not animated (no pose)", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 64, 1, -1, 22, 0, 1, 0, 1, 1},
        {"belt 64 m, culling switched off", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 64, 1, -1, 22, 1, 0, 0, 1, 1},
        {"belt, a distance given: 500 (as the game's own callers give)", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 8, 1, 500, 22, 1, 1, 0, 1, 1},
        {"belt, distance given: 100", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 8, 1, 100, 22, 1, 1, 0, 1, 1},
        {"belt, distance given: 0", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 512, 1, 0, 22, 1, 1, 0, 1, 1},
        {"belt 512 m, no camera distance wanted (flag 20h)", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 512, 1, -1, 22, 1, 1, 1, 1, 1},
        {"belt 512 m, a part whose box is not set", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 512, 1, -1, 22, 1, 1, 0, 0, 1},
        // the game's own scale for the field of view (camera fov / default fov): half the angle, twice the size
        {"belt 64 m at half the field of view: 27 px, normal", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 64, 0.5f, -1, 22, 1, 1, 0, 1, 1},
        {"belt 32 m at twice the field of view: 13.5 px, light", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 32, 2, -1, 16, 1, 1, 0, 1, 0},
        {"belt 1 m away, strong", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 1, 1, -1, 28, 1, 1, 0, 1, 1},
        {"belt 4096 m, normal", {0.3f, 0.1f, 0.1f}, {0, 0.95f, 0}, 4096, 1, -1, 22, 1, 1, 0, 1, 0},
        {"pouch 16 m, strong: 32.6 px", {0.11547f, 0.11547f, 0.11547f}, {0.2f, 1.0f, 0.1f}, 16, 1, -1, 28, 1, 1, 0, 1, 1},
    };
    for (int i = 0; i < HAND; i++) {
        struct model *m = &g_m[i];
        const struct by_hand *h = &hand[i];
        m->nlods = 1, m->lod[0] = new_lod(1, 1e9f);
        uint8_t *part = new_part(h->centre[0], h->centre[1], h->centre[2], h->across[0], h->across[1], h->across[2]);
        ((void **)PTR(m->lod[0], 0x24))[0] = part;
        U8(part, 0x18) = (uint8_t)h->boxed;
        U32(m->entry, 0x28) = 1, PTR(m->entry, 0x2C) = mem(4);
        *(void **)PTR(m->entry, 0x2C) = m->lod[0];
        for (int k = 0; k < 3; k++) F32(m->entry, 0x30 + 4 * k) = -1, F32(m->entry, 0x3C + 4 * k) = 1;   // centred: the distance is exact
        m->matrix[11] = h->dist;
        F32(m->node, 0xA58) = h->scale;
        if (h->given >= 0) m->given = F32(m->params, 0xA8) = h->given;
        if (!h->pose) PTR(m->params, 0x1C) = NULL;
        if (h->flag20) U32(m->params, 0x80) = 0x20;
    }

    // 1. the unpatched function
    int unsure_lod = 0, calls = 0;
    for (int i = 0; i < NCASE; i++) {
        struct model *m = &g_m[i];
        g_sure[i] = expect(i);
        run(i);
        g_ref_n[i] = g_n[i];
        calls += g_n[i];
        CHECK(g_n[i] <= MAXCALL, "model %d: %d calls", i, g_n[i]);
        if (!g_sure[i]) { unsure_lod++; continue; }
        const struct call *c = &g_ref[i * MAXCALL];
        int n = 0, ok = 1;
        uint32_t mask = U32(m->node, 0x9F0) | (m->has_filter ? m->filter : 0);
        for (int loop = 0; loop < 2; loop++) {
            int l = loop ? m->next : m->pick;
            for (uint32_t p = 0; l >= 0 && p < U32(m->lod[l], 0x20); p++) {
                const uint8_t *part = ((void **)PTR(m->lod[l], 0x24))[p];
                if (loop && mask && U32(part, 0xB0) && !filter_passes(U32(part, 0xB0), mask)) continue;
                ok &= n < g_n[i] && c[n].part == part && c[n].handle == (uint32_t)i && c[n].flag == ((uint32_t)i & 1);
                // the parameters handed on: the caller's, with (first loop) the squared camera distance at +0xC0
                if (ok && !loop) ok &= F32(c[n].params, 0xC0) == m->d2 && U32(c[n].params, 0xA8) == U32(m->params, 0xA8) &&
                                       PTR(c[n].params, 0x1C) == PTR(m->params, 0x1C) && U32(c[n].params, 0x80) == (U32(m->params, 0x80) | U32(part, 0x6C));
                n++;
            }
        }
        if (m->pick >= 0 && PTR(m->node, 0x9EC) && U8(m->params, 0x34)) n += (int)U32(m->lod[m->pick], 0x2C);
        CHECK(ok && n == g_n[i], "unpatched, model %d: level %d, fading %d, metric %g, d2 %g (function: %g): %d calls expected, %d made%s", i, m->pick, m->next,
              (double)m->metric, (double)m->d2, g_n[i] ? (double)F32(c[0].params, 0xC0) : -1.0, n, g_n[i], ok ? "" : ", or not the expected ones");
        if (t_failed > 10) break;
    }
    printf("unpatched: %d models, %d calls to parts and attach points; %d models too close to a detail threshold to predict\n", NCASE, calls, unsure_lod);
    CHECK(calls > 4 * NCASE && unsure_lod < NCASE / 50, "the models do not exercise the function");
    if (t_failed) return t_done("cull");

    // 2. the fix goes in; switched off it changes nothing
    uint8_t before[0x12CA];
    memcpy(before, f, sizeof before);
    CHECK(cull_install() == 1, "cull_install");
    int changed = 0;
    for (unsigned k = 0; k < sizeof before; k++) changed += before[k] != f[k] && !(k >= 0x430 && k < 0x436) && !(k >= 0xA63 && k < 0xA6A);
    CHECK(!changed && f[0x430] == 0xE9 && f[0xA63] == 0xE9 && f[0x435] == 0x90 && f[0xA68] == 0x90 && f[0xA69] == 0x90,
          "the function's bytes outside the two sites (6 and 7 bytes) changed (%d), or the sites are not jumps", changed);
    g_rec = g_ref + NCASE * MAXCALL;
    unsigned p0, s0, p1, s1, f0, want_parts, want_forced, unsure, skipped;
    g_first = 0, g_last = NCASE;
    InterlockedExchange(&g_partcull_on, 0);
    partcull_counts(&p0, &s0), f0 = partcull_forced();
    skipped = pass("culling off", 22, 1, &want_parts, &want_forced, &unsure);
    partcull_counts(&p1, &s1);
    for (int i = 0; i < NCASE && !t_failed; i++) {
        if (!g_sure[i]) continue;
        CHECK(g_n[i] == g_ref_n[i], "culling off, model %d: %d calls, unpatched %d", i, g_n[i], g_ref_n[i]);
        for (int k = 0; k < g_n[i] && !t_failed; k++) CHECK(same_call(&g_rec[i * MAXCALL + k], &g_ref[i * MAXCALL + k]), "culling off, model %d: call %d differs", i, k);
    }
    CHECK(skipped == 0 && s1 == s0 && partcull_forced() == f0 && p1 - p0 == want_parts && want_parts > 3 * NCASE,
          "culling off: %u parts left out, counters %u parts (%u looped over), %u skipped, %u forced", skipped, p1 - p0, want_parts, s1 - s0, partcull_forced() - f0);
    printf("culling off: %u parts, every call as unpatched\n", p1 - p0);

    // 3. on: the random models at each setting, 4. normal again from 8 threads; the cases by hand at their own setting
    static const float px[4] = {16, 22, 28, 22};
    unsigned at[4];
    g_first = HAND;
    for (int k = 0; k < 4 && !t_failed; k++) {
        InterlockedExchange(&g_partcull_on, 1), g_partcull_px = px[k];
        partcull_counts(&p0, &s0), f0 = partcull_forced();
        at[k] = skipped = pass(k == 3 ? "8 threads" : "culling on", px[k], k == 3 ? 8 : 1, &want_parts, &want_forced, &unsure);
        partcull_counts(&p1, &s1);
        CHECK(p1 - p0 == want_parts && s1 - s0 >= skipped && s1 - s0 <= skipped + g_maybe && partcull_forced() - f0 == want_forced,
              "%g px: counters %u parts, %u skipped, %u forced; expected %u, %u, %u", (double)px[k], p1 - p0, s1 - s0, partcull_forced() - f0, want_parts,
              skipped, want_forced);
        CHECK(unsure * 200 < want_parts, "%u of %u parts within rounding of the threshold", unsure, want_parts);
        printf("%s, %g px: %u of %u parts left out, %u of them in a fading level (%u at a given distance left alone, %u within rounding of the threshold)\n",
               k == 3 ? "8 threads" : "culling on", (double)px[k], skipped, want_parts, g_fading, want_forced, unsure);
        CHECK(g_fading > 100, "the fading level's loop is hardly exercised: %u parts left out there", g_fading);
    }
    CHECK(at[0] > NCASE / 4 && at[0] < at[1] && at[1] < at[2] && at[3] == at[1], "parts left out at 16 / 22 / 28 / 22 px: %u %u %u %u", at[0], at[1], at[2], at[3]);
    unsigned forced_hand = partcull_forced();
    for (int i = 0; i < HAND; i++) {
        InterlockedExchange(&g_partcull_on, hand[i].on), g_partcull_px = hand[i].px;
        g_first = i, g_last = i + 1;
        partcull_counts(&p0, &s0);
        skipped = pass(hand[i].what, hand[i].px, 1, &want_parts, &want_forced, &unsure);
        partcull_counts(&p1, &s1);
        CHECK(g_ref_n[i] == 1 && g_n[i] == hand[i].drawn && skipped == !hand[i].drawn && !unsure && p1 - p0 == 1 && s1 - s0 == skipped,
              "%s: drawn %d (expected %d); counters %u parts, %u skipped", hand[i].what, g_n[i], hand[i].drawn, p1 - p0, s1 - s0);
    }
    CHECK(partcull_forced() - forced_hand == 3, "the three parts with a given distance are counted as left alone: %u", partcull_forced() - forced_hand);
    return t_done("cull");
}
