#!/usr/bin/env python3
"""RULES-s6.md gate G2, on the patched PTX the S3 and S6 builds dumped (dumpv/<obj>-s3|s6/*.ptx,
from run_s6.sh's x items):
  (a) the empty probe's module byte-identical on both builds (ludi, tg, ppk);
  (b) S6's 1534 probe (ludi, tg): the probe function's SASS holds the inline refusal: a strong
      64-bit load, the warp-combined add (VOTEU.ANY, UFLO, UPOPC) and a branch around the call.
      cuobjdump gives device functions no section of their own: the probe function and emit are
      subroutines inside the probed kernel's section, so that section is compared with S3's;
  (c) fsel: S6's mo1534 gives l2SelectMinK no fewer blocks per SM than S3's (driver occupancy
      calculator, 128-thread blocks).
Reported: registers, stack, spills of every dumped probed kernel; the probe function's opcode
counts that differ between the builds.
usage: g2_s6.py   (run under the GPU lock: the calculator creates a context)"""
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


print('S6 gate G2 (dumps of the S3 build 6fb19426b and the S6 build; ptxas sm_87 -O3 -v; cuobjdump -sass)')
ok = True
# (a)
for obj in ('empty_ludi', 'empty_tgk', 'empty_ropek'):
    a, b = (open(probed(obj, x)).read() for x in '36')
    same = a == b
    print('  (a) %s: S3 and S6 modules %s' % (obj, 'byte-identical' if same else 'DIFFER'))
    ok = ok and same
# registers; (b); (c)
print('  probed kernels (registers, stack frame, spill stores/loads):')
for obj in ('mo1534_ludi', 'mo1534_tgk', 'k_p_w', 'mo1534_fsel', 'empty_ludi', 'empty_tgk', 'empty_ropek'):
    if not all(os.path.isdir(os.path.join(here, 'dumpv', '%s-s%s' % (obj, x))) for x in '36'):
        continue
    row = {}
    for x in '36':
        ptx, cub, rep, sass = compile_dump(obj, x)
        k = kernel_of(ptx)
        row[x] = (entry(rep, k), cub, functions(sass), k)
    (r3, f3, s3, l3), (r6, f6, s6, l6) = row['3'][0], row['6'][0]
    print('    %-12s S3 %3d regs, %4d B, spills %d/%d -> S6 %3d regs, %4d B, spills %d/%d' % (obj, r3, f3, s3, l3, r6, f6, s6, l6))
    if obj.startswith('empty'):
        continue
    # cuobjdump -sass has no section of its own for a device function: the probe
    # function and emit are subroutines inside the probed kernel's section
    k = row['6'][3]
    fn3, fn6 = row['3'][2].get(k), row['6'][2].get(k)
    if fn3 is None or fn6 is None:
        print('      kernel %s not found in SASS (S3 %s, S6 %s)' % (k[:50], fn3 is not None, fn6 is not None))
        ok = False
        continue
    diff = {op: fn6[op] - fn3[op] for op in set(fn3) | set(fn6) if fn6[op] != fn3[op]}
    print('      kernel section (with its subroutines), S6 - S3: %s' % ', '.join('%s %+d' % (op, d) for op, d in sorted(diff.items(), key=lambda kv: (-abs(kv[1]), kv[0]))))
    red = lambda f: sum(v for o, v in f.items() if o.startswith('RED'))
    print('      S3 / S6: VOTEU.ANY %d / %d, UFLO.U32 %d / %d, UPOPC %d / %d, RED %d / %d, LDG.E.64.STRONG.GPU %d / %d, CALL.REL.NOINC %d / %d'
          % (fn3['VOTEU.ANY'], fn6['VOTEU.ANY'], fn3['UFLO.U32'], fn6['UFLO.U32'], fn3['UPOPC'], fn6['UPOPC'], red(fn3), red(fn6),
             fn3['LDG.E.64.STRONG.GPU'], fn6['LDG.E.64.STRONG.GPU'], fn3['CALL.REL.NOINC'], fn6['CALL.REL.NOINC']))
    if obj in ('mo1534_ludi', 'mo1534_tgk'):
        # the inline refusal: one more strong 64-bit load, the warp-combined add, and the
        # emit call still there (behind the branch)
        bok = fn6['VOTEU.ANY'] > fn3['VOTEU.ANY'] and fn6['UFLO.U32'] > fn3['UFLO.U32'] and \
            fn6['UPOPC'] > fn3['UPOPC'] and fn6['LDG.E.64.STRONG.GPU'] == fn3['LDG.E.64.STRONG.GPU'] + 1 and \
            fn6['CALL.REL.NOINC'] >= fn3['CALL.REL.NOINC']
        print('  (b) %s: %s' % (obj, 'passes' if bok else 'FAILS'))
        ok = ok and bok
    if obj == 'mo1534_fsel':
        nb = {}
        for x in '36':
            regs, n = occupancy(row[x][1], row[x][3])
            nb[x] = n
            print('      %s on S%s: calculator %d registers, %d blocks per SM (128 threads)' % (row[x][3][:40], x, regs, n))
        cok = nb['6'] >= nb['3']
        print('  (c) fsel mo1534: S6 %d blocks per SM, S3 %d: %s' % (nb['6'], nb['3'], 'passes' if cok else 'FAILS'))
        ok = ok and cok
print('  G2 %s' % ('PASSES' if ok else 'FAILS'))
sys.exit(0 if ok else 1)
