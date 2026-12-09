#!/usr/bin/env python3
"""RULES-s3.md gate G2, on the patched PTX the S1 and S3 builds dumped (dumpv/<obj>-s1|s3/*.ptx,
from run_s3.sh's x items):
  (a) empty2's probed module byte-identical on both builds (ludi, tg);
  (b) S3's mo1530l module = make_ok.py's `reg` variant of S1's (ludi, tg), with %ovtv0 named
      %bpftime_tv0 and declared `.reg .b64 \t%bpftime_tv<1>;`;
  (c) S3's mo1530: no STL/LDL in the probed kernel's SASS and a 0 B stack (ludi, tg);
  (d) fsel: S3's mo1530l gives l2SelectMinK no fewer blocks per SM than S1's (driver occupancy
      calculator, 128-thread blocks, as K11).
Reported: registers, stack, spills, STL/LDL of every dumped probed kernel on both builds.
usage: g2_s3.py   (run under the GPU lock: the calculator creates a context)"""
import ctypes, glob, os, re, subprocess, sys, tempfile
here = os.path.dirname(os.path.abspath(__file__))
MAKE_OK = os.path.join(here, '..', 'optck', 'make_ok.py')
KERNELS = {
    'ludi': '_Z12lud_internalPfii',
    'tgk': '_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj',
    'fsel': '_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_',
}


def probed(obj, b):
    """the dumped module that holds a probe (one per dump directory)"""
    d = os.path.join(here, 'dumpv', '%s-s%s' % (obj, b))
    ptx = [p for p in sorted(glob.glob(d + '/*.ptx')) if '__retprobe_func__' in open(p, errors='replace').read()]
    if len(ptx) != 1:
        raise SystemExit('%s: %d probed modules dumped' % (d, len(ptx)))
    return ptx[0]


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
    k = KERNELS[obj.rsplit('_', 1)[1]]
    if not os.path.exists(sass):
        with open(sass, 'w') as f:
            r = subprocess.run(['timeout', '600', '/usr/local/cuda/bin/cuobjdump', '-sass', '-fun', k, cub],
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


def local_ops(sass):
    t = open(sass).read()
    return len(re.findall(r'\bSTL(\.[A-Z0-9]+)*\b', t)), len(re.findall(r'\bLDL(\.[A-Z0-9]+)*\b', t))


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


print('S3 gate G2 (dumps of the S1 build efbc0cad3 and the S3 build; ptxas sm_87 -O3 -v; cuobjdump -sass)')
ok = True
# (a)
for c in ('ludi', 'tgk'):
    a, b = (open(probed('empty2_' + c, x)).read() for x in '13')
    same = a == b
    print('  (a) empty2_%s: S1 and S3 modules %s (%s / %s)' % (c, 'byte-identical' if same else 'DIFFER',
          os.path.basename(probed('empty2_' + c, '1'))[:16], os.path.basename(probed('empty2_' + c, '3'))[:16]))
    ok = ok and same
# (b)
for c in ('ludi', 'tgk'):
    src = probed('mo1530l_' + c, '1')
    with tempfile.TemporaryDirectory() as td:
        r = subprocess.run([sys.executable, '-I', MAKE_OK, src, td, 'mo1530l', 'reg'], capture_output=True, text=True)
        if r.returncode != 0:
            print('  (b) mo1530l_%s: make_ok.py failed: %s' % (c, (r.stdout + r.stderr).strip()[:300]))
            ok = False
            continue
        rung = open(os.path.join(td, 'reg', os.path.basename(src))).read()
    rung = rung.replace('\t.reg .b64 \t%ovtv0;\n', '\t.reg .b64 \t%bpftime_tv<1>;\n').replace('%ovtv0', '%bpftime_tv0')
    s3 = open(probed('mo1530l_' + c, '3')).read()
    same = rung == s3
    print('  (b) mo1530l_%s: S3 module %s K1\'s `reg` variant of S1\'s (renamed)' % (c, 'equals' if same else 'DIFFERS FROM'))
    if not same:
        al, bl = rung.splitlines(), s3.splitlines()
        for i, (x, y) in enumerate(zip(al, bl)):
            if x != y:
                print('      first difference at line %d:\n        rung: %r\n        S3:   %r' % (i + 1, x[:150], y[:150]))
                break
        else:
            print('      lengths differ: %d / %d lines' % (len(al), len(bl)))
    ok = ok and same
# registers, stack, local memory; (c), (d)
print('  probed kernels (registers, stack frame, spill stores/loads, STL/LDL in SASS):')
for c in ('ludi', 'tgk', 'fsel'):
    k = KERNELS[c]
    for p in ('empty2', 'mo1530l', 'mo1530'):
        obj = '%s_%s' % (p, c)
        if not all(os.path.isdir(os.path.join(here, 'dumpv', '%s-s%s' % (obj, x))) for x in '13'):
            continue
        row = []
        for x in '13':
            ptx, cub, rep, sass = compile_dump(obj, x)
            rg, fr, ss, sl = entry(rep, k)
            stl, ldl = local_ops(sass)
            row.append((rg, fr, ss, sl, stl, ldl, cub))
            if p == 'mo1530' and x == '3' and c != 'fsel':
                cok = stl == 0 and ldl == 0 and fr == 0
                print('  (c) mo1530_%s on S3: STL %d, LDL %d, stack %d B: %s' % (c, stl, ldl, fr, 'passes' if cok else 'FAILS'))
                ok = ok and cok
        print('    %-14s S1 %3d regs, %4d B, spills %d/%d, STL %d LDL %d -> S3 %3d regs, %4d B, spills %d/%d, STL %d LDL %d'
              % (obj, *row[0][:6], *row[1][:6]))
        if c == 'fsel':
            nb = []
            for x, rr in zip('13', row):
                regs, n = occupancy(rr[6], k)
                nb.append(n)
                print('      l2SelectMinK on S%s: calculator %d registers, %d blocks per SM (128 threads)' % (x, regs, n))
            if p == 'mo1530l':
                dok = nb[1] >= nb[0]
                print('  (d) fsel mo1530l: S3 %d blocks per SM, S1 %d: %s' % (nb[1], nb[0], 'passes' if dok else 'FAILS'))
                ok = ok and dok
print('  G2 %s' % ('PASSES' if ok else 'FAILS'))
sys.exit(0 if ok else 1)
