"""RULES-rcost.md addendum 4 (2026-12-02): why 1532 costs what it costs. The
patched PTX of mo1532_<set> (dump/mo1532_<set>/<sha>.ptx) with helper 1
(_bpf_helper_ext_0001, the map lookup) replaced by one hand-written body, valid
only for this probe (one 1532 map, key 0, 8-B values). Each body returns the
address the probe then loads and stores (or 0: the probe skips the access).

  null       return 0 at entry: the call alone, no access
  faithful   the trampoline's 1532 path without its type dispatch: map_info,
             getGlobalThreadId (3-D, 32-bit as in the source), both bounds
             checks, base + key * threads * 8 + tid * 8
  tidmod     the same, the index taken modulo 32,749 (a prime; 256 KiB): the
             same lane-to-slot pattern, a footprint that stays in cache
  tidmask    the same, the index masked to 32,767 (one AND; 256 KiB): for
             mul_mat_vec_q the same adjacency with a footprint that stays in
             cache, at the cost of tidmod's 64-bit remainder removed
  lane       base + ((%smid & 7) * 32 + %laneid) * 8: no thread index, 256 slots
             (not per thread; measures an access with neither the index nor the
             footprint)
  warpmajor  a different index: the block's linear number times the block size
             plus the thread's linear number in its block (x fastest, the order
             warps are formed in), so the 32 lanes of a warp take 32 adjacent
             slots whatever the block's shape; same bounds and footprint
usage: python3 -I make_1532_ovr.py <dump.ptx> <outroot> [body ...]"""
import os, re, sys

src, outroot = sys.argv[1], sys.argv[2]
ptx = open(src).read()
HDR = '.visible .func  (.param .b64 func_retval0) _bpf_helper_ext_0001('
start = ptx.index(HDR)
m = re.compile(r'\n\t// \.globl\t').search(ptx, start)
end = m.start() + 1

SIG = HDR + """
	.param .b64 _bpf_helper_ext_0001_param_0,
	.param .b64 _bpf_helper_ext_0001_param_1,
	.param .b64 _bpf_helper_ext_0001_param_2,
	.param .b64 _bpf_helper_ext_0001_param_3,
	.param .b64 _bpf_helper_ext_0001_param_4
)
{
	.reg .pred 	%fq<4>;
	.reg .b32 	%fr<32>;
	.reg .b64 	%fx<32>;

"""
INFO = """	ld.param.u64 	%fx0, [_bpf_helper_ext_0001_param_0];
	mul.lo.s64 	%fx1, %fx0, 40;
	mov.u64 	%fx2, map_info;
	add.s64 	%fx2, %fx2, %fx1;
	ld.const.u32 	%fr0, [%fx2+8];
	ld.const.u32 	%fr1, [%fx2+12];
	ld.const.u64 	%fx3, [%fx2+24];
	ld.const.u64 	%fx4, [%fx2+32];
	ld.param.u64 	%fx5, [_bpf_helper_ext_0001_param_1];
	ld.u32 	%fr2, [%fx5];
"""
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
TIDWM = """	mov.u32 	%fr3, %tid.x;
	mov.u32 	%fr4, %ntid.x;
	mov.u32 	%fr5, %tid.y;
	mov.u32 	%fr6, %ntid.y;
	mov.u32 	%fr7, %tid.z;
	mad.lo.s32 	%fr8, %fr7, %fr6, %fr5;
	mad.lo.s32 	%fr9, %fr8, %fr4, %fr3;
	mov.u32 	%fr10, %ctaid.x;
	mov.u32 	%fr11, %nctaid.x;
	mov.u32 	%fr12, %ctaid.y;
	mov.u32 	%fr13, %nctaid.y;
	mov.u32 	%fr14, %ctaid.z;
	mad.lo.s32 	%fr15, %fr14, %fr13, %fr12;
	mad.lo.s32 	%fr16, %fr15, %fr11, %fr10;
	mov.u32 	%fr17, %ntid.z;
	mul.lo.s32 	%fr18, %fr4, %fr6;
	mul.lo.s32 	%fr18, %fr18, %fr17;
	mul.wide.u32 	%fx8, %fr16, %fr18;
	cvt.u64.u32 	%fx9, %fr9;
	add.s64 	%fx10, %fx8, %fx9;
"""
CHECK_ADDR = """	setp.ge.u64 	%fq0, %fx10, %fx4;
	@%fq0 bra 	$O_NULL;
	cvt.u64.u32 	%fx11, %fr2;
	cvt.u64.u32 	%fx12, %fr1;
	setp.ge.u64 	%fq1, %fx11, %fx12;
	@%fq1 bra 	$O_NULL;
@MOD@	cvt.u64.u32 	%fx13, %fr0;
	mul.lo.s64 	%fx14, %fx11, %fx4;
	mul.lo.s64 	%fx14, %fx14, %fx13;
	mad.lo.s64 	%fx15, %fx10, %fx13, %fx14;
	add.s64 	%fx16, %fx3, %fx15;
	st.param.b64 	[func_retval0+0], %fx16;
	ret;
$O_NULL:
	mov.u64 	%fx16, 0;
	st.param.b64 	[func_retval0+0], %fx16;
	ret;
}
"""


def body(name):
    if name == 'null':
        return SIG + '\t// rcost 1532 null\n\tmov.u64 \t%fx16, 0;\n\tst.param.b64 \t[func_retval0+0], %fx16;\n\tret;\n}\n'
    if name == 'lane':
        return SIG + '\t// rcost 1532 lane\n' + INFO + """	mov.u32 	%fr3, %smid;
	and.b32 	%fr3, %fr3, 7;
	shl.b32 	%fr3, %fr3, 5;
	mov.u32 	%fr4, %laneid;
	or.b32 	%fr3, %fr3, %fr4;
	mul.wide.u32 	%fx15, %fr3, 8;
	add.s64 	%fx16, %fx3, %fx15;
	st.param.b64 	[func_retval0+0], %fx16;
	ret;
}
"""
    tid = TIDWM if name == 'warpmajor' else TID3D
    mod = {'tidmod': '\trem.u64 \t%fx10, %fx10, 32749;\n', 'tidmask': '\tand.b64 \t%fx10, %fx10, 32767;\n'}.get(name, '')
    return SIG + '\t// rcost 1532 %s\n' % name + INFO + tid + CHECK_ADDR.replace('@MOD@', mod)


for name in sys.argv[3:] or ['null', 'faithful', 'tidmod', 'tidmask', 'lane', 'warpmajor']:
    out = ptx[:start] + body(name) + ptx[end:]
    d = os.path.join(outroot, name)
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, os.path.basename(src))
    open(p, 'w').write(out)
    print(p, len(out) - len(ptx))
