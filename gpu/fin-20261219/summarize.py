# summarize.py (RULES-fin.md): medians of the timed samples (passes 1-2; NVBit bsx gm/gmwL also 3-4)
import csv, statistics as st, collections as C, sys
rows = [r for r in csv.reader(open(sys.argv[1]), delimiter='\t') if r[0] in ('1', '2', '3', '4')]
d = C.defaultdict(lambda: C.defaultdict(list)); kinds = {}
for ps, fw, cell, tool, var, rep, rc, kind, val in rows:
    if rc != '0' or not val: print('BAD', ps, fw, cell, tool, var, rep, rc, val); continue
    grp = '12' if ps in ('1', '2') else '34'
    d[(grp, fw, cell, tool, var)][ps].append(float(val)); kinds[(grp, fw, cell, tool, var)] = kind
base = {(k[1], k[2]): st.median(sum(v.values(), [])) for k, v in d.items() if k[4] == 'base'}
for k in sorted(d):
    v = sum(d[k].values(), []); m = st.median(v); kind = kinds[k]
    b = base.get((k[1], k[2]))
    ov = ''
    if b and k[4] != 'base':
        ov = f"{((b / m - 1) if kind == 'ts' else (m / b - 1)) * 100:+.1f}%"
    pm = ' / '.join(f'{st.median(d[k][x]):.4g}' for x in sorted(d[k]))
    print(f"passes {k[0]}  {k[1]:3} {k[2]:5} {k[3]:11} {k[4]:8} {kind:9} n={len(v)} median {m:.4g} "
          f"(per pass {pm}) spread {(max(v) - min(v)) / m * 100:.1f}%  vs base {ov}")
