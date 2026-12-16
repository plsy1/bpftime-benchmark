#!/usr/bin/env python3
"""make_inl.py SRC_DIR DST_DIR: PTX overrides with the special-register helpers inlined.
Replaces each call sequence of _bpf_helper_ext_0502 (global timer), 0509 (SM id), 0510 (warp id)
and 0511 (lane id) by a read of that register into the call's result register."""
import os, re, sys
READ = {
    '0502': '\tmov.u64 \t%{r}, %globaltimer;\n',
    '0509': '\t{{ .reg .b32 %bpih; mov.u32 %bpih, %smid; cvt.u64.u32 %{r}, %bpih; }}\n',
    '0510': '\t{{ .reg .b32 %bpih; mov.u32 %bpih, %warpid; cvt.u64.u32 %{r}, %bpih; }}\n',
    '0511': '\t{{ .reg .b32 %bpih; mov.u32 %bpih, %laneid; cvt.u64.u32 %{r}, %bpih; }}\n',
}
PAT = re.compile(r'\t\{ // callseq (\d+), 0\n(?:(?!\t\} // callseq).*\n)*?\tcall\.uni \(retval0\), \n\t_bpf_helper_ext_(05(?:02|09|10|11)), \n(?:(?!\t\} // callseq).*\n)*?\tld\.param\.b64 \t%(rd\d+), \[retval0\+0\];\n\t\} // callseq \1\n')
src, dst = sys.argv[1], sys.argv[2]
os.makedirs(dst, exist_ok=True)
for f in sorted(os.listdir(src)):
    if not f.endswith('.ptx'): continue
    s = open(os.path.join(src, f)).read()
    n = {}
    def rep(m):
        n[m.group(2)] = n.get(m.group(2), 0) + 1
        return READ[m.group(2)].format(r=m.group(3))
    t = PAT.sub(rep, s)
    open(os.path.join(dst, f), 'w').write(t)
    print(f[:16], 'replaced', dict(sorted(n.items())), 'left', len(re.findall(r'^\t_bpf_helper_ext_05(?:02|09|10|11), *$', t, re.M)))
