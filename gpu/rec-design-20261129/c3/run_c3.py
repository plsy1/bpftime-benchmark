#!/usr/bin/env python3
"""
run_c3.py -- breadth-first exploration of c3model.py, the liveness continuation, the scripted
scenarios and the named runs.  One CPU core, no GPU, no bpftime.

    python3 -I run_c3.py list
    python3 -I run_c3.py <run name> [<run name> ...]
    python3 -I run_c3.py all            # every run of the report, in order (see README.md)
"""
import hashlib
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from collections import defaultdict  # noqa: E402
from c3model import (build, Viol, ROWN, PH_IDLE, PC_W1, PC_W3, PC_W4, PC_DONE,  # noqa: E402
                     READINGS, MUTATIONS, DEFAULTS)

MAX_STATES = 5000000


def rss_mb():
    try:
        with open('/proc/self/status') as f:
            for line in f:
                if line.startswith('VmRSS:'):
                    return int(line.split()[1]) // 1024
    except Exception:
        pass
    return -1


def avail_mb():
    try:
        with open('/proc/meminfo') as f:
            for line in f:
                if line.startswith('MemAvailable:'):
                    return int(line.split()[1]) // 1024
    except Exception:
        pass
    return -1


# ---------------------------------------------------------------------------- liveness
class Live(object):
    """Invariant (6).  From every reachable pass boundary at which every writer except writer 0
    has finished (writer 0 stays wherever it is, for ever), run passes with credit granted and
    the scan kernel launched.  Every committed record must reach the queue and the word must be
    open again within K passes.  Then one probe attempt before each of P passes (a fresh attempt
    of writer 1, run to its end) gives the cycle of rows; every probe that got a slot must be
    delivered too."""

    def __init__(self, m, K=12, P=24):
        self.m = m
        self.K = K
        self.P = P
        self.checked = 0
        self.maxk = 0
        self.fail = None
        self.cycles = defaultdict(int)
        self.memo = {}
        self.parked = defaultdict(int)
        self.row = '-'

    def finish(self, s):
        m = self.m
        while s[m.PHASE] != PH_IDLE:
            mv = None
            for x in m.moves(s):
                if x[0] >= 2:
                    mv = x
                    break
            if mv[0] == 4:
                self.row = ROWN[s[m.HROW]]
            s = m.apply(s, mv)
        return s

    def fair_pass(self, s):
        return self.finish(self.m.apply(s, (1, 1, 1, 0, 1, 0)))

    def probe(self, s, tok):
        m = self.m
        base = m.WR + 6
        b = bytearray(s)
        b[base + 1] = PC_W1
        s = bytes(b)
        r0, f0, c0 = s[m.GRESV], s[m.CF], s[m.CC]
        m.TOKOVR[0] = tok
        try:
            while s[base + 1] != PC_DONE:
                s = m.apply(s, (0, 1, 0))
        finally:
            m.TOKOVR[0] = 0
        if s[m.GRESV] != r0:
            out = 'kept'
        elif s[m.CF] != f0:
            out = 'FULL'
        elif s[m.CC] != c0:
            out = 'CLOSED'
        else:
            out = 'refused-by-word'
        return s, out

    def cycle(self, cur, z):
        m = self.m
        rows = []
        outs = []
        for p in range(self.P):
            cur, out = self.probe(cur, 100 + p)
            outs.append(out)
            cur = self.fair_pass(cur)
            rows.append(self.row)
        for k in range(self.K):
            cur = self.fair_pass(cur)
        okd = cur[m.ENQ] + cur[m.DROPX] == cur[m.GRESV] - z
        per = None
        for p in range(1, 9):
            if rows[-p:] == rows[-2 * p:-p] and outs[-p:] == outs[-2 * p:-p]:
                per = p
                break
        if per is None:
            cyc = 'no period <= 8: ' + ' '.join(rows)
        else:
            cyc = ' '.join('%s/%s' % (o, r) for o, r in zip(outs[-per:], rows[-per:]))
        return okd, cyc, rows, outs

    def check(self, s):
        m = self.m
        if s[m.PHASE] != PH_IDLE or s[m.EXST] != 0:
            return
        for w in range(1, m.NW):
            if s[m.WR + 6 * w + 1] != PC_DONE:
                return
        zpc = s[m.WR + 1]
        z = 1 if PC_W3 <= zpc <= PC_W4 else 0
        self.checked += 1
        self.parked['writer 0 parked between W2 and W4' if z else (
            'writer 0 finished' if zpc == PC_DONE else 'writer 0 parked before W2')] += 1
        try:
            cur = s
            k = 0
            rows = []
            while not (cur[m.ENQ] + cur[m.DROPX] == cur[m.GRESV] - z and not (cur[m.W] & m.CLOSEDBIT)):
                if k == self.K:
                    if self.fail is None:
                        self.fail = (s, 'after %d passes with credit: ENQUEUED=%d of %d deliverable records, '
                                     'word %s, rows %s' % (k, cur[m.ENQ], cur[m.GRESV] - z, m.fw(cur[m.W]), ' '.join(rows)))
                    return
                cur = self.fair_pass(cur)
                rows.append(self.row)
                k += 1
            if k > self.maxk:
                self.maxk = k
            if m.NW < 2:
                return
            sig = (cur[m.W], bytes(cur[m.CM:m.CM + 2 * m.CAP]), cur[m.F['rs.closed']], cur[m.HOLD],
                   cur[m.F['rs.heldq']], cur[m.ST], cur[m.ST + 1], cur[m.N] - cur[m.DONE],
                   cur[m.N + 1] - cur[m.DONE + 1], z, cur[m.WR + 2], cur[m.JKIND], cur[m.JBUF],
                   cur[m.F['rs.job_pass']] == cur[m.F['rs.scan_pass']],
                   (cur[m.LAP] - cur[m.GLAP]) & 3, (cur[m.LAP + 1] - cur[m.GLAP + 1]) & 3)
            res = self.memo.get(sig)
            if res is None:
                okd, cyc, _, _ = self.cycle(cur, z)
                res = (okd, cyc)
                self.memo[sig] = res
            okd, cyc = res
            if not okd and self.fail is None:
                self.fail = (s, 'a probe record that got a slot was not delivered: ' + cyc)
            self.cycles[(z, cyc)] += 1
        except Viol as v:
            if self.fail is None:
                self.fail = (s, 'violation during the continuation: %s: %s' % (v.kind, v.msg))


# ---------------------------------------------------------------------------- exploration
def explore(m, max_states=MAX_STATES, live=None, digest=False):
    """Breadth first over all interleavings.  digest=False: the visited set holds whole states and
    a parent pointer (exact; traces available).  digest=True: it holds 128-bit BLAKE2b digests
    (no traces; a missed state needs a 128-bit collision)."""
    init = m.init()
    if digest:
        H = hashlib.blake2b
        seen = set()
        seen.add(H(init, digest_size=16).digest())
        parent = None
    else:
        parent = {init: None}
    frontier = [init]
    depth = 0
    viols = {}
    ntrans = 0
    terminal = 0
    nstates = 1
    capped = False
    moves = m.moves
    apply = m.apply
    t0 = time.time()
    while frontier:
        nxt = []
        for s in frontier:
            mvs = moves(s)
            if not mvs:
                terminal += 1
            for mv in mvs:
                ntrans += 1
                try:
                    s2 = apply(s, mv)
                except Viol as v:
                    if v.kind not in viols:
                        viols[v.kind] = dict(depth=depth + 1, state=s, mv=mv, msg=v.msg, n=1)
                    else:
                        viols[v.kind]['n'] += 1
                    continue
                if digest:
                    d = H(s2, digest_size=16).digest()
                    if d not in seen:
                        seen.add(d)
                        nxt.append(s2)
                elif s2 not in parent:
                    parent[s2] = s
                    nxt.append(s2)
            if live is not None:
                live.check(s)
        depth += 1
        nstates += len(nxt)
        frontier = nxt
        if nstates > max_states:
            capped = True
            break
    return dict(parent=parent, viols=viols, states=nstates, trans=ntrans, depth=depth,
                terminal=terminal, capped=capped, secs=time.time() - t0)


def trace(m, parent, state):
    chain = []
    s = state
    while s is not None:
        chain.append(s)
        s = parent[s]
    chain.reverse()
    lines = []
    for p, c in zip(chain, chain[1:]):
        found = None
        for mv in m.moves(p):
            try:
                if m.apply(p, mv) == c:
                    found = mv
                    break
            except Viol:
                continue
        lines.append(m.describe(found, p, c))
    return lines


def print_violation(m, res, kind, out):
    v = res['viols'][kind]
    saved = dict(m.cov)
    out('  COUNTEREXAMPLE %s  (shortest: %d steps; %d violating transitions seen in this run)' % (kind, v['depth'], v['n']))
    n = 0
    if res['parent'] is not None:
        for n, l in enumerate(trace(m, res['parent'], v['state'])):
            out('    %2d. %s' % (n + 1, l))
        n += 1
    else:
        out('    (digest mode: no trace kept)')
    out('    %2d. %s' % (n + 1, m.describe(v['mv'], v['state'], None)))
    out('        => VIOLATION %s: %s' % (kind, v['msg']))
    out('    state before the violating step:')
    for l in m.fmt(v['state']).split('\n'):
        out('      ' + l)
    m.cov.clear()
    m.cov.update(saved)


def run(name, desc, expect, cfg, out, live=False, max_states=MAX_STATES, digest=False, keep=False,
        show=None):
    """expect: None = no violation may be found; a list of kinds = each of these must be found and
    no other.  show: the kinds whose traces are printed (default: all found)."""
    m = build(**cfg)
    lv = Live(m) if live else None
    out('')
    out('=' * 110)
    out('RUN %s' % name)
    for l in desc.split('\n'):
        out('  ' + l.strip())
    diff = ['%s=%r' % (k, v) for k, v in sorted(cfg.items()) if DEFAULTS.get(k) != v]
    out('  settings that differ from the defaults: %s' % (', '.join(diff) if diff else 'none'))
    lit = [k for k in sorted(READINGS) if m.cfg[k] == READINGS[k]]
    out('  readings taken literally: %s' % (', '.join(lit) if lit else 'none (all repaired)'))
    mut = [k for k in sorted(MUTATIONS) if m.cfg[k]]
    if mut:
        out('  MUTATIONS (this run is a control): %s' % ', '.join(mut))
    out('  word = COUNT %d bits | LAP %d bits | CLOSED | BUF;  CAP=%d;  attempts per writer=%s;  payload words=%d;  '
        'passes<=%d;  steps=%s;  scan threads=%d;  hint=%s;  visited set=%s' % (
            m.cfg['COUNT_BITS'], m.cfg['LAP_BITS'], m.cfg['CAP'], m.cfg['writers'], m.cfg['PW'],
            m.cfg['max_pass'], 'full' if m.cfg['fine'] else 'reduced', m.cfg['T'], m.cfg['hint'],
            '128-bit digests' if digest else 'exact'))
    res = explore(m, max_states=max_states, live=lv, digest=digest)
    out('  states=%d  transitions=%d  depth=%d  terminal states=%d  time=%.1fs  rss=%dMB  %s' % (
        res['states'], res['trans'], res['depth'], res['terminal'], res['secs'], rss_mb(),
        'STATE CAP HIT: NOT EXHAUSTIVE' if res['capped'] else 'exhaustive within the bounds'))
    out('  coverage (transitions that executed each branch):')
    for k in sorted(m.cov):
        out('    %-92s %d' % (k, m.cov[k]))
    missing = [r for r in ROWN[1:] if ('row ' + r) not in m.cov]
    if missing:
        out('    rows of 4.3 that never fired in this run (NOT checked here): %s' % ' '.join(missing))
    if m.stats:
        out('  violations of ignored kinds, explored past (transitions): %s' % dict(m.stats))
    viols = res['viols']
    if lv is not None:
        out('  liveness (6): %d quiescent pass boundaries checked %s; most passes with credit needed to deliver '
            'every committed record and reopen: %d' % (lv.checked, dict(lv.parked), lv.maxk))
        for (z, cyc), n in sorted(lv.cycles.items(), key=lambda kv: (kv[0][0], -kv[1])):
            out('    steady cycle, one probe attempt before each pass (probe result/row), writer 0 %s: [%s]  (%d states)' % (
                'parked on a slot' if z else 'holds no slot', cyc, n))
        if lv.fail is not None:
            out('  LIVENESS FAILURE: %s' % lv.fail[1])
            if res['parent'] is not None:
                for n, l in enumerate(trace(m, res['parent'], lv.fail[0])):
                    out('    %2d. %s' % (n + 1, l))
            for l in m.fmt(lv.fail[0]).split('\n'):
                out('      ' + l)
    if not viols:
        out('  violations: none')
    else:
        out('  violation kinds found (shortest depth): %s' % ', '.join(
            '%s (%d)' % (k, viols[k]['depth']) for k in sorted(viols, key=lambda k: viols[k]['depth'])))
    for kind in sorted(viols, key=lambda k: viols[k]['depth']):
        if show is None or kind in show:
            print_violation(m, res, kind, out)
    if expect is None:
        ok = not viols and (lv is None or lv.fail is None)
        verdict = 'no violation, as expected' if ok else 'UNEXPECTED VIOLATION'
    else:
        miss = [k for k in expect if k not in viols]
        extra = [k for k in viols if k not in expect]
        ok = not miss and not extra
        verdict = 'found exactly the expected kinds' if ok else (
            'DIFFERS FROM EXPECTATION: missing %s, extra %s' % (miss, extra))
    if res['capped']:
        ok = False
        verdict += ' (STATE CAP HIT)'
    out('  RESULT %s: %s' % (name, verdict))
    res['m'] = m
    res['live'] = lv
    res['ok'] = ok
    res['verdict'] = verdict
    if not keep:
        res['parent'] = None
    return res


def stable_set(m, parent):
    """States at a pass boundary in which no writer is inside an attempt."""
    st = set()
    for s in parent:
        if s[m.PHASE] != PH_IDLE:
            continue
        for w in range(m.NW):
            pc = s[m.WR + 6 * w + 1]
            if pc != PC_W1 and pc != PC_DONE:
                break
        else:
            st.add(s)
    return st


# ---------------------------------------------------------------------------- scripted scenarios
def scripted(m, title, script, out, dump=True):
    """script: a list of moves (see c3model.moves).  Prints every step."""
    out('')
    out('-' * 110)
    out('SCENARIO %s' % title)
    s = m.init()
    n = 0
    for mv in script:
        n += 1
        try:
            s2 = m.apply(s, mv)
        except Viol as v:
            out('  %2d. %s' % (n, m.describe(mv, s, None)))
            out('      => VIOLATION %s: %s' % (v.kind, v.msg))
            return s
        out('  %2d. %s' % (n, m.describe(mv, s, s2)))
        s = s2
    if dump:
        for l in m.fmt(s).split('\n'):
            out('    ' + l)
    return s


REP = dict(open_gauge='post', o1_as_s=True, hold_reset=True, o2_late=True, co_noscan=True)
W_ATT = [(0, 0, 0)] * 4          # one whole attempt of writer 0 at full granularity, PW = 1
LAUNCH = (1, 1, 1, 0, 1, 0)      # a pass with a grant, late_ok, not final, scan kernel launched


def scenario_hand(out):
    m = build(writers=(1,), max_pass=2, **REP)
    scripted(m, 'hand trace: one writer, one attempt, one pass with credit, then an idle pass (repaired readings)',
             W_ATT + [LAUNCH, (2,), (3, 0), (3, 0), (3, 0), (3, 0), (4, 1, 0), LAUNCH, (4, 1, 0)], out)


def scenario_selfcheck(out):
    """What the CPU can know of rs.done when it consumes a pass (6.2 self-check)."""
    out('')
    out('-' * 110)
    out('SCENARIO self-check inputs (6.2, UNACCOUNTED_MAX): the value of rs.done the switch thread can put into a')
    out('  header, against the taken tags of the same pass.  Two writers, one record each, three passes with credit.')
    m = build(writers=(1, 1, 1), max_pass=3, **REP)
    s = m.init()
    F = m.F

    def w(s, wi, n=4):
        for _ in range(n):
            s = m.apply(s, (0, wi, 0))
        return s
    s = w(w(s, 0), 1)
    tags_total = 0
    for p in (1, 2, 3):
        if p == 2:
            s = w(s, 2)
        s = m.apply(s, LAUNCH)
        while s[m.PHASE] == 1:
            s = m.apply(s, (2,))
        hdr_done = (s[F['rs.done[0]']], s[F['rs.done[1]']])      # all the switch kernel can publish
        hdr_n = (s[F['rs.n[0]']], s[F['rs.n[1]']])
        row = ROWN[s[m.HROW]]
        while s[m.PHASE] == 2:
            for mv in m.moves(s):
                if mv[0] == 3:
                    s = m.apply(s, mv)
                    break
        tags = sum(s[m.STAG + i] for i in range(m.CAP))
        tags_total += tags
        dev_done = (s[F['rs.done[0]']], s[F['rs.done[1]']])
        out('  pass %d row %s: header (written by the switch kernel, before the scan) n=%s done=%s, sum of done=%d | '
            'tags taken by this pass=%d, tags copied so far=%d | rs.done after the scan=%s (on the device only)' % (
                p, row, hdr_n, hdr_done, sum(hdr_done), tags, tags_total, dev_done))
        s = m.apply(s, (4, 1, 0))
    out('  => in no pass does "the sum of done" that a header can carry equal the taken tags the CPU copied up to that')
    out('     pass: the header is one scan behind, and done[b] is zeroed at the next seal of b (line 480, 727).')


def scenario_cycle(out):
    """The close / scan / reopen cycle of 4.5 with a writer that never commits."""
    out('')
    out('-' * 110)
    out('SCENARIO cycle of 4.5: writer 0 reserves (buf0, slot0) and never commits; after that, before every pass,')
    out('  PER attempts of another writer are run to their end; every pass has credit.  Printed per pass: results of')
    out('  the attempts / row taken.  "closed share" = share of pass periods that start with the word closed.')
    for hold_reset in (False, True):
        for per in (1, 2):
            for skip in (0, 1):
                cfg = dict(REP)
                cfg.update(writers=(1, 1), max_pass=1, hold_reset=hold_reset)
                m = build(**cfg)
                lv = Live(m)
                s = m.init()
                s = m.apply(m.apply(s, (0, 0, 0)), (0, 0, 0))       # writer 0: W1, W2, then parks
                b = bytearray(s)
                b[m.WR + 6 + 1] = PC_DONE
                s = bytes(b)
                seq = []
                closed = 0
                tok = 100
                NP = 16
                for p in range(NP):
                    outs = []
                    if s[m.W] & m.CLOSEDBIT:
                        closed += 1
                    if skip == 0 or p % 2 == 0:
                        for _ in range(per):
                            s, o = lv.probe(s, tok)
                            tok += 1
                            outs.append(o)
                    s = lv.fair_pass(s)
                    seq.append('%s/%s' % ('+'.join(outs) if outs else 'none', lv.row))
                out('  hold reset at B2: %-5s | %d attempt(s) before %s pass | closed share %d/%d | %s' % (
                    hold_reset, per, 'every' if skip == 0 else 'every second', closed, NP, '  '.join(seq)))


# ---------------------------------------------------------------------------- the named runs
RUNS = []


def R(name, desc, expect, cfg, **opt):
    RUNS.append((name, desc, expect, cfg, opt))


def rep(**kw):
    d = dict(REP)
    d.update(kw)
    return d


# --- L: the text as written, then one switch flipped at a time (C3's own rule, line 1505-1507)
R('L0-literal',
  'Baseline: every reading literal, full step granularity, three writers with one attempt each, six passes,\n'
  'credit granted or not at every pass.',
  ['ID1_complete', 'CHAIN_FAULT'],
  dict(writers=(1, 1, 1), max_pass=6))
R('L1-open-gauge-repaired',
  'As L0 with OPEN taken from the word the row\'s action left (not from the peek).',
  ['CHAIN_FAULT'],
  dict(writers=(1, 1, 1), max_pass=6, open_gauge='post'))
R('L2-o1-repaired',
  'As L1 with row O1 doing "lap[it]++, it ACTIVE" as row S does.  hold is still reset only in row S.',
  None,
  dict(writers=(1, 1, 1), max_pass=6, open_gauge='post', o1_as_s=True), live=True)
R('L3-counters-only-literal',
  'As L2, with the CPU also allowed late_ok = 0 ("counters-only pass") and one scan kernel that fails to launch.',
  ['counters_only_pass_takes'],
  dict(writers=(1, 1, 1), max_pass=4, open_gauge='post', o1_as_s=True, late0=True, scan_fail=1))
R('L4-o2-late-repaired',
  'As L3 with "if late_ok" added to row O2\'s job.  Row R still re-issues a FIRST job in a counters-only pass.',
  ['counters_only_pass_takes'],
  dict(writers=(1, 1, 1), max_pass=4, open_gauge='post', o1_as_s=True, late0=True, scan_fail=1, o2_late=True))
R('L5-counters-only-repaired',
  'As L4 with the CPU launching only the switch kernel in a counters-only pass.',
  None,
  dict(writers=(1, 1, 1), max_pass=4, open_gauge='post', o1_as_s=True, late0=True, scan_fail=1, o2_late=True,
       co_noscan=True))

# --- M: all readings repaired; the invariants (1)-(6)
R('M1-full-111-p6',
  'Main run, full step granularity: writers (1,1,1), six passes, credit granted or not.',
  None, rep(writers=(1, 1, 1), max_pass=6), live=True, keep=True)
R('M1r-reduced-111-p6',
  'The same bounds in the reduced mode with one strided scan thread (cross-check of the reduction).',
  None, rep(writers=(1, 1, 1), max_pass=6, fine=False, T=1), live=True, keep=True)
R('M2-full-111-p4-cpu',
  'Full granularity, writers (1,1,1), four passes, every CPU choice: grant or not, late_ok = 0, one scan kernel\n'
  'that fails to launch (row R).',
  None, rep(writers=(1, 1, 1), max_pass=4, late0=True, scan_fail=1), live=True)
R('M3-full-111-exit',
  'Full granularity, writers (1,1,1), three passes, then or earlier the exit sequence (row X, closing passes,\n'
  'counting pass), staged records that may not fit the queue, one scan kernel that fails to launch.',
  None, rep(writers=(1, 1, 1), max_pass=3, exit=True, exit_nofit=True, scan_fail=1, grants=(1,)), live=True)
R('M4-full-121-p4',
  'Full granularity, writers (1,2,1), four passes, credit granted or not.',
  None, rep(writers=(1, 2, 1), max_pass=4), live=True)
R('M5-full-122-p3',
  'Full granularity at the largest bounds run: writers (1,2,2), three passes, credit granted or not.\n'
  'The A9 ghost is off here (it is on in M1-M4).',
  None, rep(writers=(1, 2, 2), max_pass=3, a9=False), live=True, digest=True, max_states=14000000)
R('M6-full-pw2',
  'Full granularity with two payload words stored and copied in separate steps: writers (1,1,1), four passes.',
  None, rep(writers=(1, 1, 1), max_pass=4, PW=2), live=True)
R('M7-full-stale-hint',
  'Full granularity with a W1 that may be stale (it may say "go" on a full or closed word): writers (1,2,1),\n'
  'three passes.  COUNT cannot wrap here (at most 4 adds between two reader writes).',
  None, rep(writers=(1, 2, 1), max_pass=3, hint='stale'), live=True)
R('M8-reduced-122-p6',
  'Reduced mode: writers (1,2,2), six passes, credit granted or not, one scan kernel that fails to launch.',
  None, rep(writers=(1, 2, 2), max_pass=6, fine=False, T=1, scan_fail=1, a9=False), live=True, digest=True,
  max_states=14000000)
R('M9-reduced-122-exit',
  'Reduced mode: writers (1,2,2), four passes then or earlier the exit sequence, staged records that may not fit.',
  None, rep(writers=(1, 2, 2), max_pass=4, fine=False, T=1, exit=True, exit_nofit=True, grants=(1,), a9=False),
  live=True, digest=True, max_states=14000000)
R('M10-reduced-r-any',
  'Reduced mode with row R firing for any job kind (step 1 of 4.3) instead of FIRST only (the table).',
  None, rep(writers=(1, 1, 1), max_pass=5, fine=False, T=1, scan_fail=2, late0=True, r_any=True), live=True)

# --- W: COUNT wrap (invariant 7)
R('W1-wrap-count2',
  'COUNT narrowed to 2 bits (a wrap needs 4 adds between two reader writes), fresh W1 hints, writers (2,2,1),\n'
  'two passes.  Reduced mode.',
  ['dup_slot'],
  rep(writers=(2, 2, 1), max_pass=2, COUNT_BITS=2, fine=False, T=1))
R('W2-wrap-count2-past',
  'As W1 at full granularity with two payload words, exploring past the duplicate reservation and past the\n'
  'device-level conservation checks: what do the run-time checks of the design see?',
  ['bad_record_delivered', 'duplicate_delivery', 'early_offer', 'stale_store', 'torn_record', 'foreign_record',
   'double_take', 'ID1_complete', 'ID3', 'A9_cover', 'TAKE_FAULT', 'CHAIN_FAULT', 'dirty_offer',
   'dead_payload_read', 'staging_overwritten', 'in_flight_bound'],
  rep(writers=(2, 2, 1), max_pass=3, COUNT_BITS=2, PW=2, normalize=False, grants=(1,),
      ignore=('dup_slot', 'D1', 'D2', 'D3')),
  show=('bad_record_delivered', 'duplicate_delivery', 'TAKE_FAULT', 'CHAIN_FAULT', 'ID1_complete'))
R('W3-nowrap-count3-fresh',
  'COUNT 3 bits, fresh hints, writers (3,3,3) in the reduced mode, two passes: can three writers reach 8 adds\n'
  'between two reader writes?',
  None,
  rep(writers=(3, 3, 3), max_pass=2, fine=False, T=1, a9=False), digest=True, max_states=14000000)
R('W4-wrap-count3-stale',
  'COUNT 3 bits, W1 may be stale, writers (3,3,3), no pass at all (the reader is absent): 9 attempts.',
  ['dup_slot'],
  rep(writers=(3, 3, 3), max_pass=0, hint='stale', fine=False, T=1))

# --- P: LAP repeat (invariant 7)
R('P1-lap-repeat-switch',
  'LAP 2 bits.  One writer with 10 attempts, 10 passes with credit: buffers alternate, buffer 0 reaches true\n'
  'lap 4 (LAP bits 0 again) and beyond.  Full granularity.',
  None, rep(writers=(10,), max_pass=10, grants=(1,)))
R('P2-lap-repeat-reopen',
  'LAP 2 bits.  Writer 0 parks on a slot of buffer 0; writer 1 makes 8 attempts; 14 passes with credit: buffer 1\n'
  'is closed, scanned and reopened until its true lap passes 5 (LAP bits 1 again).  Reduced mode.',
  None, rep(writers=(1, 8), max_pass=14, grants=(1,), fine=False, T=1), live=True)
R('P3-no-lap-bits',
  'As M1 (full granularity, (1,1,1), six passes) with LAP narrowed to 0 bits: is any invariant resting on the\n'
  'lap bits under sequential consistency?',
  None, rep(writers=(1, 1, 1), max_pass=6, LAP_BITS=0), live=True)

# --- C: controls that must fail, and mutations that show what C3 cannot see
R('C1-no-quiet-test',
  'CONTROL (C6, line 1550): RETIRED -> FREE without the done == n test.',
  ['early_offer'],
  rep(writers=(1, 1, 1), max_pass=4, mut_noquiet=True, ignore=('D3',)))
R('C2-no-quiet-test-past',
  'The same control, exploring past the early offer with two payload words and LAP 2 bits: which of the\n'
  'design\'s own run-time checks notice, and is a bad record delivered while they are all 0?',
  ['stale_store', 'dup_slot', 'dirty_offer', 'CHAIN_FAULT', 'torn_record', 'foreign_record', 'bad_record_delivered',
   'ID3', 'ID1_complete', 'A9_cover', 'double_take', 'duplicate_delivery', 'TAKE_FAULT', 'dead_payload_read',
   'in_flight_bound', 'staging_overwritten'],
  rep(writers=(1, 2, 1), max_pass=4, PW=2, mut_noquiet=True, normalize=False, grants=(1,),
      ignore=('early_offer', 'D1', 'D2', 'D3')),
  show=('bad_record_delivered', 'CHAIN_FAULT', 'stale_store'))
R('C3-commit-before-payload',
  'CONTROL: W4 before W3 (two payload words).',
  ['torn_record', 'foreign_record'],
  rep(writers=(1, 1), max_pass=2, PW=2, mut_commit_first=True, normalize=False, grants=(1,)))
R('C4-no-in-flight-rule',
  'CONTROL (4.2 P0): the CPU may drop an unconsumed pass and launch the next one, as today\'s delivery does.',
  ['taken_record_lost'],
  rep(writers=(1, 1), max_pass=3, mut_no_inflight=True, grants=(1,)))
R('C5-seal-not-atomic',
  'CONTROL: the seal is a load followed by a store instead of one exchange.',
  ['D1', 'D2'],
  rep(writers=(1, 1, 1), max_pass=2, mut_plain_seal=True, grants=(1,)))
R('C6-plain-store-take',
  'MUTATION, not expected to fail: the take is an unconditional store of 0 instead of the compare-and-swap.\n'
  'Same bounds as M1.  If this is clean, C3 cannot tell the compare-and-swap take from a plain store.',
  None, rep(writers=(1, 1, 1), max_pass=6, mut_plain_take=True), live=True)
R('C7-no-lap-compare',
  'MUTATION, not expected to fail: the scan accepts a committed word whatever its LAP field.  Same bounds as M1.',
  None, rep(writers=(1, 1, 1), max_pass=6, mut_nolapcmp=True), live=True)


def main(argv):
    lines = []

    def out(x=''):
        print(x)
        sys.stdout.flush()
        lines.append(x)
    names = argv[1:]
    if not names or names == ['list']:
        for name, desc, expect, cfg, opt in RUNS:
            print('%-28s %s' % (name, desc.split('\n')[0]))
        print('%-28s %s' % ('scenarios', 'the scripted scenarios (hand trace, self-check inputs, the cycle of 4.5)'))
        print('%-28s %s' % ('xcheck', 'full against reduced granularity: equality of the stable states (after M1, M1r)'))
        return 0
    todo = names
    if names == ['all']:
        todo = ['scenarios'] + [r[0] for r in RUNS] + ['xcheck']
    out('c3: exhaustive exploration of the control-word state machine of designs/SYNTHESIS.md')
    out('python %s; MemAvailable %d MB at start; one process, one core' % (sys.version.split()[0], avail_mb()))
    t0 = time.time()
    summary = []
    kept = {}
    for nm in todo:
        if nm == 'scenarios':
            scenario_hand(out)
            scenario_selfcheck(out)
            scenario_cycle(out)
            continue
        if nm == 'xcheck':
            out('')
            out('=' * 110)
            out('XCHECK full against reduced granularity')
            if 'M1-full-111-p6' in kept and 'M1r-reduced-111-p6' in kept:
                a = kept['M1-full-111-p6']
                b = kept['M1r-reduced-111-p6']
                sa = stable_set(a['m'], a['parent'])
                sb = stable_set(b['m'], b['parent'])
                same = sa == sb
                out('  states at a pass boundary with no writer inside an attempt: full %d, reduced %d, identical sets: %s' % (
                    len(sa), len(sb), same))
                summary.append(('xcheck', 'identical' if same else 'DIFFERENT', same, 0, 0))
            else:
                out('  needs M1-full-111-p6 and M1r-reduced-111-p6 in the same invocation')
            continue
        found = [r for r in RUNS if r[0] == nm]
        if not found:
            out('unknown run %s' % nm)
            return 2
        name, desc, expect, cfg, opt = found[0]
        if avail_mb() < 1200:
            out('RUN %s SKIPPED: MemAvailable %d MB' % (name, avail_mb()))
            summary.append((name, 'SKIPPED (memory)', False, 0, 0))
            continue
        res = run(name, desc, expect, cfg, out, **opt)
        summary.append((name, res['verdict'], res['ok'], res['states'], res['secs']))
        if opt.get('keep'):
            kept[name] = res
    out('')
    out('=' * 110)
    out('SUMMARY (%d s in all)' % (time.time() - t0))
    for name, verdict, ok, st, secs in summary:
        out('  %-28s %-4s states=%-9d %6.1fs  %s' % (name, 'ok' if ok else 'FAIL', st, secs, verdict))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
