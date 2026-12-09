"""RULES-k11.md (2026-12-09): rungs of check K11, made from K10's as-built dump of the 1532 probe on
fsel (dumpv/mo1532_fsel/<sha>.ptx -> ovrv/mo1532_fsel/<variant>/<sha>.ptx; the agent compiles it
instead: BPFTIME_CUDA_PTX_OVERRIDE_DIR). Every rung must keep the S2 gate (one
`ld.const.u32 %bpftime_on` load), and every change must happen exactly as often as written, or
nothing is written.
Variants:
  r48     `.maxnreg 48` between the parameter list and `{` of the one entry
          _ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128E... (the probed kernel); nothing else.
  nowarn  helper 1 (_bpf_helper_ext_0001) without its five vprintf call blocks
          (`{ // callseq k, 0` ... `} // callseq k`); the paths after them return 0 as built.
  nohost  helper 1 with its default branch ($L__BB2_20 up to $L__BB2_51, the host-call path)
          replaced by `mov.u64 %rd273, 0; bra.uni $L__BB2_60`; no label inside the cut may be
          referenced outside it.
  bare    nowarn and nohost together.
usage: python3 -I make_k11.py <dump.ptx> <outroot> [variant ...]"""
import os, re, sys

src, outroot = sys.argv[1], sys.argv[2]
ptx = open(src).read()

GATE_LOAD = "\tld.const.u32 \t%bpftime_on, [__bpftime_probes_enabled];\n"
KERNEL = "_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_"
H1 = ".visible .func  (.param .b64 func_retval0) _bpf_helper_ext_0001(\n"


def r48(t):
    head = ".visible .entry %s(\n" % KERNEL
    if t.count(head) != 1:
        raise SystemExit('kernel entry found %d times' % t.count(head))
    a = t.index(head)
    b = t.index("\n)\n{\n", a)
    if t.find(".entry", a + len(head), b) >= 0 or re.search(r"\.(maxnreg|maxntid|minnctapersm|reqntid)", t[a:b + 5]):
        raise SystemExit('unexpected text between the entry and its body')
    return t[:b] + "\n)\n.maxnreg 48\n{\n" + t[b + len("\n)\n{\n"):]


def helper1(t):
    if t.count(H1) != 1:
        raise SystemExit('helper 1 found %d times' % t.count(H1))
    a = t.index(H1)
    b = t.index("\n}\n", a) + len("\n}\n")
    return a, b


CALLSEQ = re.compile(r"\t\{ // callseq (\d+), 0\n.*?\t\} // callseq \1\n", re.S)


def nowarn(t):
    a, b = helper1(t)
    body = t[a:b]
    blocks = CALLSEQ.findall(body)
    if len(blocks) != 5:
        raise SystemExit('helper 1 has %d call blocks, expected 5' % len(blocks))
    for m in CALLSEQ.finditer(body):
        if '\tvprintf, \n' not in m.group(0):
            raise SystemExit('call block %s is not a vprintf call' % m.group(1))
    body2 = CALLSEQ.sub('', body)
    if 'vprintf' in body2 or 'callseq' in body2:
        raise SystemExit('vprintf left in helper 1')
    return t[:a] + body2 + t[b:]


def nohost(t):
    a, b = helper1(t)
    body = t[a:b]
    s, e = "$L__BB2_20:\n", "$L__BB2_51:\n"
    if body.count(s) != 1 or body.count(e) != 1:
        raise SystemExit('cut labels not found once')
    i, j = body.index(s), body.index(e)
    if not i < j:
        raise SystemExit('cut labels out of order')
    cut = body[i:j]
    outside = body[:i] + body[j:]
    for lab in re.findall(r"^(\$L__BB2_\d+):\n", cut, re.M):
        if lab == "$L__BB2_20":
            continue
        if re.search(re.escape(lab) + r"\b", outside):
            raise SystemExit('label %s inside the cut is referenced outside it' % lab)
    for need in ('__bpftime_module_comm_lock', 'bar.warp.sync', 'activemask'):
        if need not in cut:
            raise SystemExit('cut does not hold %s: not the host-call path' % need)
    new = s + "\tmov.u64 \t%rd273, 0;\n\tbra.uni \t$L__BB2_60;\n"
    return t[:a] + body[:i] + new + body[j:] + t[b:]


VARIANTS = {'r48': r48, 'nowarn': nowarn, 'nohost': nohost, 'bare': lambda t: nohost(nowarn(t))}
if ptx.count(GATE_LOAD) != 1:
    raise SystemExit('dump does not hold exactly one gate load')
for name in sys.argv[3:]:
    out = VARIANTS[name](ptx)
    if out.count(GATE_LOAD) != 1:
        raise SystemExit('gate load count changed')
    d = os.path.join(outroot, name)
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, os.path.basename(src))
    open(p, 'w').write(out)
    print(p, len(out) - len(ptx))
