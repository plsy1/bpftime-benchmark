#!/usr/bin/env python3
"""RULES-s5.md amendment S5-A1, gate G2 for the variant, on the patched PTX dumped by the S6 build
(dumpv/<obj>-s6), commit 1 (dumpv/<obj>-s5c1) and the variant (dumpv/<obj>-s5); <obj>-np = without
prefill. Replaces g2_s5.py's checks:
  (a) the empty probes' modules byte-identical on S6 and the variant (ludi, tg);
  (b) the prefilled mo1533 modules byte-identical to commit 1's (ludi, tg, fsel);
  (b') the unprefilled mo1533 modules byte-identical to S6's (ludi, tg);
  (c) fsel: the variant's prefilled mo1533 gives l2SelectMinK no fewer blocks per SM than S6's.
usage: g2_s5b.py   (run under the GPU lock: the calculator creates a context)"""
import collections, ctypes, glob, os, re, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__))


def probed(obj, b):
    d = os.path.join(here, 'dumpv', '%s-s%s' % (obj, b))
    ptx = [p for p in sorted(glob.glob(d + '/*.ptx')) if '__retprobe_func__' in open(p, errors='replace').read()]
    if len(ptx) != 1:
        raise SystemExit('%s: %d probed modules dumped' % (d, len(ptx)))
    return ptx[0]


def kernel_of(ptx):
    names = set(re.findall(r'call(?:\.uni)?\s+__retprobe_func__([A-Za-z0-9_]+)\s*;', open(ptx).read()))
    if len(names) != 1:
        raise SystemExit('%s: probed kernels %s' % (ptx, sorted(names)))
    return names.pop()


def compile_dump(obj, b):
    ptx = probed(obj, b)
    out = os.path.join(here, 'cubin', '%s-s%s' % (obj, b))
    os.makedirs(out, exist_ok=True)
    cub, rep, sass = out + '/patched.cubin', out + '/patched.ptxas.txt', out + '/patched.sass.txt'
    if not os.path.exists(cub):
        with open(rep, 'w') as f:
            r = subprocess.run(['timeout', '3600', '/usr/local/cuda/bin/ptxas', '-arch=sm_87', '-O3', '-v',
                                ptx, '-o', cub], stdout=f, stderr=subprocess.STDOUT)
        if r.returncode != 0:
            raise SystemExit('ptxas failed on %s' % ptx)
    if not os.path.exists(sass):
        with open(sass, 'w') as f:
            r = subprocess.run(['timeout', '600', '/usr/local/cuda/bin/cuobjdump', '-sass', cub],
                               stdout=f, stderr=subprocess.STDOUT)
        if r.returncode != 0:
            raise SystemExit('cuobjdump failed on %s' % cub)
    return ptx, cub, rep, sass


def entry(rep, name):
    t = open(rep).read()
    m = re.search(r"Compiling entry function '%s' for 'sm_87'\n.*?Function properties for %s\n\s+(\d+) bytes stack frame, (\d+) bytes spill stores, (\d+) bytes spill loads\n.*?Used (\d+) registers" % (re.escape(name), re.escape(name)), t, re.S)
    if not m:
        raise SystemExit('%s: no entry %s' % (rep, name[:40]))
    return int(m.group(4)), int(m.group(1)), int(m.group(2)), int(m.group(3))


def functions(sass):
    """name -> opcode Counter, per 'Function : name' section of cuobjdump -sass"""
    out, cur = {}, None
    for line in open(sass):
        m = re.match(r'\s+Function : (\S+)', line)
        if m:
            cur = out.setdefault(m.group(1), collections.Counter())
            continue
        m = re.match(r'\s+/\*[0-9a-f]{4}\*/\s+(?:@!?U?P\w+\s+)?([A-Z][A-Z0-9_.]*)', line)
        if m and cur is not None:
            cur[m.group(1)] += 1
    return out


_cu = None
def occupancy(cub, name, block=128):
    global _cu
    cu = _cu or ctypes.CDLL('libcuda.so.1')
    def ck(r, what):
        if r != 0:
            raise SystemExit('%s failed: %d' % (what, r))
    if _cu is None:
        ck(cu.cuInit(0), 'cuInit')
        dev = ctypes.c_int(); ck(cu.cuDeviceGet(ctypes.byref(dev), 0), 'cuDeviceGet')
        ctx = ctypes.c_void_p(); ck(cu.cuDevicePrimaryCtxRetain(ctypes.byref(ctx), dev), 'retain')
        ck(cu.cuCtxSetCurrent(ctx), 'setcurrent')
        _cu = cu
    mod = ctypes.c_void_p(); ck(cu.cuModuleLoad(ctypes.byref(mod), cub.encode()), 'load')
    fn = ctypes.c_void_p(); ck(cu.cuModuleGetFunction(ctypes.byref(fn), mod, name.encode()), 'getfunction')
    regs = ctypes.c_int(); ck(cu.cuFuncGetAttribute(ctypes.byref(regs), 4, fn), 'attr')
    nb = ctypes.c_int(); ck(cu.cuOccupancyMaxActiveBlocksPerMultiprocessor(ctypes.byref(nb), fn, block, ctypes.c_size_t(0)), 'occ')
    cu.cuModuleUnload(mod)
    return regs.value, nb.value




print('S5 variant (amendment A1) gate G2 (dumps of S6 9fea623f1, commit 1 81d059278, the variant)')
ok = True
def same(obj, x, y, label):
    a, b = (open(probed(obj, z)).read() for z in (x, y))
    r = a == b
    print('  %s %s: s%s and s%s modules %s' % (label, obj, x, y, 'byte-identical' if r else 'DIFFER'))
    return r
for obj in ('empty_ludi', 'empty_tgk'):
    ok = same(obj, '6', '5', '(a)') and ok
for obj in ('mo1533_ludi', 'mo1533_tgk', 'mo1533_fsel'):
    ok = same(obj, '5c1', '5', '(b)') and ok
for obj in ('mo1533_ludi-np', 'mo1533_tgk-np'):
    ok = same(obj, '6', '5', "(b')") and ok
nb = {}
for x in '65':
    ptx, cub, rep, sass = compile_dump('mo1533_fsel', x)
    k = kernel_of(ptx)
    regs, n = occupancy(cub, k)
    nb[x] = n
    print('      %s on S%s: calculator %d registers, %d blocks per SM (128 threads)' % (k[:40], x, regs, n))
cok = nb['5'] >= nb['6']
print('  (c) fsel mo1533: variant %d blocks per SM, S6 %d: %s' % (nb['5'], nb['6'], 'passes' if cok else 'FAILS'))
ok = ok and cok
print('  G2 %s' % ('PASSES' if ok else 'FAILS'))
sys.exit(0 if ok else 1)
