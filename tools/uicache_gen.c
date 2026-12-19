// Writes src/uicache.bc.h: the shaders the battle UI cache shows its textures with, compiled here, at build time, so the
// fix needs no shader compiler in the game. The compiler is Windows' own d3dcompiler_47.dll.
// build and run (from rewrite/enginefix32, CC = the i686 clang of build.sh):
//   $CC -O2 -w -static -mwindows -o build/uicache_gen.exe tools/uicache_gen.c
//   ./build/uicache_gen.exe > src/uicache.bc.h
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#define NL "\x0a"

// One triangle over the viewport (the panel's box on the target). The textures are the target's size, so each pixel
// reads the texel at its own place on the target (SV_Position). ps: what the panel adds (drawn over black) and what it
// keeps of the scene (drawn over white, minus that), colour and alpha alike, for a blend "target x keep + add"
// (dual-source). limit: the texel of the texture at t0 as it is (the panel drawn over white on a target of the game's
// kind), for a blend "the least of target and this".
static const char hlsl[] =
    "float4 vs(uint i : SV_VertexID) : SV_Position { float2 uv = float2((i << 1) & 2, i & 2); return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }" NL
    "Texture2D black : register(t0); Texture2D white : register(t1);" NL
    "struct O { float4 add : SV_Target0; float4 keep : SV_Target1; };" NL
    "O ps(float4 p : SV_Position) { int3 at = int3(p.xy, 0); O o; o.add = black.Load(at); o.keep = white.Load(at) - o.add; return o; }" NL
    "float4 limit(float4 p : SV_Position) : SV_Target { return black.Load(int3(p.xy, 0)); }" NL;

typedef struct Blob { struct BlobVtbl { void *qi, *addref, *release; void *(__stdcall *ptr)(struct Blob *); SIZE_T(__stdcall *size)(struct Blob *); } *v; } Blob;
typedef HRESULT(WINAPI *Compile)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, Blob **, Blob **);

static int one(Compile compile, const char *entry, const char *target, const char *name) {
    Blob *b = NULL, *err = NULL;
    if (FAILED(compile(hlsl, strlen(hlsl), "uicache", NULL, NULL, entry, target, 1 << 15 /* D3DCOMPILE_OPTIMIZATION_LEVEL3 */, 0, &b, &err)) || !b) {
        fprintf(stderr, "uicache_gen: %s does not compile: %s\n", entry, err ? (const char *)err->v->ptr(err) : "?");
        return 0;
    }
    const unsigned char *p = b->v->ptr(b);
    SIZE_T n = b->v->size(b);
    printf("static const unsigned char %s[%u] = {", name, (unsigned)n);
    for (SIZE_T i = 0; i < n; i++) printf("%s%u", i % 32 ? "," : i ? ",\n    " : "\n    ", p[i]);
    printf("};\n");
    return 1;
}

int main(void) {
    HMODULE m = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    Compile compile = m ? (Compile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    if (!compile) return fprintf(stderr, "uicache_gen: no d3dcompiler_47.dll\n"), 1;
    _setmode(_fileno(stdout), _O_BINARY);   // plain line ends, as the other sources have
    printf("// Written by tools/uicache_gen.c (vs_4_0 and two ps_4_0 from the HLSL there). Do not edit.\n");
    return one(compile, "vs", "vs_4_0", "uic_vs") && one(compile, "ps", "ps_4_0", "uic_ps") && one(compile, "limit", "ps_4_0", "uic_limit") ? 0 : 1;
}
