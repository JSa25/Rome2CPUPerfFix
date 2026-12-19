// Writes src/helper.bc.h: the add-on helper side's shaders (src/helper.c), compiled here at build time, so the game needs
// no shader compiler. The compiler is Windows' own d3dcompiler_47.dll. The bodies are the old heapfix/fgbridge.c's
// (cs_src, sharp_src, fill_src, react_src, up_src); only their constants moved into one buffer of 144 bytes that every
// pass shares (helper.c's struct consts): reproj c0-c3, fill c4, mask c5-c6, sharpening c7, render size + jitter c8.
// build and run (from rewrite/enginefix32, CC = the i686 clang of build.sh):
//   $CC -O2 -w -static -o build/helper_gen.exe tools/helper_gen.c && ./build/helper_gen.exe > src/helper.bc.h
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#define NL "\x0a"

// Depth -> R32F and the camera's motion vectors (previous minus current pixel, from prev_vp x inverse(vp) made on the CPU
// in double). Under a negative jitter the render's last column / row was never drawn: its depth is the neighbour's.
static const char mv[] =
    "cbuffer B : register(b0) { row_major float4x4 reproj : packoffset(c0); float2 size : packoffset(c8); float2 jit : packoffset(c8.z); };" NL
    "Texture2D<float> dep : register(t0);" NL
    "RWTexture2D<float> d32 : register(u0);" NL
    "RWTexture2D<float2> mv : register(u1);" NL
    "[numthreads(8, 8, 1)] void cs(uint3 id : SV_DispatchThreadID) {" NL
    "  if (id.x >= (uint)size.x || id.y >= (uint)size.y) return;" NL
    "  uint2 s = id.xy;" NL
    "  if (jit.x < 0 && s.x == (uint)size.x - 1 && s.x) s.x--;" NL
    "  if (jit.y < 0 && s.y == (uint)size.y - 1 && s.y) s.y--;" NL
    "  float z = dep[s];" NL
    "  d32[id.xy] = z;" NL
    "  float2 cur = float2(id.xy) + 0.5 - jit;" NL
    "  float2 ndc = float2(cur.x / size.x * 2 - 1, 1 - cur.y / size.y * 2);" NL
    "  float4 p = mul(reproj, float4(ndc, z, 1)); p.xy /= p.w;" NL
    "  float2 prev = float2((p.x * 0.5 + 0.5) * size.x, (0.5 - p.y * 0.5) * size.y);" NL
    "  mv[id.xy] = prev - cur; }" NL;

// AMD FidelityFX RCAS (robust contrast-adaptive sharpening, MIT licence); k.x = con = exp2(-stops).
static const char sharp[] =
    "Texture2D<float4> src : register(t0);" NL
    "RWTexture2D<float4> dst : register(u0);" NL
    "cbuffer c : register(b0) { float4 k : packoffset(c7); }" NL
    "float3 at(int2 p, int2 m) { return src[clamp(p, int2(0, 0), m)].rgb; }" NL
    "[numthreads(8, 8, 1)] void cs(uint3 id : SV_DispatchThreadID) {" NL
    "  uint w, h; src.GetDimensions(w, h);" NL
    "  if (id.x >= w || id.y >= h) return;" NL
    "  int2 p = int2(id.xy), m = int2(w - 1, h - 1);" NL
    "  float3 b = at(p + int2(0, -1), m), d = at(p + int2(-1, 0), m), f = at(p + int2(1, 0), m), hh = at(p + int2(0, 1), m);" NL
    "  float4 e4 = src[p];" NL
    "  float3 mn4 = min(min(b, d), min(f, hh)), mx4 = max(max(b, d), max(f, hh));" NL
    "  float3 hitMin = min(mn4, e4.rgb) / (4.0 * mx4 + 1e-6), hitMax = (1.0 - max(mx4, e4.rgb)) / (4.0 * mn4 - 4.0 - 1e-6);" NL
    "  float3 lobeRGB = max(-hitMin, hitMax);" NL
    "  float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * k.x;" NL
    "  dst[p] = float4((lobe * (b + d + f + hh) + e4.rgb) / (4.0 * lobe + 1.0), e4.a);" NL
    "}" NL;

// Hole fill after the per-object pass (AMD backends): a pixel without motion of its own takes that of the nearest pixel
// with it (rings 1, 2, 3, 4, 8, 12 px, 8 directions) at nearly the same depth (1 - d within tol); with FSR upscaling the
// moving pixels go to unitk in the reactive mask. cam: camera-only vectors, obj: after the pass.
static const char fill[] =
    "Texture2D<float2> cam : register(t0);" NL
    "Texture2D<float2> obj : register(t1);" NL
    "RWTexture2D<float2> dst : register(u0);" NL
    "RWTexture2D<float> dep : register(u1);" NL
    "RWTexture2D<unorm float> rct : register(u2);" NL
    "cbuffer c : register(b0) { uint2 size : packoffset(c4); float tol : packoffset(c4.z); float unitk : packoffset(c4.w); }" NL
    "bool own(int2 q) { return any(abs(obj[q] - cam[q]) > 0.05); }" NL
    "[numthreads(8, 8, 1)] void cs(uint3 id : SV_DispatchThreadID) {" NL
    "  int2 p = int2(id.xy);" NL
    "  if (id.x >= size.x || id.y >= size.y) return;" NL
    "  if (own(p)) { if (unitk > 0) rct[p] = max(rct[p], unitk); return; }" NL
    "  float zp = 1 - dep[p];" NL
    "  if (zp <= 0) return;" NL
    "  const int2 dir[8] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, -1), int2(1, -1), int2(-1, 1) };" NL
    "  const int ring[6] = { 1, 2, 3, 4, 8, 12 };" NL
    "  [loop] for (int r = 0; r < 6; r++) {" NL
    "    float best = tol; float2 v = 0;" NL
    "    [unroll] for (int k = 0; k < 8; k++) {" NL
    "      int2 q = p + dir[k] * ring[r];" NL
    "      if (q.x < 0 || q.y < 0 || q.x >= (int)size.x || q.y >= (int)size.y || !own(q)) continue;" NL
    "      float e = abs((1 - dep[q]) / zp - 1);" NL
    "      if (e < best) { best = e; v = obj[q]; }" NL
    "    }" NL
    "    if (best < tol) { dst[p] = v; if (unitk > 0) rct[p] = max(rct[p], unitk); return; }" NL
    "  }" NL
    "}" NL;

// AMD FSR's reactive mask: where the transparent effects changed the scene, relative to its brightness, up to cap.
static const char react[] =
    "Texture2D<float3> opq : register(t0);" NL
    "Texture2D<float3> cur : register(t1);" NL
    "RWTexture2D<unorm float> dst : register(u0);" NL
    "cbuffer c : register(b0) { uint2 size : packoffset(c5); float scale : packoffset(c5.z); float cap : packoffset(c5.w); float floor_ : packoffset(c6); }" NL
    "[numthreads(8, 8, 1)] void cs(uint3 id : SV_DispatchThreadID) {" NL
    "  if (id.x >= size.x || id.y >= size.y) return;" NL
    "  float3 a = opq[id.xy], b = cur[id.xy], d = abs(b - a);" NL
    "  float l = max(max(max(a.r, a.g), a.b), max(max(b.r, b.g), b.b));" NL
    "  float r = max(max(d.r, d.g), d.b) / (l + 0.05);" NL
    "  dst[id.xy] = min(cap, saturate(scale * (r - floor_) / (1 - floor_)));" NL
    "}" NL;

// Depth back to full size below native: a full-screen triangle writes each pixel's depth from the nearest render pixel.
static const char up[] =
    "Texture2D<float> d : register(t0);" NL
    "cbuffer c : register(b0) { float4 sz : packoffset(c8); }" NL
    "float4 vs(uint i : SV_VertexID) : SV_Position { float2 t = float2((i << 1) & 2, i & 2); return float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }" NL
    "float ps(float4 p : SV_Position) : SV_Depth { uint w, h; d.GetDimensions(w, h); return d.Load(int3(p.xy * sz.xy / float2(w, h), 0)); }" NL;

typedef struct Blob { struct BlobVtbl { void *qi, *addref, *release; void *(__stdcall *ptr)(struct Blob *); SIZE_T(__stdcall *size)(struct Blob *); } *v; } Blob;
typedef HRESULT(WINAPI *Compile)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, Blob **, Blob **);
typedef HRESULT(WINAPI *Strip)(const void *, SIZE_T, UINT, Blob **);
static Strip strip;

static int one(Compile compile, const char *src, const char *entry, const char *target, unsigned flags, const char *name) {
    Blob *b = NULL, *err = NULL, *s = NULL;
    if (FAILED(compile(src, strlen(src), "helper", NULL, NULL, entry, target, flags, 0, &b, &err)) || !b ||
        FAILED(strip(b->v->ptr(b), b->v->size(b), 1 | 2 | 4, &s))) {   // reflection, debug, test blobs: D3D needs none of them
        fprintf(stderr, "gen: %s does not compile: %s\n", name, err ? (const char *)err->v->ptr(err) : "?");
        return 0;
    }
    const unsigned char *p = s->v->ptr(s);
    SIZE_T n = s->v->size(s);
    printf("static const unsigned char %s[%u] = {", name, (unsigned)n);
    for (SIZE_T i = 0; i < n; i++) printf("%s%u", i % 32 ? "," : i ? ",\n    " : "\n    ", p[i]);
    printf("};\n");
    return 1;
}

int main(void) {
    enum { O3 = 1 << 15 };   // D3DCOMPILE_OPTIMIZATION_LEVEL3, as the old code compiled them (the depth upscale with 0)
    HMODULE m = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    Compile compile = m ? (Compile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    strip = m ? (Strip)(void *)GetProcAddress(m, "D3DStripShader") : NULL;
    if (!compile || !strip) return fprintf(stderr, "gen: no d3dcompiler_47.dll\n"), 1;
    _setmode(_fileno(stdout), _O_BINARY);
    printf("// Written by tools/helper_gen.c (four cs_5_0, vs_5_0, ps_5_0 from the HLSL there). Do not edit.\n");
    return one(compile, mv, "cs", "cs_5_0", O3, "hb_mv") && one(compile, sharp, "cs", "cs_5_0", O3, "hb_sharp") &&
           one(compile, fill, "cs", "cs_5_0", O3, "hb_fill") && one(compile, react, "cs", "cs_5_0", O3, "hb_react") &&
           one(compile, up, "vs", "vs_5_0", 0, "hb_up_vs") && one(compile, up, "ps", "ps_5_0", 0, "hb_up_ps") ? 0 : 1;
}
