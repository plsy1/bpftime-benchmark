#!/usr/bin/env python3
"""RULES-k11.md amendment A4: the CUDA driver's occupancy calculator on this round's offline cubins
(ptxas sm_87 -O3, cubin/<obj>/<v>.cubin): registers, local bytes and the maximum resident blocks
per SM for 128-thread blocks with no dynamic shared memory (fsel's launches: 512 x 128, 1 KiB
static shared memory). Calibration: `empty` must give 10 blocks (n1's ncu report of the unprobed
48-register kernel: block limit 10 by registers, 12 by warps, 16 by shared memory).
usage: occ_k11.py   (run under the GPU lock; it creates a context and loads modules only)"""
import ctypes, os
here = os.path.dirname(os.path.abspath(__file__))
K = b'_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_'
cu = ctypes.CDLL('libcuda.so.1')
def ck(r, what):
    if r != 0:
        raise SystemExit('%s failed: %d' % (what, r))
ck(cu.cuInit(0), 'cuInit')
dev = ctypes.c_int(); ck(cu.cuDeviceGet(ctypes.byref(dev), 0), 'cuDeviceGet')
ctx = ctypes.c_void_p(); ck(cu.cuDevicePrimaryCtxRetain(ctypes.byref(ctx), dev), 'retain')
ck(cu.cuCtxSetCurrent(ctx), 'setcurrent')
ITEMS = [('empty', 'empty_fsel/asbuilt'), ('mo1532', 'mo1532_fsel/asbuilt'), ('o1532-faithful', 'mo1532_fsel/faithful'),
         ('o1532-r48', 'mo1532_fsel/r48'), ('o1532-nowarn', 'mo1532_fsel/nowarn'), ('o1532-nohost', 'mo1532_fsel/nohost'),
         ('o1532-bare', 'mo1532_fsel/bare')]
print('K11 occupancy calculator (driver, cuOccupancyMaxActiveBlocksPerMultiprocessor, block 128, dynamic smem 0)')
for name, c in ITEMS:
    mod = ctypes.c_void_p(); ck(cu.cuModuleLoad(ctypes.byref(mod), os.path.join(here, 'cubin', c + '.cubin').encode()), 'load ' + c)
    fn = ctypes.c_void_p(); ck(cu.cuModuleGetFunction(ctypes.byref(fn), mod, K), 'getfunction')
    a = {}
    for label, attr in (('regs', 4), ('local B', 3), ('static smem B', 1), ('max threads/block', 0)):
        v = ctypes.c_int(); ck(cu.cuFuncGetAttribute(ctypes.byref(v), attr, fn), 'attr'); a[label] = v.value
    nb = ctypes.c_int(); ck(cu.cuOccupancyMaxActiveBlocksPerMultiprocessor(ctypes.byref(nb), fn, 128, ctypes.c_size_t(0)), 'occ')
    rounds = -(-512 // (8 * nb.value))
    print('  %-15s regs %2d  local %4d B  static smem %4d B  -> %2d blocks/SM (theoretical occupancy %.1f%%; 512 blocks on 8 SMs: %.2f waves, %d rounds)' % (
        name, a['regs'], a['local B'], a['static smem B'], nb.value, 100.0 * nb.value * 4 / 48, 512 / (8 * nb.value), rounds))
    ck(cu.cuModuleUnload(mod), 'unload')
