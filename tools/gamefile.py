# The two game files as the fixes see them: bytes at their addresses, where the loader relocates, and the same
# function found in the other build. Used by sites.py (the address table) and asm.py (reading the game's code).
import os, struct, capstone

# Rome II: the Steam build 69CE2041 (the reference: //@ lines give its addresses), the "pantheon" beta 6AB978BD, GOG 6A564E92
_bins = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../gamebins")
STEAM = os.environ.get("GAME", os.path.join(_bins, "69CE2041/empire.retail.dll"))
BETA = os.environ.get("BETA", os.path.join(_bins, "6AB978BD/empire.retail.dll"))
GOG = os.environ.get("GOG", os.path.join(_bins, "6A564E92/empire.retail.dll"))
STAMPS = (0x69CE2041, 0x6AB978BD, 0x6A564E92)
# Function starts of the Steam build (Ghidra's analysis, one hex rva a line): sizes for asm.py, owners for xref.py
FUNCS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../tools/funcs_cache.txt")


def func_starts():
    return sorted(int(l, 16) for l in open(FUNCS) if l.strip())
BASE = 0x10000000
MD = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
MD.detail = True


class Image:
    def __init__(self, path):
        d = open(path, "rb").read()
        pe = struct.unpack_from("<I", d, 0x3C)[0]
        self.stamp = struct.unpack_from("<I", d, pe + 8)[0]
        nsec, optsize = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
        opt = pe + 24
        assert struct.unpack_from("<I", d, opt + 28)[0] == BASE, "image base"
        img = bytearray(struct.unpack_from("<I", d, opt + 56)[0])
        self.sections = {}
        for i in range(nsec):
            s = opt + optsize + 40 * i
            vsize, va, rsize, raw = struct.unpack_from("<IIII", d, s + 8)
            img[va:va + min(vsize, rsize)] = d[raw:raw + min(vsize, rsize)]
            self.sections[d[s:s + 8].rstrip(b"\0").decode()] = (va, vsize)
        self.b = bytes(img)
        rva, size = struct.unpack_from("<II", d, opt + 96 + 8 * 5)   # the base relocation directory
        self.relocs = set()
        p = rva
        while p < rva + size:
            page, block = struct.unpack_from("<II", img, p)
            if block < 8: break
            for k in range((block - 8) // 2):
                e = struct.unpack_from("<H", img, p + 8 + 2 * k)[0]
                if e >> 12 == 3: self.relocs.add(page + (e & 0xFFF))   # IMAGE_REL_BASED_HIGHLOW
            p += block
        self.text = self.sections[".text"]

    def u32(self, rva): return struct.unpack_from("<I", self.b, rva)[0]

    def insns(self, rva, n):
        """Whole instructions of [rva, rva+n); raises if the range does not end on an instruction boundary.
        A relocated address that begins where an instruction would begin is a jump-table entry inside the code and is
        stepped over (an instruction's own address operand never starts the instruction)."""
        out, p = [], rva
        while p < rva + n:
            if p in self.relocs:
                p += 4
                continue
            i = next(MD.disasm(self.b[p:min(p + 16, rva + n)], BASE + p), None)
            if i is None: raise ValueError("+0x%X: %d bytes do not decode as whole instructions (stops at +0x%X)" % (rva, n, p))
            out.append(i)
            p += i.size
        if p != rva + n: raise ValueError("+0x%X: %d bytes do not end on an instruction boundary" % (rva, n))
        return out

    def mask(self, rva, n):
        """1 for every byte of [rva, rva+n) that differs between builds by design: relocated addresses and the
        rel32 operands of call / jmp / jcc (targets move when code moves)."""
        m = bytearray(n)
        for r in self.relocs_in(rva, n):
            assert rva <= r and r + 4 <= rva + n, "a relocation straddles the range at +0x%X" % r
            m[r - rva:r - rva + 4] = b"\1\1\1\1"
        for i in self.insns(rva, n):
            if (capstone.x86.X86_GRP_JUMP in i.groups or capstone.x86.X86_GRP_CALL in i.groups) and i.encoding.imm_size == 4 \
                    and i.operands and i.operands[0].type == capstone.x86.X86_OP_IMM:
                o = i.address - BASE - rva + i.encoding.imm_offset
                m[o:o + 4] = b"\1\1\1\1"
        return m

    def relocs_in(self, rva, n): return sorted(r for r in range(rva - 3, rva + n) if r in self.relocs)

    def fnv(self, rva, n):
        h = 0x811C9DC5
        for c in self.b[rva:rva + n]: h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
        return h


def find(src, dst, rva, n):
    """The addresses in dst whose n bytes equal src's at rva outside the mask, with relocations at the same places."""
    want, m = src.b[rva:rva + n], src.mask(rva, n)
    best, i = (0, 0), 0                                  # the longest unmasked run is the search key
    while i < n:
        if m[i]: i += 1; continue
        j = i
        while j < n and not m[j]: j += 1
        if j - i > best[1] - best[0]: best = (i, j)
        i = j
    assert best[1] - best[0] >= 4, "+0x%X: no run of 4 plain bytes to search for" % rva
    key, lo, hi = want[best[0]:best[1]], dst.text[0], dst.text[0] + dst.text[1]
    rel = [r - rva for r in src.relocs_in(rva, n)]
    hits, p = [], dst.b.find(key, lo, hi)
    while p != -1:
        c = p - best[0]
        if all(m[k] or dst.b[c + k] == want[k] for k in range(n)) and [r - c for r in dst.relocs_in(c, n)] == rel:
            hits.append(c)
        p = dst.b.find(key, p + 1, hi)
    return hits


def same_code(src, dst, a, b, n=32):
    """The code at src +a and dst +b is the same for at least n bytes of whole instructions (masked as in find)."""
    size = 0
    for i in MD.disasm(src.b[a:a + n + 16], BASE + a):
        size += i.size
        if size >= n: break
    if size < n: return False
    m, rel = src.mask(a, size), [r - a for r in src.relocs_in(a, size)]
    return all(m[k] or src.b[a + k] == dst.b[b + k] for k in range(size)) and [r - b for r in dst.relocs_in(b, size)] == rel
