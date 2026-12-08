"""RULES-ok2.md (2026-12-08): the rungs of checks K8 and K9 (results gpu/opt-plan-20261207), as
PTX overrides of the agent's patched PTX (dumpv/<obj>/<sha>.ptx -> ovrv/<obj>/<variant>/<sha>.ptx,
the agent compiles it instead: BPFTIME_CUDA_PTX_OVERRIDE_DIR). Every substitution must match
exactly the expected number of times, or nothing is written.
Variants:
  mo1531   one   every thread adds to key 0's shard 0 (12-06's `one`: index key*256 + shard ->
                 key*256); the CPU still sums all shards
  mo1531k  one   K8: the same on the lane-key probe (key threadIdx.x & 15): one word per key
  mo1532   nolk  K9: the probe function keeps its gate and returns; the stack frame, the key's
                 store, the lookup call (helper 1) and the value's load/add/store are removed.
                 The map stays in the object, so the agent creates, routes and delivers it as
                 built
usage: python3 -I make_ok2.py <dump.ptx> <outroot> <map> [variant ...]"""
import os, re, sys

src, outroot, mapname = sys.argv[1], sys.argv[2], sys.argv[3]
ptx = open(src).read()

def sub(text, pat, rep, n, flags=0):
    new, k = re.subn(pat, rep, text, flags=flags)
    if k != n:
        raise SystemExit('%s: pattern %r matched %d times, expected %d' % (src, pat[:70], k, n))
    return new

GATE_END = "\tsetp.eq.s32 \t%bpftime_off, %bpftime_on, 0;\n\t@%bpftime_off ret;\n\t}\n"

def nolk(t):
    heads = [m.start() for m in re.finditer(r"\.visible \.func __retprobe_func_[A-Za-z0-9_]+\(\)\n\{\n", t)]
    if len(heads) != 1:
        raise SystemExit('expected one exit probe function, found %d' % len(heads))
    a = t.index(GATE_END, heads[0]) + len(GATE_END)
    b = t.index("\n}\n", a)
    body = t[a:b]
    for pat, n in ((r"call\.uni \(retval0\), \n\t_bpf_helper_ext_0001, ", 1), (r"\tcall", 1),
                   (r"st\.u32 \t\[%rd\d+\], %rd\d+;", 1), (r"st\.u32 \t\[%rd\d+\+4\], %rd\d+;", 1),
                   (r"__local_depot0\[592\]", 1)):
        if len(re.findall(pat, body)) != n:
            raise SystemExit('probe body differs from the assumed form: %r' % pat)
    return t[:a] + "\tret;\n" + t[b:]

def variant(name):
    t = ptx
    if mapname in ('mo1531', 'mo1531k') and name == 'one':
        t = sub(t, r"mad\.lo\.u32 \t%bpsm_k0, %bpsm_k0, 256, %bpsm_s0;", 'mul.lo.u32 \t%bpsm_k0, %bpsm_k0, 256;', 1)
    elif mapname == 'mo1532' and name == 'nolk':
        t = nolk(t)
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
