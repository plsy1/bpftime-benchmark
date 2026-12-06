#!/usr/bin/env python3
"""Namespace test (12-06): compare the bpftime dump with the kernel dump record by record (reference = kernel helper).
Also reports the target's own system-call truth against the kernel (namespace-local vs initial-namespace answers).
Usage: compare_ns.py --truth T --kernel k.dump --user u.dump --leg NAME --setting S   (one JSON row per scenario x field)
"""
import argparse, json
from collections import defaultdict
from compare_e5 import read_truth, read_dump, FIELDS

ap = argparse.ArgumentParser()
ap.add_argument('--truth', action='append', required=True); ap.add_argument('--kernel', required=True)
ap.add_argument('--user'); ap.add_argument('--leg', default='?'); ap.add_argument('--setting', default='?')
a = ap.parse_args()
truth, _ = read_truth(a.truth); k, _ = read_dump(a.kernel); u = read_dump(a.user)[0] if a.user else None
cnt = defaultdict(lambda: dict(n=0, wrong=0, missing=0, ex=[]))
for seq, (scen, point, t1, t2) in truth.items():
    kr = k.get(seq)
    for side, rec in (('U', u.get(seq) if u is not None else None), ('T', t1)):
        if side == 'U' and u is None:
            continue
        for f in FIELDS:
            c = cnt[(side, scen, f)]
            if kr is None or rec is None:
                c['missing'] += 1; continue
            c['n'] += 1
            if rec[f] != kr[f]:
                c['wrong'] += 1
                if len(c['ex']) < 2: c['ex'].append((point, kr[f], rec[f]))
for (side, scen, f), c in sorted(cnt.items()):
    print(json.dumps(dict(setting=a.setting, leg=a.leg, side=side, scenario=scen, field=f, **c)))
