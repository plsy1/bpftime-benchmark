#!/usr/bin/env python3
"""RULES-s5.md gate G2, on the patched PTX the S6 and S5 builds dumped (dumpv/<obj>-s6|s5/*.ptx,
from run_s5.sh's x items; <obj>-np = without prefill):
  (a) the empty probe's module byte-identical on both builds (ludi, tg);
  (b) S5's mo1533 (ludi, tg): one word, __bpftime_dhk_<fd>_0, initialised to key 0's live header
      (prefilled) or 0 (not prefilled), and the probed kernel's SASS reads a constant bank (c[0x3])
      more often than S6's (the word is read, not folded);
  (c) fsel: S5's prefilled mo1533 gives l2SelectMinK no fewer blocks per SM than S6's.
Reported: registers, stack, spills of every dumped probed kernel.
usage: g2_s5.py   (run under the GPU lock: the calculator creates a context)"""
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



print('S5 gate G2 (dumps of the S6 build 9fea623f1 and the S5 build; ptxas sm_87 -O3 -v; cuobjdump -sass)')
ok = True
# (a)
for obj in ('empty_ludi', 'empty_tgk'):
    a, b = (open(probed(obj, x)).read() for x in '65')
    same = a == b
    print('  (a) %s: S6 and S5 modules %s' % (obj, 'byte-identical' if same else 'DIFFER'))
    ok = ok and same
# (b) the words: prefilled bound, unprefilled 0, read from a constant bank in SASS
cbank = lambda f: sum(1 for l in open(f) if 'c[0x3]' in l)
for obj, want_bound in (('mo1533_ludi', True), ('mo1533_tgk', True), ('mo1533_ludi-np', False), ('mo1533_tgk-np', False)):
    if not all(os.path.isdir(os.path.join(here, 'dumpv', '%s-s%s' % (obj, x))) for x in '65'):
        print('  (b) %s: dumps missing' % obj); ok = False; continue
    t5 = open(probed(obj, '5')).read()
    words = re.findall(r'\.visible \.const \.align 8 \.b64 (__bpftime_dhk_\d+_(\d+)) = (-?\d+);', t5)
    s6 = compile_dump(obj, '6')[3]; s5 = compile_dump(obj, '5')[3]
    c6, c5 = cbank(s6), cbank(s5)
    good = len(words) == 1 and words[0][1] == '0' and ((int(words[0][2]) != 0) == want_bound) and c5 > c6
    print('  (b) %s: words %s; SASS lines reading c[0x3]: S6 %d, S5 %d: %s' % (obj, [(w[0], w[2]) for w in words], c6, c5, 'passes' if good else 'FAILS'))
    ok = ok and good
# registers; (c)
print('  probed kernels (registers, stack frame, spill stores/loads):')
for obj in ('mo1533_ludi', 'mo1533_tgk', 'mo1533_ludi-np', 'mo1533_tgk-np', 'mo1533_fsel', 'empty_ludi', 'empty_tgk'):
    if not all(os.path.isdir(os.path.join(here, 'dumpv', '%s-s%s' % (obj, x))) for x in '65'):
        continue
    row = {}
    for x in '65':
        ptx, cub, rep, sass = compile_dump(obj, x)
        k = kernel_of(ptx)
        row[x] = (entry(rep, k), cub, k)
    (r6, f6, s6_, l6), (r5, f5, s5_, l5) = row['6'][0], row['5'][0]
    print('    %-15s S6 %3d regs, %4d B, spills %d/%d -> S5 %3d regs, %4d B, spills %d/%d' % (obj, r6, f6, s6_, l6, r5, f5, s5_, l5))
    if obj == 'mo1533_fsel':
        nb = {}
        for x in '65':
            regs, n = occupancy(row[x][1], row[x][2])
            nb[x] = n
            print('      %s on S%s: calculator %d registers, %d blocks per SM (128 threads)' % (row[x][2][:40], x, regs, n))
        cok = nb['5'] >= nb['6']
        print('  (c) fsel mo1533: S5 %d blocks per SM, S6 %d: %s' % (nb['5'], nb['6'], 'passes' if cok else 'FAILS'))
        ok = ok and cok
print('  G2 %s' % ('PASSES' if ok else 'FAILS'))
sys.exit(0 if ok else 1)
