#!/bin/sh
# Rome II engine fix, rebuilt on the Attila 7.7 design. One script: the address tables, every test on the three game
# files (Steam 69CE2041, beta 6AB978BD, GOG 6A564E92), every broken copy (a fix with one line changed, which its test
# must catch), then the DLL. usage: sh build.sh     QUICK=1: without the broken copies     ONLY="sort frame": just those
set -e
cd "$(dirname "$0")"
BIN=/c/Tools/llvm-mingw-20261006-ucrt-x86_64/bin
CC=$BIN/i686-w64-mingw32-clang
BINS=../../gamebins
GAME=${GAME:-$BINS/69CE2041/empire.retail.dll}   # = the Steam game folder's file (checked by cmp below when it is there)
BETA=${BETA:-$BINS/6AB978BD/empire.retail.dll}
GOG=${GOG:-$BINS/6A564E92/empire.retail.dll}
export GAME BETA GOG
CFLAGS="-O2 -Wall -Wextra -Werror -Isrc -Ithird_party"
TFLAGS="-mwindows"   # test programs are windowless: on this PC Windows Terminal opens a window for every console program started
QUICK=${QUICK:-0}
want() { [ -z "$ONLY" ] && return 0; case " $ONLY " in *" $1 "*) return 0;; esac; return 1; }
mkdir -p build
[ -f "$GAME" ] && [ -f "$BETA" ] && [ -f "$GOG" ] || { echo "the three empire.retail.dll files are needed (GAME=, BETA=, GOG=)"; exit 1; }
export STEAMDIR="${STEAMDIR:-E:/SteamLibrary/steamapps/common/Total War Rome II}"
[ ! -f "$STEAMDIR/empire.retail.dll" ] || cmp -s "$STEAMDIR/empire.retail.dll" "$GAME" || echo "NOTE: the Steam game's empire.retail.dll is not $GAME (a game update?)"

# every game address in src/*.sites.h is what the three game files give today
if [ -z "$ONLY" ]; then
    python tools/sites.py --check
    # The whole run: every fix's test and broken copies through this script with ONLY=<fix>, NJ fixes at a time, then the DLL.
    rm -f build/all_*.log build/all_failed
    grep -o '^t [a-z0-9_]*' build.sh | cut -c3- | QUICK=$QUICK xargs -P "${NJ:-6}" -I{} sh -c 'ONLY={} sh build.sh > build/all_{}.log 2>&1 || echo {} >> build/all_failed'
    if [ -f build/all_failed ]; then
        for n in $(cat build/all_failed); do echo "==== $n"; tail -30 "build/all_$n.log"; done
        echo "FAILED: $(tr '\n' ' ' < build/all_failed)"; exit 1
    fi
    grep -h ': ok$' build/all_*.log | tr '\n' ' '; echo
    ONLY=dll
else for n in $ONLY; do [ ! -f "src/$n.c" ] || python tools/sites.py --check "src/$n.c"; done; fi

# t <name> <fix sources...>: tests/<name>_test.c with those sources, run on all three game files
t() {
    want "$1" || return 0
    name=$1; shift
    $CC $CFLAGS $TFLAGS -static -o "build/${name}_test.exe" "tests/${name}_test.c" "$@" src/base.c
    for g in "$GAME" "$BETA" "$GOG"; do
        timeout 300 "./build/${name}_test.exe" "$g" > "build/${name}_test.log" 2>&1 || { cat "build/${name}_test.log"; echo "FAILED: $name test on $g"; exit 1; }
    done
    tail -1 "build/${name}_test.log"
}
# broken <name> <n> <source> <sed script> [other sources...]: the test must fail on the Steam file with this one change
broken() {
    [ "$QUICK" = 1 ] && return 0
    want "$1" || return 0
    name=$1; n=$2; src=$3; script=$4; shift 4
    sed "$script" "$src" > "build/broken_${name}_$n.c"
    cmp -s "$src" "build/broken_${name}_$n.c" && { echo "broken copy $name $n: the line to change is not in $src"; exit 1; }
    $CC $CFLAGS $TFLAGS -w -static -o "build/broken_${name}_$n.exe" "tests/${name}_test.c" "build/broken_${name}_$n.c" "$@" src/base.c
    if timeout 300 "./build/broken_${name}_$n.exe" "$GAME" > "build/broken_${name}_$n.log" 2>&1; then   # a hang is caught too, after 5 minutes
        echo "NOT CAUGHT: $name test passes with: $script"; exit 1
    fi
}

t frame src/frame.c
broken frame 1 src/frame.c 's|fxrstor (%esp)\\n ||'                                                       # a check's SSE / FPU state leaks into the game
broken frame 2 src/frame.c 's|    g_frames++;||'                                                           # frames are not counted
broken frame 3 src/frame.c 's|bin\[d < 0 ? 0 : d \* 20 < BINS - 1 ? (unsigned)(d \* 20) : BINS - 1\]++;||'   # the summary has no frame times

t tilescan src/tilescan.c
broken tilescan 1 src/tilescan.c 's|old >= 0xFFFE \|\| run|run|'                                             # a counter at 0xFFFF is not brought down to 0xFFFE
broken tilescan 2 src/tilescan.c 's|if (!old) g_push|if (0) g_push|'                                        # nothing appended to the list
broken tilescan 3 src/tilescan.c 's|x = b ? (b0 \& 0xF) << 8 \| b2|x = b ? (b2 \& 0xF) << 8 \| b0|'            # layout B decoded as layout A
broken tilescan 4 src/tilescan.c 's|pitch = frame\[0x1C / 4\] \* 4|pitch = cols * 4|'                         # rows wider than their entries read wrong
broken tilescan 5 src/tilescan.c 's|^    if (prev) hit(g, prev, run, b);||'                                    # the last run is lost

t round src/round.c
broken round 1 src/round.c 's|imm = (uint8_t)(8 + b->mode)|imm = 9|'                                             # every roundss rounds down
broken round 2 src/round.c 's|0x24, c + 2,|0x24, c,|'                                                             # truncate: T's upper half is not the game's
broken round 3 src/round.c 's|memcmp(p, want, b->len) == 0 \&\& ||'                                               # a block another part has written into is rewritten
broken round 4 src/round.c 's#GetThreadId(h) == GetCurrentThreadId() || !game_thread(h)#GetThreadId(h) == GetCurrentThreadId()#'   # a thread that is not the game's puts the blocks back
broken round 5 src/round.c 's|wait_ms\[4\] = {0, 2, 5, 11}|wait_ms[4] = {0, 0, 0, 0}|'                            # four reads at once: one look decides
broken round 6 src/round.c 's|rva - g_blocks\[i\].rva < g_blocks\[i\].len) return 1;|rva - g_blocks[i].rva < g_blocks[i].len) return 0;|'   # bytes go back under a thread
broken round 7 src/round.c 's|(mxcsr \& 0x1FC0) == 0x1F80|(mxcsr \& 0x1F80) == 0x1F80|'                           # DAZ on a game thread is not seen

t heap src/heap.c
broken heap 1 src/heap.c 's|memcpy(q, p, old < n ? old : n);|memcpy(q, p, 0);|'                          # a moved block loses its contents
broken heap 2 src/heap.c 's|else if (p) game_free(p);|else if (0) game_free(p);|'                        # large blocks are never freed
broken heap 3 src/heap.c 's|((uintptr_t)n ^ g_key) == ((const uintptr_t \*)p)\[1\] \&\& n|n|'            # a stale write is believed
broken heap 4 src/heap.c 's|    call_to(realloc_ + 0x2C, my_realloc);||'                                 # pool blocks reach the game's dlrealloc
broken heap 5 src/heap.c 's|(trim + 2) != 0;|(trim + 2) == 0;|'                                          # "game already running" inverted
broken heap 6 src/heap.c 's|detour(free_, my_free, 8)|detour(free_, my_free, 5)|'                        # the detour cuts an instruction

t soundguard src/soundguard.c
broken soundguard 1 src/soundguard.c 's|if (src >= LOW \&\& dst >= LOW) game_mix|if (1) game_mix|'                     # no guard: the players' crash
broken soundguard 2 src/soundguard.c 's|if (src >= LOW \&\& dst >= LOW) game_mix|if (dst >= LOW) game_mix|'            # a missing source is mixed
broken soundguard 3 src/soundguard.c 's|enum { LOW = 0x10000 };|enum { LOW = 0x70000000 };|'                           # real buffers are left out
broken soundguard 4 src/soundguard.c 's|game_mix(src, dst, gain, step, frames);|game_mix(src, dst, gain, 0, frames);|' # the gain ramp is lost
broken soundguard 5 src/soundguard.c 's|i < 5; i++) call_to|i < 4; i++) call_to|'                                      # the fifth call is not guarded

t menuver src/menuver.c
broken menuver 1 src/menuver.c 's|return \*g_s_ui != NULL;|return *g_s_ui == NULL;|'                 # the label shows when the menus are gone
broken menuver 2 src/menuver.c 's|memcpy(\&g_s_ui, at + 0x19, 4);|memcpy(\&g_s_ui, at + 1, 4);|'      # another operand is taken for the pointer's address
broken menuver 3 src/menuver.c 's|    g_fgp_menu_label = menus_up;||'                                  # the panel is never told

t plugins src/plugins.c
broken plugins 1 src/plugins.c 's|_wcsicmp(fd.cFileName, best) < 0|0|'                                        # not loaded in name order
broken plugins 2 src/plugins.c 's|!(fd.dwFileAttributes \& FILE_ATTRIBUTE_DIRECTORY) \&\& ||'                # a folder named z.dll is tried
broken plugins 3 src/plugins.c 's|ok++, say|say|'                                                             # the summary counts none

t sort src/sort.c
broken sort 1 src/sort.c 's|key_of(first\[j - 1\], at) > k|key_of(first[j - 1], at) >= k|'                  # short lists: equal keys end up in reverse
broken sort 2 src/sort.c 's|a\[i\].key = key_of(first\[i\], at), a\[i\].item = first\[i\];|a[i].key = key_of(first[n - 1 - i], at), a[i].item = first[n - 1 - i];|'   # long lists: sorted, but equal keys in reverse
broken sort 3 src/sort.c 's|for (unsigned d = 0; d < 8; d++) {|for (unsigned d = 7; d < 8; d--) {|'          # the key's bytes in the wrong order
broken sort 4 src/sort.c 's|DRAW_KEY = 0x68|DRAW_KEY = 0x6C|'                                               # the draw key read from the wrong place
broken sort 5 src/sort.c 's|LIST_KEY = 0x40|LIST_KEY = 0x44|'                                               # the list key read from the wrong place
broken sort 6 src/sort.c 's|if (lo == hi) continue;|if (lo + 1 >= hi) continue;|'                           # a byte with two neighbouring values counts as the same in every key
broken sort 7 src/sort.c 's|t_task\[t_next\].first == first &&|0 \&\&|'                                       # a list sorted ahead is sorted again in the loop
broken sort 8 src/sort.c 's|t_count = 0;   // another|// another|'                                         # after a changed list the old tasks are still matched
broken sort 9 src/sort.c 's|sort_keys(t.first, t.first + t.n, DRAW_KEY);|sort_keys(t.first, t.first + t.n / 2, DRAW_KEY);|'   # the threads sort half of each list
broken sort 10 src/sort.c 's|for (unsigned spin = 0; g_left; spin++)|for (unsigned spin = 0; 0; spin++)|'   # the node does not wait for its helpers
broken sort 11 src/sort.c 's|list_at\[\] = {0x2E, 0x2E, 0x2A, 0x2E}|list_at[] = {0x2E, 0x2E, 0x2E, 0x2E}|'   # one of the list sort's calls looked for in the wrong place

t script src/script.c src/frame.c
broken script 1 src/script.c 's/++x->env\[i\].frames < 2 || //' src/frame.c                                    # an environment is used in the frame it appears
broken script 2 src/script.c 's/|| lua.status(T)) continue;/) continue;/' src/frame.c                          # a suspended environment is opened
broken script 3 src/script.c 's/_wcsicmp(fd.cFileName, best) < 0/0/' src/frame.c                               # scripts not run in name order
broken script 4 src/script.c 's/ || \*(lua_State \*\*)seen\[j\] != x->env\[i\].T//' src/frame.c                # a replaced thread goes unnoticed
broken script 5 src/script.c 's/big ? CREATE_ALWAYS : OPEN_ALWAYS/CREATE_ALWAYS/' src/frame.c                  # the log is emptied at every start
broken script 6 src/script.c 's/known &= (at\[i\] = site(api\[i\])) != NULL;/at[i] = site(api[i]);/' src/frame.c   # changed game code is not refused
broken script 7 src/script.c 's/    else if (lua.status(T)) out("that environment is busy (suspended), try again");//' src/frame.c   # a line runs in a suspended thread
broken script 8 src/script.c 's/lua.pcall(T, 0, shown ? ALL : 0, 0)/lua.pcall(T, 0, 0, 0)/' src/frame.c       # the console shows no results
broken script 9 src/script.c 's/memcpy(\&x->end, chain + 0x11, 4);/memcpy(\&x->end, chain + 0xE, 4);/' src/frame.c   # the chain's end read at Attila's offset

t gfx src/gfx.c -ld3d11 -ldxgi -ldxguid
broken gfx 1 src/gfx.c 's|    void \*next = \*g_slot\[m\];|    void *next = g_fn[m];|' -ld3d11 -ldxgi -ldxguid                         # a second wrapper cuts the first out
broken gfx 2 src/gfx.c 's|\&\& \*(void \*\*)(r + 0x138) ? r : NULL;|? r : NULL;|' -ld3d11 -ldxgi -ldxguid                       # a renderer without a device counts as one
broken gfx 3 src/gfx.c 's|r \&\& \*(void \*\*\*)r == g_rtable \&\& |r \&\& |' -ld3d11 -ldxgi -ldxguid                           # another of the game's renderers taken for the D3D11 one
broken gfx 4 src/gfx.c 's|pushal\\n pushfl\\n call _gone\\n|pushal\\n pushfl\\n|' -ld3d11 -ldxgi -ldxguid                            # the parts are not told that the device goes
broken gfx 5 src/gfx.c 's|{0x134, 0x84, 0x88, 0x8C, 0x90}|{0x134, 0x84, 0x8C, 0x88, 0x90}|' -ld3d11 -ldxgi -ldxguid                  # two draw methods taken for each other
broken gfx 6 src/gfx.c 's|    call_to(dtor + 0x3B, gone_stub);||' -ld3d11 -ldxgi -ldxguid                                               # at exit (the destructor's way in) the parts are not told
broken gfx 7 src/gfx.c 's|    if (!c) ID3D11Device_GetImmediateContext|    if (0) ID3D11Device_GetImmediateContext|' -ld3d11 -ldxgi -ldxguid   # Attila 7.7: the empty context field given out (crash)
broken gfx 8 src/gfx.c 's|, ID3D11DeviceContext_Release(c);|;|' -ld3d11 -ldxgi -ldxguid                                                # the fallback keeps a reference to the game's context

t cull src/cull.c
broken cull 1 src/cull.c 's|    if (\*(const uint32_t \*)(params + 0xA8) != g_none) return c->forced++, 0;||'
broken cull 2 src/cull.c 's|(head ? HEAD_PX : g_partcull_px)|g_partcull_px|'
broken cull 3 src/cull.c 's|movl %ebx, %ecx|movl 0x38(%esp), %ecx|'
broken cull 4 src/cull.c 's|    if (!g_partcull_on) return 0;||'
broken cull 5 src/cull.c 's| \* \*(const float \*)(\*(const uint8_t \*const \*)(frame + 0x40) + 0xA58)||'
broken cull 6 src/cull.c 's| movl 0x74(%esp), %edx\\n jmp \*_g_cull_back2| jmp *_g_cull_back2|'
broken cull 7 src/cull.c 's|(frame + 0x278)|(frame + 0x274)|'
broken cull 8 src/cull.c 's|    c->parts++;||'
broken cull 9 src/cull.c 's|    if (!(across2 < 1.0f)) return 0;||'
broken cull 10 src/cull.c 's|    if (!part\[0x18\]) return 0;||'
broken cull 11 src/cull.c 's|    if (!\*(const uint32_t \*)(params + 0x1C)) return 0;||'
broken cull 12 src/cull.c 's|movl 0x38(%esp), %ecx\\n movl %esp, %edx\\n call _cull_skip|movl %ebx, %ecx\\n movl %esp, %edx\\n call _cull_skip|'

if want helper; then   # the shaders' bytecode is what its generator writes; the shared block is Rome II's dlss/proof copy
    $CC -O2 -w -static -o build/helper_gen.exe tools/helper_gen.c
    ./build/helper_gen.exe | cmp - src/helper.bc.h || { echo "src/helper.bc.h is not what tools/helper_gen.c writes: ./build/helper_gen.exe > src/helper.bc.h"; exit 1; }
    [ ! -f ../../dlss/proof/fgb_proto.h ] || cmp -s src/fgb_proto.h ../../dlss/proof/fgb_proto.h || { echo "src/fgb_proto.h is not dlss/proof/fgb_proto.h"; exit 1; }
fi
t helper src/helper.c -ld3d11 -ldxgi -ldxguid
broken helper 1 src/helper.c 's|    ID3D11DeviceContext4_Wait(g_c4, g_fence\[1\], g_n + 1);||' -ld3d11 -ldxgi -ldxguid                                   # the helper's output copied before the helper wrote it
broken helper 2 src/helper.c 's|    ID3D11DeviceContext_CSSetShader(c, ocs, NULL, 0);||' -ld3d11 -ldxgi -ldxguid                                        # the game's compute shader not put back
broken helper 3 src/helper.c 's|    if (!make_fences(f)) return|    if (0) return|' -ld3d11 -ldxgi -ldxguid                                                     # a new helper on the old (lost) fences
broken helper 4 src/helper.c 's|    for (unsigned i = 0; LOAD(done) < g_n; i++) {|    for (unsigned i = 0; 0; i++) {|' -ld3d11 -ldxgi -ldxguid                  # no pacing: the game runs ahead of the helper
broken helper 5 src/helper.c 's|    if (dx) ID3D11DeviceContext_CopySubresourceRegion(g_ctx, dst, 0, w - 1|    if (0) ID3D11DeviceContext_CopySubresourceRegion(g_ctx, dst, 0, w - 1|' -ld3d11 -ldxgi -ldxguid   # the undrawn last column goes out
broken helper 6 src/helper.c 's|    if (!g_hud_done) g_have_prev = 0;|    ;|' -ld3d11 -ldxgi -ldxguid                                                       # after a menu the old camera counts (a smear)
broken helper 7 src/helper.c 's|    if ((w < g_w \|\| h < g_h) \&\& g_depth_frame == g_n) depth_upscale();||' -ld3d11 -ldxgi -ldxguid                     # the depth stays at render size
broken helper 8 src/helper.c 's|OMSetRenderTargetsAndUnorderedAccessViews(c, nrt, rtv, dsv, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, NULL, NULL)|OMSetRenderTargets(c, nrt, rtv, dsv)|' -ld3d11 -ldxgi -ldxguid   # the game's pixel-shader UAVs dropped
broken helper 9 src/helper.c 's|^            release_gpu_waits();$||' -ld3d11 -ldxgi -ldxguid                                                           # the watchdog leaves the game's GPU waiting
broken helper 10 src/helper.c 's|    if (g_job) CloseHandle(g_job), g_job = NULL;||' -ld3d11 -ldxgi -ldxguid                                            # a job handle per helper stays
broken helper 11 src/helper.c 's|    for (int i = 0; i < 3 + TEX; i++)|    for (int i = 0; i < 3; i++)|' -ld3d11 -ldxgi -ldxguid                               # the textures' handles stay (and their memory)
broken helper 12 src/helper.c 's|!(create = (create_fn)dxgi_own(f, 10, \&direct))|!(create = NULL)|' -ld3d11 -ldxgi -ldxguid                           # the fallback made through other mods' hooks
broken helper 13 src/helper.c 's|        ID3D11DeviceContext_CopyResource(g_ctx, out, hud);||' -ld3d11 -ldxgi -ldxguid                                     # the sharpened picture not in the helper's copy
broken helper 14 src/helper.c 's|void \*own = dxgi_own(g_fb_sc, 8, \&direct);|void *own = NULL;|' -ld3d11 -ldxgi -ldxguid                                 # the fallback presented through other mods' Present hooks
broken helper 15 src/helper.c 's|(g_fb_watch \&\& memcmp(g_fb_watch, k_hot, 5))|0|' -ld3d11 -ldxgi -ldxguid                                          # a jump put over Present later is not seen
broken helper 16 src/helper.c 's|        WaitForSingleObject(g_lat, 100);|        ;|' -ld3d11 -ldxgi -ldxguid                                                 # no latency cap: the GPU runs frames behind
broken helper 17 src/helper.c 's|        ID3D11DeviceContext_ClearUnorderedAccessViewFloat(g_ctx, g_uav\[T_MVEC\], zero);||' -ld3d11 -ldxgi -ldxguid     # an unreadable depth leaves old vectors
broken helper 18 src/helper.c 's|    int ok = !memcmp(\&dd, \&g_ddesc, sizeof dd);|    int ok = !memcmp(\&dd, \&g_ddesc, sizeof dd); if (!ok) return 0;|' -ld3d11 -ldxgi -ldxguid   # an unreadable depth stops upscaling (Attila's form)
broken helper 19 src/helper.c 's| \&\& g_depth_frame == g_n) depth_upscale();|) depth_upscale();|' -ld3d11 -ldxgi -ldxguid                               # the depth upscaled from a stale / no copy
broken helper 20 src/helper.c 's|    if (!ctx) ID3D11Device_GetImmediateContext(dev, \&ic), ctx = ic;||' -ld3d11 -ldxgi -ldxguid                              # no start without a context (Attila 7.7's crash)

t diag src/diag.c
broken diag 1 src/diag.c 's|enum { MAX_RECORDS = 8 };|enum { MAX_RECORDS = 9 };|'                       # a ninth record
broken diag 2 src/diag.c 's|(last_chance \&\& r == g_last_rec) \|\| ||'                                   # the fatal exception is written twice
broken diag 3 src/diag.c 's|int heap_risk = code == 0xC0000374 \|\| (at_base \&\& at_base == g_ntdll);|int heap_risk = code == 0xC0000374;|'   # the heap's lock is taken after a fault in ntdll
broken diag 4 src/diag.c 's|while (n < width \&\& n < sizeof d) d\[n++\] = .0.;||'                       # numbers lose their leading zeros
broken diag 5 src/diag.c 's|        if (\*g_loading) loading = now;||'                                    # a load is a FREEZE? again (30 s)
broken diag 6 src/diag.c 's|reporting \|= \*sp == g_reporting;||'                                         # the crash reporter is a FREEZE? again (30 s)
broken diag 7 src/diag.c 's|        if (!from) from = strchr(keep, .\\n.);||'                             # one game start over 256 KB: the log is never cut
broken diag 8 src/diag.c 's|"[\]r[\]n======== Rome 2 Engine|"======== Rome 2 Engine|'                      # the header does not begin a line of its own

t memwatch src/memwatch.c
broken memwatch 1 src/memwatch.c 's|g_map_lines = 40,|g_map_lines = 4000,|'                                                  # a failing loop fills the log
broken memwatch 2 src/memwatch.c 's|if (p \|\| !(type \& MEM_COMMIT)) return p;|if (p) return p;|'                        # the map's address probe is logged
broken memwatch 3 src/memwatch.c '0,/    SetLastError(err);/s///'                                                         # the game sees say()'s error, not the map's
broken memwatch 4 src/memwatch.c 's|while (next < 4 \&\& mb < marks\[next\]) next++;|next++;|'                            # marks passed together give a line each
broken memwatch 5 src/memwatch.c 's|if (InterlockedDecrement(\&g_alloc_lines) >= 0) {|if (InterlockedDecrement(\&g_map_lines) >= 0) {|'   # one cap for both

t update src/update.c
broken update 1 src/update.c 's|n \&\& n < MAX_PATH \&\& last \&\& !_wcsicmp(last, L"steamapps")|n \&\& n < MAX_PATH \&\& last|'      # a game outside a Steam library takes files from two folders up
broken update 2 src/update.c 's| \|\| ini_int(L"mod", L"launcher", 1) == 2) return;|) return;|'                                  # launcher=2 is not honoured
broken update 3 src/update.c 's|if (theirs <= (mine ? mine : MOD_VERSION_NUM)) return 0;|if (theirs < (mine ? mine : MOD_VERSION_NUM)) return 0;|'   # the same version is installed again
broken update 4 src/update.c 's|    if (!whole) {|    if (0) {|'                                                                       # a file Steam has not finished is installed
broken update 5 src/update.c 's|L"\\"%ls\\" --install \\"%ls\\""|L"\\"%ls\\" --install %ls"|'                                        # the game folder is not quoted for --install
broken update 6 src/update.c 's|(mine ? mine : MOD_VERSION_NUM)|mine|'                                                         # a DLL without the marker takes any version
broken update 7 src/update.c 's|if (!there(path(mine_in, g_dir, L"FrameBridge")) \|\| !there(|if (!there(|'                    # the add-on is installed where it was not
broken update 8 src/update.c 's|if (!k \|\| (v\[k\] \&\& !strchr("\\r\\n \\t", v\[k\]))) return out;|if (!k) return out;|'   # source.txt's id may go on with a path
broken update 9 src/update.c 's|if (!in_game_dir(L"Rome2.exe") \|\| |if (|'                                                   # the launcher check runs without Rome2.exe
broken update 10 src/update.c 's|if (!self_update(workshop(ws, FIX_ITEM L"dinput8.dll"))) addon_update();|self_update(workshop(ws, FIX_ITEM L"dinput8.dll")), addon_update();|'   # the add-on before its DLL
broken update 11 src/update.c 's| \|\| !_wcsicmp(fd.cFileName, L"version.txt")) continue;|) continue;|'                       # version.txt early: a failed update is not tried again
broken update 12 src/update.c 's|k < 20 \&\& v\[k\]|v[k]|'                                                                    # an id of 21 digits is followed

t fileio src/fileio.c
broken fileio 1 src/fileio.c '/^static BOOL WINAPI my_WriteFile/,/^}/s|changed(h);|;|'                                   # a write leaves the reader its old bytes
broken fileio 2 src/fileio.c 's|changed(h);   // the file is empty now|;|'                                               # a file made anew is still read from the buffer
broken fileio 3 src/fileio.c 's|f->start = f->pos, f->len = filled, at = 0;|f->len = filled, at = 0;|'                   # the buffer is believed to be where it was
broken fileio 4 src/fileio.c 's| \&\& (wide \|\| !(\*to >> 32))||'                                                       # a 32-bit seek is told a place past 4 GB
broken fileio 5 src/fileio.c 's|while (i--) import_hook(name\[i\], was\[i\]);|;|'                                        # hooks stay in after a failed install
broken fileio 6 src/fileio.c 's|flags == READER \&\& !tmpl \&\&|!tmpl \&\&|'                                               # opens that are not the game's reader's are buffered
broken fileio 7 src/fileio.c 's|flags \&= ~FILE_FLAG_NO_BUFFERING;   // the same|;   // the same|'                        # packs still skip the file cache
broken fileio 8 src/fileio.c 's|L".pack")) flags|L".temp")) flags|'                                                       # another file loses NO_BUFFERING, not the packs

t attrcache src/attrcache.c
broken attrcache 1 src/attrcache.c 's|return g_port \&\& WaitForSingleObject(g_port, 0) != WAIT_TIMEOUT;|return 0;|'      # the change reports are not looked at
broken attrcache 2 src/attrcache.c 's|for (unsigned j = 0; ok \&\& j <= k; j++)|for (unsigned j = k; ok \&\& j <= k; j++)|'   # only the folder itself is watched, none above it
broken attrcache 3 src/attrcache.c 's|q\[n - 1\] == L.\.. \|\| q\[n - 1\] == L. . \|\| device|device|'                    # names that end in a dot or a space are cached
broken attrcache 4 src/attrcache.c 's|missing(hash, q, i)) err = ERROR_PATH_NOT_FOUND;|missing(hash, q, i)) err = ERROR_FILE_NOT_FOUND;|'   # the wrong error below a missing folder
broken attrcache 5 src/attrcache.c 's|win_attributes = check, win_open = open_;|win_attributes = check;|'                 # opens skip whatever was hooked before
broken attrcache 6 src/attrcache.c 's|enum { PROBE = FILE_ATTRIBUTE_READONLY|enum { PROBE = FILE_FLAG_DELETE_ON_CLOSE \| FILE_ATTRIBUTE_READONLY|'   # an open the game does not make is answered

t strfix src/strfix.c
broken strfix 1 src/strfix.c 's|diff16(x + n - 16, y + n - 16)|diff16(x + n - 15, y + n - 15)|'            # reads one byte past the string
broken strfix 2 src/strfix.c 's|return (signed char)a->p\[i\] - (signed char)b->p\[i\];|return (unsigned char)a->p[i] - (unsigned char)b->p[i];|'   # bytes compared unsigned
broken strfix 3 src/strfix.c 's|\& ~(uintptr_t)3)|\& ~(uintptr_t)7)|'                                       # assign's bytes at another place
broken strfix 4 src/strfix.c 's|g_free(\&k2);|g_free(\&k1);|'                                                # the keys destroyed wrongly
broken strfix 5 src/strfix.c 's|return a->len == b->len \&\& (|return (|'                                    # equality ignores the lengths
broken strfix 6 src/strfix.c 's|if (!n) return (void)(s->p = g_empty);|;|'                                   # an empty string allocated

broken strfix 5 src/strfix.c 's|return a->len == b->len \&\& (|return (|'                                    # the pair search ignores the lengths
broken strfix 7 src/strfix.c 's|(uint8_t)a->p\[i < n ? i : n - 1\]|(uint8_t)a->p[0]|'                          # equality returns with another ECX
broken strfix 8 src/strfix.c 's|r\[2\] = (unsigned)((uintptr_t)b->p - (uintptr_t)a->p);|r[2] = 0;|'          # equality returns with another EDX

if want motion; then   # the pass's shaders as bytecode (src/motion.bc.h): what tools/motion_gen.c gives today
    $CC -O2 -w -static $TFLAGS -o build/motion_gen.exe tools/motion_gen.c
    ./build/motion_gen.exe | cmp - src/motion.bc.h || { echo "src/motion.bc.h is not what tools/motion_gen.c writes: ./build/motion_gen.exe > src/motion.bc.h"; exit 1; }
fi
if want addon; then   # the crop shaders' bytecode is what its generator writes
    $CC -O2 -w -static -o build/addon_gen.exe tools/addon_gen.c
    ./build/addon_gen.exe | cmp - src/addon.bc.h || { echo "src/addon.bc.h is not what tools/addon_gen.c writes: ./build/addon_gen.exe > src/addon.bc.h"; exit 1; }
fi
if want uicache; then   # the UI cache's bytecode is what its generator writes
    $CC -O2 -w -static -o build/uicache_gen.exe tools/uicache_gen.c
    ./build/uicache_gen.exe | cmp - src/uicache.bc.h || { echo "src/uicache.bc.h is not what tools/uicache_gen.c writes: ./build/uicache_gen.exe > src/uicache.bc.h"; exit 1; }
fi
if want panel; then   # the panel's bytecode is what its generator writes
    $CC -O2 -w -static -o build/panel_gen.exe tools/panel_gen.c
    ./build/panel_gen.exe | cmp - src/panel.bc.h || { echo "src/panel.bc.h is not what tools/panel_gen.c writes: ./build/panel_gen.exe > src/panel.bc.h"; exit 1; }
fi
t panel src/panel.c src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32
broken panel 1 src/panel.c 's|    ID3D11DeviceContext_RSSetViewports(c, nvp, vp);||' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # the game's viewports are not put back
broken panel 2 src/panel.c 's|    if (any_ua) ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews|    if (0) ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # UAVs bound with the targets are lost
broken panel 3 src/panel.c 's|    if (p_block) {|    if (0) {|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # clicks on the panel reach the game
broken panel 4 src/panel.c 's|now - t_start >= 20000|now - t_start >= 200000|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # a pop-up stays past its 20 s
broken panel 5 src/panel.c 's|    if (!held) drop();||' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # fonts and GPU objects held while nothing shows
broken panel 6 src/panel.c 's|if (!inside++ \&\& !p_drawn)|if (inside++ >= 0 \&\& !p_drawn)|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # a present inside the present draws again
broken panel 7 src/panel.c 's|if (w != BW \|\| h != BH) drop()|if (!BW) drop()|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # the size frozen at the first frame
broken panel 8 src/panel.c 's|                if (c_have) c_have = 0, P\[PANEL\].dirty = 1;||' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # Culling shows a stale number
broken panel 9 src/panel.c 's|if (!gfx_on_device_gone(device_gone) \|\| |if (|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # the game's old device kept alive
broken panel 10 src/panel.c 's|{ p_drawn = 1, frame(target, width, height); }|{ frame(target, width, height); }|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # after panel_draw the game's present draws again
broken panel 11 src/panel.c 's|(int)(46 \* U)|(int)(70 * U)|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # the label not at Rome II's place
broken panel 12 src/panel.c 's|pick(&p_cull, 1, culling_pick)|pick(\&p_cull, 0, culling_pick)|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # Culling Defaults not Light
broken panel 13 src/panel.c 's|pick(&S.sharp, 1, A->sharp)|pick(\&S.sharp, 2, A->sharp)|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # Defaults sharpness not Low
broken panel 14 src/panel.c 's|        if (\*g_wheel != 0) \*g_wheel = -0.0f;||' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # the wheel on the panel scrolls the game
broken panel 15 src/panel.c 's|memset(g_wheel + 1, 0, 3)|memset(g_wheel + 1, 0, 2)|' src/gfx.c -ld3d11 -ldxgi -ldxguid -lgdi32   # the third button reaches the game

t uicache src/uicache.c src/gfx.c -ld3d11 -ldxgi -ldxguid
broken uicache 1 src/uicache.c 's|    g_flush(batch);   // the quads gathered before the panel|    //|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the quads before the panel land in the cache
broken uicache 2 src/uicache.c 's|        if (g_red) g_flush(batch);   // the panel|        // |' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the panel's last quads go to the screen (Attila run 4)
broken uicache 3 src/uicache.c 's|!DA(b->SrcBlend) \&\& ||' src/gfx.c -ld3d11 -ldxgi -ldxguid   # dest-alpha blending cached
broken uicache 4 src/uicache.c 's|DRAWS(ctx) - R.draws != R.n ? "a clear, or another change of the game.s draw count" : moved(c)|moved(c)|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # a draw past the table not seen
broken uicache 5 src/uicache.c 's|if (dst == R.target \|\| src == R.target) leave|if (0) leave|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # a copy into the target cached
broken uicache 6 src/uicache.c 's|(1 - p\[1\])|(1 + p[1])|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the records' y through the viewport wrong
broken uicache 7 src/uicache.c 's|        grow(v->TopLeftX, v->TopLeftY), grow(v->TopLeftX + v->Width, v->TopLeftY + v->Height);||' src/gfx.c -ld3d11 -ldxgi -ldxguid   # other code's draw outside the box lost
broken uicache 8 src/uicache.c 's|now - g.drawn < INTERVAL|1|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # never redrawn by the interval
broken uicache 9 src/uicache.c 's|for (int i = 1; i < 3; i++) {|for (int i = 1; i < 2; i++) {|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the limit texture not drawn
broken uicache 10 src/uicache.c 's|depth.DepthEnable \|\| depth.StencilEnable ? "a depth or stencil test" : NULL|NULL|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # a depth test cached without depth
broken uicache 11 src/uicache.c 's|cmpl \$11, 0x70(%ecx)|cmpl $12, 0x70(%ecx)|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the cards never reach on_draw
broken uicache 12 src/uicache.c 's|memset(k.details + 0x11, 0, 3), memset(k.details + 0x2E, 0, 2);||' src/gfx.c -ld3d11 -ldxgi -ldxguid   # stack garbage in the padding redraws
broken uicache 13 src/uicache.c 's|    if (rt\[0\] != g.rtv\[0\]) ID3D11DeviceContext_OMSetRenderTargets|    if (0) ID3D11DeviceContext_OMSetRenderTargets|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # giving up loses the game's own target
broken uicache 14 src/uicache.c 's/|| !gfx_on_device_gone(drop))/|| 0)/' src/gfx.c -ld3d11 -ldxgi -ldxguid   # textures kept past the device
broken uicache 15 src/uicache.c 's|x >= g.box\[0\] - 16 \* sx|x >= g.box[0] - 0 * sx|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the cursor's 16 px margin lost
broken uicache 16 src/uicache.c 's|        poke(copy\[i\] + at\[i\], b, 6);||' src/gfx.c -ld3d11 -ldxgi -ldxguid   # copies not redirected
broken uicache 17 src/uicache.c 's|GetTickCount() - g.used > 1000|GetTickCount() - g.used > 100000|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # textures kept after the battle
broken uicache 18 src/uicache.c 's|    ID3D11DeviceContext_RSSetViewports(c, n, vp);||' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the game's viewport not put back
broken uicache 19 src/uicache.c 's|DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}|DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # 8-bit textures cut off
broken uicache 20 src/uicache.c 's|    if (!redraw) { REL(was.rt); REL(was.ds); }|    if (!redraw) { REL(was.rt); REL(was.ds); } err = 0;|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # the game's last error lost
broken uicache 21 src/uicache.c 's|R.lo\[0\] - 2, y0 = R.lo\[1\] - 2, x1 = R.hi\[0\] + 3|R.lo[0], y0 = R.lo[1] - 2, x1 = R.hi[0] + 3|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # 2.3's padding lost
broken uicache 22 src/uicache.c 's|    if (fit \&\& g.valid \&\& !memcmp(\&k, \&g.key, sizeof k)|    if (fit \&\& g.valid|' src/gfx.c -ld3d11 -ldxgi -ldxguid   # other arguments shown from the old cache

t motion src/motion.c -ld3d11 -ldxgi -ldxguid
broken motion 1 src/motion.c 's|#define CULL_PX 0.125f|#define CULL_PX 0.0f|' -ld3d11 -ldxgi -ldxguid                                   # nothing culled: still models and trees drawn
broken motion 2 src/motion.c 's/ || (!skin \&\& refilled(d))) continue;/) continue;/' -ld3d11 -ldxgi -ldxguid                           # a refilled plant drawn
broken motion 3 src/motion.c 's|    if (kind <= SKIN4 \&\& rows != 4) return|    if (0) return|' -ld3d11 -ldxgi -ldxguid                  # a layout of another record kept
broken motion 4 src/motion.c 's|    ID3D11DeviceContext_ClearState(c);   // ours holds|    ;   // ours holds|' -ld3d11 -ldxgi -ldxguid   # our state keeps the game's buffers alive
broken motion 5 src/motion.c 's|    if (m_nskin \&\& m_prev_anim) ID3D11DeviceContext_CopyResource(c, (ID3D11Resource \*)m_prev_anim, m_anim_res);|    ;|' -ld3d11 -ldxgi -ldxguid   # no last bones
broken motion 6 src/motion.c 's|        ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource \*)m_clsb\[m_cur\], 0, \&box, m_cls, 0, 0);|        ;|' -ld3d11 -ldxgi -ldxguid   # kinds not uploaded: another kind's history
broken motion 7 src/motion.c 's|D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_EQUAL|D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_ALWAYS|' -ld3d11 -ldxgi -ldxguid   # drawn over what hides it
broken motion 8 src/motion.c 's|    int last = m_cam_last ? !m_cur : m_cur;|    int last = !m_cur;|' -ld3d11 -ldxgi -ldxguid                # a camera that is not the last frame's
broken motion 9 src/motion.c 's|    if (!kind \|\| !layout \|\| !e \|\| n > ELEMS) return;|    if (!m_on \|\| !kind \|\| !layout \|\| !e \|\| n > ELEMS) return;|' -ld3d11 -ldxgi -ldxguid   # layouts made before the pass lost
broken motion 10 src/motion.c 's|        if (of != dev) REL(L->game);|        ;|' -ld3d11 -ldxgi -ldxguid                                # the old device kept alive
broken motion 11 src/motion.c 's/ || m_passed || c != m_ctx/ || c != m_ctx/' -ld3d11 -ldxgi -ldxguid                                     # draws after the pass taken

t addon src/addon.c src/gfx.c -ld3d11 -ldxgi -ldxguid
if want addon && [ "$QUICK" != 1 ]; then CC="$CC" GAME="$GAME" python tests/addon_broken.py > build/addon_broken.log || { tail -5 build/addon_broken.log; echo "NOT CAUGHT: addon (build/addon_broken.log)"; exit 1; }; fi

# ---- the DLL: every part in src/, linked with no C runtime. The C functions come from Windows' own ntdll.dll
# (src/ntdll_crt.def), thread-local storage from mingw's self-contained tlssup.o, the stack probe and 64-bit division
# from the compiler's builtins: the DLL needs no C runtime DLL and runs no C runtime start-up code (as Attila 7.7).
if want dll; then
    OLD=../../release/Rome2CPUPerfFix/dinput8.dll   # the released 2.4 (1bbaf0b2), for the contract check at the end
    mkdir -p build/dll build/obj
    CORE="base main frame tilescan round sort fileio strfix attrcache soundguard heap menuver plugins script cull diag memwatch update gfx uicache panel helper motion addon"
    rm -f build/obj/*.o
    for f in $CORE; do $CC $CFLAGS -c -o build/obj/$f.o src/$f.c & done
    $BIN/i686-w64-mingw32-clang++ -std=c++17 -O2 -fno-exceptions -fno-rtti -fno-threadsafe-statics -Wall -Wextra -Werror -Isrc -isystem third_party/reshade -c -o build/obj/reshade.o src/reshade.cpp &
    $BIN/i686-w64-mingw32-windres -Isrc -O coff -o build/obj/dinput8_res.o src/dinput8.rc &
    wait
    for f in $CORE reshade dinput8_res; do [ -f build/obj/$f.o ] || { echo "FAILED: compiling $f"; exit 1; }; done
    $BIN/llvm-dlltool -m i386 -d src/ntdll_crt.def -l build/obj/libntdll_crt.a
    (cd build/obj && $BIN/llvm-ar x "$BIN/../i686-w64-mingw32/lib/libmingw32.a" lib32_libmingw32_a-tlssup.o)
    # not stripped, a fixed link time and the PE checksum (-release): the same source gives the same file. Microsoft's cloud
    # ML flagged this DLL with no timestamp and no checksum (VirusTotal 2026-12-19: 021a92e1 Wacatac.B!ml; this form 0/73)
    $CC -shared -nostdlib -Wl,-e,DllMain@12 -Wl,-Xlink=-timestamp:1797711672 -Wl,-Xlink=-release -o build/dll/dinput8.dll \
        $(for f in $CORE reshade; do echo build/obj/$f.o; done) build/obj/lib32_libmingw32_a-tlssup.o build/obj/dinput8_res.o src/dinput8.def \
        build/obj/libntdll_crt.a $(ls $BIN/../lib/clang/*/lib/windows/libclang_rt.builtins-i386.a) \
        -lkernel32 -luser32 -ladvapi32 -lgdi32 -ld3d11 -ldxgi -ldxguid
    $BIN/llvm-objdump -p build/dll/dinput8.dll | grep -i "DLL Name: api-ms-win-crt\|DLL Name: msvcr\|DLL Name: ucrtbase" && { echo "FAILED: the DLL needs a C runtime DLL"; exit 1; }

    # the DLL as a whole, each run in its own scratch folder. mapped / ini / again: the game DLL mapped, not started (all
    # three builds). late / normal: the Steam game DLL loaded for real from a private copy of the game's DLLs (never the
    # game folder: other mods' DLLs and settings there are not ours to touch), so its own start-up code runs on the patched code.
    $CC -O2 -Wall -Wextra -Werror -static $TFLAGS -o build/loader_test.exe tests/loader_test.c
    loader() {   # loader <mode> <folder> <game dll>
        mkdir -p "$2"
        cp build/dll/dinput8.dll "$2/dinput8.dll"
        ./build/loader_test.exe "$1" "$(cygpath -w "$PWD/$2")" "$(cygpath -w "$3")" > "$2/test_$1.log" 2>&1 || { cat "$2/test_$1.log"; echo "FAILED: loader $1 in $2"; exit 1; }
        tail -1 "$2/test_$1.log"
    }
    rm -rf build/run
    loader mapped build/run/steam "$GAME"
    loader mapped build/run/beta "$BETA"
    loader mapped build/run/gog "$GOG"
    loader ini build/run/ini "$GAME"
    loader again build/run/ini "$GAME"
    if [ -f "$STEAMDIR/empire.retail.dll" ]; then
        if [ ! -f build/gamecopy/empire.retail.dll ] || [ "$STEAMDIR/empire.retail.dll" -nt build/gamecopy/empire.retail.dll ]; then
            rm -rf build/gamecopy; mkdir -p build/gamecopy
            for f in "$STEAMDIR"/*.dll; do
                case "$(basename "$f" | tr A-Z a-z)" in dinput8.dll|version.dll|xinput1_3.dll|d3d11.dll|dxgi.dll|winmm.dll|dsound.dll|d3d9.dll|opengl32.dll) ;; *) cp "$f" build/gamecopy/;; esac
            done
        fi
        for mode in late normal; do
            rm -rf build/run/$mode; cp -r build/gamecopy build/run/$mode
            loader $mode build/run/$mode "$PWD/build/run/$mode/empire.retail.dll"
        done
        # the contract with the released 2.4: the same starts with both; STATUS block, a new rome2fix.ini's settings,
        # version marker and exports must agree
        python tools/contract.py $OLD build/dll/dinput8.dll build/loader_test.exe build/run "$GAME" build/gamecopy
    else
        echo "NOT RUN: late / normal starts and the contract (no Steam game folder at $STEAMDIR)"
    fi
    ls -l build/dll/dinput8.dll | awk '{print "dinput8.dll: " $5 " bytes"}'
fi

echo "all tests passed, all broken copies caught"
