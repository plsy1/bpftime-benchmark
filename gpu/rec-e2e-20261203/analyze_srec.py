#!/usr/bin/env python3
"""analyze_srec.py RUNDIR...  (RULES-srec.md part 1)

Per run: the six checks of part 1 from rec.json (status words, the loader's
record checks), chk.bin (the probe's own counts in the 1531 sum array: per
kernel k, k*8+0 attempts, k*8+1 returns of 0, k*8+5 other returns) and the
client log (the routing pass's line, llama-bench's exit and tokens/s).
Prints one block per run and PASS/FAIL per check."""
import json
import re
import struct
import sys


def chk_counts(path):
    b = open(path, 'rb').read()
    w = struct.unpack('<%dQ' % (len(b) // 8), b)
    att = sum(w[k * 8 + 0] for k in range(len(w) // 8))
    ok = sum(w[k * 8 + 1] for k in range(len(w) // 8))
    other = sum(w[k * 8 + 5] for k in range(len(w) // 8))
    mid = sum(w[k * 8 + j] for k in range(len(w) // 8) for j in (2, 3, 4))
    return att, ok, other, mid


def main():
    bad_runs = 0
    for d in sys.argv[1:]:
        rec = json.load(open(d + '/rec.json'))
        s = rec['status']
        att, ok, other, mid = chk_counts(d + '/chk.bin')
        log = open(d + '/client.log', errors='replace').read()
        meta = open(d + '/meta.txt').read()
        routes = re.findall(
            r'Record streams in \S+: (\d+) output calls made emit calls, '
            r'(\d+) made count calls, (\d+) left to the trampoline', log)
        ts = [float(x) for x in re.findall(r'"avg_ts": ([0-9.]+)', log)]
        crc = re.search(r'client_rc=(\d+)', meta)
        c = rec['checks']
        checks = [
            ('1 routed: every patched module made an emit call, none left',
             bool(routes) and all(int(e) >= 1 and int(l) == 0 and int(n) == 0
                                  for e, n, l in routes)),
            ('2 ATTEMPTS = the probe\'s attempts',
             s['ATTEMPTS'] == att),
            ('2 ATTEMPTS = RESERVED + OPEN + DROP_*, OPEN 0',
             s['OPEN'] == 0 and s['ATTEMPTS'] == s['RESERVED'] + s['OPEN'] +
             s['DROP_FULL'] + s['DROP_CLOSED'] + s['DROP_SIZE'] +
             s['DROP_ALIGN'] + s['DROP_UNROUTED']),
            ('3 RESERVED = the probe\'s OK returns',
             s['RESERVED'] == ok),
            ('3 RESERVED = ENQUEUED + PENDING + NO_ROOM + EXIT_FULL + LOST',
             s['DROP_NO_ROOM'] == 0 and s['PENDING'] == 0 and
             s['RESERVED'] == s['ENQUEUED'] + s['PENDING'] +
             s['DROP_NO_ROOM'] + s['DROP_EXIT_QUEUE_FULL'] +
             s['LOST_PENDING_AT_EXIT']),
            ('4 ENQUEUED = CONSUMED = records received',
             s['ENQUEUED'] == s['CONSUMED'] == rec['records']),
            ('4 records whole, in range, none twice',
             c['bad_size'] == 0 and c['bad_check'] == 0 and
             c['bad_tid'] == 0 and c['w1_dup'] == 0),
            ('5 FAULTS, UNACCOUNTED_MAX, READER_STATE 0; EXIT_DELIVERY 1; '
             'STATE exited; OWNER_PID 0; PRODUCERS_REFUSED 0',
             s['FAULTS'] == 0 and s['UNACCOUNTED_MAX'] == 0 and
             s['READER_STATE'] == 0 and s['EXIT_DELIVERY'] == 1 and
             s['STATE'] == 2 and s['OWNER_PID'] == 0 and
             s['PRODUCERS_REFUSED'] == 0),
            ('5 the probe\'s other returns = ATTEMPTS - RESERVED (none 1-3)',
             other == s['ATTEMPTS'] - s['RESERVED'] and mid == 0),
            ('6 llama-bench exit 0, tokens/s printed',
             crc is not None and crc.group(1) == '0' and len(ts) > 0),
        ]
        print('== %s' % d.rstrip('/').split('/')[-1])
        print('   attempts %d (probe %d), OK %d (probe %d), DROP_FULL %d, '
              'DROP_CLOSED %d, enqueued %d, records %d, exit drops %d, lost %d'
              % (s['ATTEMPTS'], att, s['RESERVED'], ok, s['DROP_FULL'],
                 s['DROP_CLOSED'], s['ENQUEUED'], rec['records'],
                 s['DROP_EXIT_QUEUE_FULL'], s['LOST_PENDING_AT_EXIT']))
        print('   kept %.2f%% of attempts; deliveries %d, held passes %d, '
              'syncs covered %d; batches %d, late %d; avg t/s %s; routed %s'
              % (100.0 * s['RESERVED'] / max(1, s['ATTEMPTS']),
                 s['DELIVERIES'], s['HELD_PASSES'], s['SYNCS_COVERED'],
                 rec['stream']['batches'], rec['stream']['late'],
                 ' '.join('%.2f' % x for x in ts), routes))
        for name, okc in checks:
            print('   %s  %s' % ('PASS' if okc else 'FAIL', name))
            bad_runs += not okc
    return 1 if bad_runs else 0


if __name__ == '__main__':
    sys.exit(main())
