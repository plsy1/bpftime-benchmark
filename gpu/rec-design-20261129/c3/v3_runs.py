#!/usr/bin/env python3
"""
v3_runs.py -- reruns of the state model of check C3 for the verification round (DESIGN-v2.md, marks [v3]),
2026-12-01.

Nothing in this directory is edited: v2_runs.py (and through it recmc.py, recmc_runs.py) is imported as it is,
with the same in-memory substitutions, so the model is the one of v2-output.txt.  What changed in the text:

  exit step (2) of DESIGN-v2 6.4 [v3]: the closing passes stop when every shard is closed, no FIRST job is owed
  and, since the last closing pass that took a record, every pending buffer has been rescanned once without a
  take (or when their share of the exit deadline ends).  SYNTHESIS.md / v2 said "until PENDING is 0", and the
  v2 runs explored at most ONE further closing pass for pending slots (exit_extra=1).

  The model's switch exit_extra=k lets the CPU choose, after each closing pass that leaves the word closed with
  nothing owed and a pending slot, between the counting pass and one more closing pass, up to k such passes.
  That choice is a superset of the v3 stop rule as long as the rule never needs more than k further closing
  passes.  In these bounds (CAP 2, one shard, two buffers) each closing pass rescans one pending buffer (row O2,
  alternating when both are pending), and no slot is reserved once the word is closed, so the pending slots
  only shrink.  Between two passes with a take there is at most one pass without (a second one would complete
  the round); a final round has at most two.  With t passes with a take the rule needs at most 2 t + 2 further
  passes, and 2 t when the t-th take empties the last pending slot.  Writers (1,1,1) reserve at most 3 slots:
  t = 3 gives 6, t = 2 gives 5 (one slot left, one buffer), t = 1 gives 4, t = 0 gives 2: 6.  Writers
  (2,2,1): at most 2 x CAP = 4 pending slots: t = 4 gives 8, t = 3 gives 8: 8.  A closing pass whose scan kernel
  is not launched rescans nothing and does not count for the rule, but it uses one of the model's k further
  passes; so a run that allows f failed launches covers the rule with k = 6 + f (writers (1,1,1)).  The runs:
  V3k and V10k (one failed launch) k = 7; V3bk (any number of failed launches) k = 7, which covers the rule's
  schedules with at most one failed launch among the further passes; V9bk (no failed launch) k = 8.

  The second counting pass of step (4) [v3: a switch kernel only, an empty late mask, no scan kernel; it
  publishes only EXIT_QUIET] is not in the model (it was not in v2 either); what it may not do -- take a
  record -- is the counters-only rule co_scan=False of every v2 run.

  Room rules 5 and 6 changed in wording only [v3: a START frame is never skipped; rule 6 holds from an
  owner's first grant on]; the enumeration (which has no START frame and no succession) is rerun unchanged
  as a check that nothing else moved.

    python3 -I -B v3_runs.py > v3-output.txt        (one process, one core; check with ps first)
"""
import os
import sys
import time

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import recmc_runs                  # noqa: E402  (unmodified)
import v2_runs                     # noqa: E402  (unmodified; builds the patched module in memory)
from v2_runs import V2MOD, RECMC_SHA, APPLIED, use, v2   # noqa: E402

K = 7          # writers (1,1,1): 6 + one failed scan launch
K5 = 8         # writers (2,2,1)

RUNS = [
    ('A1-regress-M1', 'REGRESSION: the patched module with every new switch at its default and the settings of\n'
     'recmc_runs M1; must give states=235142 transitions=573585 as in v2-output.txt and recmc-output.txt.',
     None, dict(recmc_runs.FIX, writers=(1, 1, 1)), dict(live=True), (235142, 573585)),
    ('V3k-closure-111-exit', 'V3 of v2-output.txt with up to %d further closing passes for pending slots\n'
     '(exit_extra=%d; v2: 1).  EXIT at any pass boundary, records that may not fit, one scan launch error\n'
     '(digests; v2 ran V3 in exact mode with the liveness check).' % (K, K),
     None, v2(writers=(1, 1, 1), exit=True, exit_nofit=True, scan_fail=1, exit_extra=K),
     dict(live=False, digest=True, max_states=40000000), None),
    ('V3bk-closure-111-exit-cpu', 'V3b with exit_extra=%d: every CPU choice, any number of scan launch errors\n'
     '(digests).' % K,
     None, v2(writers=(1, 1, 1), exit=True, exit_nofit=True, scan_fail='any', late0=True, exit_extra=K),
     dict(live=False, digest=True, max_states=40000000), None),
    ('V9bk-absent-consumer-then-exit', 'V9b with exit_extra=%d: no credit before the exit, then the exit with\n'
     'records that may not fit, stale hints, writers (2,2,1) (digests).' % K5,
     None, v2(writers=(2, 2, 1), grants=(0,), late0=True, exit=True, exit_nofit=True, hint='stale', exit_extra=K5),
     dict(live=False, digest=True, max_states=40000000), None),
    ('V10k-late-credit', 'V10 with exit_extra=%d: a consumer that comes and goes, stale hints, one scan launch\n'
     'error, the exit: writers (1,1,1) (digests).' % K,
     None, v2(writers=(1, 1, 1), late0=True, scan_fail=1, exit=True, exit_nofit=True, hint='stale', exit_extra=K),
     dict(live=False, digest=True, max_states=40000000), None),
]


def main(argv):
    lines = []

    def out(x=''):
        print(x)
        sys.stdout.flush()
        lines.append(x)
    names = argv[1:]
    todo = [r[0] for r in RUNS] + ['room'] if not names else names
    out('v3_runs: reruns of the C3 state model for the verification round of designs/DESIGN-v2.md')
    out('python %s; MemAvailable %d MB at start; one process, one core' % (
        sys.version.split()[0], recmc_runs.avail_mb()))
    out('recmc.py sha256 %s (read, not written); %d substitutions of v2_runs.py applied in memory' % (
        RECMC_SHA, len(APPLIED)))
    t0 = time.time()
    summary = []
    for nm in todo:
        if nm == 'room':
            ok = v2_runs.room_check(out)
            summary.append(('room', 'no rule broken' if ok else 'SEE ABOVE', ok, 0, 0.0))
            continue
        found = [r for r in RUNS if r[0] == nm]
        if not found:
            out('unknown run %s' % nm)
            return 2
        name, desc, expect, cfg, opt, must = found[0]
        if recmc_runs.avail_mb() < 1200:
            out('RUN %s SKIPPED: MemAvailable %d MB' % (name, recmc_runs.avail_mb()))
            summary.append((name, 'SKIPPED (memory)', False, 0, 0.0))
            continue
        use(V2MOD)
        res = recmc_runs.run(name, desc, expect, cfg, out, **opt)
        ok = res['ok']
        verdict = res['verdict']
        if must is not None:
            same = (res['states'], res['trans']) == must
            out('  REGRESSION %s: states=%d transitions=%d, v2-output.txt has states=%d transitions=%d: %s' % (
                name, res['states'], res['trans'], must[0], must[1], 'IDENTICAL' if same else 'DIFFERENT'))
            ok = ok and same
        cov = res['m'].cov
        n_more = sum(v for k, v in cov.items() if k.startswith('exit: one more closing pass'))
        if 'exit' in cfg and cfg.get('exit'):
            out('  NOTE %s: further closing passes for pending slots allowed up to exit_extra=%d; "one more closing '
                'pass because the word is open or a FIRST job is owed" = %d' % (name, cfg['exit_extra'], n_more))
        summary.append((name, verdict, ok, res['states'], res['secs']))
        del res
    out('')
    out('=' * 110)
    out('SUMMARY (%d s in all)' % (time.time() - t0))
    for name, verdict, ok, st, secs in summary:
        out('  %-38s %-9s states=%-9d %7.1fs  %s' % (name, 'as listed' if ok else 'DIFFERS', st, secs, verdict))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
