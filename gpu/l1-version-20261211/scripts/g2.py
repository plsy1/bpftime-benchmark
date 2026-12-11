#!/usr/bin/env python3
"""RULES-l1.md G2: S10 against L1 dumps of every probe object.
G2a: each L1 module equals an S10 module with only its first `.version` line changed to the
module's own (9.2); CUTLASS: each L1 module equals acc-20261211's S10 override byte for byte.
G2b: each S10/L1 pair compiled offline (ptxas sm_87 -O3, the agent's options) and every
function's SASS compared (instruction text and encoding). CUTLASS's S10 dump does not compile
(the problem L1 fixes); its comparison is G2a against the override, which is what acc ran.
usage: g2.py   (in proto/l1, after dumps.sh s10 and dumps.sh l1)"""
import glob, hashlib, os, re, subprocess, sys
PTXAS = '/usr/local/cuda/bin/ptxas'; CUOBJ = '/usr/local/cuda/bin/cuobjdump'
WORK = 'g2work'; os.makedirs(WORK, exist_ok=True)
ACC = '../acc'

def files(d):
    return sorted(glob.glob(os.path.join(d, '*.ptx')))

def to_92(t):
    return re.sub(r'^\.version 8\.1$', '.version 9.2', t, count=1, flags=re.M)

def sass(ptx_path, tag):
    cub = os.path.join(WORK, tag + '.cubin')
    r = subprocess.run([PTXAS, '-arch=sm_87', '-O3', ptx_path, '-o', cub], capture_output=True, text=True)
    if r.returncode != 0:
        return None, r.stderr.strip().split('\n')[-1][:160]
    out = subprocess.run([CUOBJ, '-sass', cub], capture_output=True, text=True).stdout
    funcs = {}
    for part in re.split(r'\n\s*Function : ', out)[1:]:
        name = part.split('\n', 1)[0].strip()
        funcs[name] = [l.strip() for l in part.split('\n')[1:] if re.match(r'\s*/\*[0-9a-f]{4,}\*/', l) or re.match(r'\s+/\* 0x[0-9a-f]+ \*/', l)]
    return funcs, None

pairs = []  # (label, s10 dir, l1 dir, cutlass override dir or None)
for d in sorted(glob.glob('dumpv/*-s10')):
    obj = os.path.basename(d)[:-4]
    pairs.append((obj, d, 'dumpv/%s-l1' % obj, None))
for d in sorted(glob.glob('dump-s10/*')):
    obj = os.path.basename(d)
    pairs.append((obj, d, 'dump-l1/%s' % obj, None))
for d in sorted(glob.glob('dump-l1/*')):
    obj = os.path.basename(d)
    if re.search(r'_(csg|chg|chc)$', obj):
        pairs.append((obj, os.path.join(ACC, 'dump-s10', obj), d, os.path.join(ACC, 'ovr-s10', obj)))

bad = 0; timed = []
print('%-22s %7s %5s %-34s %s' % ('object', 'modules', 'G2a', 'G2b (functions: identical / differ)', 'notes'))
for obj, ds, dl, ovr in pairs:
    S, L = files(ds), files(dl)
    lt = {open(p).read(): p for p in L}
    notes = []
    if not S or not L:
        print('%-22s missing dumps (s10 %d, l1 %d)' % (obj, len(S), len(L))); bad += 1; continue
    g2a = True; g2b_same = g2b_diff = 0; difffuncs = []
    for p in S:
        st = open(p).read()
        if ovr:
            o = os.path.join(ovr, os.path.basename(p))
            ref = open(o).read() if os.path.exists(o) else None
            if ref is None or ref not in lt:
                g2a = False; notes.append('L1 != override ' + os.path.basename(p)[:12])
            continue
        want = to_92(st)
        if want == st:
            notes.append('S10 module without `.version 8.1` ' + os.path.basename(p)[:12])
        if want not in lt:
            g2a = False; notes.append('no L1 module = S10 with 9.2 for ' + os.path.basename(p)[:12]); continue
        f1, e1 = sass(p, obj + '-s10-' + os.path.basename(p)[:12])
        f2, e2 = sass(lt[want], obj + '-l1-' + os.path.basename(p)[:12])
        if e1 or e2:
            notes.append('ptxas: ' + (e1 or e2)); g2b_diff += 1; continue
        for name in sorted(set(f1) | set(f2)):
            if f1.get(name) == f2.get(name):
                g2b_same += 1
            else:
                g2b_diff += 1; difffuncs.append(name[:40])
    if len(lt) != len(S):
        g2a = False; notes.append('module count s10 %d l1 %d' % (len(S), len(L)))
    if not g2a or g2b_diff:
        bad += 1
    if g2b_diff:
        timed.append(obj)
    g2b = 'n/a (override = what acc ran)' if ovr else '%d / %d' % (g2b_same, g2b_diff)
    print('%-22s %7d %5s %-34s %s' % (obj, len(S), 'OK' if g2a else 'FAIL', g2b, '; '.join(notes + difffuncs[:3])))
print('\nobjects: %d; with a failure or a SASS difference: %d; need a timed check: %s' % (len(pairs), bad, timed or 'none'))
