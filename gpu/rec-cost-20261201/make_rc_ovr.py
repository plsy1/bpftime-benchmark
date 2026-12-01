"""RULES-rcost.md (2026-12-01): helper 25's body in a dumped patched PTX replaced
by hand-written forms of the record-stream writer (rec-design-20261129, SPEC 3.2).
The whole _bpf_helper_ext_0025 function is replaced; module-scope .global
storage is inserted after .address_size. Everything else is unchanged.

  ret    the call alone: return 0 at entry
  drop   the design's writer, its reservation word preset full: every attempt
         takes the hint path (one strong load, tests, one red on an (SM, lane)
         counter word), NSH = 1
  kept1  the design's writer with a word that never fills: hint load, atom.acq_rel
         add on one word for the whole device, two 8-byte loads from the probe's
         record and two stores into the slot, st.release of the commit word, NSH = 1
  kept8  the same with one word per SM (NSH = 8, word = %smid & 7)

Measurement form, not the design: the hint compares COUNT with 2^57 (never
reached) instead of CAP, and the slot index is COUNT masked to the ring
(32,768 slots for NSH = 1, 8,192 per shard for NSH = 8), so slots are reused
with no reader. Nothing reads the slots.
usage: python3 -I make_rc_ovr.py <dump.ptx> <outroot> [body ...]"""
import os, sys

src, outroot = sys.argv[1], sys.argv[2]
ptx = open(src).read()
HDR = '.visible .func  (.param .b64 func_retval0) _bpf_helper_ext_0025('
start = ptx.index(HDR)
end = ptx.index('// .globl\t_bpf_helper_ext_0501', start)
AS = '.address_size 64\n'
ai = ptx.index(AS) + len(AS)

GLOBALS = """
// rcost (RULES-rcost.md): storage of the hand-written record writer
.global .align 128 .u64 rc_wfull = 0xFFFFFFFFFFFFFFC0;
.global .align 128 .b8 rc_w[1024];
.global .align 8 .b8 rc_ctr[16384];
.global .align 128 .b8 rc_buf[3145728];
"""

SIG = HDR + """
	.param .b64 _bpf_helper_ext_0025_param_0,
	.param .b64 _bpf_helper_ext_0025_param_1,
	.param .b64 _bpf_helper_ext_0025_param_2,
	.param .b64 _bpf_helper_ext_0025_param_3,
	.param .b64 _bpf_helper_ext_0025_param_4
)
{
	.reg .pred 	%cq<8>;
	.reg .b32 	%cr<8>;
	.reg .b64 	%cx<32>;

"""


def ret_body():
    return SIG + """	// rcost ret: the call alone
	mov.u64 	%cx0, 0;
	st.param.b64 	[func_retval0+0], %cx0;
	ret;
}
	"""


def writer(word, nsh8, ring):
    shard = ("""	mov.u32 	%cr0, %smid;
	and.b32 	%cr5, %cr0, 7;
	mul.wide.u32 	%cx2, %cr5, 128;
	mov.u64 	%cx3, rc_w;
	add.s64 	%cx1, %cx3, %cx2;
""" if nsh8 else """	mov.u32 	%cr5, 0;
	mov.u64 	%cx1, @WORD@;
""".replace('@WORD@', word))
    return SIG + "\t// rcost writer: word {}, NSH {}, ring {}\n".format(word, 8 if nsh8 else 1, ring) + shard + """	// W1: hint
	ld.relaxed.gpu.global.u64 	%cx4, [%cx1];
	and.b64 	%cx5, %cx4, 2;
	setp.ne.s64 	%cq0, %cx5, 0;
	@%cq0 bra 	$RC_F2;
	shr.u64 	%cx6, %cx4, 6;
	setp.ge.u64 	%cq1, %cx6, 144115188075855872;
	@%cq1 bra 	$RC_F1;
	// W2: reserve
	atom.acq_rel.gpu.global.add.u64 	%cx10, [%cx1], 64;
	and.b64 	%cx11, %cx10, 2;
	setp.ne.s64 	%cq2, %cx11, 0;
	@%cq2 bra 	$RC_RCLOSED;
	shr.u64 	%cx12, %cx10, 6;
	setp.ge.u64 	%cq3, %cx12, 144115188075855872;
	@%cq3 bra 	$RC_RFULL;
	and.b64 	%cx13, %cx12, @MASK@;
	and.b64 	%cx14, %cx10, 1;
	shr.u64 	%cx15, %cx10, 2;
	and.b64 	%cx15, %cx15, 15;
	// W3: the record into the slot
	cvt.u64.u32 	%cx16, %cr5;
	shl.b64 	%cx17, %cx16, 1;
	add.s64 	%cx17, %cx17, %cx14;
	mul.lo.s64 	%cx17, %cx17, @RING@;
	add.s64 	%cx17, %cx17, %cx13;
	mul.lo.s64 	%cx18, %cx17, 24;
	mov.u64 	%cx19, rc_buf;
	add.s64 	%cx19, %cx19, %cx18;
	ld.param.u64 	%cx20, [_bpf_helper_ext_0025_param_3];
	ld.u64 	%cx21, [%cx20];
	st.global.u64 	[%cx19+8], %cx21;
	ld.u64 	%cx22, [%cx20+8];
	st.global.u64 	[%cx19+16], %cx22;
	// W4: commit
	shl.b64 	%cx23, %cx15, 44;
	or.b64 	%cx23, %cx23, 0x8000000200000000;
	or.b64 	%cx23, %cx23, %cx13;
	st.release.gpu.global.u64 	[%cx19], %cx23;
	mov.u64 	%cx9, 0;
	bra.uni 	$RC_RET;
$RC_RCLOSED:
	mov.u64 	%cx9, -11;
	bra.uni 	$RC_RET;
$RC_RFULL:
	mov.u64 	%cx9, -28;
	bra.uni 	$RC_RET;
$RC_F2:
	mov.u32 	%cr2, 256;
	mov.u64 	%cx9, -11;
	bra.uni 	$RC_COUNT;
$RC_F1:
	mov.u32 	%cr2, 0;
	mov.u64 	%cx9, -28;
$RC_COUNT:
	mov.u32 	%cr0, %smid;
	and.b32 	%cr1, %cr0, 7;
	shl.b32 	%cr1, %cr1, 5;
	mov.u32 	%cr3, %laneid;
	or.b32 	%cr1, %cr1, %cr3;
	add.s32 	%cr1, %cr1, %cr2;
	mul.wide.u32 	%cx7, %cr1, 8;
	mov.u64 	%cx8, rc_ctr;
	add.s64 	%cx8, %cx8, %cx7;
	red.relaxed.gpu.global.add.u64 	[%cx8], 1;
$RC_RET:
	st.param.b64 	[func_retval0+0], %cx9;
	ret;
}
	""".replace('@MASK@', str(ring - 1)).replace('@RING@', str(ring))


def relax(body, add, commit):
    if add:
        body = body.replace('atom.acq_rel.gpu.global.add.u64', 'atom.relaxed.gpu.global.add.u64', 1)
    if commit:
        body = body.replace('st.release.gpu.global.u64', 'st.relaxed.gpu.global.u64', 1)
    return body


BODIES = {
    'ret': ret_body,
    'drop': lambda: writer('rc_wfull', False, 32768),
    'kept1': lambda: writer('rc_w', False, 32768),
    'kept8': lambda: writer('rc_w', True, 8192),
    # attribution only (addendum 2), not correct protocol forms
    'kept1a': lambda: relax(writer('rc_w', False, 32768), True, False),
    'kept1c': lambda: relax(writer('rc_w', False, 32768), False, True),
    'kept1n': lambda: relax(writer('rc_w', False, 32768), True, True),
}
want = sys.argv[3:] or ['ret', 'drop', 'kept1', 'kept8']
for name in want:
    out = ptx[:ai] + GLOBALS + ptx[ai:start] + BODIES[name]() + ptx[end:]
    d = os.path.join(outroot, name)
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, os.path.basename(src))
    open(p, 'w').write(out)
    print(p, len(out) - len(ptx))
