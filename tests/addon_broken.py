# broken copies of src/addon.c (build.sh runs this; too many quotes for sed lines) (one change each): the test must fail on every one (Steam build)
import subprocess, os, sys
CC = os.environ.get("CC") or "C:/Tools/llvm-mingw-20261006-ucrt-x86_64/bin/i686-w64-mingw32-clang.exe"
GAME = os.environ.get("GAME") or "../../gamebins/69CE2041/empire.retail.dll"
os.makedirs("build/addon", exist_ok=True)
src = open("src/addon.c", encoding="utf-8").read()
cases = [
 ("the jitter not added", "    if (jitter) v.TopLeftX += g_jx, v.TopLeftY += g_jy;\n", "\n"),
 ("the hidden swap chain presented with the game's V-Sync", "    if (hidden) AT(r, 0x1BBD, uint8_t) = 0;", "    if (0) AT(r, 0x1BBD, uint8_t) = 0;"),
 ("the hidden swap chain not SEQUENTIAL with one buffer", "        c.BufferCount = 1, c.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;", ""),
 ("the camera's vertical offset with the wrong sign", "oy = (bottom ? sy - 1 : 1 - sy)", "oy = (bottom ? sy - 1 : sy - 1)"),
 ("no mip bias", "-16.0f : d.MipLODBias + bias;", "-16.0f : d.MipLODBias;"),
 ("the UI drawn with the scene's glue", "    g_hud_frame = g_n;\n    jit_frame_end();", "    g_hud_frame = g_n;"),
 ("the game reads back D3D's (scaled) viewport", "memcmp(&g_avp, &AT(c, 0x1244, D3D11_VIEWPORT), sizeof g_avp)) AT(c, 0x125C, uint8_t) = 1;", "memcmp(&g_avp, &AT(c, 0x1244, D3D11_VIEWPORT), sizeof g_avp)) {}"),
 ("the scene depth not bound at the HUD-less point", "        if (scaled() && g_scene_dsv) ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, g_scene_dsv);", ""),
 ("the tone mapper's size without the render scale", "float k[4] = {(float)g_rw / g_w / g_rt_w, (float)g_rh / g_h / g_rt_h, 0, 0};", "float k[4] = {1.0f / g_rt_w, 1.0f / g_rt_h, 0, 0};"),
 ("the camera slot not put back", "    ID3D11DeviceContext_PSSetConstantBuffers(c, (UINT)g_cs_slot, 1, &g_cs_game);", ""),
 ("the depth crop drawn at 1x1", "    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};", "    D3D11_VIEWPORT vp = {0, 0, 1, 1, 0, 1};"),
 ("the reflection in the top-left", "        if (g_rt_overlay == 2) v.TopLeftY = (float)g_rt_h - v.Height;", ""),
 ("the hidden swap chain switched to fullscreen", "    if (!is_hidden(sc)) return IDXGISwapChain_SetFullscreenState(sc, fs, target);", "    if (1) return IDXGISwapChain_SetFullscreenState(sc, fs, target);"),
 ("no model draws to the motion pass", "    draw_pre(1, n, inst, start, base), g_drawii", "    draw_pre(0, n, inst, start, base), g_drawii"),
 ("UpdateSubresource not a refill", "    if (g_motion && dim == D3D11_RESOURCE_DIMENSION_BUFFER) fgm_mapped(r, D3D11_MAP_WRITE_DISCARD, NULL);", ""),
 ("old files not migrated", 'strstr(text, "version=3") ? 3 : 2', 'strstr(text, "version=3") ? 3 : 3'),
 ("only 1 KB of settings.txt read", 'file_text(L"settings.txt", text, sizeof text)', 'file_text(L"settings.txt", text, 1024)'),
 ("the game's camera buffers kept after the device", "ID3D11Buffer_Release(g_cam[i].game), ID3D11Buffer_Release(g_cam[i].ours);", "ID3D11Buffer_Release(g_cam[i].ours);"),
 ("the page touch drawn in the shrunk viewport", "    ID3D11DeviceContext_RSSetViewports(c, 1, &full);", ""),
 ("the shader stub without the device", ' " pushl %edi' + chr(92) + 'n"' + chr(10), ""),
 ("the reactive mask outside the effects stage", "    if (!g_fx_call || !rtv", "    if (!rtv"),
 ("the main view's camera taken after the HUD-less point", "    if (!g_lv_scene || g_hud_frame == g_n) return;\n    memcpy(g_vp", "    memcpy(g_vp"),
 ("the bottom-left camera copy jittered", "    cam_patch(f, g_rw, g_rh, 1, 0, 0);", "    cam_patch(f, g_rw, g_rh, 1, g_jx, g_jy);"),
 ("SR stopped when the depth cannot be read", "    g_jit_on = g_frame_scaled = g_scene_last && (g_jx != 0 || g_jy != 0 || scaled());", "    g_jit_on = g_frame_scaled = !fgb_depth_failed() && g_scene_last && (g_jx != 0 || g_jy != 0 || scaled());"),
]
which = [int(a) for a in sys.argv[1:]] or range(len(cases))
bad = 0
for n in which:
    what, a, b = cases[n]
    if src.count(a) != 1: print("case %d (%s): the text is in addon.c %d times" % (n, what, src.count(a))); bad += 1; continue
    open("build/addon/broken_%d.c" % n, "w", encoding="utf-8", newline="\n").write(src.replace(a, b))
    exe = "build/addon/broken_%d.exe" % n
    r = subprocess.run([CC, "-O2", "-w", "-Isrc", "-Ithird_party", "-mwindows", "-static", "-o", exe, "tests/addon_test.c", "build/addon/broken_%d.c" % n, "src/gfx.c", "src/base.c", "-ld3d11", "-ldxgi", "-ldxguid"], capture_output=True, text=True)
    if r.returncode: print("case %d (%s): does not compile: %s" % (n, what, r.stderr[:300])); bad += 1; continue
    try:
        t = subprocess.run([os.path.abspath(exe), GAME], capture_output=True, text=True, timeout=300)
        caught, out = t.returncode != 0, t.stdout
    except subprocess.TimeoutExpired:
        caught, out = True, "timeout"
    first = next((l for l in out.splitlines() if "FAIL" in l), out.splitlines()[-1] if out else "")
    print("%-3d %-6s %s: %s" % (n, "caught" if caught else "NOT", what, first[:160]))
    bad += not caught
print("broken copies:", "all caught" if not bad else "%d NOT caught" % bad)
sys.exit(1 if bad else 0)
