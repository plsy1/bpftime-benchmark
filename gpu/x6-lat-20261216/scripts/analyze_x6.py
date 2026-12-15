# analyze_x6.py out-PASS.log...: RULES-x6 C1 (totals) and C2 (neut vs bpf overhead, resolution)
import re, sys, statistics
for path in sys.argv[1:]:
    items = {}; cur = None
    for line in open(path):
        m = re.match(r"===== (\S+) (\S+):(\S+):(\S+) ", line)
        if m:
            cur = (m.group(2), m.group(3), m.group(4)); items[cur] = {}
            continue
        if cur is None:
            continue
        m = re.search(r'"samples_ts": \[([^\]]*)\]', line)
        if m:
            items[cur]['ts'] = statistics.median(float(x) for x in m.group(1).split(','))
        m = re.match(r"sum (\d+) buckets (\{.*\})", line)
        if m:
            items[cur]['sum'] = int(m.group(1)); items[cur]['b'] = eval(m.group(2), {})
        m = re.match(r"deliveries (\d+) exit (\d+)", line)
        if m:
            items[cur]['exit'] = int(m.group(2))
    print("==", path)
    for t, wl in sorted({(k[0], k[1]) for k in items}):
        g = lambda v: items.get((t, wl, v), {})
        b, bb, tb, tn = g('base').get('ts'), g('base-b').get('ts'), g('bpf').get('ts'), g('neut').get('ts')
        k = {'ropek': 3, 'mmvq': 2}[t]
        ns = g('bpf').get('b', {}).get(k * 65 + 64, 0)
        c1 = (g('bpf').get('sum') == g('neut').get('sum') and g('bpf').get('sum') and ns == 0 and g('neut').get('exit') == 1)
        line = f"  {t:5s} {wl}: sums bpf {g('bpf').get('sum')} neut {g('neut').get('sum')} nostart {ns} exit {g('neut').get('exit')} C1 {'holds' if c1 else 'MISS'}"
        if None not in (b, bb, tb, tn):
            res = abs(b - bb) / b * 100; ob = (b - tb) / b * 100; on = (b - tn) / b * 100
            line += f" | t/s base {b:.2f} base-b {bb:.2f} bpf {tb:.2f} neut {tn:.2f} | overhead bpf {ob:.2f}% neut {on:.2f}% res {res:.2f}% C2 {'holds' if on - ob <= res else 'MISS'}"
        print(line)
        print(f"      buckets bpf {g('bpf').get('b')} neut {g('neut').get('b')}")
