#!/usr/bin/env python3
# make_wa.py (RULES-wa.md): override forms of the sum array's add, from the agent's dumps.
#   same: the dump unchanged (the override path's own A/A)
#   grp:  lanes that hold the same key (match.any.sync over the active lanes) add once:
#         the lowest lane of each group adds popc(group); the tools add 1, so this is exact
#   grpv: grp for a general 64-bit value: the group's sum by three redux.sync over the group
#         mask (bits 0-15, 16-31 and 32-63), the value here the probe's constant 1
# The key is the register the preceding sum-map lookup reads (mov.u32 %bpsm_kN, %rX).
import os, re, sys, glob
ADD = re.compile(r'\t\{ // bpftime: atomic on a sum map\'s value\n\t\.reg \.b64 %bpag_a0;\n'
                 r'\tadd\.u64 %bpag_a0, (%rd\d+), 0;\n\tcvta\.to\.global\.u64 %bpag_a0, %bpag_a0;\n'
                 r'\tatom\.global\.add\.u64 (%rd\d+), \[%bpag_a0\], 1;\n\t\}\n')
KEY = re.compile(r'mov\.u32 \t%bpsm_k\d+, (%r\d+);')
def form(name, ptr, res, key):
    h = ('\t{ // wa %s: lanes with the same key add once\n'
         '\t.reg .b64 %%bpag_a0, %%wa_v;\n\t.reg .b32 %%wa_m, %%wa_g, %%wa_t, %%wa_b, %%wa_n;\n'
         '\t.reg .pred %%wa_p;\n'
         '\tadd.u64 %%bpag_a0, %s, 0;\n\tcvta.to.global.u64 %%bpag_a0, %%bpag_a0;\n'
         '\tactivemask.b32 %%wa_m;\n\tmatch.any.sync.b32 %%wa_g, %s, %%wa_m;\n'
         '\tneg.s32 %%wa_t, %%wa_g;\n\tand.b32 %%wa_t, %%wa_t, %%wa_g;\n'
         '\tmov.u32 %%wa_b, %%lanemask_eq;\n\tsetp.eq.u32 %%wa_p, %%wa_t, %%wa_b;\n') % (name, ptr, key)
    if name == 'grp':
        h += '\tpopc.b32 %wa_n, %wa_g;\n\tcvt.u64.u32 %wa_v, %wa_n;\n'
    else:
        h += ('\t{\n\t.reg .b64 %wa_x, %wa_y;\n\t.reg .b32 %wa_lo, %wa_hi, %wa_s0, %wa_s1, %wa_s2;\n'
              '\tmov.u64 %wa_x, 1;\n\tmov.b64 {%wa_lo, %wa_hi}, %wa_x;\n'
              '\tand.b32 %wa_s0, %wa_lo, 65535;\n\tshr.u32 %wa_s1, %wa_lo, 16;\n'
              '\tredux.sync.add.u32 %wa_s0, %wa_s0, %wa_g;\n\tredux.sync.add.u32 %wa_s1, %wa_s1, %wa_g;\n'
              '\tredux.sync.add.u32 %wa_s2, %wa_hi, %wa_g;\n'
              '\tcvt.u64.u32 %wa_v, %wa_s0;\n\tcvt.u64.u32 %wa_y, %wa_s1;\n\tshl.b64 %wa_y, %wa_y, 16;\n'
              '\tadd.u64 %wa_v, %wa_v, %wa_y;\n\tcvt.u64.u32 %wa_y, %wa_s2;\n\tshl.b64 %wa_y, %wa_y, 32;\n'
              '\tadd.u64 %wa_v, %wa_v, %wa_y;\n\t}\n')
    h += '\t@%%wa_p atom.global.add.u64 %s, [%%bpag_a0], %%wa_v;\n\t}\n' % res
    return h
MMVQ = '_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
def make(src, name):
    t = open(src).read()
    if name == 'same':
        return t, 0
    out, pos, n = [], 0, 0
    for m in ADD.finditer(t):
        keys = KEY.findall(t[:m.start()])
        if not keys:
            sys.exit('no key before an add in ' + src)
        out.append(t[pos:m.start()]); out.append(form(name, m.group(1), m.group(2), keys[-1]))
        pos = m.end(); n += 1
    out.append(t[pos:])
    return ''.join(out), n
jobs = [('dump/lat', 'ovr/lat-%s'), ('dump/pp-lat', 'ovr/lat-%s'), ('dump/mo1531k_ludi', 'ovr/mo1531k_ludi/%s'), ('dump/mo1531k_tgk', 'ovr/mo1531k_tgk/%s')]
for d, o in jobs:
    for name in ('same', 'grp', 'grpv'):
        od = o % name; os.makedirs(od, exist_ok=True)
        for f in sorted(glob.glob(d + '/*.ptx')):
            t, n = make(f, name)
            if od.startswith('ovr/lat-'):
                # addendum 1: the agent's register cap is not applied to overridden PTX; apply it
                # as the agent does (reg_cap::with_maxnreg) to the one kernel it caps
                k = '.entry ' + MMVQ
                i = t.find(k)
                if i >= 0:
                    c = t.find(')', t.find('(', i + len(k)))
                    t = t[:c + 1] + '\n.maxnreg 60' + t[c + 1:]
                    print('  cap .maxnreg 60 on mul_mat_vec_q')
            open(os.path.join(od, os.path.basename(f)), 'w').write(t)
            print(od, os.path.basename(f)[:12], 'adds replaced', n)
