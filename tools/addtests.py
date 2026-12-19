# Puts a fix's "t ..." / "broken ..." lines from its notes file into build.sh, before the DLL step.
# usage: addtests.py <fix> ...      (lines already in build.sh are left alone)
import os, sys

root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
path = os.path.join(root, "build.sh")
text = open(path, encoding="utf-8").read()
end = '# ---- the DLL: every part in src/'   # the tests come before the DLL is linked
for fix in sys.argv[1:]:
    lines = [l.strip() for l in open(os.path.join(root, "notes", fix + ".md"), encoding="utf-8")
             if l.strip().startswith(("t " + fix, "broken " + fix))]
    new = [l for l in lines if l not in text]
    if new: text = text.replace(end, "\n".join(new) + "\n\n" + end)
    print("%s: %d lines added" % (fix, len(new)))
open(path, "w", encoding="utf-8", newline="\n").write(text)
