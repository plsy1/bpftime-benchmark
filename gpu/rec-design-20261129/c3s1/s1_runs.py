#!/usr/bin/env python3
"""s1_runs.py -- the runs of STAGE1's check C3 (s1mc.py). usage: python3 -I -B s1_runs.py [name ...]
Each run is exhaustive within its bounds unless it prints CAPPED."""
import sys
import time
import resource
import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s1mc

RUNS = [
    # name, settings, expect ('ok' or a violation kind), liveness
    ('base-111', dict(writers=(1, 1, 1)), 'ok', True),
    ('w211', dict(writers=(2, 1, 1)), 'ok', True),
    ('w22', dict(writers=(2, 2)), 'ok', True),
    ('pw2-111', dict(writers=(1, 1, 1), PW=2), 'ok', True),
    ('cap1-21', dict(CAP=1, writers=(2, 1)), 'ok', True),
    ('cap1-111', dict(CAP=1, writers=(1, 1, 1)), 'ok', True),
    ('stale-111', dict(writers=(1, 1, 1), hint='stale'), 'ok', True),
    ('stale-21', dict(writers=(2, 1), hint='stale'), 'ok', True),
    ('exit-111', dict(writers=(1, 1, 1), exit=True), 'ok', True),
    ('exit-21', dict(writers=(2, 1), exit=True), 'ok', True),
    ('exit-cap1', dict(CAP=1, writers=(2, 1), exit=True), 'ok', True),
    ('fail-111', dict(writers=(1, 1, 1), scan_fail=True), 'ok', True),
    ('absent-111', dict(writers=(1, 1, 1), consumer='absent'), 'ok', False),
    ('absent-q2-21', dict(writers=(2, 1), consumer='absent', QE=2), 'ok', False),
    ('absent-exit-21', dict(writers=(2, 1), consumer='absent', exit=True), 'ok', False),
    ('q2-21', dict(writers=(2, 1), QE=2), 'ok', True),
    ('w1111', dict(writers=(1, 1, 1, 1)), 'ok', True),
    ('absent-q2-211', dict(writers=(2, 1, 1), consumer='absent', QE=2), 'ok', False),
    # controls: each must fail
    ('ctl-noquiet', dict(writers=(1, 1, 1), noquiet=True), 'viol', False),
    ('ctl-s-closed', dict(writers=(1, 1, 1), s_closed=True), 'viol', False),
    ('ctl-plain-clamp', dict(writers=(1, 1, 1, 1), plain_clamp=True), 'viol', False),
    ('ctl-plain-seal', dict(writers=(1, 1, 1), plain_seal=True), 'viol', False),
    ('ctl-no-room', dict(writers=(2, 1, 1), consumer='absent', QE=2, no_room=True), 'viol', False),
    ('ctl-no-inflight', dict(writers=(1, 1, 1), no_inflight=True), 'viol', False),
]


def run(name, kw, expect, liveness):
    m = s1mc.build(**kw)
    t0 = time.time()
    r = s1mc.search(m, liveness=liveness)
    dt = time.time() - t0
    rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss // 1024
    print('RUN %s  %r' % (name, kw))
    print('  states=%d transitions=%s time=%.1fs peak_rss=%dMB%s' % (
        r['states'], r.get('transitions'), dt, rss, '  CAPPED: NOT EXHAUSTIVE' if r['capped'] else ''))
    ok = True
    if r['viol']:
        v, s, mv = r['viol']
        tr = s1mc.trace(r['parent'], s)
        print('  VIOLATION %s (%s) after %d steps; last move %r' % (v.kind, v.msg, len(tr), mv))
        print('  trace: %s' % ' '.join(mv_str(x) for x in tr + ([mv] if mv else [])))
        ok = expect == 'viol'
    else:
        print('  no violation of the safety invariants')
        ok = expect == 'ok'
    if liveness and not r['viol']:
        print('  liveness: %d states with every writer finished that cannot reach a drained state' % r['liveness_bad'])
        if r['liveness_bad']:
            ok = False
            print('  example: %r' % (r['liveness_example'],))
    print('  RESULT %s: %s (expected %s)' % (name, 'AS EXPECTED' if ok else 'UNEXPECTED', expect))
    sys.stdout.flush()
    return ok


def mv_str(mv):
    if mv[0] == 'w':
        return 'w%d%s' % (mv[1], '*' if mv[2] else '')
    if mv[0] == 'launch':
        return 'L(g%d,l%d%s%s)' % (mv[1], mv[2], ',fin' if mv[3] else '', ',FAIL' if mv[4] else '')
    if mv[0] == 'scan':
        return 's%d' % mv[1]
    return mv[0]


if __name__ == '__main__':
    want = sys.argv[1:]
    allok = True
    for name, kw, expect, live in RUNS:
        if want and name not in want:
            continue
        allok &= run(name, kw, expect, live)
    print('ALL AS EXPECTED' if allok else 'SOME RUNS UNEXPECTED')
