"""RULES-k10.md (2026-12-08): rungs of check K10 on the S2 build's patched PTX of the 1532 probe on
fsel (dumpv/mo1532_fsel/<sha>.ptx -> ovrv/mo1532_fsel/<variant>/<sha>.ptx; the agent compiles it
instead: BPFTIME_CUDA_PTX_OVERRIDE_DIR). `faithful` comes from make_1532_ovr.py (rec-cost, copied
here unchanged). Every rung must keep the S2 gate (one `ld.const.u32 %bpftime_on` load), or
nothing is written.
Variants:
  nolk  as K9 (../optck2/make_ok2.py): the probe function keeps its gate and returns; the stack
        frame, the key's store, the lookup call and the value's load/add/store are removed.
  inl   the probe function keeps its gate, then computes its slot inline: no stack frame, no
        key in memory, no call. Key 0 as a constant; the map's entry in map_info (its index is
        the call's first argument in the dump); the thread index as `faithful` (make_1532_ovr.py
        TID3D, text for text); both bounds checks (thread < the map's thread count, key 0 <
        max_entries); slot = base + thread * value_size; then the value's load, add and store
        as built (two 32-bit halves).
usage: python3 -I make_k10.py <dump.ptx> <outroot> [variant ...]"""
import os, re, sys

src, outroot = sys.argv[1], sys.argv[2]
ptx = open(src).read()

GATE_LOAD = "\tld.const.u32 \t%bpftime_on, [__bpftime_probes_enabled];\n"
GATE_END = "\tsetp.eq.s32 \t%bpftime_off, %bpftime_on, 0;\n\t@%bpftime_off ret;\n\t}\n"

def probe_body(t):
    heads = [m.start() for m in re.finditer(r"\.visible \.func __retprobe_func_[A-Za-z0-9_]+\(\)\n\{\n", t)]
    if len(heads) != 1:
        raise SystemExit('expected one exit probe function, found %d' % len(heads))
    a = t.index(GATE_END, heads[0]) + len(GATE_END)
    if t.find(GATE_LOAD, heads[0], a) < 0:
        raise SystemExit('probe gate is not the S2 constant-bank load')
    b = t.index("\n}\n", a)
    body = t[a:b]
    for pat, n in ((r"call\.uni \(retval0\), \n\t_bpf_helper_ext_0001, ", 1), (r"\tcall", 1),
                   (r"st\.u32 \t\[%rd\d+\], %rd\d+;", 1), (r"st\.u32 \t\[%rd\d+\+4\], %rd\d+;", 1),
                   (r"__local_depot0\[592\]", 1), (r"st\.local\.u32 \t\[%rd\d+\+508\], %r\d+;", 1)):
        if len(re.findall(pat, body)) != n:
            raise SystemExit('probe body differs from the assumed form: %r' % pat)
    return a, b, body

TID3D = """	mov.u32 	%fr3, %ctaid.x;
	mov.u32 	%fr4, %ntid.x;
	mov.u32 	%fr5, %tid.x;
	mad.lo.s32 	%fr6, %fr3, %fr4, %fr5;
	mov.u32 	%fr7, %ctaid.y;
	mov.u32 	%fr8, %ntid.y;
	mov.u32 	%fr9, %tid.y;
	mad.lo.s32 	%fr10, %fr7, %fr8, %fr9;
	mov.u32 	%fr11, %ctaid.z;
	mov.u32 	%fr12, %ntid.z;
	mov.u32 	%fr13, %tid.z;
	mad.lo.s32 	%fr14, %fr11, %fr12, %fr13;
	mov.u32 	%fr15, %nctaid.x;
	mul.lo.s32 	%fr16, %fr15, %fr4;
	mov.u32 	%fr17, %nctaid.y;
	mul.lo.s32 	%fr18, %fr17, %fr8;
	cvt.s64.s32 	%fx6, %fr14;
	mul.wide.s32 	%fx7, %fr18, %fr16;
	mul.lo.s64 	%fx8, %fx7, %fx6;
	mad.lo.s32 	%fr19, %fr10, %fr16, %fr6;
	cvt.s64.s32 	%fx9, %fr19;
	add.s64 	%fx10, %fx8, %fx9;
"""

def check_tid3d():  # the same text as make_1532_ovr.py's, so faithful - inl holds no index change
    here = os.path.dirname(os.path.abspath(__file__))
    t = open(os.path.join(here, 'make_1532_ovr.py')).read()
    if 'TID3D = """' + TID3D + '"""' not in t:
        raise SystemExit('TID3D differs from make_1532_ovr.py')

def nolk(t):
    a, b, body = probe_body(t)
    return t[:a] + "\tret;\n" + t[b:]

def inl(t):
    a, b, body = probe_body(t)
    m = re.search(r"st\.param\.b64 \t\[param0\+0\], %rd(\d+);", body)
    m2 = m and re.search(r"mov\.u64 \t%%rd%s, (\d+);" % m.group(1), body)
    if not m2:
        raise SystemExit('map index (first argument) not found')
    idx = int(m2.group(1))
    o = idx * 40
    new = ("""	.reg .pred 	%fq<2>;
	.reg .b32 	%fr<24>;
	.reg .b64 	%fx<20>;
	// k10 inl: 1532 slot inline, key 0, map_info entry {0}, no frame, no call
	mov.u64 	%fx0, map_info;
	ld.const.u32 	%fr0, [%fx0+{1}];
	ld.const.u32 	%fr1, [%fx0+{2}];
	ld.const.u64 	%fx3, [%fx0+{3}];
	ld.const.u64 	%fx4, [%fx0+{4}];
""".format(idx, o + 8, o + 12, o + 24, o + 32)) + TID3D + """	setp.ge.u64 	%fq0, %fx10, %fx4;
	@%fq0 bra 	$K10_END;
	setp.eq.s32 	%fq1, %fr1, 0;
	@%fq1 bra 	$K10_END;
	cvt.u64.u32 	%fx11, %fr0;
	mad.lo.s64 	%fx12, %fx10, %fx11, %fx3;
	ld.u32 	%fx13, [%fx12];
	ld.u32 	%fx14, [%fx12+4];
	shl.b64 	%fx15, %fx14, 32;
	or.b64  	%fx16, %fx15, %fx13;
	add.s64 	%fx17, %fx16, 1;
	st.u32 	[%fx12], %fx17;
	shr.u64 	%fx18, %fx17, 32;
	st.u32 	[%fx12+4], %fx18;
$K10_END:
	ret;"""
    return t[:a] + new + t[b:]

check_tid3d()
for name in sys.argv[3:]:
    out = {'nolk': nolk, 'inl': inl}[name](ptx)
    if out.count(GATE_LOAD) != ptx.count(GATE_LOAD) or ptx.count(GATE_LOAD) != 1:
        raise SystemExit('gate load count changed or not one')
    d = os.path.join(outroot, name)
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, os.path.basename(src))
    open(p, 'w').write(out)
    print(p, len(out) - len(ptx))
