# The contract with the old DLL: what players, the Mod Manager and other tools read stays the same.
# usage: contract.py <old dinput8.dll> <new dinput8.dll> <loader_test.exe> <scratch folder> <game dll> <game folder copy>
# Both DLLs are put through the same starts in scratch folders (the game DLL mapped: all fixes on; with two fixes
# switched off in rome2fix.ini; the game DLL loaded for real from a private copy), and compared are:
#   rome2fix.log: the header line's form, the STATUS block and the Culling line word for word
#   rome2fix.ini: every setting and section of a newly written file (only the head comment may differ)
#   the DLL: the version marker the self-update and the Mod Manager read, the exports other programs call
# The loader test's own checks are made for the new DLL; the old one only has to start (its exit code is not looked at).
import os, re, shutil, subprocess, sys

old, new, test, scratch, game, copy = [os.path.abspath(a) for a in sys.argv[1:7]]
failed = []


def check(ok, what):
    if not ok: failed.append(what)


def start(which, dll, mode, gamedll, base=None):
    d = os.path.join(scratch, "contract_%s_%s" % (which, mode))
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(base, d) if base else os.makedirs(d)
    shutil.copy(dll, os.path.join(d, "dinput8.dll"))
    subprocess.run([test, mode, d, gamedll or os.path.join(d, "empire.retail.dll")], capture_output=True, timeout=300)
    read = lambda n: open(os.path.join(d, n), "rb").read().decode("latin-1") if os.path.exists(os.path.join(d, n)) else ""
    return read("rome2fix.log"), read("rome2fix.ini")


def lines(log, mark):
    """The log's lines from the first that holds `mark`, without their time stamps."""
    out = [re.sub(r"^\[\d\d:\d\d:\d\d\.\d\d\d\] ", "", l) for l in log.splitlines()]
    return out[next((i for i, l in enumerate(out) if mark in l), len(out)):]


def status(log):
    s = lines(log, "STATUS:")
    return [l for l in s[:17] if l.startswith(("STATUS:", "  on ", "  OFF", "  part", "  Culling:"))]


def settings(ini):
    return [l for l in ini.splitlines() if l and not l.startswith(";")]


HEAD = r"======== Rome 2 Engine Performance Fix v\d+\.\d+(\.\d+)? - game started \d{4}-\d\d-\d\d \d\d:\d\d ========"
for mode, gamedll, base in (("mapped", game, None), ("ini", game, None), ("normal", None, copy)):
    a_log, a_ini = start("old", old, mode, gamedll, base)
    b_log, b_ini = start("new", new, mode, gamedll, base)
    check(re.search(HEAD, a_log) and re.search(HEAD, b_log), "%s: the header line's form" % mode)
    check(status(a_log) and status(a_log) == status(b_log),
          "%s: the STATUS block differs:\n  old: %s\n  new: %s" % (mode, "\n       ".join(status(a_log)), "\n       ".join(status(b_log))))
    if mode == "mapped":
        check(settings(a_ini) and settings(a_ini) == settings(b_ini), "a new rome2fix.ini's settings differ:\n  old: %s\n  new: %s" % (settings(a_ini), settings(b_ini)))
    print("contract %s: STATUS %s" % (mode, status(b_log)[0] if status(b_log) else "missing"))

a, b = open(old, "rb").read(), open(new, "rb").read()
mark = lambda d: re.search(rb"Rome2CPUPerfFix-version:(\d+)", d[:2 << 20])
check(mark(a) and mark(b) and int(mark(b).group(1)) >= int(mark(a).group(1)), "the version marker in the DLL's first 2 MB")
objdump = "C:/Tools/llvm-mingw-20261006-ucrt-x86_64/bin/llvm-objdump.exe"
exports = lambda p: set(re.findall(r"^\s+\d+\s+0x[0-9a-f]+\s+(\w+)$", subprocess.run([objdump, "-p", p], capture_output=True, text=True).stdout, re.M))
check(exports(old) <= exports(new), "an export of the old DLL is missing: %s" % sorted(exports(old) - exports(new)))
print("contract: marker %s, exports old %d new %d (%s)" % (mark(b).group(0).decode() if mark(b) else "none", len(exports(old)), len(exports(new)),
                                                          ", ".join(sorted(exports(new) - exports(old))) or "the same"))
for f in failed: print("CONTRACT BROKEN:", f)
sys.exit(1 if failed else 0)
