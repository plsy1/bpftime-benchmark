#!/usr/bin/env python3
"""
recmc_runs.py -- breadth-first exploration of recmc.py, the liveness continuation (invariant 6),
scripted scenarios and the named runs.  One process, one core, no GPU, no bpftime.

    python3 -I -B recmc_runs.py list
    python3 -I -B recmc_runs.py <run> [<run> ...]
    python3 -I -B recmc_runs.py all
"""
import hashlib
import os
import sys
import time
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from recmc import (build, Viol, KINDS, READINGS, MUTATIONS, DEFAULTS, ROW_NAME, IDLE, SWACT,  # noqa: E402
                   W_W1, W_W3, W_W4, W_DONE, WSZ, PROBE_TOKEN)

MAX_STATES = 6000000


def rss_mb():
    # peak resident set of this process so far (it only grows over the runs of one invocation)
    try:
        import resource
        return resource.getrusage(resource.RUSAGE_SELF).ru_maxrss // 1024
    except Exception:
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


# ------------------------------------------------------------------------------------ search
def explore(m, max_states=MAX_STATES, visit=None, digest=False):
    """Breadth first over all interleavings.  Exact mode keeps every state and a parent pointer
    (traces are shortest).  Digest mode keeps 96-bit BLAKE2b digests (no traces)."""
    init = m.init()
    if digest:
        H = hashlib.blake2b
        seen = {H(init, digest_size=12).digest()}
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
                    e = viols.get(v.kind)
                    if e is None:
                        viols[v.kind] = dict(depth=depth + 1, state=s, mv=mv, msg=v.msg, n=1)
                    else:
                        e['n'] += 1
                    continue
                if digest:
                    d = H(s2, digest_size=12).digest()
                    if d not in seen:
                        seen.add(d)
                        nxt.append(s2)
                elif s2 not in parent:
                    parent[s2] = s
                    nxt.append(s2)
            if visit is not None:
                visit(s)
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
    saved = (dict(m.cov), dict(m.past))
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
    m.cov.clear(); m.cov.update(saved[0])
    m.past.clear(); m.past.update(saved[1])
    return lines


# ------------------------------------------------------------------------------------ liveness
class Live(object):
    """Invariant (6).  At every reachable pass boundary at which every writer except writer 0 has
    finished (writer 0 stays where it is for ever: before W2, between W2 and W4, or done), run
    passes with credit, late_ok and a launched scan kernel.  Within K passes every record that
    was committed must be in the queue and the word must be open again.  Then one fresh attempt
    of writer 1 before each of P further passes gives the steady cycle (attempt result / row);
    every probe that got a slot must be delivered as well."""

    def __init__(self, m, K=12, P=24):
        self.m = m
        self.K = K
        self.P = P
        self.checked = 0
        self.maxk = 0
        self.fail = None
        self.cycles = defaultdict(int)
        self.memo = {}
        self.where = defaultdict(int)
        self.row = '-'

    def fair_pass(self, s):
        m = self.m
        s = m.apply(s, (1, 1, 1, 0, 1, 0))
        self.row = ROW_NAME[s[m.HROW]]
        while s[m.PH] != IDLE:
            mv = None
            for x in m.moves(s):
                if x[0] >= 2:
                    mv = x
                    break
            s = m.apply(s, mv)
        return s

    def probe(self, s, w=1):
        m = self.m
        o = m.WR + WSZ * w
        b = bytearray(s)
        b[o] = m.ATT[w] - 1
        b[o + 1] = W_W1
        s = bytes(b)
        r0, f0, c0 = s[m.GRESV], s[m.CF], s[m.CC]
        m.TOKOVR[0] = PROBE_TOKEN
        try:
            while s[o + 1] != W_DONE:
                s = m.apply(s, (0, w, 0))
        finally:
            m.TOKOVR[0] = 0
        if s[m.GRESV] != r0:
            return s, 'kept'
        if s[m.CF] != f0:
            return s, 'FULL'
        if s[m.CC] != c0:
            return s, 'CLOSED'
        return s, 'refused-by-word'

    def cycle(self, cur, z):
        m = self.m
        rows = []
        outs = []
        for p in range(self.P):
            cur, out = self.probe(cur)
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
            cyc = 'no period <= 8: ' + ' '.join('%s/%s' % (o, r) for o, r in zip(outs, rows))
        else:
            cyc = ' '.join('%s/%s' % (o, r) for o, r in zip(outs[-per:], rows[-per:]))
        return okd, cyc

    def visit(self, s):
        m = self.m
        if s[m.PH] != IDLE or s[m.EXST] != 0:
            return
        for w in range(1, m.NW):
            if s[m.WR + WSZ * w + 1] != W_DONE:
                return
        zpc = s[m.WR + 1]
        z = 1 if W_W3 <= zpc <= W_W4 else 0
        self.checked += 1
        self.where['writer 0 stopped between W2 and W4' if z else (
            'writer 0 finished' if zpc == W_DONE else 'writer 0 stopped before W2')] += 1
        saved = (dict(m.cov), dict(m.past), dict(m.gauge))
        try:
            cur = s
            k = 0
            rows = []
            while not (cur[m.ENQ] + cur[m.DROPX] == cur[m.GRESV] - z and not (cur[m.W] & m.CLB)):
                if k == self.K:
                    if self.fail is None:
                        self.fail = (s, 'after %d passes with credit: ENQUEUED=%d of %d deliverable records, word %s, '
                                     'rows %s' % (k, cur[m.ENQ], cur[m.GRESV] - z, m.fw(cur[m.W]), ' '.join(rows)))
                    return
                cur = self.fair_pass(cur)
                rows.append(self.row)
                k += 1
            if k > self.maxk:
                self.maxk = k
            if m.NW < 2:
                return
            res = self.memo.get(cur)
            if res is None:
                res = self.cycle(cur, z)
                self.memo[cur] = res
            okd, cyc = res
            if not okd and self.fail is None:
                self.fail = (s, 'a probe record that got a slot was not delivered: ' + cyc)
            self.cycles[(z, cyc)] += 1
        except Viol as v:
            if self.fail is None:
                self.fail = (s, 'violation during the continuation: %s: %s' % (v.kind, v.msg))
        finally:
            m.cov.clear(); m.cov.update(saved[0])
            m.past.clear(); m.past.update(saved[1])
            m.gauge.clear(); m.gauge.update(saved[2])


# ------------------------------------------------------------------------------------ one run
def print_violation(m, res, kind, out):
    v = res['viols'][kind]
    inv, rule = KINDS.get(kind, ('?', '?'))
    out('  COUNTEREXAMPLE %s  [invariant %s; rule: %s]' % (kind, inv, rule))
    out('    shortest trace: %d steps; %d violating transitions in this run' % (v['depth'], v['n']))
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


def run(name, desc, expect, cfg, out, live=False, max_states=MAX_STATES, digest=False, keep=False,
        show=None, liveK=12):
    """expect: None = no violation may be found; a list = exactly these kinds must be found.
    show: the kinds whose traces are printed (default: all found)."""
    m = build(**cfg)
    lv = Live(m, K=liveK) if live else None
    out('')
    out('=' * 110)
    out('RUN %s' % name)
    for l in desc.split('\n'):
        out('  ' + l.strip())
    diff = ['%s=%r' % (k, v) for k, v in sorted(cfg.items()) if DEFAULTS.get(k) != v]
    out('  settings that differ from the defaults: %s' % (', '.join(diff) if diff else 'none'))
    rd = ['%s=%r' % (k, m.cfg[k]) for k in sorted(READINGS) if m.cfg[k] != READINGS[k]]
    out('  readings that differ from the printed text: %s' % (', '.join(rd) if rd else 'none (the text as printed)'))
    mut = [k for k in sorted(MUTATIONS) if m.cfg[k]]
    if mut:
        out('  MUTATIONS (this run is a control): %s' % ', '.join(mut))
    c = m.cfg
    out('  word = COUNT %d bits | LAP %d bits | CLOSED | BUF;  CAP=%d;  attempts per writer=%s;  payload words=%d;  '
        'passes: %s;  hint=%s;  visited set=%s' % (
            c['COUNT_BITS'], c['LAP_BITS'], c['CAP'], c['writers'], c['PW'],
            'any number (closure)' if c['max_pass'] is None else '<= %d' % c['max_pass'], c['hint'],
            '96-bit digests' if digest else 'exact'))
    res = explore(m, max_states=max_states, visit=lv.visit if lv else None, digest=digest)
    out('  states=%d  transitions=%d  depth=%d  terminal states=%d  time=%.1fs  peak rss so far=%dMB  %s' % (
        res['states'], res['trans'], res['depth'], res['terminal'], res['secs'], rss_mb(),
        'STATE CAP HIT: NOT EXHAUSTIVE' if res['capped'] else 'exhaustive within the bounds'))
    out('  largest COUNT any add produced: %d (field holds 0..%d, CAP=%d)' % (
        m.gauge['max COUNT'], (1 << c['COUNT_BITS']) - 1, c['CAP']))
    out('  coverage (transitions that executed each branch):')
    for k in sorted(m.cov):
        out('    %-88s %d' % (k, m.cov[k]))
    missing = [r for r in ROW_NAME[1:] if ('row ' + r) not in m.cov]
    if missing:
        out('    rows of 4.3 that never fired in this run (not checked by it): %s' % ' '.join(missing))
    if m.past:
        out('  violations of kinds explored past (transitions): %s' % dict(m.past))
    viols = res['viols']
    if lv is not None:
        out('  liveness (6): %d pass boundaries with all writers but writer 0 finished %s; most passes with '
            'credit needed to deliver every committed record and have the word open: %d' % (
                lv.checked, dict(lv.where), lv.maxk))
        for (z, cyc), n in sorted(lv.cycles.items(), key=lambda kv: (kv[0][0], -kv[1])):
            out('    steady cycle with one attempt before each pass (attempt result/row), writer 0 %s: [%s]  (%d states)' % (
                'holding a slot for ever' if z else 'holding no slot', cyc, n))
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
    found = set(viols)
    if lv is not None and lv.fail is not None:
        found.add('LIVENESS')
    if expect is None:
        ok = not found
        verdict = 'no violation' if ok else 'VIOLATION'
    else:
        miss = [k for k in expect if k not in found]
        extra = [k for k in found if k not in expect]
        ok = not miss and not extra
        verdict = 'found the listed kinds: %s' % ', '.join(expect) if ok else (
            'DIFFERS FROM THE LISTED KINDS: missing %s, extra %s' % (miss, extra))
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


# ------------------------------------------------------------------------------------ scripted scenarios
def scripted(m, title, script, out, dump=True):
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


FIX = dict(o1='as_s', open_gauge='post', o2_late=True, co_scan=False)     # the repaired readings
PASS = (1, 1, 1, 0, 1, 0)       # a pass with a grant, late_ok, not final, scan kernel launched
NOGRANT = (1, 0, 1, 0, 1, 0)


def drive(m, s, mv):
    """apply mv, then run the reader to the next pass boundary"""
    s = m.apply(s, mv)
    row = ROW_NAME[s[m.HROW]]
    while s[m.PH] != IDLE:
        nx = None
        for x in m.moves(s):
            if x[0] >= 2:
                nx = x
                break
        s = m.apply(s, nx)
    return s, row


def attempt(m, s, w):
    o = m.WR + WSZ * w
    a = s[o]
    while s[o] == a and s[o + 1] != W_DONE:
        s = m.apply(s, (0, w, 0))
    return s


def scenario_hand(out):
    m = build(writers=(1,), **FIX)
    scripted(m, 'hand trace: one writer, one record, one pass with credit, one idle pass (repaired readings)',
             [(0, 0, 0)] * 4 + [PASS, (2,), (3, 0), (3, 0), (3, 0), (3, 0), (4, 1, 0), PASS, (4, 1, 0)], out)


def scenario_o1(out):
    """Row O1 as printed: one stalled writer, then the close / reopen cycle."""
    out('')
    out('-' * 110)
    out('SCENARIO row O1 as printed (line 485): writer 0 reserves (buf0, slot0) and never commits; one further')
    out('  attempt of writer 1 before every pass; every pass has credit.  Printed per pass: attempt result / row.')
    for o1 in ('literal', 'as_s'):
        cfg = dict(FIX)
        cfg.update(writers=(1, 1), o1=o1, past=('CHAIN_FAULT',))
        m = build(**cfg)
        lv = Live(m)
        s = m.init()
        s = m.apply(m.apply(s, (0, 0, 0)), (0, 0, 0))       # writer 0: W1, W2; it never moves again
        seq = []
        for p in range(12):
            s, o = lv.probe(s)
            s, row = drive(m, s, PASS)
            seq.append('%s/%s' % (o, row))
        out('  o1=%-7s | %s' % (o1, '  '.join(seq)))
        out('             end: word %s, buf0 %s n=%d done=%d, buf1 %s n=%d done=%d, CHAIN_FAULT=%d, ENQUEUED=%d of %d '
            'committed records' % (m.fw(s[m.W]), ('FREE', 'ACTIVE', 'RETIRED')[s[m.ST]], s[m.N], s[m.DONE],
                                   ('FREE', 'ACTIVE', 'RETIRED')[s[m.ST + 1]], s[m.N + 1], s[m.DONE + 1],
                                   s[m.FCHAIN], s[m.ENQ], s[m.GRESV] - 1))


def scenario_cycle(out):
    """The close / scan / reopen cycle of 4.5 with a writer that never commits."""
    out('')
    out('-' * 110)
    out('SCENARIO cycle of 4.5 (line 539-544): writer 0 holds (buf0, slot0) for ever; PER attempts of writer 1 are')
    out('  run to their end before every pass (or every second pass); every pass has credit.  "closed" = share of')
    out('  the last 12 pass periods that begin with the word closed.  Row O1 repaired in all lines.')
    for hold_reset in ('S', 'B2', 'O1'):
        for per in (1, 2):
            for skip in (0, 1):
                cfg = dict(FIX)
                cfg.update(writers=(1, 1), hold_reset=hold_reset)
                m = build(**cfg)
                lv = Live(m)
                s = m.init()
                s = m.apply(m.apply(s, (0, 0, 0)), (0, 0, 0))
                seq = []
                closed = []
                NPASS = 20
                for p in range(NPASS):
                    outs = []
                    closed.append(1 if s[m.W] & m.CLB else 0)
                    if skip == 0 or p % 2 == 0:
                        for _ in range(per):
                            s, o = lv.probe(s)
                            outs.append(o)
                    s, row = drive(m, s, PASS)
                    seq.append('%s/%s' % ('+'.join(outs) if outs else 'none', row))
                out('  hold reset in %-2s | %d attempt(s) before %-12s pass | closed %2d/12 | %s' % (
                    hold_reset, per, 'every' if skip == 0 else 'every second', sum(closed[-12:]),
                    '  '.join(seq[:12])))


def scenario_two_stuck(out):
    """4.5 line 545-547: a second lane that never commits, in the other buffer."""
    out('')
    out('-' * 110)
    out('SCENARIO two lanes that never commit (4.5 line 545-547): writer 0 holds (buf0, slot0), then writer 1 holds')
    out('  (buf1, slot0); attempts of writer 2 before every pass; every pass has credit.')
    m = build(writers=(1, 1, 1), **FIX)
    lv = Live(m)
    s = m.init()
    s = m.apply(m.apply(s, (0, 0, 0)), (0, 0, 0))           # writer 0: W1, W2 on buf0
    s, row = drive(m, s, PASS)                              # row S: buf0 sealed, buf1 open
    seq = ['-/%s' % row]
    s = m.apply(m.apply(s, (0, 1, 0)), (0, 1, 0))           # writer 1: W1, W2 on buf1
    for p in range(8):
        s, o = lv.probe(s, 2)
        s, row = drive(m, s, PASS)
        seq.append('%s/%s' % (o, row))
    out('  %s' % '  '.join(seq))
    out('  end: word %s, ctr CLOSED=%d, closed_cur=%d, buf0 n=%d done=%d, buf1 n=%d done=%d, ENQUEUED=%d' % (
        m.fw(s[m.W]), s[m.CC], s[m.CLC], s[m.N], s[m.DONE], s[m.N + 1], s[m.DONE + 1], s[m.ENQ]))


def scenario_selfcheck(out):
    """6.2 self-check: what a pass's header can carry of rs.done, against the tags of the same pass."""
    out('')
    out('-' * 110)
    out('SCENARIO self-check inputs (6.2 line 788-790, UNACCOUNTED_MAX): "the sum of done on the device" as the')
    out('  switch thread can publish it in a pass\'s header, against "the number of taken tags it copied".')
    out('  Three writers, one record each; three passes with credit; no stall, no fault, every pass complete.')
    m = build(writers=(1, 1, 1), **FIX)
    s = m.init()
    s = attempt(m, attempt(m, s, 0), 1)
    copied = 0
    for p in (1, 2, 3):
        if p == 2:
            s = attempt(m, s, 2)
        s = m.apply(s, PASS)
        row = ROW_NAME[s[m.HROW]]
        while s[m.PH] == SWACT:
            s = m.apply(s, (2,))
        hdr_n = (s[m.N], s[m.N + 1])
        hdr_done = (s[m.DONE], s[m.DONE + 1])           # everything the switch kernel can publish
        while s[m.PH] == 2:
            s = m.apply(s, [x for x in m.moves(s) if x[0] == 3][0])
        tags = sum(s[m.TAG + i] for i in range(m.CAP))
        copied += tags
        dev = (s[m.DONE], s[m.DONE + 1])
        s = m.apply(s, (4, 1, 0))
        out('  pass %d row %s: header (written before the scan) n=%s done=%s, sum of done=%d | tags taken by this pass=%d, '
            'tags copied so far=%d | rs.done after the scan=%s (device only)  => difference %d' % (
                p, row, hdr_n, hdr_done, sum(hdr_done), tags, copied, dev, copied - sum(hdr_done)))
    out('  rs.done[b] is zeroed at every seal of b (line 480) and the header is written by the switch kernel, before')
    out('  the scan of the same pass (line 492-493): no header carries a "sum of done" equal to the tags copied.')


def scenario_wrap_reader(out):
    """COUNT wrap with the reader running: what CLAMP does and does not bound."""
    m = build(writers=(4, 3, 3), hint='stale', grants=(0,), past=('count_wrap', 'D1', 'D2', 'dup_slot'), **FIX)
    S1 = (0, 0, 1)
    scripted(m, 'COUNT wrap with the reader present and the consumer absent (3-bit COUNT, stale hints): rows H with '
             'CLAMP between the adds',
             [(0, 0, 0), (0, 0, 0), (0, 0, 0), (0, 0, 0),              # w0: slot 0, committed
              (0, 1, 0), (0, 1, 0), (0, 1, 0), (0, 1, 0),              # w1: slot 1, committed  (COUNT = 2 = CAP)
              (0, 2, 1), (0, 2, 0),                                    # w2: stale go, overshoot (COUNT = 3)
              NOGRANT, (2,), (4, 1, 0),                                # row H, CLAMP succeeds (COUNT = 2)
              S1, (0, 0, 0), (0, 2, 1), (0, 2, 0), (0, 1, 1),          # two more stale adds (COUNT 4), w1 at W2
              NOGRANT, (0, 1, 0), (2,), (4, 1, 0),                     # row H; an add lands after the peek: CLAMP fails
              S1, (0, 0, 0), (0, 2, 1), (0, 2, 0), (0, 1, 1), (0, 1, 0),   # COUNT 5 -> 6 -> 7 -> 0 (wrap)
              S1, (0, 0, 0), S1, (0, 0, 0)], out)                      # COUNT 0: the next add is given slot 0 again


# ------------------------------------------------------------------------------------ the named runs
RUNS = []


def R(name, desc, expect, cfg, **opt):
    RUNS.append((name, desc, expect, cfg, opt))


def all_but(*keep):
    return tuple(k for k in sorted(KINDS) if k not in keep)


def fix(**kw):
    d = dict(FIX)
    d.update(kw)
    return d


# ---- T: the text as printed, then one reading repaired at a time (C3's rule, line 1505-1507)
R('T0a-text-as-printed',
  'The table and 6.2 exactly as printed.  Writers (1,1,1), any number of passes, credit granted or not.\n'
  'The search stops at each violating transition.',
  ['ATT_overstated', 'ID1_complete'],
  dict(writers=(1, 1, 1)))
R('T0b-text-as-printed-past-accounting',
  'As T0a, exploring past the two accounting kinds, so that the rest of the printed table is reached.',
  ['CHAIN_FAULT', 'LIVENESS'],
  dict(writers=(1, 1, 1), past=('ATT_overstated', 'ID1_complete')), live=True)
R('T0c-text-as-printed-past-chain-fault',
  'As T0b, exploring past CHAIN_FAULT as well: what follows the first fault?',
  ['LIVENESS'],
  dict(writers=(1, 1, 1), past=('ATT_overstated', 'ID1_complete', 'CHAIN_FAULT')), live=True)
R('T1-open-gauge-repaired',
  'As T0, with OPEN published as the COUNT the row\'s action left in the open word (not the peek).',
  ['CHAIN_FAULT', 'LIVENESS'],
  dict(writers=(1, 1, 1), open_gauge='post'), live=True)
R('T2-row-O1-repaired',
  'As T1, with row O1 doing "lap[it]++, it ACTIVE" as row S does.',
  None,
  dict(writers=(1, 1, 1), open_gauge='post', o1='as_s'), live=True)
R('T3-counters-only-as-printed',
  'As T2, with the counters-only pass of P1 (no grant, late_ok = 0) and a scan kernel that may fail to launch.',
  ['co_take'],
  dict(writers=(1, 1, 1), open_gauge='post', o1='as_s', late0=True, scan_fail=1))
R('T3b-counters-only-row-O2',
  'As T3 without scan launch errors: the remaining way into a taking counters-only pass is row O2.',
  ['co_take'],
  dict(writers=(1, 1, 1), open_gauge='post', o1='as_s', late0=True))
R('T4-row-O2-late-ok',
  'As T3, with "if late_ok" added to row O2\'s job.  Row R still re-issues its FIRST job in a counters-only pass.',
  ['co_take'],
  dict(writers=(1, 1, 1), open_gauge='post', o1='as_s', late0=True, scan_fail=1, o2_late=True))
R('T5-counters-only-repaired',
  'As T4, with a counters-only pass launching the switch kernel only.',
  None,
  dict(writers=(1, 1, 1), open_gauge='post', o1='as_s', late0=True, scan_fail=1, o2_late=True, co_scan=False))
R('T6-row-R-not-refreshed',
  'Repaired readings, but row R leaves job_pass untouched ("the same job again" read literally): one scan\n'
  'kernel that fails to launch.',
  ['LIVENESS'],
  fix(writers=(1, 1, 1), scan_fail=1, r_refresh=False), live=True)

# ---- M: repaired readings; invariants (1)-(6)
R('M1-closure-111',
  'Main run: writers (1,1,1), any number of passes, credit granted or not.',
  None, fix(writers=(1, 1, 1)), live=True, keep=True)
R('M2-closure-111-cpu',
  'Writers (1,1,1), any number of passes, every CPU choice: grant or not, the counters-only pass, any number\n'
  'of scan kernels that fail to launch (row R).',
  None, fix(writers=(1, 1, 1), late0=True, scan_fail='any'), live=True)
R('M3-closure-111-exit',
  'Writers (1,1,1), any number of passes, the exit sequence at any pass boundary (row X, closing passes, the\n'
  'counting pass), staged records that may not fit the queue, one scan kernel that fails to launch.',
  None, fix(writers=(1, 1, 1), exit=True, exit_nofit=True, scan_fail=1), live=True)
R('M4-closure-121',
  'Writers (1,2,1), any number of passes, credit granted or not.',
  None, fix(writers=(1, 2, 1)), live=True)
R('M5-closure-pw2',
  'Two payload words stored and copied in separate steps: writers (1,1,1), any number of passes.',
  None, fix(writers=(1, 1, 1), PW=2), live=True)
R('M6-closure-stale-hint',
  'W1 may be stale (it may say "go" on a full or closed word): writers (1,1,1), any number of passes.\n'
  'COUNT cannot wrap here (3 attempts).',
  None, fix(writers=(1, 1, 1), hint='stale'), live=True)
R('M7-closure-r-any',
  'Row R for any job kind (step 1 of 4.3) instead of FIRST only (the table): any number of scan launch errors.',
  None, fix(writers=(1, 1, 1), scan_fail='any', r_kind='any'), live=True)
R('M8-closure-122',
  'The largest bounds run: writers (1,2,2), any number of passes, credit granted or not.',
  None, fix(writers=(1, 2, 2)), live=True, digest=True, max_states=34000000)
R('M9-absent-consumer',
  'No credit ever (a full queue, or no consumer): writers (2,2,1), any number of passes.',
  None, fix(writers=(2, 2, 1), grants=(0,)), live=False)

R('M10-hold-reset-at-O1',
  'As M1 with `hold` also reset in row O1 (the reading under which 4.5\'s "one pass period out of every two to\n'
  'four" can hold): invariants and the steady cycle.',
  None, fix(writers=(1, 1, 1), hold_reset='O1'), live=True)

R('M11-closure-211',
  'Writers (2,1,1): writer 0, the one that stays stopped in the liveness check, may stop in its second attempt,\n'
  'in a later lap, while its first record is anywhere on its way.',
  None, fix(writers=(2, 1, 1)), live=True)

# ---- W: COUNT (invariant 7)
R('W1-count3-fresh-hints',
  'COUNT 3 bits, fresh hints, writers (3,3,3), no reader at all: how far can three writers push COUNT?',
  None, fix(writers=(3, 3, 3), max_pass=0))
R('W2-count2-fresh-hints',
  'COUNT 2 bits (a wrap needs 4 adds between two reader writes), fresh hints, writers (2,2,1), no reader.',
  ['count_wrap'], fix(writers=(2, 2, 1), max_pass=0, COUNT_BITS=2))
R('W3-count2-past-the-wrap',
  'As W2 with two payload words and up to two passes with credit, exploring past the wrap and past every\n'
  'intermediate check: is a bad record delivered, and what do the design\'s own run-time checks (TAKE_FAULT,\n'
  'CHAIN_FAULT) show at that moment?  The kinds explored past are listed with their transition counts.',
  ['bad_record_delivered'],
  fix(writers=(2, 2, 1), max_pass=2, COUNT_BITS=2, PW=2, grants=(1,), past=all_but('bad_record_delivered')))
R('W4-count3-stale-no-reader',
  'COUNT 3 bits, W1 may be stale, writers (3,3,3), no reader: 9 attempts.',
  ['count_wrap'], fix(writers=(3, 3, 3), max_pass=0, hint='stale'))
R('W5-count3-stale-reader-clamps',
  'COUNT 3 bits, W1 may be stale, writers (3,3,3), the reader runs any number of passes without credit (rows H\n'
  'and E only, CLAMP on every pass that sees COUNT > CAP): can CLAMP keep COUNT from wrapping?',
  ['count_wrap'], fix(writers=(3, 3, 3), hint='stale', grants=(0,)))

R('W6-count3-stale-once-no-reader',
  'COUNT 3 bits; W1 may be stale, but not for a writer whose own add already wrote COUNT >= CAP since the\n'
  'reader last opened a buffer (5.5, first statement); writers (3,3,3), no reader: 9 attempts.',
  None, fix(writers=(3, 3, 3), max_pass=0, hint='stale1'))
R('W7-count3-stale-once-reader-clamps',
  'As W6 with the reader running any number of passes without credit (rows H and E, CLAMP).',
  None, fix(writers=(3, 3, 3), hint='stale1', grants=(0,)))
R('W8-count3-stale-once-two-passes',
  'As W6 with writers (2,2,1) and up to two passes with credit (a seal opens a buffer and every writer may be\n'
  'stale once more in the new lap).',
  None, fix(writers=(2, 2, 1), hint='stale1', grants=(1,), max_pass=2), digest=True, max_states=12000000)

# ---- P: LAP (invariant 7)
R('P1-lap-repeat-switch',
  'LAP 2 bits.  One writer with 10 attempts, passes with credit: the buffers alternate through every LAP value\n'
  'several times.',
  None, fix(writers=(10,), grants=(1,)), live=False)
R('P2-lap-repeat-reopen',
  'LAP 2 bits.  Writer 0 holds a slot of buffer 0 for ever; writer 1 makes 6 attempts; passes with credit: buffer\n'
  '1 is closed, scanned and reopened through every LAP value.',
  None, fix(writers=(1, 6), grants=(1,)), live=True)
R('P3-no-lap-bits',
  'As M1 with LAP narrowed to 0 bits: does any invariant rest on the lap bits under sequential consistency?',
  None, fix(writers=(1, 1, 1), LAP_BITS=0), live=True)
R('P4-lap1-no-quiet-test',
  'CONTROL: LAP 1 bit and no done == n test.  Writer 0 may hold a slot across laps; writer 1 makes 4 attempts;\n'
  'up to 5 passes with credit.  Explores past every intermediate check: is a commit word of an EARLIER lap\n'
  'taken as a record of the current lap when the LAP bits repeat, while CHAIN_FAULT is still 0?  (The search\n'
  'stops at CHAIN_FAULT > 0, so every other_lap_commit it reports happened with CHAIN_FAULT = 0.)',
  ['CHAIN_FAULT', 'other_lap_commit'],
  fix(writers=(1, 4), LAP_BITS=1, noquiet=True, grants=(1,), max_pass=5,
      past=all_but('other_lap_commit', 'CHAIN_FAULT')),
  max_states=9000000, show=('other_lap_commit',))
R('P5-lap2-no-quiet-test',
  'CONTROL: as P4 with LAP 2 bits (a repeat needs 4 further laps of the buffer, which 5 passes cannot give):\n'
  'the same hole is caught by the LAP compare here.',
  None,
  fix(writers=(1, 4), LAP_BITS=2, noquiet=True, grants=(1,), max_pass=5, past=all_but('other_lap_commit')),
  max_states=9000000)

R('P6-lap2-no-quiet-test-payload',
  'CONTROL: as P5 (LAP 2 bits, no done == n test), stopping at any fault counter > 0: is a record with the\n'
  'payload of another attempt delivered while TAKE_FAULT = CHAIN_FAULT = 0?  (The lap bits compare the commit\n'
  'word, not the payload.)',
  ['CHAIN_FAULT', 'TAKE_FAULT', 'bad_record_delivered'],
  fix(writers=(1, 4), LAP_BITS=2, noquiet=True, grants=(1,), max_pass=5,
      past=all_but('bad_record_delivered', 'CHAIN_FAULT', 'TAKE_FAULT')),
  max_states=9000000, show=('bad_record_delivered',))

# ---- C: controls that must fail, and mutations that show what a sequentially consistent search cannot see
R('C1-no-quiet-test',
  'CONTROL (C6, line 1550): RETIRED -> FREE without the done == n test.',
  ['early_offer', 'ID3'],
  fix(writers=(1, 1, 1), noquiet=True, max_pass=4, past=('D3',)))
R('C2-commit-before-payload',
  'CONTROL: W4 before W3 (two payload words).',
  ['torn_record', 'foreign_record'],
  fix(writers=(1, 1), PW=2, commit_first=True, grants=(1,), max_pass=2))
R('C3-no-in-flight-rule',
  'CONTROL (4.2 P0): the CPU may drop an unconsumed pass and launch the next one, as today\'s delivery does.',
  ['taken_record_lost'],
  fix(writers=(1, 1), no_inflight=True, grants=(1,), max_pass=3))
R('C4-seal-not-atomic',
  'CONTROL: the seal is a load followed by a store instead of one exchange.',
  ['D1'],
  fix(writers=(1, 1, 1), plain_seal=True, grants=(1,), max_pass=2))
R('C5-plain-store-take',
  'MUTATION, not expected to fail: the take is an unconditional store of 0 instead of the compare-and-swap.\n'
  'Same bounds as M1.  If this is clean, this search cannot tell the two takes apart.',
  None, fix(writers=(1, 1, 1), plain_take=True), live=True)
R('C6-no-lap-compare',
  'MUTATION, not expected to fail: the scan accepts a committed word whatever its LAP field.  Same bounds as M1.',
  None, fix(writers=(1, 1, 1), nolapcmp=True), live=True)


def main(argv):
    lines = []

    def out(x=''):
        print(x)
        sys.stdout.flush()
        lines.append(x)
    names = argv[1:]
    if not names or names == ['list']:
        for name, desc, expect, cfg, opt in RUNS:
            print('%-38s %s' % (name, desc.split('\n')[0]))
        print('%-30s %s' % ('scenarios', 'scripted scenarios: hand trace, row O1, the cycle of 4.5, the self-check, '
                                         'COUNT wrap under CLAMP'))
        return 0
    todo = names
    if names == ['all']:
        todo = ['scenarios'] + [r[0] for r in RUNS]
    out('recmc: exhaustive exploration of the control-word state machine of designs/SYNTHESIS.md (check C3)')
    out('python %s; MemAvailable %d MB at start; one process, one core' % (sys.version.split()[0], avail_mb()))
    t0 = time.time()
    summary = []
    for nm in todo:
        if nm == 'scenarios':
            scenario_hand(out)
            scenario_o1(out)
            scenario_cycle(out)
            scenario_two_stuck(out)
            scenario_selfcheck(out)
            scenario_wrap_reader(out)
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
        del res
    out('')
    out('=' * 110)
    out('SUMMARY (%d s in all)' % (time.time() - t0))
    for name, verdict, ok, st, secs in summary:
        out('  %-38s %-9s states=%-9d %7.1fs  %s' % (name, 'as listed' if ok else 'DIFFERS', st, secs, verdict))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
