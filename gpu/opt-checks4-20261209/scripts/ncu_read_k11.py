#!/usr/bin/env python3
"""RULES-k11.md (Nsight Compute pass, amendment A2): per item, the 3 profiled launches of the exact
probed kernel from <out>/<item>.raw.csv (ncu --page raw --csv, exported as user jetson); validity
(3 results, the exact mangled kernel, runtime registers per thread = ptxas's) and the readings
(median of the 3 launches). Writes <out>/ncu-k11.json for analyze_k11.py.
usage: ncu_read_k11.py OUT"""
import csv, json, os, re, statistics, sys

out = sys.argv[1]
K = '_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_'
PTXAS = {'empty': 48, 'mo1532': 49, 'o1532-faithful': 48, 'o1532-r48': 33, 'o1532-nowarn': 47,
         'o1532-nohost': 50, 'o1532-bare': 48}
WANT = {'empty': 0, 'mo1532': 0}
READ = [
    ('registers/thread', 'launch__registers_per_thread', '%.0f'),
    ('block limit registers', 'launch__occupancy_limit_registers', '%.0f'),
    ('block limit shared mem', 'launch__occupancy_limit_shared_mem', '%.0f'),
    ('block limit warps', 'launch__occupancy_limit_warps', '%.0f'),
    ('block limit SM', 'launch__occupancy_limit_blocks', '%.0f'),
    ('theoretical occupancy %', 'sm__maximum_warps_per_active_cycle_pct', '%.2f'),
    ('achieved occupancy %', 'sm__warps_active.avg.pct_of_peak_sustained_active', '%.2f'),
    ('waves per SM', 'launch__waves_per_multiprocessor', '%.2f'),
    ('duration ns', 'gpu__time_duration.sum', '%.0f'),
    ('elapsed cycles (SM avg)', 'sm__cycles_elapsed.avg', '%.0f'),
    ('active cycles (SM avg)', 'sm__cycles_active.avg', '%.0f'),
    ('instructions executed', 'smsp__inst_executed.sum', '%.0f'),
    ('SM throughput %', 'sm__throughput.avg.pct_of_peak_sustained_elapsed', '%.2f'),
    ('IPC (issued/active cycle)', 'sm__inst_issued.avg.per_cycle_active', '%.3f'),
    ('warp cycles per issued instr.', 'smsp__average_warp_latency_per_inst_issued.ratio', '%.2f'),
    ('L1 hit rate %', 'l1tex__t_sector_hit_rate.pct', '%.2f'),
    ('L2 hit rate %', 'lts__t_sector_hit_rate.pct', '%.2f'),
    ('DRAM bytes', 'dram__bytes.sum', '%.0f'),
    ('shared mem config bytes', 'launch__shared_mem_config_size', '%.0f'),
]


def num(s):
    s = (s or '').replace(',', '').strip()
    try:
        return float(s)
    except ValueError:
        return None


def overrides(item):
    t = ''
    try:
        t = open(os.path.join(out, 'run-fsel-%s' % item, 'client.log'), errors='replace').read()
    except OSError:
        pass
    return t.count('PTX override')


res = {}
print('K11 ncu (%s): median of the profiled launches per item' % os.path.basename(out.rstrip('/')))
for item in PTXAS:
    p = os.path.join(out, '%s.raw.csv' % item)
    if not os.path.exists(p):
        print('  %-15s no report' % item)
        continue
    rows = list(csv.reader(open(p, errors='replace')))
    hdr, data = rows[0], rows[2:]
    col = {h: i for i, h in enumerate(hdr)}
    kcol = col.get('Kernel Name') if 'Kernel Name' in col else None
    names = set(r[kcol] for r in data) if kcol is not None else set()
    regs = [num(r[col['launch__registers_per_thread']]) for r in data]
    why = []
    if len(data) != 3:
        why.append('%d results' % len(data))
    if not names or any(K not in n for n in names):
        # the raw page prints the demangled name by default; the mangled one is in 'Function Name' or similar
        alt = [h for h in hdr if 'Mangled' in h or h == 'Function Name']
        ok = any(all(K in r[col[h]] for r in data) for h in alt)
        if not ok and not any('l2SelectMinK<int, float, 32, 2, 128>' in n for n in names):
            why.append('kernel %s' % sorted(names))
    if any(r != PTXAS[item] for r in regs):
        why.append('registers %s, ptxas %d' % (regs, PTXAS[item]))
    want = WANT.get(item, 1)
    nov = overrides(item)
    if nov != want:
        why.append('overrides %d, want %d' % (nov, want))
    vals = {}
    for label, m, fmt in READ:
        if m in col:
            xs = [num(r[col[m]]) for r in data]
            xs = [x for x in xs if x is not None]
            if xs:
                vals[label] = statistics.median(xs)
    res[item] = dict(valid=not why, why=why, names=sorted(names), **{'m:' + k: v for k, v in vals.items()})
    print('  %-15s %s%s' % (item, 'VALID' if not why else 'INVALID', ('  (' + '; '.join(why) + ')') if why else ''))
print()
items = [i for i in PTXAS if i in res]
print('  %-30s ' % 'reading' + ' '.join('%14s' % i.replace('o1532-', '') for i in items))
for label, m, fmt in READ:
    if not any(('m:' + label) in res[i] for i in items):
        print('  %-30s (not in the report)' % label)
        continue
    print('  %-30s ' % label + ' '.join('%14s' % ((fmt % res[i]['m:' + label]) if ('m:' + label) in res[i] else '-') for i in items))
json.dump(res, open(os.path.join(out, 'ncu-k11.json'), 'w'), indent=1)
