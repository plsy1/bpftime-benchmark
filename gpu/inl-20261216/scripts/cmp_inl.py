#!/usr/bin/env python3
"""cmp_inl.py: the inl build's patched PTX of the reference objects equals pace-fix-wip's with the
plain call blocks of helpers 0502/0509/0510/0511 replaced exactly as the routing pass does."""
import glob, os, re
PAT = re.compile(r'\{ // callseq (\d+), 0\n(?:(?!\t\} // callseq).*\n)*?\tcall\.uni \(retval0\), \n\t_bpf_helper_ext_05(02|09|10|11), \n(?:(?!\t\} // callseq).*\n)*?\tld\.param\.b64 \t(%rd\d+), \[retval0\+0\];\n\t\} // callseq \1\n')
def rep(m):
    h, r = m.group(2), m.group(3)
    if h == '02':
        return 'mov.u64 \t' + r + ', %globaltimer; // bpftime helper 502 inline\n'
    reg = {'09': 'smid', '10': 'warpid', '11': 'laneid'}[h]
    return '{ .reg .b32 %bpsr; mov.u32 %bpsr, %' + reg + '; cvt.u64.u32 ' + r + ', %bpsr; } // bpftime helper 5' + h + ' inline\n'
X5 = '/home/jetson/src/bpftime-gpu-work/proto/x5'
pairs = [(d, d.replace('-pace', '-inl')) for d in glob.glob(X5 + '/dumpv/*-pace')] + [(X5 + '/dump-pace', X5 + '/dump-inl')]
tot = same = changed = 0; bad = []
for a, b in pairs:
    fa = {os.path.relpath(f, a): f for f in glob.glob(a + '/**/*.ptx', recursive=True)}
    fb = {os.path.relpath(f, b): f for f in glob.glob(b + '/**/*.ptx', recursive=True)}
    # names are the original module's hash: the same files
    for k in sorted(set(fa) | set(fb)):
        tot += 1
        if k not in fa or k not in fb:
            bad.append((b, k, 'missing')); continue
        ta, tb = open(fa[k]).read(), open(fb[k]).read()
        exp, n = PAT.subn(rep, ta)
        if exp == tb:
            same += 1; changed += n > 0
        else:
            bad.append((b, k, 'differs'))
print('files', tot, 'as expected', same, '(with inlined calls: %d)' % changed, 'not', len(bad))
for x in bad[:10]: print(' ', x)
