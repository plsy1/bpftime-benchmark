#!/usr/bin/env python3
"""A1 static step: lat's patched modules on p0, s10, l1: matched by their kernels, the PTX diff
size, and per kernel the registers, stack and SASS instruction count; SASS compared per function.
usage: lat_static.py"""
import glob, os, re, subprocess
PTXAS = '/usr/local/cuda/bin/ptxas'; CUOBJ = '/usr/local/cuda/bin/cuobjdump'
os.makedirs('static', exist_ok=True)
def mods(b):
    out = {}
    for f in sorted(glob.glob('dump/lat-%s/*.ptx' % b)):
        t = open(f).read()
        ents = sorted(re.findall(r'^(?:\.visible\s+|\.weak\s+)?\.entry\s+(\w+)', t, re.M))
        probed = [e for e in ents if ('probe_func__' + e in t)]
        out[tuple(probed)] = f
    return out
def compile_(f, tag):
    cub = 'static/%s.cubin' % tag
    r = subprocess.run([PTXAS, '-arch=sm_87', '-O3', '-v', f, '-o', cub], capture_output=True, text=True)
    info = {}
    for m in re.finditer(r"Compiling entry function '(\w+)'.*?\n(?:.*?\n)?.*?(\d+) bytes stack frame.*?\n.*?Used (\d+) registers", r.stderr, re.S):
        info[m.group(1)] = (int(m.group(3)), int(m.group(2)))
    sass = subprocess.run([CUOBJ, '-sass', cub], capture_output=True, text=True).stdout
    funcs = {}
    for part in re.split(r'\n\s*Function : ', sass)[1:]:
        name = part.split('\n', 1)[0].strip()
        funcs[name] = [l.strip() for l in part.split('\n')[1:] if re.match(r'\s*/\*[0-9a-f]{4,}\*/', l)]
    return info, funcs, r.returncode
B = ['p0', 's10', 'l1']
M = {b: mods(b) for b in B}
for key in M['p0']:
    print('module probing %s' % ', '.join(k[:40] for k in key))
    res = {}
    for b in B:
        f = M[b].get(key)
        if not f:
            print('  %s: missing' % b); continue
        res[b] = compile_(f, '%s-%s' % (b, key[0][:30]))
        print('  %-4s %s  ptxas rc %d' % (b, os.path.basename(f)[:12], res[b][2]))
    for k in key:
        line = '    %-42s' % k[:42]
        for b in B:
            if b in res and k in res[b][0]:
                line += '  %s: %d regs %d B stack %d instr' % (b, res[b][0][k][0], res[b][0][k][1], len(res[b][1].get(k, [])))
        print(line)
    for a, c in (('p0', 's10'), ('s10', 'l1')):
        if a in res and c in res:
            fa, fc = res[a][1], res[c][1]
            same = [n for n in fa if fa.get(n) == fc.get(n)]
            diff = [n for n in set(fa) | set(fc) if fa.get(n) != fc.get(n)]
            print('    SASS %s -> %s: %d functions identical, %d differ %s' % (a, c, len(same), len(diff), [d[:30] for d in diff][:6]))
