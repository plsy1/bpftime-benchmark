"""RULES-ok2.md, S2 step 3: the control for the S2 build. Takes a patched PTX dump made with the
S2 build (gate read with ld.const) and removes every probe function's gate, as make_ok.py's
nogate does for the global form. usage: python3 -I make_nogate_s2.py <dump.ptx> <outdir>"""
import os, re, sys
src, outdir = sys.argv[1], sys.argv[2]
t = open(src).read()
GATE = (r"\t\{\n\t\.reg \.pred \t%bpftime_off;\n\t\.reg \.b32 \t%bpftime_on;\n"
        r"\tld\.const\.u32 \t%bpftime_on, \[__bpftime_probes_enabled\];\n"
        r"\tsetp\.eq\.s32 \t%bpftime_off, %bpftime_on, 0;\n(.*?)\t@%bpftime_off ret;\n\t\}\n")
n = t.count('@%bpftime_off ret;')
new, k = re.subn(GATE, "\t{\n\\1\t}\n", t, flags=re.S)
if n < 1 or k != n:
    raise SystemExit('gates %d, removed %d' % (n, k))
os.makedirs(outdir, exist_ok=True)
open(os.path.join(outdir, os.path.basename(src)), 'w').write(new)
print('removed', k, 'gates')
