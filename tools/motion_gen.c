// Writes src/motion.bc.h: the motion pass's shaders (src/motion.c), compiled here at build time, so the game needs no
// shader compiler. The compiler is Windows' own d3dcompiler_47.dll. The HLSL is Rome II 2.4.1's (src/r2motionvs.h,
// src/r2windvs.h, r2motion.c's cs_src) without the dev builds' debug view (OWN), compiled with 2.4.1's targets and flags
// (models, pixel and compute shaders 5_0 with flags 0, the wind vs_4_0 with optimization level 3), so the instructions
// are those 2.4.1 compiled in the game. Only reflection, debug and test blobs are stripped (the input signatures stay:
// motion.c makes its input layouts against them).
// build and run (from rewrite/enginefix32, CC = the i686 clang of build.sh):
//   $CC -O2 -w -static -o build/motion_gen.exe tools/motion_gen.c && ./build/motion_gen.exe > src/motion.bc.h
//
// Each vertex shader gives two clip positions per vertex: this frame's (cur, also SV_Position) and the previous frame's
// (prev). cur equals the game's own shader's position bit for bit (tests/motion_test.c runs the game's bytecode against
// these), because the pass tests depth EQUAL against the game's depth: the game's position math is repeated instruction
// for instruction. The pixel shader writes previous minus current in render pixels (the bridge's convention).
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#define NL "\x0a"

// Soldiers, horses, campaign models: the game's skinned shaders (vs a779cfb30091fd73 2 bones; 8dc6a79851998275 /
// 16ba4ce7298fd83f 4 bones, position path only): bone indices floor(POSITION1 x 255.01) x 3, a bone's three texels
// sampled (point sampler, level 0) at u = i w, i w + w, (i w + w) + w in row v = TEXCOORD3.x h (w, h from the game's
// variant_animation_size block), rows dot [pos, 1], the weighted sum, the instance's world rows TEXCOORD0..2, then
// view_projection; once with this frame's bones, record and camera, once with the previous frame's (PREV0..2 = the
// previous record's world rows, PREV3.x its animation row, .y < 0: no history). SKIN4 for the 4-bone layouts.
static const char skin[] =
    // dt: seconds since the last pass; cull_px: what moves on its own less than this many render pixels is not drawn
    "cbuffer motion : register(b0) { float2 size; float dt; float cull_px; };" NL
    // byte copies of the game's camera_VS_PS (view_projection at row 9) and variant_animation_size (x: rows - 1,
    // y: 1 / rows, z: columns - 1, w: 1 / (columns - 1)) blocks of this frame and the previous one
    "cbuffer camera : register(b1) { float4 c_pad[9]; float4 vp[4]; };" NL
    "cbuffer prev_camera : register(b2) { float4 p_pad[9]; float4 prev_vp[4]; };" NL
    "cbuffer anim_size : register(b3) { float4 asz; };" NL
    "cbuffer prev_anim_size : register(b4) { float4 prev_asz; };" NL
    "Texture2D<float4> anim : register(t0);" NL
    "Texture2D<float4> prev_anim : register(t1);" NL
    "SamplerState pt : register(s0);" NL
    "struct VIn {" NL
    "  float4 pos : POSITION0; float4 bi : POSITION1;" NL
    "#ifdef SKIN4" NL
    "  float4 bw : POSITION2;" NL
    "#endif" NL
    "  float4 w0 : TEXCOORD0; float4 w1 : TEXCOORD1; float4 w2 : TEXCOORD2; float4 t3 : TEXCOORD3;" NL
    "  float4 p0 : PREV0; float4 p1 : PREV1; float4 p2 : PREV2; float4 p3 : PREV3; };" NL
    "struct VOut { float4 pos : SV_Position; float4 cur : TEXCOORD0; float4 prev : TEXCOORD1;" NL
    "  float clipd : SV_CullDistance0; };" NL
    // one bone at texel index i3 (= 3 x bone) in row v: rows x, y, z dot p (the game: u = i w; u1 = i w + w; u2 = u1 + w)
    "float3 bone(Texture2D<float4> t, float i3, float w, float v, float4 p) {" NL
    "  float u0 = i3 * w; float u1 = i3 * w + w; float u2 = u1 + w;" NL
    "  return float3(dot(p, t.SampleLevel(pt, float2(u0, v), 0)), dot(p, t.SampleLevel(pt, float2(u1, v), 0))," NL
    "                dot(p, t.SampleLevel(pt, float2(u2, v), 0))); }" NL
    "float3 skin(Texture2D<float4> t, float4 sz, VIn i, float row) {" NL
    "  float4 p = float4(i.pos.xyz, 1); float v = row * sz.y;" NL
    "#ifdef SKIN4" NL
    "  float4 k = (float4)((int4)floor(i.bi.zyxw * 255.01) * 3);" NL   // bones from .z, .y, .x, .w
    "  float wl = 1 - ((i.bw.y + i.bw.z) + i.bw.x);" NL
    "  float3 r = bone(t, k.y, sz.w, v, p) * i.bw.y;" NL
    "  r = i.bw.z * bone(t, k.x, sz.w, v, p) + r;" NL
    "  r = i.bw.x * bone(t, k.z, sz.w, v, p) + r;" NL
    "  return wl * bone(t, k.w, sz.w, v, p) + r;" NL
    "#else" NL
    "  float2 k = (float2)((int2)floor(i.bi.zy * 255.01) * 3);" NL     // bone A from .z (weight .x), bone B from .y (1 - .x)
    "  float3 r = bone(t, k.y, sz.w, v, p) * (1 - i.bi.x);" NL
    "  return i.bi.x * bone(t, k.x, sz.w, v, p) + r;" NL
    "#endif" NL
    "}" NL
    // render pixels per metre at o (an object reaching r metres towards the camera; near the camera: never skipped)
    "float px_per_m(float3 o, float r, float4 m0, float4 m1, float4 m3) {" NL
    "  float w = dot(float4(o, 1), m3) - r;" NL
    "  if (w <= 0.5) return 1e9;" NL
    "  return 0.5 * max(size.x * length(m0.xyz), size.y * length(m1.xyz)) / w; }" NL
    // an instance that is not drawn: every vertex behind the camera (its pixels keep the camera's motion from depth)
    "VOut culled() { VOut o; o.pos = float4(0, 0, 0, -1); o.cur = o.pos; o.prev = o.pos; o.clipd = -1;" NL
    "  return o; }" NL
    // a vertex's own motion in render pixels: its last pose and place (q) and this frame's (c), both through this frame's
    // camera. It goes into a cull distance, which drops a triangle whose three corners all moved less than cull_px; not a
    // clip distance: that cuts triangles, and their depth would no longer equal the game's
    "float own_px(float4 q, float4 c) {" NL
    "  if (q.w <= 0 || c.w <= 0) return 1e9;" NL
    "  return length((q.xy / q.w - c.xy / c.w) * 0.5 * size); }" NL
    "float4 place(float3 s, float4 r0, float4 r1, float4 r2, float4 m[4]) {" NL
    "  float4 q = float4(s, 1); float4 w = float4(dot(q, r0), dot(q, r1), dot(q, r2), 1);" NL
    "  return float4(dot(w, m[0]), dot(w, m[1]), dot(w, m[2]), dot(w, m[3])); }" NL
    // own motion bound: the place's move, its turn over 3 m (rider and horse), limbs and weapons at up to 6 m/s
    "VOut vs(VIn i) {" NL
    "  if (cull_px > 0) {" NL
    "    if (i.p3.y < 0) return culled();" NL   // no history: the pass would write the camera's motion
    "    float3 d = float3(i.w0.w - i.p0.w, i.w1.w - i.p1.w, i.w2.w - i.p2.w);" NL
    "    float3 a = i.w0.xyz - i.p0.xyz, b = i.w1.xyz - i.p1.xyz, c = i.w2.xyz - i.p2.xyz;" NL
    "    float m = length(d) + 3.0 * sqrt(dot(a, a) + dot(b, b) + dot(c, c)) + 6.0 * dt;" NL
    "    if (m * px_per_m(float3(i.w0.w, i.w1.w, i.w2.w), 3.0, vp[0], vp[1], vp[3]) < cull_px) return culled();" NL
    "  }" NL
    "  VOut o;" NL
    "  o.cur = place(skin(anim, asz, i, i.t3.x), i.w0, i.w1, i.w2, vp);" NL
    "  o.clipd = cull_px < 0 ? -1 : 1;" NL
    "  if (i.p3.y < 0) o.prev = place(skin(anim, asz, i, i.t3.x), i.w0, i.w1, i.w2, prev_vp);" NL
    "  else { float3 s = skin(prev_anim, prev_asz, i, i.p3.x); o.prev = place(s, i.p0, i.p1, i.p2, prev_vp);" NL
    "    if (cull_px > 0) o.clipd = own_px(place(s, i.p0, i.p1, i.p2, vp), o.cur) - cull_px; }" NL
    "  o.pos = o.cur;" NL
    "  return o; }" NL
    "float2 ps(VOut i) : SV_Target {" NL
    "  float2 c = i.cur.xy / i.cur.w, p = i.prev.xy / i.prev.w;" NL
    "  return (p - c) * float2(0.5, -0.5) * size; }" NL;

// The history: each of this frame's records (88 bytes: world rows T0..T2 at 0 / 16 / 32, translation in .w; T3.x the
// animation row at 48) takes the previous frame's nearest record of the same model kind within 0.35 m, found in a hash
// grid of 0.5 m cells (build: the previous records into it; match: per record). Out: 64 bytes a record, the previous
// world rows and row with .y = 1, or .y = -1 for none.
static const char match[] =
    "ByteAddressBuffer rec : register(t0);" NL        // the records being placed in the grid / matched
    "ByteAddressBuffer cls : register(t1);" NL
    "ByteAddressBuffer prev_rec : register(t2);" NL   // the previous frame's
    "ByteAddressBuffer prev_cls : register(t3);" NL
    "RWByteAddressBuffer heads : register(u0);" NL
    "RWByteAddressBuffer next : register(u1);" NL
    "RWByteAddressBuffer outp : register(u2);" NL
    "cbuffer c : register(b0) { uint n; uint nprev; uint pad0, pad1; };" NL
    "float3 pos(ByteAddressBuffer b, uint i) { return asfloat(uint3(b.Load(i * 88 + 12), b.Load(i * 88 + 28), b.Load(i * 88 + 44))); }" NL
    "int3 cell(float3 p) { return (int3)floor(p / 0.5); }" NL
    "uint hashc(int3 c) { return ((uint)c.x * 73856093u ^ (uint)c.y * 19349663u ^ (uint)c.z * 83492791u) & 65535u; }" NL
    "[numthreads(64, 1, 1)] void build(uint3 id : SV_DispatchThreadID) {" NL
    "  if (id.x >= nprev) return;" NL
    "  uint old; heads.InterlockedExchange(hashc(cell(pos(prev_rec, id.x))) * 4, id.x + 1, old);" NL
    "  next.Store(id.x * 4, old); }" NL
    "[numthreads(64, 1, 1)] void match(uint3 id : SV_DispatchThreadID) {" NL
    "  if (id.x >= n) return;" NL
    "  float3 p = pos(rec, id.x); int3 c0 = cell(p); uint t = cls.Load(id.x * 4); uint best = 0; float bd = 0.35 * 0.35;" NL
    "  for (int dz = -1; dz <= 1; dz++) for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {" NL
    "    int3 cc = c0 + int3(dx, dy, dz); uint j = heads.Load(hashc(cc) * 4);" NL
    "    for (uint k = 0; j && k < 4096; k++) {" NL
    "      if (prev_cls.Load((j - 1) * 4) == t && all(cell(pos(prev_rec, j - 1)) == cc)) {" NL
    "        float3 d = pos(prev_rec, j - 1) - p; float dd = dot(d, d); if (dd < bd) { bd = dd; best = j; } }" NL
    "      j = next.Load((j - 1) * 4); } }" NL
    "  uint o = id.x * 64;" NL
    "  if (best) { uint b = (best - 1) * 88;" NL
    "    outp.Store4(o, prev_rec.Load4(b)); outp.Store4(o + 16, prev_rec.Load4(b + 16)); outp.Store4(o + 32, prev_rec.Load4(b + 32));" NL
    "    outp.Store4(o + 48, uint4(prev_rec.Load(b + 48), asuint(1.0), 0, 0)); }" NL
    "  else outp.Store4(o + 48, uint4(0, asuint(-1.0), 0, 0)); }" NL;

// Swaying trees and plants: the game's wind code, a function of the camera block's time_in_sec (c26.x), the wind block
// (wind_VS: wind_direction.xy / wind_vegetation_multiplier in c0, hstrength / vstrength in c1), a phase per instance and
// a weight per vertex, repeated instruction for instruction (mad() where the game has mad, precise against fusing, its
// constants by their bits) at this frame's time with this frame's camera and at the previous frame's.
//   tree_a: vs 72e5f54ba5fa935c and ecdb01be03e86b1c (the same code); tree_b: vs fb22dfcbda8c29cf; plant: vs 1d3a911d5b740853.
static const char wind[] =
    "cbuffer motion : register(b0) { float2 size; float dt; float cull_px; };" NL   // as the models'
    "cbuffer game_camera : register(b5) { float4 cam[27]; };" NL   // byte copies of the game's camera_VS_PS block (this frame)
    "cbuffer prev_game_camera : register(b6) { float4 pcam[27]; };" NL   // and the previous frame's
    "cbuffer wind : register(b7) { float4 wind0; float4 wind1; };" NL    // a copy of the game's wind_VS block
    "struct VOut { float4 pos : SV_Position; float4 cur : TEXCOORD0; float4 prev : TEXCOORD1;" NL
    "  float clipd : SV_CullDistance0; };" NL   // as the models' (the pixel shader is theirs)
    "float4 clip(float4 p, float4 r0, float4 r1, float4 r2, float4 r3) { return float4(dot(p, r0), dot(p, r1), dot(p, r2), dot(p, r3)); }" NL
    "float px_per_m(float3 o, float r, float4 m0, float4 m1, float4 m3) {" NL
    "  float w = dot(float4(o, 1), m3) - r;" NL
    "  if (w <= 0.5) return 1e9;" NL
    "  return 0.5 * max(size.x * length(m0.xyz), size.y * length(m1.xyz)) / w; }" NL
    "VOut culled() { VOut o; o.pos = float4(0, 0, 0, -1); o.cur = o.pos; o.prev = o.pos; o.clipd = -1;" NL
    "  return o; }" NL
    // a tree's sway between the two frames' times, at most: the side sway exactly (tree_sway's r0.x, the same for the
    // whole instance, times weight^2 <= 1); the up-down part sin(6 (x + t)) s(t) |wind0.w| (saturate(wt - 0.7) 10/3 <= 1)
    // with s = sin(0.3 (2 ph + t)) wind1.y the same for the instance: at most 2 |sin(3 dt)| |s(t)| + |s(t) - s(tp)|, times
    // |wind0.w|; instance origin in TEXCOORD0..2 .w, trees up to 30 m towards the camera
    "float own_px(float4 q, float4 c) {" NL
    "  if (q.w <= 0 || c.w <= 0) return 1e9;" NL
    "  return length((q.xy / q.w - c.xy / c.w) * 0.5 * size); }" NL
    "float tree_h(float t, float ph) { return (sin(mad(ph, 4.0, t)) * sin(t * 3.0) * wind1.x * 0.5 + 1.0) * (sin(t * 0.5) * 0.5 + 0.75) * wind1.x; }" NL
    "bool tree_still(float4 a0, float4 a1, float4 a2, float ph) {" NL
    "  if (cull_px <= 0) return false;" NL
    "  float t = cam[26].x, tp = pcam[26].x;" NL
    "  float s0 = sin(mad(ph, 2.0, t) * 0.3) * wind1.y, s1 = sin(mad(ph, 2.0, tp) * 0.3) * wind1.y;" NL
    "  float m = (abs(tree_h(t, ph) - tree_h(tp, ph)) * length(wind0.xy) + 2.0 * abs(sin(3.0 * (t - tp))) * abs(s0) + abs(s0 - s1)) * abs(wind0.w);" NL
    "  return m * px_per_m(float3(a0.w, a1.w, a2.w), 30.0, cam[9], cam[10], cam[12]) < cull_px; }" NL
    // a plant: side sway 0.5 x 2 max(wind0.w, 0.1) x |wind0.xy| x wind1.x^2 / 2 x a rate up to 4, up-down
    // 7/3 x 2 max(wind0.w, 0.1) x 0.3 x |wind1.y| x a rate up to 5.3 (plant_at; COLOR0.w <= 1); 3 m towards the camera
    "bool plant_still(float4 r0, float4 r1, float4 r2) {" NL
    "  if (cull_px <= 0) return false;" NL
    "  float h = abs(cam[26].x - pcam[26].x), s = max(wind0.w, 0.1);" NL
    "  float m = 2.0 * s * length(wind0.xy) * wind1.x * wind1.x * h + 7.42 * s * abs(wind1.y) * h;" NL
    "  return m * px_per_m(float3(r0.w, r1.w, r2.w), 3.0, cam[9], cam[10], cam[12]) < cull_px; }" NL
    // the trees' sway added to the blended position b (xyz) for weight wt (POSITION7.w) and phase ph (TEXCOORD3.x)
    "float3 tree_sway(float t, float4 b, float wt, float ph) {" NL
    "  precise float4 r0; precise float r2;" NL
    "  r0.x = mad(ph, 4.0, t);" NL
    "  r0.yz = t * float2(3.0, 0.5);" NL
    "  r0.xyz = sin(r0.xyz);" NL
    "  r0.x = r0.y * r0.x;" NL
    "  r0.y = mad(r0.z, 0.5, 0.75);" NL
    "  r0.x = r0.x * wind1.x;" NL
    "  r0.x = mad(r0.x, 0.5, 1.0);" NL
    "  r0.x = r0.y * r0.x;" NL
    "  r0.x = r0.x * wind1.x;" NL
    "  r0.y = wt * wt;" NL                           // Rome II: the weight squared, then the strength
    "  r0.y = r0.y * wind0.w;" NL
    "  r0.yz = r0.yy * wind0.xy;" NL
    "  r0.xz = r0.xx * r0.yz;" NL
    "  r0.y = 0;" NL
    "  r0.xyz = r0.xyz + b.xyz;" NL
    "  r0.w = b.x + t;" NL
    "  r0.w = r0.w * 6.0;" NL
    "  r0.w = sin(r0.w);" NL
    "  r2 = mad(ph, 2.0, t);" NL
    "  r2 = r2 * asfloat(0x3e99999a);" NL           // 0.3
    "  r2 = sin(r2);" NL
    "  r2 = r2 * wind1.y;" NL
    "  r0.w = r0.w * r2;" NL
    "  r2 = saturate(wt + asfloat(0xbf333333));" NL  // - 0.7
    "  r2 = r2 * wind0.w;" NL
    "  r0.w = r0.w * r2;" NL
    "  return mad(r0.www, float3(0, asfloat(0x40555555), 0), r0.xyz); }" NL   // 10/3
    "struct TreeIn { float4 p0 : POSITION0; float4 p1 : POSITION1; float4 p6 : POSITION6; float4 p7 : POSITION7;" NL
    "  float4 a0 : TEXCOORD0; float4 a1 : TEXCOORD1; float4 a2 : TEXCOORD2; float4 ph : TEXCOORD3; float4 b0 : TEXCOORD4;" NL
    "  float4 b1 : TEXCOORD5; float4 b2 : TEXCOORD6; };" NL
    "VOut tree_out(float4 r1, float wt, float ph) {" NL
    "  VOut o;" NL
    "  o.cur = clip(float4(tree_sway(cam[26].x, r1, wt, ph), r1.w), cam[9], cam[10], cam[11], cam[12]);" NL
    "  o.prev = clip(float4(tree_sway(pcam[26].x, r1, wt, ph), r1.w), pcam[9], pcam[10], pcam[11], pcam[12]);" NL
    "  o.clipd = cull_px < 0 ? -1 : 1;" NL
    "  if (cull_px > 0) o.clipd = own_px(clip(float4(tree_sway(pcam[26].x, r1, wt, ph), r1.w), cam[9], cam[10], cam[11], cam[12]), o.cur) - cull_px;" NL
    "  o.pos = o.cur; return o; }" NL
    "VOut tree_a(TreeIn v) {" NL
    "  if (tree_still(v.a0, v.a1, v.a2, v.ph.x)) return culled();" NL
    "  precise float4 r1, r2;" NL
    "  r1 = float4(dot(v.b0, v.p1), dot(v.b1, v.p1), dot(v.b2, v.p1), v.p1.w);" NL
    "  r1 = r1 * v.p6.y;" NL
    "  r2 = float4(dot(v.a0, v.p0), dot(v.a1, v.p0), dot(v.a2, v.p0), v.p0.w);" NL
    "  r1 = mad(r2, v.p6.x, r1);" NL
    "  return tree_out(r1, v.p7.w, v.ph.x); }" NL
    "VOut tree_b(TreeIn v) {" NL
    "  if (tree_still(v.a0, v.a1, v.a2, v.ph.x)) return culled();" NL
    "  precise float4 r1, r2; precise float f;" NL
    "  f = saturate(0 < v.p6.y && v.p6.y < 1 ? 1 - v.p6.y : v.p6.y);" NL
    "  r1 = float4(dot(v.b0, v.p1), dot(v.b1, v.p1), dot(v.b2, v.p1), v.p1.w);" NL
    "  r2 = float4(dot(v.a0, v.p0), dot(v.a1, v.p0), dot(v.a2, v.p0), v.p0.w);" NL
    "  r1 = r1 - r2;" NL
    "  r1 = mad(f, r1, r2);" NL
    "  return tree_out(r1, v.p7.w, v.ph.x); }" NL
    "struct PlantIn { float4 pos : POSITION0; float4 col : COLOR0; float4 r0 : TEXCOORD1; float4 r1 : TEXCOORD2; float4 r2 : TEXCOORD3; };" NL
    // the plant at time t (vs 1d3a911d5b740853's position path)
    "float4 plant_at(PlantIn v, float t) {" NL
    "  precise float4 r0, r1, r2;" NL
    "  r0.x = saturate(v.col.w + asfloat(0xbf333333));" NL   // - 0.7
    "  r0.y = max(wind0.w, asfloat(0x3dcccccd));" NL         // 0.1
    "  r0.y = r0.y + r0.y;" NL
    "  r0.x = r0.y * r0.x;" NL
    "  r0.y = r0.y * v.col.w;" NL
    "  r0.yz = r0.yy * wind0.xy;" NL
    "  r1.z = dot(v.r2, v.pos);" NL
    "  r1.x = dot(v.r0, v.pos);" NL
    "  r2.xy = r1.xz * 0.25;" NL
    "  r2.xy = sin(r2.xy);" NL
    "  r0.w = mad(r2.x, r2.y, t);" NL
    "  r1.w = r0.w * asfloat(0x3e99999a);" NL                // 0.3
    "  r0.w = sin(r0.w);" NL
    "  r1.w = sin(r1.w);" NL
    "  r1.w = r1.w * wind1.y;" NL
    "  r2.x = r1.x + t;" NL
    "  r2.x = r2.x * 5.0;" NL
    "  r2.x = cos(r2.x);" NL
    "  r1.w = r1.w * r2.x;" NL
    "  r0.x = r0.x * r1.w;" NL
    "  r1.w = t * 3.0;" NL
    "  r1.w = sin(r1.w);" NL
    "  r0.w = r0.w * r1.w;" NL
    "  r0.w = r0.w * wind1.x;" NL
    "  r0.w = mad(r0.w, 0.5, 0.5);" NL
    "  r0.w = r0.w * wind1.x;" NL
    "  r0.yz = r0.ww * r0.yz;" NL
    "  r2.xz = r0.yz * 0.5;" NL
    "  r2.y = 0;" NL
    "  r0.xyz = mad(r0.xxx, float3(0, asfloat(0x40155555), 0), r2.xyz);" NL   // 7/3
    "  r1.y = dot(v.r1, v.pos);" NL
    "  r2.xyz = r0.xyz + r1.xyz;" NL
    "  r2.w = v.pos.w;" NL
    "  return r2; }" NL
    "VOut plant(PlantIn v) {" NL
    "  if (plant_still(v.r0, v.r1, v.r2)) return culled();" NL
    "  VOut o; float4 p = plant_at(v, cam[26].x), q = plant_at(v, pcam[26].x);" NL
    "  o.cur = clip(p, cam[9], cam[10], cam[11], cam[12]);" NL
    "  o.prev = clip(q, pcam[9], pcam[10], pcam[11], pcam[12]);" NL
    "  o.clipd = cull_px > 0 ? own_px(clip(q, cam[9], cam[10], cam[11], cam[12]), o.cur) - cull_px : cull_px < 0 ? -1 : 1;" NL
    "  o.pos = o.cur; return o; }" NL;

typedef struct Blob { struct BlobVtbl { void *qi, *addref, *release; void *(__stdcall *ptr)(struct Blob *); SIZE_T(__stdcall *size)(struct Blob *); } *v; } Blob;
typedef struct { const char *name, *value; } Macro;
typedef HRESULT(WINAPI *Compile)(const void *, SIZE_T, const char *, const Macro *, void *, const char *, const char *, UINT, UINT, Blob **, Blob **);
typedef HRESULT(WINAPI *Strip)(const void *, SIZE_T, UINT, Blob **);
static Compile compile;
static Strip strip;

static int one(const char *hlsl, const Macro *defs, const char *entry, const char *target, unsigned flags, const char *name) {
    Blob *b = NULL, *err = NULL, *s = NULL;
    if (FAILED(compile(hlsl, strlen(hlsl), "motion", defs, NULL, entry, target, flags, 0, &b, &err)) || !b ||
        FAILED(strip(b->v->ptr(b), b->v->size(b), 1 | 2 | 4, &s))) {   // reflection, debug, test blobs: D3D needs none of them
        fprintf(stderr, "motion_gen: %s does not compile: %s\n", name, err ? (const char *)err->v->ptr(err) : "?");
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
    enum { O3 = 1 << 15 };   // D3DCOMPILE_OPTIMIZATION_LEVEL3: 2.4.1's flags for the wind (0 for the others)
    static const Macro skin4[2] = {{"SKIN4", "1"}, {NULL, NULL}};
    HMODULE m = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    compile = m ? (Compile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    strip = m ? (Strip)(void *)GetProcAddress(m, "D3DStripShader") : NULL;
    if (!compile || !strip) return fprintf(stderr, "motion_gen: no d3dcompiler_47.dll\n"), 1;
    _setmode(_fileno(stdout), _O_BINARY);   // plain line ends, as the other sources have
    printf("// Written by tools/motion_gen.c (vs_5_0 x 2, ps_5_0, cs_5_0 x 2, vs_4_0 x 3 from the HLSL there). Do not edit.\n");
    return one(skin, NULL, "vs", "vs_5_0", 0, "fgm_vs_skin2") && one(skin, skin4, "vs", "vs_5_0", 0, "fgm_vs_skin4") &&
           one(wind, NULL, "tree_a", "vs_4_0", O3, "fgm_vs_tree_a") && one(wind, NULL, "tree_b", "vs_4_0", O3, "fgm_vs_tree_b") &&
           one(wind, NULL, "plant", "vs_4_0", O3, "fgm_vs_plant") && one(skin, NULL, "ps", "ps_5_0", 0, "fgm_ps") &&
           one(match, NULL, "build", "cs_5_0", 0, "fgm_cs_build") && one(match, NULL, "match", "cs_5_0", 0, "fgm_cs_match") ? 0 : 1;
}
