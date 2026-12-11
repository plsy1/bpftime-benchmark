#!/usr/bin/env python3
"""RULES-fivf.md step 2: the driver's occupancy calculator on the four offline cubins
(ptxas sm_87 -O3, cubin/<item>.cubin): registers, local bytes, blocks per SM for 64-thread blocks
(nsys: grid 32x1024, block 64, 768 B static shared memory, no dynamic).
usage: occ_fivf.py   (under the GPU lock)"""
import ctypes, os
here = os.path.dirname(os.path.abspath(__file__))
K = b'_ZN5faiss3gpu18ivfInterleavedScanINS0_10CodecFloatENS0_10L2DistanceELi64ELi32ELi2EEEvNS0_6TensorIfLi2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS4_IfLi3ELb1ElS6_EENS4_IlLi2ELb1ElS6_EEPPvSB_NS0_14IndicesOptionsEPlT_T0_iS8_NS4_IlLi3ELb1ElS6_EEbb'
cu = ctypes.CDLL('libcuda.so.1')
def ck(r, what):
    if r != 0:
        raise SystemExit('%s failed: %d' % (what, r))
ck(cu.cuInit(0), 'cuInit')
dev = ctypes.c_int(); ck(cu.cuDeviceGet(ctypes.byref(dev), 0), 'cuDeviceGet')
ctx = ctypes.c_void_p(); ck(cu.cuDevicePrimaryCtxRetain(ctypes.byref(ctx), dev), 'retain')
ck(cu.cuCtxSetCurrent(ctx), 'setcurrent')
print('fivf occupancy calculator (driver, cuOccupancyMaxActiveBlocksPerMultiprocessor, block 64, dynamic smem 0)')
for name in ('empty-p0', 'mo1532-p0', 'empty-s10', 'mo1532-s10'):
    mod = ctypes.c_void_p(); ck(cu.cuModuleLoad(ctypes.byref(mod), os.path.join(here, 'cubin', name + '.cubin').encode()), 'load ' + name)
    fn = ctypes.c_void_p(); ck(cu.cuModuleGetFunction(ctypes.byref(fn), mod, K), 'getfunction')
    a = {}
    for label, attr in (('regs', 4), ('local', 3), ('smem', 1)):
        v = ctypes.c_int(); ck(cu.cuFuncGetAttribute(ctypes.byref(v), attr, fn), 'attr'); a[label] = v.value
    nb = ctypes.c_int(); ck(cu.cuOccupancyMaxActiveBlocksPerMultiprocessor(ctypes.byref(nb), fn, 64, ctypes.c_size_t(0)), 'occ')
    print('  %-11s regs %2d  local %4d B  static smem %4d B  -> %2d blocks/SM (%d warps of 48)' % (name, a['regs'], a['local'], a['smem'], nb.value, 2 * nb.value))
    ck(cu.cuModuleUnload(mod), 'unload')
