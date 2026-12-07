"""RULES-ok.md (2026-12-07): the rungs of the optimization checks K1-K7 (results
gpu/opt-plan-20261207), as PTX overrides. Takes the patched PTX the agent generated for one probe
on one kernel (dumpv/<obj>/<sha>.ptx) and writes one variant per directory,
ovrv/<obj>/<variant>/<sha>.ptx (the agent compiles it instead, BPFTIME_CUDA_PTX_OVERRIDE_DIR).
Every substitution must match exactly the expected number of times, or nothing is written.
Variants (from ../mbench/ovrgen/make_ovr.py where the name is the same):
  any      nogate  every probe function without its enable gate
           cgate   K2: the gate's word in constant memory (.const, read with ld.const)
  mo1530l  reg     K1: the kernel carries the thread's value in a register (.reg), not in the
                   .local variable (stores and loads around the calls become moves)
  mo1531   one     every thread adds to one counter (12-06)
           sm      K3: one word per SM (smid & 7), no lane: the address is the same for every
                   lane of a warp
  mo1531k  sm      K3: as mo1531 sm, on the lane-key probe
  mo1533   crow    K4: the directory word comes from a constant-memory word holding key 0's
                   live header (row 0): no hash, no global load; the tests and the miss path stay
           weak    K5: the directory word's load as a plain (weak) load (measurement form)
  mo1534   weak    K5: the emit function's state-word load (the hint) as a plain (weak) load
                   (measurement form)
           inl     K6a: the refusal inlined in the probe before the emit call: the state word's
                   relaxed load, the closed and full tests, the count on the (SM, lane) shard of
                   the CLOSED or FULL row as the emit function does; the call only when neither
           inlsm   K6b: as inl, the count on one word per SM (smid & 7, no lane)
  empty    jit     K7: the kernel's call of the exit probe removed (only the agent's build)
usage: python3 -I make_ok.py <dump.ptx> <outroot> <map> [variant ...]"""
import os, re, sys

src, outroot, mapname = sys.argv[1], sys.argv[2], sys.argv[3]
ptx = open(src).read()

def sub(text, pat, rep, n, flags=0):
    new, k = re.subn(pat, rep, text, flags=flags)
    if k != n:
        raise SystemExit('%s: pattern %r matched %d times, expected %d' % (src, pat[:70], k, n))
    return new

def count(text, pat, flags=0):
    return len(re.findall(pat, text, flags))

GATE = (r"\t\{\n\t\.reg \.pred \t%bpftime_off;\n\t\.reg \.b32 \t%bpftime_on;\n"
        r"\tld\.global\.u32 \t%bpftime_on, \[__bpftime_probes_enabled\];\n"
        r"\tsetp\.eq\.s32 \t%bpftime_off, %bpftime_on, 0;\n(.*?)\t@%bpftime_off ret;\n\t\}\n")
GATE_LOAD = r"ld\.global\.u32 \t%bpftime_on, \[__bpftime_probes_enabled\];"
GATE_DECL = r"\.visible \.global \.align 4 \.u32 __bpftime_probes_enabled = 1;"
SHARD_LANE = (r"\tshl\.b32 \t%(bp[a-z]+)_s0, %\1_s0, 5;\n\tmov\.u32 \t%\1_l0, %laneid;\n"
              r"\tor\.b32 \t%\1_s0, %\1_s0, %\1_l0;\n")

def emit_span(text):
    a = text.index('.func  (.param .b64 func_retval0) __bpftime_recstream_emit(')
    b = text.index('\n}\n', a) + 3
    return a, b

EMIT_BLOCK = (r"\t// bpftime record stream output, map \d+: emit\n\t\{\n\t\.param \.b64 \tbprs0_a0;\n"
              r"\tst\.param\.b64 \t\[bprs0_a0\], (\d+);\n\t\.param \.b64 \tbprs0_a1;\n"
              r"\tst\.param\.b64 \t\[bprs0_a1\], (\d+);\n.*?ld\.param\.b64 \t(%rd\d+), \[bprs0_r\];\n\t\}\n")

def inline_refusal(t, per_sm):
    a, b = emit_span(t)
    f = t[a:b]
    # the emit function as this round assumes it: word at +128, closed = bit 1 (value 2),
    # count = word >> 6, cap = geom & 0xffffff, CLOSED row at +2560, FULL row at +512, shard
    # ((smid << 5) & 224) | lane, 8 bytes each
    for pat in (r"add\.s64 \t%rd\d+, %rd\d+, 128;", r"and\.b64  \t%rd\d+, %rd\d+, 2;\n",
                r"shr\.u64 \t%rd\d+, %rd\d+, 6;", r"and\.b64  \t%rd\d+, %rd\d+, 16777215;",
                r"add\.s64 \t%rd\d+, %rd\d+, 2560;", r"add\.s64 \t%rd\d+, %rd\d+, 512;",
                r"and\.b32  \t%r\d+, %r\d+, 224;"):
        if count(f, pat) < 1:
            raise SystemExit('emit function differs from the assumed form: %r' % pat)
    m = re.search(EMIT_BLOCK, t, re.S)
    if not m or count(t, EMIT_BLOCK, re.S) != 1:
        raise SystemExit('emit block not found once')
    base, geom, ret = int(m.group(1)), int(m.group(2)), m.group(3)
    cap = geom & 0xffffff
    shard = ("\tand.b32 \t%ovk_s0, %ovk_s0, 7;\n" if per_sm else
             "\tshl.b32 \t%ovk_s0, %ovk_s0, 5;\n\tand.b32 \t%ovk_s0, %ovk_s0, 224;\n"
             "\tmov.u32 \t%ovk_s1, %laneid;\n\tor.b32 \t%ovk_s0, %ovk_s0, %ovk_s1;\n")
    pre = ("\t{ // ovr: the refusal inlined (%s)\n"
           "\t.reg .pred \t%%ovk_p<3>;\n\t.reg .b32 \t%%ovk_s<2>;\n\t.reg .b64 \t%%ovk_q<6>;\n"
           "\tmov.u64 \t%%ovk_q0, %d;\n\tcvta.to.global.u64 \t%%ovk_q0, %%ovk_q0;\n"
           "\tld.relaxed.gpu.global.b64 \t%%ovk_q1, [%%ovk_q0+128];\n"
           "\tand.b64 \t%%ovk_q2, %%ovk_q1, 2;\n\tsetp.ne.s64 \t%%ovk_p0, %%ovk_q2, 0;\n"
           "\tshr.u64 \t%%ovk_q3, %%ovk_q1, 6;\n\tsetp.ge.u64 \t%%ovk_p1, %%ovk_q3, %d;\n"
           "\tor.pred \t%%ovk_p2, %%ovk_p0, %%ovk_p1;\n\t@!%%ovk_p2 bra \t$Lovk_call;\n"
           "\tmov.u32 \t%%ovk_s0, %%smid;\n%s"
           "\tmul.wide.u32 \t%%ovk_q4, %%ovk_s0, 8;\n\tadd.u64 \t%%ovk_q4, %%ovk_q0, %%ovk_q4;\n"
           "\tselp.u64 \t%%ovk_q5, 2560, 512, %%ovk_p0;\n\tadd.u64 \t%%ovk_q4, %%ovk_q4, %%ovk_q5;\n"
           "\tred.relaxed.gpu.global.add.u64 \t[%%ovk_q4], 1;\n"
           "\tselp.u64 \t%s, -11, -28, %%ovk_p0;\n\tbra.uni \t$Lovk_done;\n$Lovk_call:\n"
           % ('one word per SM' if per_sm else '(SM, lane) shard', base, cap, shard, ret))
    post = "$Lovk_done:\n\t} // ovr: the refusal inlined\n"
    return t[:m.start()] + pre + m.group(0) + post + t[m.end():]

def variant(name):
    t = ptx
    if name == 'nogate':
        t = sub(t, GATE, "\t{\n\\1\t}\n", count(t, r"@%bpftime_off ret;"), re.S)
    elif name == 'cgate':
        t = sub(t, GATE_DECL, '.visible .const .align 4 .u32 __bpftime_probes_enabled = 1;', 1)
        n = count(t, GATE_LOAD)
        if n < 1 or count(t, r"__bpftime_probes_enabled") != n + 1:
            raise SystemExit('the gate word has other uses')
        t = sub(t, GATE_LOAD, 'ld.const.u32 \t%bpftime_on, [__bpftime_probes_enabled];', n)
    elif mapname == 'mo1530l' and name == 'reg':
        t = sub(t, r"\t\.local \.align 8 \.b8 \t__bpftime_tv\[8\];\n", '\t.reg .b64 \t%ovtv0;\n', 1)
        t = sub(t, r"st\.local\.u64 \t\[__bpftime_tv\+0\], 0;", 'mov.u64 \t%ovtv0, 0;', 1)
        n = count(t, r"ld\.local\.u64 \t%bpftime_tv_a0, \[__bpftime_tv\+0\];")
        if n < 2:
            raise SystemExit('expected the value read before entry and exit calls')
        t = sub(t, r"ld\.local\.u64 \t%bpftime_tv_a0, \[__bpftime_tv\+0\];", 'mov.u64 \t%bpftime_tv_a0, %ovtv0;', n)
        t = sub(t, r"st\.local\.u64 \t\[__bpftime_tv\+0\], %bpftime_tv_r0;", 'mov.u64 \t%ovtv0, %bpftime_tv_r0;', 1)
        if '__bpftime_tv' in t.replace('%bpftime_tv_', ''):
            raise SystemExit('__bpftime_tv still used')
    elif mapname == 'mo1531' and name == 'one':
        t = sub(t, r"mad\.lo\.u32 \t%bpsm_k0, %bpsm_k0, 256, %bpsm_s0;", 'mul.lo.u32 \t%bpsm_k0, %bpsm_k0, 256;', 1)
    elif mapname in ('mo1531', 'mo1531k') and name == 'sm':
        t = sub(t, SHARD_LANE.replace(r"(bp[a-z]+)", "(bpsm)"), '', 1)
    elif mapname == 'mo1533' and name == 'crow':
        t = sub(t, r"\txor\.b64 \t%bph_x0, %bph_kk0, -?\d+;\n\tmul\.lo\.u64 \t%bph_x0, %bph_x0, -?\d+;\n"
                   r"\tshr\.u64 \t%bph_x0, %bph_x0, \d+;\n\tshl\.b64 \t%bph_x0, %bph_x0, \d+;\n"
                   r"\tadd\.u64 \t%bph_a0, %bph_x0, \d+;\n\tcvta\.to\.global\.u64 \t%bph_a0, %bph_a0;\n"
                   r"\tld\.relaxed\.gpu\.global\.b64 \t%bph_h0, \[%bph_a0\];\n",
                "\tld.const.b64 \t%bph_h0, [__ovr_hdr]; // ovr: key 0's live header, row 0\n", 1)
        t = sub(t, r"(\.address_size 64\n)", r"\1\n.const .align 8 .b64 __ovr_hdr = 2;\n", 1)
    elif mapname == 'mo1533' and name == 'weak':
        t = sub(t, r"ld\.relaxed\.gpu\.global\.b64 \t%bph_h0, \[%bph_a0\];", 'ld.global.b64 \t%bph_h0, [%bph_a0];', 1)
    elif mapname == 'mo1534' and name == 'weak':
        a, b = emit_span(t)
        f = sub(t[a:b], r"ld\.relaxed\.gpu\.global\.b64 (%rd\d+), \[(%rd\d+)\];", r"ld.global.b64 \1, [\2];", 1)
        t = t[:a] + f + t[b:]
    elif mapname == 'mo1534' and name in ('inl', 'inlsm'):
        t = inline_refusal(t, name == 'inlsm')
    elif mapname == 'empty' and name == 'jit':
        t = sub(t, r"\n\s*call __retprobe_func_[A-Za-z0-9_]+;\n", '\n', 1)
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
