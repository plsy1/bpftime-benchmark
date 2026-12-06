#!/usr/bin/env python3
"""R1 (12-06): kernel sslsniff on a BPF ring buffer as a third kernel baseline. Paired GMR [95% CI] and dx us/event."""
import json, sys
from analyze_c2 import index, pairs
from analyze_u1 import effect
rows = [json.loads(l) for l in open(sys.argv[1])]
rows = [r for r in rows if not r.get('warmup') and 'rps' in r]
by = index(rows)
KB = 'K+SSLSNIFF_PB_WAKEUP=32'; RB = 'K@S4rb2'; RBN = 'K@S4rb2+SSLSNIFF_RB_FLAGS=nowakeup+SSLSNIFF_RB_POLL_MS=1'
CS = 'Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1'
print(f'rows {len(rows)}, invalid {sum(1 for r in rows if not r.get("valid"))}')
for leg in ['K', RB, RBN, 'Dall', 'Dallpc', CS, 'Olpc']:
    e = effect(pairs(by, leg, KB))
    print(f'  {leg:62s} / Kb {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}] dx {e["dx"]:+.3f} us/ev n={e["n"]}')
print('against the ring-buffer kernels')
for leg in ['Dallpc', CS, 'Dall', 'Olpc']:
    for base in (RB, RBN):
        e = effect(pairs(by, leg, base))
        print(f'  {leg:50s} / {base[:30]:30s} {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}]')
lost = {}
for r in rows:
    if r['leg'] in (RB, RBN, KB, 'K'):
        lost.setdefault(r['leg'], []).append(r.get('del_over_exp'))
for k, v in lost.items(): print(f'  delivery {k[:40]:40s} min {min(x for x in v if x is not None):.6f}')
