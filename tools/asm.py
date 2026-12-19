# Reads the game's code: asm.py <steam rva hex> [bytes] [beta|gog]   (bytes default: up to the next function start)
# Prints the disassembly of the Steam build (or, with "beta" / "gog", of the same code found in that build).
# Ghidra's C for a function: ..\..\..\ghidra\dump.cmd <out file> <VA hex>  (VA = 0x10000000 + rva; Steam build)
import sys, bisect
from gamefile import Image, STEAM, BETA, GOG, BASE, MD, find, func_starts


def size_of(rva):
    """Bytes to the next function start in Ghidra's list; None when rva is not a function start."""
    starts = func_starts()
    i = bisect.bisect_left(starts, rva)
    if i == len(starts) or starts[i] != rva: return None
    return starts[i + 1] - rva if i + 1 < len(starts) else None


if __name__ == "__main__":
    rva = int(sys.argv[1], 16)
    if rva >= BASE: rva -= BASE
    args = sys.argv[2:]
    other = next((a for a in args if a in ("beta", "gog")), None)
    nums = [a for a in args if a not in ("beta", "gog")]
    n = int(nums[0], 0) if nums else size_of(rva) or 0x80   # not a function start: 128 bytes
    img = Image(STEAM)
    if other:
        g = Image(BETA if other == "beta" else GOG)
        hits = find(img, g, rva, n)
        print("%s: %s" % (other, ", ".join("+0x%X" % h for h in hits) or "not found"))
        if len(hits) != 1: sys.exit(1)
        img, rva = g, hits[0]
    for i in MD.disasm(img.b[rva:rva + n], BASE + rva):   # as far as it decodes: the last instruction may be cut
        print("+%07X  %-24s %s %s" % (i.address - BASE, i.bytes.hex(), i.mnemonic, i.op_str))
