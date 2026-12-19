# pe_checksum.py <exe>: fills in the PE header's checksum, as the linker's -release does (llvm-strip writes it back as 0).
# Microsoft's cloud ML flagged the Mod Manager without it (VirusTotal 2026-12-19: d78ff120 Wacapew.C!ml; with it undetected).
# The same sum as lld's -release: on dinput8.dll both give the same file byte for byte.
import sys, struct
p = sys.argv[1]; d = bytearray(open(p, 'rb').read())
co = struct.unpack_from('<I', d, 0x3c)[0] + 24 + 64
struct.pack_into('<I', d, co, 0)
s = 0
for (w,) in struct.iter_unpack('<H', d + b'\0' * (len(d) % 2)):
    s += w; s = (s & 0xffff) + (s >> 16)
struct.pack_into('<I', d, co, ((s + (s >> 16)) & 0xffff) + len(d))
open(p, 'wb').write(d)
