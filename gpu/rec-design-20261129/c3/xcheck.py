#!/usr/bin/env python3
"""
xcheck.py -- differential check of two models of the same text.

recmc.py (this review's model) against c3model.py / run_c3.py (an earlier, unfinished model that
was already in this directory; imported read-only, not edited).  For matched bounds and matched
readings both are explored exhaustively and the sets of protocol-visible states at pass boundaries
(reader idle, no exit begun) are compared after projecting each model's state onto the same tuple:
the reservation word, the commit words, the payload tokens, the two counters, rs (closed, hold,
heldq, state, lap modulo 2^LAP_BITS, n, done, job), the cumulative counts, the fault counts, ENQUEUED, the
number of passes launched and every writer's (attempts, pc, buffer, index, lap bits).
For the exit comparison the projected sets of final states are compared.

    python3 -I -B xcheck.py
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import recmc                       # noqa: E402
import recmc_runs                  # noqa: E402
import c3model                     # noqa: E402
import run_c3                      # noqa: E402


def word(v):
    # closed words carry no buffer / lap information; the two models leave different dead bits there
    if v & 2:
        return (1, v >> 4)
    return (0, v)


def proj_new(m, s, final, lm):
    F = m.F
    cap = m.CAP
    jk = s[m.JKIND]
    t = [word(s[m.W])]
    t.append(bytes(s[m.CM:m.CM + 2 * cap]))
    t.append(bytes(s[m.PAY:m.PAY + 2 * cap * m.PW]))
    t += [s[m.CF], s[m.CC], s[m.CLOSED], s[m.HOLD], s[m.HELDQ], s[m.ST], s[m.ST + 1],
          s[m.LAP] & lm, s[m.LAP + 1] & lm, s[m.N], s[m.N + 1], s[m.DONE], s[m.DONE + 1],
          jk, s[m.JBUF] if jk else 0, s[m.JRUN] if jk else 0,
          s[m.RES], s[m.OVB], s[m.OVQ], s[m.OVP], s[m.CLC], s[m.FTAKE], s[m.FCHAIN], s[m.ENQ]]
    if final:
        t += [s[m.DROPX], s[m.LOSTX]]
    else:
        t.append(s[m.PASSES])
    for w in range(m.NW):
        o = m.WR + 6 * w
        t.append(bytes(s[o:o + 5]))
    return tuple(t)


def proj_old(m, s, final, lm):
    F = m.F
    cap = m.CAP
    jk = s[F['rs.job_kind']]
    t = [word(s[F['W']])]
    t.append(bytes(s[F['commit[0]']:F['commit[0]'] + 2 * cap]))
    t.append(bytes(s[F['pay[0]']:F['pay[0]'] + 2 * cap * m.PW]))
    t += [s[F['ctr_FULL']], s[F['ctr_CLOSED']], s[F['rs.closed']], s[F['rs.hold']], s[F['rs.heldq']],
          s[F['rs.state[0]']], s[F['rs.state[1]']], s[F['rs.lap[0]']] & lm, s[F['rs.lap[1]']] & lm,
          s[F['rs.n[0]']], s[F['rs.n[1]']], s[F['rs.done[0]']], s[F['rs.done[1]']],
          jk, s[F['rs.job_buf']] if jk else 0,
          (1 if s[F['rs.job_pass']] == s[F['rs.scan_pass']] else 0) if jk else 0,
          s[F['rs.reserved']], s[F['rs.over_burst']], s[F['rs.over_queue']], s[F['rs.over_pending']],
          s[F['rs.closed_cur']], s[F['TAKE_FAULT']], s[F['CHAIN_FAULT']], s[F['ENQUEUED']]]
    if final:
        t += [s[F['DROP_EXIT_QUEUE_FULL']], s[F['LOST_PENDING_AT_EXIT']]]
    else:
        t.append(s[F['pass']])
    for w in range(m.NW):
        o = m.WR + 6 * w
        t.append(bytes(s[o:o + 5]))
    return tuple(t)


def compare(title, new_cfg, old_cfg, out, final=False, cap=6000000):
    out('')
    out('-' * 100)
    out('XCHECK %s' % title)
    out('  recmc.py   settings: %s' % ', '.join('%s=%r' % kv for kv in sorted(new_cfg.items())))
    out('  c3model.py settings: %s' % ', '.join('%s=%r' % kv for kv in sorted(old_cfg.items())))
    t0 = time.time()
    mn = recmc.build(**new_cfg)
    lm = mn.LM                     # the LAP mask: recmc.py keeps rs.lap modulo lm + 1, c3model.py at full width
    rn = recmc_runs.explore(mn, max_states=cap)
    out('  recmc.py  : states=%d transitions=%d depth=%d violations=%s%s' % (
        rn['states'], rn['trans'], rn['depth'], sorted((k, v['depth']) for k, v in rn['viols'].items()),
        '  STATE CAP HIT' if rn['capped'] else ''))
    if final:
        sn = set(proj_new(mn, s, True, lm) for s in rn['parent'] if s[mn.PH] == recmc.ENDED)
    else:
        sn = set(proj_new(mn, s, False, lm) for s in rn['parent'] if s[mn.PH] == recmc.IDLE and s[mn.EXST] == 0)
    capped = rn['capped']
    del rn
    mo = c3model.build(**old_cfg)
    ro = run_c3.explore(mo, max_states=cap)
    F = mo.F
    maxlap = max(max(s[F['rs.lap[0]']], s[F['rs.lap[1]']]) for s in ro['parent'])
    out('  c3model.py: states=%d transitions=%d depth=%d violations=%s%s; largest full-width rs.lap reached: %d' % (
        ro['states'], ro['trans'], ro['depth'], sorted((k, v['depth']) for k, v in ro['viols'].items()),
        '  STATE CAP HIT' if ro['capped'] else '', maxlap))
    if final:
        so = set(proj_old(mo, s, True, lm) for s in ro['parent'] if s[mo.PHASE] == c3model.PH_END)
        what = 'final states (exit sequence finished)'
    else:
        so = set(proj_old(mo, s, False, lm) for s in ro['parent'] if s[mo.PHASE] == c3model.PH_IDLE and s[mo.EXST] == 0)
        what = 'states at pass boundaries'
    capped = capped or ro['capped']
    del ro
    same = sn == so and not capped
    out('  projected %s: recmc.py %d, c3model.py %d, identical sets: %s%s   (%.0f s)' % (
        what, len(sn), len(so), sn == so, '  (NOT EXHAUSTIVE: a state cap was hit)' if capped else '',
        time.time() - t0))
    if not same:
        a = sorted(sn - so)[:3]
        b = sorted(so - sn)[:3]
        out('  only in recmc.py  (%d): %s' % (len(sn - so), a))
        out('  only in c3model.py (%d): %s' % (len(so - sn), b))
    return same


def main():
    lines = []

    def out(x=''):
        print(x)
        sys.stdout.flush()
        lines.append(x)
    out('xcheck: recmc.py against c3model.py, exhaustive on matched bounds')
    ok = True
    ok &= compare('repaired readings, writers (1,1,1), at most 5 passes, credit granted or not',
                  dict(writers=(1, 1, 1), max_pass=5, o1='as_s', open_gauge='post'),
                  dict(writers=(1, 1, 1), max_pass=5, o1_as_s=True, open_gauge='post'), out)
    ok &= compare('repaired readings, writers (1,2,1), at most 3 passes, credit granted or not',
                  dict(writers=(1, 2, 1), max_pass=3, o1='as_s', open_gauge='post'),
                  dict(writers=(1, 2, 1), max_pass=3, o1_as_s=True, open_gauge='post'), out)
    ok &= compare('repaired readings, two payload words, writers (1,1,1), at most 3 passes',
                  dict(writers=(1, 1, 1), max_pass=3, PW=2, o1='as_s', open_gauge='post'),
                  dict(writers=(1, 1, 1), max_pass=3, PW=2, o1_as_s=True, open_gauge='post'), out)
    ok &= compare('every CPU choice (counters-only pass, one scan launch error), writers (1,1,1), at most 4 passes',
                  dict(writers=(1, 1, 1), max_pass=4, o1='as_s', open_gauge='post', late0=True, scan_fail=1,
                       o2_late=True, co_scan=False),
                  dict(writers=(1, 1, 1), max_pass=4, o1_as_s=True, open_gauge='post', late0=True, scan_fail=1,
                       o2_late=True, co_noscan=True), out)
    ok &= compare('row R for any job kind, two scan launch errors, writers (1,1,1), at most 4 passes',
                  dict(writers=(1, 1, 1), max_pass=4, o1='as_s', open_gauge='post', scan_fail=2, r_kind='any'),
                  dict(writers=(1, 1, 1), max_pass=4, o1_as_s=True, open_gauge='post', scan_fail=2, r_any=True), out)
    ok &= compare('stale hints, writers (1,2,1), at most 3 passes',
                  dict(writers=(1, 2, 1), max_pass=3, o1='as_s', open_gauge='post', hint='stale'),
                  dict(writers=(1, 2, 1), max_pass=3, o1_as_s=True, open_gauge='post', hint='stale'), out)
    ok &= compare('exit sequence at any pass boundary, staged records that may not fit, writers (1,1,1), at most 3 passes',
                  dict(writers=(1, 1, 1), max_pass=3, o1='as_s', open_gauge='post', exit=True, exit_nofit=True,
                       grants=(1,), o2_late=True, co_scan=False),
                  dict(writers=(1, 1, 1), max_pass=3, o1_as_s=True, open_gauge='post', exit=True, exit_nofit=True,
                       grants=(1,), o2_late=True, co_noscan=True), out, final=True)
    ok &= compare('the text as printed (both models stop at their first violations; compare kinds and depths), '
                  'writers (1,1,1), at most 6 passes',
                  dict(writers=(1, 1, 1), max_pass=6, past=('ATT_overstated',)),
                  dict(writers=(1, 1, 1), max_pass=6), out)
    # ---- LAP repeat: recmc.py keeps rs.lap modulo 2^LAP_BITS, c3model.py at full width.  With LAP 1 bit the
    #      bits repeat at the second further lap of a buffer, which these bounds reach in both models.
    ok &= compare('LAP 1 bit, repaired readings, writers (1,1,1), at most 5 passes, credit granted or not',
                  dict(writers=(1, 1, 1), max_pass=5, LAP_BITS=1, o1='as_s', open_gauge='post'),
                  dict(writers=(1, 1, 1), max_pass=5, LAP_BITS=1, o1_as_s=True, open_gauge='post'), out)
    ok &= compare('LAP 1 bit, one writer with 6 attempts, at most 6 passes with credit (the buffers alternate by SWITCH)',
                  dict(writers=(6,), max_pass=6, LAP_BITS=1, o1='as_s', open_gauge='post', grants=(1,)),
                  dict(writers=(6,), max_pass=6, LAP_BITS=1, o1_as_s=True, open_gauge='post', grants=(1,)), out)
    ok &= compare('LAP 1 bit, writers (1,4), at most 8 passes with credit (writer 0 may hold a slot: close / REOPEN cycle)',
                  dict(writers=(1, 4), max_pass=8, LAP_BITS=1, o1='as_s', open_gauge='post', grants=(1,)),
                  dict(writers=(1, 4), max_pass=8, LAP_BITS=1, o1_as_s=True, open_gauge='post', grants=(1,)), out)
    ok &= compare('LAP 2 bits, one writer with 9 attempts, at most 9 passes with credit (rs.lap passes 4 in c3model.py)',
                  dict(writers=(9,), max_pass=9, o1='as_s', open_gauge='post', grants=(1,)),
                  dict(writers=(9,), max_pass=9, o1_as_s=True, open_gauge='post', grants=(1,)), out, cap=9000000)
    out('')
    out('XCHECK RESULT: %s' % ('all projected sets identical' if ok else 'DIFFERENCES FOUND OR NOT EXHAUSTIVE (see above)'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
