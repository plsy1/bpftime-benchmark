#!/usr/bin/env python3
"""RULES-k11.md static checks 1, 3, 4: ptxas facts per entry for every K11 rung against as built.
usage: static_k11.py   (reads cubin/mo1532_fsel/<v>.ptxas.txt and ovrv/mo1532_fsel/<v>/*.ptx)"""
import glob, os, re
here = os.path.dirname(os.path.abspath(__file__))
KS = '_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128E'
GATE = "\tld.const.u32 \t%bpftime_on, [__bpftime_probes_enabled];\n"

def entries(v):
    t = open(os.path.join(here, 'cubin/mo1532_fsel/%s.ptxas.txt' % v)).read()
    out = {}
    for m in re.finditer(r"Compiling entry function '([^']+)' for 'sm_87'\n.*?Function properties for \1\n\s+(\d+) bytes stack frame, (\d+) bytes spill stores, (\d+) bytes spill loads\n.*?Used (\d+) registers[^\n]*", t, re.S):
        out[m.group(1)] = dict(frame=int(m.group(2)), sst=int(m.group(3)), sld=int(m.group(4)), regs=int(m.group(5)))
    return out

base = entries('asbuilt')
fa = entries('faithful')
kname = [n for n in base if n.startswith(KS)]
assert len(kname) == 1, kname
k = kname[0]
print('entries in the module: %d; probed kernel %s...' % (len(base), k[:60]))
for v in ('asbuilt', 'faithful', 'r48', 'nowarn', 'nohost', 'bare'):
    e = entries(v)
    assert set(e) == set(base), v
    others = [n for n in base if n != k and e[n] != base[n]]
    ptx = glob.glob(os.path.join(here, 'ovrv/mo1532_fsel/%s/*.ptx' % v)) if v != 'asbuilt' else glob.glob(os.path.join(here, 'dumpv/mo1532_fsel/*.ptx'))
    gates = open(ptx[0]).read().count(GATE)
    p = e[k]
    q = 'at most 48 regs, no spills: %s' % ('yes' if (p['regs'] <= 48 and p['sst'] == 0 and p['sld'] == 0) else 'no')
    print('  %-9s kernel: %2d regs, %3d B frame, spill st/ld %d/%d  | other entries changed vs as built: %d  | gate loads %d  | %s' % (
        v, p['regs'], p['frame'], p['sst'], p['sld'], len(others), gates, q))
    for n in others:
        print('      changed: %s %s -> %s' % (n[:70], base[n], e[n]))
