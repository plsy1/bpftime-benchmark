#!/usr/bin/env python3
"""RULES-s1.md gate G2: ptxas (sm_87 -O3 -v, as bpftime's nvPTXCompiler) on the patched PTX the S1
and S2 builds dumped (dumpv/<obj>-s1|s2/*.ptx, from run_s1f.sh / run_s1l.sh dump items), then the
driver's occupancy calculator (cuOccupancyMaxActiveBlocksPerMultiprocessor, 128-thread blocks,
no dynamic shared memory, as K11) on fsel's l2SelectMinK<int, float, 32, 2, 128>.
Gate: S1's l2SelectMinK at <= 48 registers, 0 spills, 10 blocks per SM.
Also reported (not gated): every entry whose registers, frame or spills differ between the S2 and
the S1 dump of the same object (tg's and pp's probed kernels among them).
usage: g2_s1.py   (run under the GPU lock: the calculator creates a context)"""
import ctypes, glob, os, re, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__))
K = '_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_'


def compile_dump(obj, b):
    """the dump's module that holds a probe (one per dump directory) -> cubin and ptxas report"""
    d = os.path.join(here, 'dumpv', '%s-s%s' % (obj, b))
    ptx = [p for p in sorted(glob.glob(d + '/*.ptx')) if '__retprobe_func__' in open(p, errors='replace').read()]
    if len(ptx) != 1:
        raise SystemExit('%s: %d probed modules dumped' % (d, len(ptx)))
    out = os.path.join(here, 'cubin', '%s-s%s' % (obj, b))
    os.makedirs(out, exist_ok=True)
    cub, rep = out + '/patched.cubin', out + '/patched.ptxas.txt'
    if not os.path.exists(cub):
        with open(rep, 'w') as f:
            r = subprocess.run(['timeout', '3600', '/usr/local/cuda/bin/ptxas', '-arch=sm_87', '-O3', '-v',
                                ptx[0], '-o', cub], stdout=f, stderr=subprocess.STDOUT)
        if r.returncode != 0:
            raise SystemExit('ptxas failed on %s' % ptx[0])
    return ptx[0], cub, rep


def entries(rep):
    t = open(rep).read()
    out = {}
    for m in re.finditer(r"Compiling entry function '([^']+)' for 'sm_87'\n.*?Function properties for \1\n\s+(\d+) bytes stack frame, (\d+) bytes spill stores, (\d+) bytes spill loads\n.*?Used (\d+) registers[^\n]*", t, re.S):
        out[m.group(1)] = (int(m.group(5)), int(m.group(2)), int(m.group(3)), int(m.group(4)))
    return out


def occupancy(cub, name):
    cu = ctypes.CDLL('libcuda.so.1')
    def ck(r, what):
        if r != 0:
            raise SystemExit('%s failed: %d' % (what, r))
    ck(cu.cuInit(0), 'cuInit')
    dev = ctypes.c_int(); ck(cu.cuDeviceGet(ctypes.byref(dev), 0), 'cuDeviceGet')
    ctx = ctypes.c_void_p(); ck(cu.cuDevicePrimaryCtxRetain(ctypes.byref(ctx), dev), 'retain')
    ck(cu.cuCtxSetCurrent(ctx), 'setcurrent')
    mod = ctypes.c_void_p(); ck(cu.cuModuleLoad(ctypes.byref(mod), cub.encode()), 'load')
    fn = ctypes.c_void_p(); ck(cu.cuModuleGetFunction(ctypes.byref(fn), mod, name.encode()), 'getfunction')
    regs = ctypes.c_int(); ck(cu.cuFuncGetAttribute(ctypes.byref(regs), 4, fn), 'attr')
    nb = ctypes.c_int(); ck(cu.cuOccupancyMaxActiveBlocksPerMultiprocessor(ctypes.byref(nb), fn, 128, ctypes.c_size_t(0)), 'occ')
    cu.cuModuleUnload(mod)
    return regs.value, nb.value


print('S1 gate G2 (ptxas sm_87 -O3 -v on the dumped patched modules; driver occupancy calculator)')
ok = True
for obj in ('mo1532_fsel', 'mo1532_mmvq', 'mo1532_ropek'):
    have = all(os.path.isdir(os.path.join(here, 'dumpv', '%s-s%s' % (obj, b))) for b in '12')
    if not have:
        print('  %s: dumps missing' % obj)
        ok = ok and obj != 'mo1532_fsel'
        continue
    r = {b: compile_dump(obj, b) for b in '21'}
    e = {b: entries(r[b][2]) for b in '21'}
    print('  %s: %d entries; S2 %s, S1 %s' % (obj, len(e['1']), os.path.basename(r['2'][0])[:16], os.path.basename(r['1'][0])[:16]))
    if set(e['1']) != set(e['2']):
        print('    entry sets differ')
    for n in sorted(set(e['1']) & set(e['2'])):
        if e['1'][n] != e['2'][n]:
            print('    %-60s S2 %2d regs, %4d B frame, spills %d/%d -> S1 %2d regs, %4d B frame, spills %d/%d' % ((n[:57] + '...') if len(n) > 60 else n, *e['2'][n], *e['1'][n]))
    if obj == 'mo1532_fsel':
        for b in '21':
            regs, nb = occupancy(r[b][1], K)
            rg, fr, ss, sl = e[b][K]
            print('    l2SelectMinK on S%s: ptxas %d registers, frame %d B, spills %d/%d; calculator %d registers, %d blocks per SM' % (b, rg, fr, ss, sl, regs, nb))
        rg, fr, ss, sl = e['1'][K]
        regs, nb = occupancy(r['1'][1], K)
        gate = rg <= 48 and ss == 0 and sl == 0 and nb == 10
        print('  G2 %s: S1 l2SelectMinK %d registers, spills %d/%d, %d blocks per SM (want <= 48, 0, 10)' % ('PASSES' if gate else 'FAILS', rg, ss, sl, nb))
        ok = ok and gate
sys.exit(0 if ok else 1)
