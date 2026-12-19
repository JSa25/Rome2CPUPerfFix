# Every game function a fix relies on is named in that fix's source, in lines like
#     //@ sort_draw 0x14A8370 0x276   the draw-list sort, replaced whole      (name, Steam rva, bytes; then free text)
# This writes src/<fix>.sites.h from them, for Rome II's three builds (Steam 69CE2041, beta 6AB978BD, GOG 6A564E92):
#     static struct site S_sort_draw = {{steam, beta, gog rva}, {steam, beta, gog hash}, bytes, "sort_draw", 0};
# usage: sites.py [--check] [fix.c ...]   (--check: writes nothing, fails if a header is not what it would write)
# For each stretch: the bytes must decode as whole instructions; the same code is looked up in the beta and the GOG
# file (equal outside relocated addresses and rel32 call / jump operands, relocations at the same places) and must be
# there exactly once; the targets of its rel32 calls / jumps must be the same code too (32 bytes of whole instructions,
# one level deep). A build where it is not found gets 0, 0: that build does not get what uses it.
import os, sys, glob, re
from gamefile import Image, STEAM, BETA, GOG, STAMPS, BASE, find, same_code, capstone

SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../src")
s, others = Image(STEAM), [("beta", Image(BETA)), ("GOG", Image(GOG))]
assert (s.stamp, others[0][1].stamp, others[1][1].stamp) == STAMPS, "not Rome II's Steam 69CE2041 / beta 6AB978BD / GOG 6A564E92 files"


def targets(img, rva, n):
    """Where the rel32 calls / jumps of [rva, rva+n) go, in order."""
    return [i.operands[0].imm - BASE for i in img.insns(rva, n)
            if (capstone.x86.X86_GRP_JUMP in i.groups or capstone.x86.X86_GRP_CALL in i.groups) and i.encoding.imm_size == 4
            and i.operands and i.operands[0].type == capstone.x86.X86_OP_IMM]


def same_targets(g, rva, other, n):
    """The rel32 calls / jumps of the other build's copy go where the Steam ones go: inside the stretch to the same
    offset, outside it to the same code."""
    return all(a - rva == b - other if rva <= a < rva + n else same_code(s, g, a, b)
               for a, b in zip(targets(s, rva, n), targets(g, other, n)))


check = "--check" in sys.argv
files = [a for a in sys.argv[1:] if a != "--check"] or sorted(glob.glob(os.path.join(SRC, "*.c")))
total, missing = 0, {"beta": 0, "GOG": 0}
for path in files:
    rows = []
    for line in open(path, encoding="utf-8"):
        f = re.match(r"\s*//@\s+(\w+)\s+0x([0-9A-Fa-f]+)\s+0x([0-9A-Fa-f]+)", line)
        if not f: continue
        name, rva, n = f.group(1), int(f.group(2), 16), int(f.group(3), 16)
        s.insns(rva, n)                                   # raises when the stretch is not whole instructions
        rvas, hashes = [rva], [s.fnv(rva, n)]
        for label, g in others:
            hits = [h for h in find(s, g, rva, n) if same_targets(g, rva, h, n)]
            at = hits[0] if len(hits) == 1 else 0
            if not at:
                print("sites.py: %s (+0x%X): %s in the %s file - that build will not get what uses it"
                      % (name, rva, "not found" if not hits else "%d copies" % len(hits), label))
                missing[label] += 1
            rvas.append(at)
            hashes.append(g.fnv(at, n) if at else 0)
        rows.append((name, rvas, hashes, n))
    if not rows: continue
    out = path[:-2] + ".sites.h"
    text = "// Written by tools/sites.py from the //@ lines of %s and the three game files. Do not edit.\n" % os.path.basename(path)
    for name, rvas, hashes, n in rows:
        text += 'static struct site S_%s = {{0x%07X, 0x%07X, 0x%07X}, {0x%08X, 0x%08X, 0x%08X}, 0x%X, "%s", 0};\n' % (
            name, *rvas, *hashes, n, name)
    if check:
        if not os.path.exists(out) or open(out, encoding="utf-8").read() != text:
            sys.exit("sites.py: %s is not what its //@ lines and the game files give - run tools/sites.py" % out)
    else:
        open(out, "w", encoding="utf-8", newline="\n").write(text)
    total += len(rows)
print("sites.py: %d stretches of game code, %d with no beta address, %d with no GOG address" % (total, missing["beta"], missing["GOG"]))
