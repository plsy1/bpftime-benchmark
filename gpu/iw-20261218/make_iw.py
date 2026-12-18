#!/usr/bin/env python3
# make_iw.py IN.ptx OUT.ptx (RULES-iw.md): the record stream's emit call made inline
import re, sys
s = open(sys.argv[1]).read()
BUF_OFF, WORD_OFF, ADD, CLOSED = 16896, 128, 64, 2
call = re.compile(r'\$Lbprs_call_(\d+):\n\t\{\n\t\.param \.b64 \tbprs\1_a0;\n\tst\.param\.b64 \t\[bprs\1_a0\], (\d+);\n'
                  r'\t\.param \.b64 \tbprs\1_a1;\n\tst\.param\.b64 \t\[bprs\1_a1\], (\d+);\n'
                  r'\t\.param \.b64 \tbprs\1_a2;\n\tst\.param\.b64 \t\[bprs\1_a2\], (%\w+);\n'
                  r'\t\.param \.b64 \tbprs\1_r;\n\tcall \(bprs\1_r\), __bpftime_recstream_emit, \(bprs\1_a0, bprs\1_a1, bprs\1_a2\);\n'
                  r'\tld\.param\.b64 \t(%\w+), \[bprs\1_r\];\n\t\}\n')
n = 0
def rep(m):
    global n
    n += 1
    k, base, geom, ptr, ret = m.group(1), int(m.group(2)), int(m.group(3)), m.group(4), m.group(5)
    cap, sw, rw = geom & 0xffffff, (geom >> 32) & 0xff, (geom >> 40) & 0xff
    slot = 8 + 8 * sw
    T = '%iw' + k
    o = [f'$Lbprs_call_{k}:', '\t{', f'\t.reg .b64 \t{T}_q<8>;', f'\t.reg .pred \t{T}_p<2>;',
         f'\tmov.u64 \t{T}_q7, {base};', f'\tcvta.to.global.u64 \t{T}_q7, {T}_q7;',
         f'\tatom.acq_rel.gpu.global.add.u64 \t{T}_q0, [{T}_q7+{WORD_OFF}], {ADD};',
         f'\tand.b64 \t{T}_q1, {T}_q0, {CLOSED};', f'\tsetp.ne.s64 \t{T}_p0, {T}_q1, 0;',
         f'\t@{T}_p0 mov.u64 \t{ret}, -11;', f'\t@{T}_p0 bra.uni \t$Lbprs_done_{k};',
         f'\tshr.u64 \t{T}_q1, {T}_q0, 6;', f'\tsetp.ge.u64 \t{T}_p1, {T}_q1, {cap};',
         f'\t@{T}_p1 mov.u64 \t{ret}, -28;', f'\t@{T}_p1 bra.uni \t$Lbprs_done_{k};',
         f'\tand.b64 \t{T}_q2, {T}_q0, 1;', f'\tmul.lo.u64 \t{T}_q2, {T}_q2, {cap};',
         f'\tadd.u64 \t{T}_q2, {T}_q2, {T}_q1;', f'\tmul.lo.u64 \t{T}_q2, {T}_q2, {slot};',
         f'\tadd.u64 \t{T}_q2, {T}_q2, {T}_q7;', f'\tadd.u64 \t{T}_q2, {T}_q2, {BUF_OFF};']
    for w in range(rw):
        o += [f'\tld.u64 \t{T}_q3, [{ptr}+{8 * w}];', f'\tst.global.u64 \t[{T}_q2+{8 + 8 * w}], {T}_q3;']
    o += [f'\tshr.u64 \t{T}_q4, {T}_q0, 2;', f'\tand.b64 \t{T}_q4, {T}_q4, 15;', f'\tshl.b64 \t{T}_q4, {T}_q4, 44;',
          f'\tand.b64 \t{T}_q5, {T}_q1, 4294967295;', f'\tor.b64 \t{T}_q5, {T}_q5, {T}_q4;',
          f'\tor.b64 \t{T}_q5, {T}_q5, 0x{(1 << 63) | (rw << 32):016x};',
          f'\tst.release.gpu.global.b64 \t[{T}_q2], {T}_q5;', f'\tmov.u64 \t{ret}, 0;', '\t}', '']
    return '\n'.join(o)
s = call.sub(rep, s)
print('calls replaced:', n, file=sys.stderr)
open(sys.argv[2], 'w').write(s)
