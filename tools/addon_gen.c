// Writes src/addon.bc.h: the add-on game side's one pass of its own (src/addon.c crop_depth: the top-left corner of a
// depth texture into an R32_FLOAT target, for the water reflection's screen-space pass and the terrain's page touch below
// native size), compiled here at build time so the game needs no shader compiler. The compiler is Windows' own
// d3dcompiler_47.dll. The bodies are the 2.4.1 add-on's (Rome2\src\bridgeprobe.c, its "ssrcrop" source, compiled there at
// run time as vs_5_0 / ps_5_0).
// build and run (from rewrite/enginefix32, CC = the i686 clang of build.sh):
//   $CC -O2 -w -static -o build/addon_gen.exe tools/addon_gen.c && ./build/addon_gen.exe > src/addon.bc.h
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#define NL "\x0a"

// a full-screen triangle from the vertex index (no vertex buffer, no input layout)
static const char vs[] =
    "float4 vs(uint i : SV_VertexID) : SV_Position {" NL
    "  float2 t = float2((i << 1) & 2, i & 2);" NL
    "  return float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }" NL;
// each pixel of the target is the depth at the same pixel: the viewport (the corner's size) does the crop
static const char ps[] =
    "Texture2D<float> d : register(t0);" NL
    "float ps(float4 p : SV_Position) : SV_Target { return d.Load(int3(p.xy, 0)); }" NL;

typedef struct Blob { struct BlobVtbl { void *qi, *addref, *release; void *(__stdcall *ptr)(struct Blob *); SIZE_T(__stdcall *size)(struct Blob *); } *v; } Blob;
typedef HRESULT(WINAPI *Compile)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, Blob **, Blob **);
typedef HRESULT(WINAPI *Strip)(const void *, SIZE_T, UINT, Blob **);
static Strip strip;

static int one(Compile compile, const char *src, const char *entry, const char *target, const char *name) {
    Blob *b = NULL, *err = NULL, *s = NULL;
    if (FAILED(compile(src, strlen(src), "addon", NULL, NULL, entry, target, 0, 0, &b, &err)) || !b ||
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
    HMODULE m = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    Compile compile = m ? (Compile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    strip = m ? (Strip)(void *)GetProcAddress(m, "D3DStripShader") : NULL;
    if (!compile || !strip) return fprintf(stderr, "gen: no d3dcompiler_47.dll\n"), 1;
    _setmode(_fileno(stdout), _O_BINARY);
    printf("// Written by tools/addon_gen.c (vs_5_0, ps_5_0 from the HLSL there). Do not edit.\n");
    return one(compile, vs, "vs", "vs_5_0", "addon_crop_vs") && one(compile, ps, "ps", "ps_5_0", "addon_crop_ps") ? 0 : 1;
}
