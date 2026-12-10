#!/usr/bin/env python3
"""E5-harm summary: per probe kind, workload and leg, summed over runs: wrong-ID records / pairs (unambiguous part,
probe tgid = a workload process), processes with a wrong ID / processes paired, comm wrong, ambiguous, unpaired.
Usage: analyze_harm.py results/E5harm-20261208.jsonl"""
import collections, json, sys

LEGS = ['Kc', 'Ol', 'Dallpc', 'Dallpc+BPFTIME_CAREFUL=1', 'Dviewpc+BPFTIME_CAREFUL=1+BPFTIME_VIEW=1',
        'Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1', 'Dallpc+BPFTIME_DIAG_EXACT=1']
NAME = {'Kc': 'kernel uprobe', 'Ol': 'current bpftime', 'Dallpc': 'Tern cache', 'Dallpc+BPFTIME_CAREFUL=1': 'careful',
        'Dviewpc+BPFTIME_CAREFUL=1+BPFTIME_VIEW=1': 'careful+view',
        'Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1': 'notification',
        'Dallpc+BPFTIME_DIAG_EXACT=1': 'syscall/query'}
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
items = [r for r in rows if r.get('kind') == 'item']
print(f'items {len(items)}, ok {sum(1 for r in items if r.get("ok"))}')
for r in items:
    if not r.get('ok'):
        print('  NOT OK', r['workload'], r['leg'], r['run'], r.get('error'), r.get('problems'), r.get('workload_info'))
S = collections.defaultdict(collections.Counter)
for r in rows:
    if r.get('kind') != 'summary':
        continue
    k = (r['probe_kind'], r['workload'], r['leg'])
    c = S[k]
    for f in ('pairs', 'truth', 'probe', 'unpaired_probe', 'ambiguous', 'records_with_id_mismatch',
              'id_mismatch_unambiguous', 'id_mismatch_probe_tgid_is_workload_process', 'processes_paired',
              'processes_with_wrong_id'):
        c[f] += r[f]
    c['comm'] += r['mismatch']['comm']
    c['uidgid'] += r['mismatch']['uid'] + r['mismatch']['gid']
    c['fail'] += r['truth_stats']['fail'] + r['probe_stats']['fail']
    c['runs'] += 1
for kind in ('exec', 'open', 'write'):
    print(f'\n## {kind}: wrong tgid/tid records / pairs (%)  [unambiguous wrong; wrong value is a workload pid]  '
          f'processes wrong/paired; comm wrong')
    print('| leg | ' + ' | '.join('MPJB') + ' |')
    print('|---|' + '---|' * 4)
    for leg in LEGS:
        cells = []
        for w in 'MPJB':
            c = S.get((kind, w, leg))
            if not c:
                cells.append('-')
                continue
            pct = 100 * c['records_with_id_mismatch'] / c['pairs'] if c['pairs'] else 0
            cells.append(f"{c['records_with_id_mismatch']}/{c['pairs']} ({pct:.1f}%) "
                         f"[{c['id_mismatch_unambiguous']}; {c['id_mismatch_probe_tgid_is_workload_process']}] "
                         f"p {c['processes_with_wrong_id']}/{c['processes_paired']}; comm {c['comm']}")
        print(f'| {NAME[leg]} | ' + ' | '.join(cells) + ' |')
print('\n## checks: uid/gid mismatches, map insert failures, unpaired probe records, ambiguous (all kinds, all items)')
tot = collections.Counter()
for k, c in S.items():
    tot['uidgid'] += c['uidgid']; tot['fail'] += c['fail']; tot['unpaired'] += c['unpaired_probe']
    tot['ambiguous'] += c['ambiguous']; tot['pairs'] += c['pairs']
print(dict(tot))
for k, c in sorted(S.items()):
    if c['unpaired_probe']:
        print('  unpaired', k, c['unpaired_probe'], '/', c['probe'])
