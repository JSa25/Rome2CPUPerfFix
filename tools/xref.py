# Who uses a game address: xref.py <steam rva hex> ...   (rel32 calls / jumps to it, and relocated absolute references)
import sys, struct, bisect
from gamefile import Image, STEAM, BASE, func_starts

img = Image(STEAM)
starts = func_starts()
def fn_of(r): return starts[bisect.bisect_right(starts, r) - 1]

want = {int(a, 16) % BASE for a in sys.argv[1:]}
lo, hi = img.text[0], img.text[0] + img.text[1]
found = {w: [] for w in want}
for op in (b"\xE8", b"\xE9"):
    p = img.b.find(op, lo, hi)
    while p != -1:
        t = (p + 5 + struct.unpack_from("<i", img.b, p + 1)[0]) & 0xFFFFFFFF
        if t in want: found[t].append(("call" if op == b"\xE8" else "jmp", p))
        p = img.b.find(op, p + 1, hi)
for r in img.relocs:
    v = img.u32(r) - BASE
    if v in want: found[v].append(("addr", r))
for w in sorted(want):
    print("+%07X: %d references" % (w, len(found[w])))
    by = {}
    for kind, at in sorted(found[w], key=lambda x: x[1]): by.setdefault((kind, fn_of(at) if lo <= at < hi else None), []).append(at)
    for (kind, f), ats in sorted(by.items(), key=lambda kv: kv[1][0])[:40]:
        print("   %-4s in %s: %s" % (kind, "fn +%07X" % f if f is not None else "data", " ".join("+%07X" % a for a in ats[:6]) + (" ..." if len(ats) > 6 else "")))
    if len(by) > 40: print("   ... %d more functions" % (len(by) - 40))
