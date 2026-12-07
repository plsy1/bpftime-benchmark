"""RULES-ovr.md (2026-12-06): where each map's cost goes, by PTX overrides.
Takes the patched PTX the agent generated for one minimal probe on one kernel
(dumpv/<obj>/<sha>.ptx, BPFTIME_CUDA_PTX_DUMP_DIR) and writes one variant per
directory, ovrv/<obj>/<variant>/<sha>.ptx (the same name: the agent compiles it
instead, BPFTIME_CUDA_PTX_OVERRIDE_DIR). Every substitution must match exactly
the expected number of times, or nothing is written for that variant.
Variants (each removes or swaps one piece; see RULES-ovr.md for the ladder):
  any     nogate  every probe function without its enable gate (the load of
                  __bpftime_probes_enabled and the early return)
  mo1530  notv   the kernel keeps the thread's value in a register, not local
                  memory: no store at kernel start, no load/store around the call
  mo1531  nop     no atomic (the lookup is then dead code)
          ldst    the atomic replaced by a plain load, add, store (same address)
          one     every thread adds to one counter (no (SM, lane) shards)
          wide    the counter address taken from the thread's linear index
                  (& 32767, an 8-B slot each, in a 256-KiB array of the module):
                  lanes adjacent, warps on separate slots
  mo1533  nop     no lookup, no atomic
          dir     the lookup's hash and directory load kept, no atomic
          dirfix  as dir, the hash replaced by its value for key 0 (addendum 1)
  mo1534  nocall  no emit call (the record is then dead code)
          retnp   the call kept, the record pointer not passed (0), the emit
                  body returns at entry
          ret     the call with the record pointer, the body returns at entry
          nored   the emit body as built without its two drop-counter reds
usage: python3 -I make_ovr.py <dump.ptx> <outroot> <map> [variant ...]"""
import os, re, sys

src, outroot, mapname = sys.argv[1], sys.argv[2], sys.argv[3]
ptx = open(src).read()

def sub(text, pat, rep, n, flags=0):
    new, k = re.subn(pat, rep, text, flags=flags)
    if k != n:
        raise SystemExit('%s: pattern %r matched %d times, expected %d' % (src, pat[:60], k, n))
    return new

ATOM_BLOCK = r"\t\{ // bpftime: atomic on a sum map's value\n.*?\n\t\}\n"

def emit_span(text):
    a = text.index('.func  (.param .b64 func_retval0) __bpftime_recstream_emit(')
    b = text.index('\n}\n', a) + 3
    return a, b

WIDE_ADDR = r"""	.reg .b32 %ovw<14>;
	.reg .b64 %ovx<2>;
	mov.u32 %ovw0, %tid.x; mov.u32 %ovw1, %tid.y; mov.u32 %ovw2, %tid.z;
	mov.u32 %ovw3, %ntid.x; mov.u32 %ovw4, %ntid.y; mov.u32 %ovw5, %ntid.z;
	mad.lo.u32 %ovw6, %ovw2, %ovw4, %ovw1; mad.lo.u32 %ovw6, %ovw6, %ovw3, %ovw0;
	mov.u32 %ovw7, %ctaid.x; mov.u32 %ovw8, %ctaid.y; mov.u32 %ovw9, %ctaid.z;
	mov.u32 %ovw10, %nctaid.x; mov.u32 %ovw11, %nctaid.y;
	mad.lo.u32 %ovw12, %ovw9, %ovw11, %ovw8; mad.lo.u32 %ovw12, %ovw12, %ovw10, %ovw7;
	mul.lo.u32 %ovw13, %ovw3, %ovw4; mul.lo.u32 %ovw13, %ovw13, %ovw5;
	mad.lo.u32 %ovw12, %ovw12, %ovw13, %ovw6; and.b32 %ovw12, %ovw12, 32767;
	mul.wide.u32 %ovx0, %ovw12, 8; mov.u64 %ovx1, __ovr_wide; add.u64 %bpag_a0, %ovx1, %ovx0;
"""

GATE = (r"\t\{\n\t\.reg \.pred \t%bpftime_off;\n\t\.reg \.b32 \t%bpftime_on;\n"
        r"\tld\.global\.u32 \t%bpftime_on, \[__bpftime_probes_enabled\];\n"
        r"\tsetp\.eq\.s32 \t%bpftime_off, %bpftime_on, 0;\n(.*?)\t@%bpftime_off ret;\n\t\}\n")

def variant(name):
    t = ptx
    if name == 'nogate':  # any map: every probe function without its enable gate
        n = len(re.findall(r"@%bpftime_off ret;", t))
        t = sub(t, GATE, "\t{\n\\1\t}\n", n, re.S)
    elif mapname == 'mo1530' and name == 'notv':
        t = sub(t, r"\t\.local \.align 8 \.b8 \t__bpftime_tv\[8\];\n", '', 1)
        t = sub(t, r"\tst\.local\.u64 \t\[__bpftime_tv\+0\], 0;\n", '', 1)
        t = sub(t, r"ld\.local\.u64 \t%bpftime_tv_a0, \[__bpftime_tv\+0\];", 'mov.u64 \t%bpftime_tv_a0, 0;', 1)
        t = sub(t, r"\tst\.local\.u64 \t\[__bpftime_tv\+0\], %bpftime_tv_r0;\n", '', 1)
    elif mapname == 'mo1531' and name == 'nop':
        t = sub(t, ATOM_BLOCK, '', 1, re.S)
    elif mapname == 'mo1531' and name == 'ldst':
        t = sub(t, r"atom\.global\.add\.u64 (%rd\d+), \[%bpag_a0\], 1;",
                r"ld.global.u64 \1, [%bpag_a0];\n\tadd.u64 \1, \1, 1;\n\tst.global.u64 [%bpag_a0], \1;", 1)
    elif mapname == 'mo1531' and name in ('one', 'wide'):
        t = sub(t, r"mad\.lo\.u32 \t%bpsm_k0, %bpsm_k0, 256, %bpsm_s0;", 'mul.lo.u32 \t%bpsm_k0, %bpsm_k0, 256;', 1)
        if name == 'wide':
            t = sub(t, r"\tadd\.u64 %bpag_a0, %rd\d+, 0;\n\tcvta\.to\.global\.u64 %bpag_a0, %bpag_a0;\n", WIDE_ADDR, 1)
            t = sub(t, r"(\.address_size 64\n)", r"\1\n.global .align 128 .b8 __ovr_wide[262144];\n", 1)
    elif mapname == 'mo1533' and name == 'nop':
        reg = re.search(r"mov\.u64 \t(%rd\d+), %bph_v0;", t).group(1)
        t = sub(t, r"\t\{ // bpftime hash-map lookup, map \d+\n.*?\n\} // bpftime hash-map lookup\n",
                '\tmov.u64 \t%s, 0;\n' % reg, 1, re.S)
        t = sub(t, ATOM_BLOCK, '', 1, re.S)
    elif mapname == 'mo1533' and name == 'dir':
        t = sub(t, ATOM_BLOCK, '', 1, re.S)
    elif mapname == 'mo1533' and name == 'dirfix':
        # as dir, with the hash replaced by its value for the probe's key (0): the same slot
        # word, loaded from a constant address
        assert re.search(r"\tmov\.u32 \t%r1, 0;\n", t) and 'mov.u32 \t%bph_k0, %r1;' in t
        m = re.search(r"\txor\.b64 \t%bph_x0, %bph_kk0, (-?\d+);\n\tmul\.lo\.u64 \t%bph_x0, %bph_x0, (-?\d+);\n"
                      r"\tshr\.u64 \t%bph_x0, %bph_x0, (\d+);\n\tshl\.b64 \t%bph_x0, %bph_x0, (\d+);\n", t)
        seed, mult, sh, sl = (int(g) for g in m.groups())
        x = (((0 ^ (seed % 2**64)) * (mult % 2**64)) % 2**64 >> sh) << sl
        t = t[:m.start()] + '\tmov.u64 \t%%bph_x0, %d; // ovr: the hash of key 0\n' % x + t[m.end():]
        t = sub(t, ATOM_BLOCK, '', 1, re.S)
    elif mapname == 'mo1534' and name == 'nocall':
        t = sub(t, r"\t// bpftime record stream output, map \d+: emit\n\t\{\n.*?ld\.param\.b64 \t(%rd\d+), \[bprs0_r\];\n\t\}\n",
                r"\tmov.u64 \t\1, -28;\n", 1, re.S)
    elif mapname == 'mo1534' and name in ('retnp', 'ret', 'nored'):
        a, b = emit_span(t)
        f = t[a:b]
        if name == 'nored':
            f = sub(f, r"\tred\.relaxed\.gpu\.global\.add\.u64 \[%rd\d+\], %rd\d+;\n", '', 2)
        else:
            hdr = f[:f.index('{\n') + 2]
            f = hdr + '\t// ovr: returns at entry\n\tst.param.b64 \t[func_retval0+0], -28;\n\tret;\n}\n'
        t = t[:a] + f + t[b:]
        if name == 'retnp':
            t = sub(t, r"st\.param\.b64 \t\[bprs0_a2\], %rd\d+;", 'st.param.b64 \t[bprs0_a2], 0;', 1)
    else:
        raise SystemExit('unknown variant %s %s' % (mapname, name))
    return t

for name in sys.argv[4:]:
    out = variant(name)
    d = os.path.join(outroot, name)
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, os.path.basename(src))
    open(p, 'w').write(out)
    print(p, len(out) - len(ptx))
