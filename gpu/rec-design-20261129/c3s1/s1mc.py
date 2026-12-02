#!/usr/bin/env python3
"""
s1mc.py -- explicit-state model checker for the reduced stage one of the record stream
(STAGE1.md sections 3-8, 2026-12-02): STAGE1's check C3. CPU only.

Written from STAGE1.md (and the SPEC passages it keeps unchanged), independently of ../c3/,
which models SYNTHESIS.md's nine-row table.

Atomics are sequentially consistent; every step is one atomic transition and the search visits
every interleaving. A writer may stop for ever between any two of its steps (every prefix of
every interleaving is a reachable state).

  writer    W1 hint load -> F1 (FULL counter add) | F2 (CLOSED counter add) | W2 add on the word
            -> W3 one step per payload word -> W4 commit word
  reader    LAUNCH  the agent's choices: grant (only by the room rule), late_ok (only with a
                    pending buffer), final (exit), the scan kernel enqueued when grant, late_ok or
                    final; then the switch thread's quiet test and the peek of the word
            ACT     the row's exchange or CLAMP compare-and-swap (a separate atomic step after the
                    peek) with its bookkeeping and the job
            SCAN    per slot below n[job_buf]: LOAD (acquire of the commit word), COPY (one step per
                    payload word), CAS (the take), ADD (done, taken); interleaved with everything
            CONSUME the agent copies the taken records into the queue; may wait for any time, and
                    no pass starts before it (one pass in flight)
  consumer  takes one queue entry (live) or never (absent)
  exit      closing passes with final (row X first, then row C), until a pass takes nothing or the
            deadline (exit_max passes); then the counting pass (one atomic step: harvest, publish)
  failure   the scan kernel's launch fails: READER_STATE failed, no further pass

Rows (STAGE1 section 4): X (open, final), S (open, other buffer FREE, c > 0, grant), E (open,
c = 0), H (open, other FREE, no grant), B (open, other pending), C (closed).

Ghost state (never read by the protocol): who reserved each slot in its buffer's current lap and
whether it was taken; which records were delivered; how many attempts did their counting operation.
"""
from collections import deque

FREE, ACTIVE, RETIRED = 0, 1, 2
J_NONE, J_FIRST, J_RESCAN = 0, 1, 2
ROWS = ('-', 'X', 'S', 'E', 'H', 'B', 'C')
RX, RS, RE, RH, RB, RC = 1, 2, 3, 4, 5, 6
W1, F1, F2, W2, W4, WIDLE = 0, 1, 2, 3, 50, 99
W3 = 10                      # W3 + k: payload word k
S_LOAD, S_CAS, S_ADD, S_END = 0, 30, 31, 32
S_COPY = 1                   # S_COPY + k: payload word k
DEAD = -1

DEFAULTS = dict(
    CAP=2, PW=1, LAP_BITS=2, COUNT_BITS=6,
    writers=(1, 1, 1),
    QE=None,                 # queue entries; None: 2 * CAP (STAGE1 section 2)
    hint='sc',               # 'sc' or 'stale' (W1 may also say go on a full or closed word)
    consumer='live',         # 'live' or 'absent'
    exit=False,
    exit_max=4,
    scan_fail=False,
    # controls: each must produce a violation
    noquiet=False,           # a RETIRED buffer becomes FREE without done == n
    s_closed=False,          # row S sets closed = 1 (the defect the review found, M1)
    plain_clamp=False,       # CLAMP stores CAP without comparing, booking the peek's overshoot
    plain_seal=False,        # the seal reads the word, then writes it in a later step
    no_room=False,           # grant whatever the room
    no_inflight=False,       # a pass may start before the previous one was consumed
)

# reader tuple: (phase, grant, late, final, row, peek, threads, staged, scan, aux)
#   phase 'I' idle, 'A' act due, 'R' seal read done (plain_seal), 'S' scanning, 'C' consume due,
#         'F' reader failed, 'E' ended (after the exit's counting pass)
#   aux: the word read by a plain seal (phase R); the records the last pass took (phase I)
RD_IDLE = ('I', 0, 0, 0, 0, None, (), (), 0, 0)


class Viol(Exception):
    def __init__(self, kind, msg=''):
        Exception.__init__(self, kind + ': ' + msg)
        self.kind, self.msg = kind, msg


class Skip(Exception):
    pass


def setl(t, i, v):
    l = list(t)
    l[i] = v
    return tuple(l)


def build(**kw):
    c = dict(DEFAULTS)
    for k in kw:
        if k not in c:
            raise KeyError(k)
    c.update(kw)
    CAP, PW = c['CAP'], c['PW']
    LAPM = 1 << c['LAP_BITS']
    CMAX = 1 << c['COUNT_BITS']
    QE = c['QE'] if c['QE'] is not None else 2 * CAP
    NW = len(c['writers'])
    EMPTY_SLOT = (0, (0,) * PW, 0, False)

    # state: (word, slots, rs, ctr, wr, rd, ag, gh)
    # word  (count, lap, closed, buf)
    # slots [b][i] = (cw, pay, ghost reserver, ghost taken); cw 0 or (lap, i)
    # rs    (open, closed, st0, st1, lap0, lap1, n0, n1, done0, done1, job_kind, job_buf,
    #        reserved, over, closed_cur, taken)
    # ctr   (full, closed)
    # wr    per writer (left, pc, b, i, l)
    # ag    (copied0, copied1, used, exit_phase, exit_passes, drop_exit, lost_pending)
    # gh    (attempts counted, delivered set, enqueued)
    def init():
        slots = tuple(tuple(EMPTY_SLOT for _ in range(CAP)) for _ in range(2))
        rs = (0, 0, ACTIVE, FREE, 0, 0, 0, 0, 0, 0, J_NONE, 0, 0, 0, 0, 0)
        wr = tuple((a, W1 if a else WIDLE, 0, 0, 0) for a in c['writers'])
        return ((0, 0, 0, 0), slots, rs, (0, 0), wr, RD_IDLE, (0, 0, 0, 0, 0, 0, 0), (0, frozenset(), 0))

    def rid_of(w, left):
        return (w + 1) * 16 + (c['writers'][w] - left)

    def set_slot(slots, b, i, v):
        return setl(slots, b, setl(slots[b], i, v))

    def device_sum(word, rs, ctr):
        return word[0] + rs[12] + rs[13] + rs[14] + ctr[0] + ctr[1]

    def pending_dev(rs):
        return sum(rs[6 + b] - rs[8 + b] for b in (0, 1) if rs[2 + b] == RETIRED)

    def reserve_agent(rs, ag):
        return sum(rs[6 + b] - ag[b] for b in (0, 1) if rs[2 + b] == RETIRED)

    def check(s):
        word, slots, rs, ctr, wr, rd, ag, gh = s
        if word[0] >= CMAX:
            raise Viol('count_wrap', str(word))
        if device_sum(word, rs, ctr) != gh[0]:
            raise Viol('D1', 'attempts counted %d, device terms %d' % (gh[0], device_sum(word, rs, ctr)))
        for b in (0, 1):
            if rs[8 + b] > rs[6 + b]:
                raise Viol('done_gt_n', 'b%d' % b)
        if rs[1] != word[2] and rd[0] != 'R':
            raise Viol('closed_mirror', 'rs.closed %d, word closed bit %d' % (rs[1], word[2]))
        if not rs[1] and (word[3] != rs[0] or word[1] != rs[4 + rs[0]]):
            raise Viol('open_mirror', 'word %r rs %r' % (word, rs))
        if rd[0] in ('I', 'F') and ag[3] != 2:
            if rs[12] != gh[2] + pending_dev(rs) + ag[5]:
                raise Viol('ID3', 'reserved %d enq %d pending %d drop_exit %d' % (rs[12], gh[2], pending_dev(rs), ag[5]))
        if ag[2] > QE:
            raise Viol('queue_overflow', '')

    def moves(s):
        word, slots, rs, ctr, wr, rd, ag, gh = s
        out = []
        for w in range(NW):
            if wr[w][1] != WIDLE:
                out.append(('w', w, 0))
                if wr[w][1] == W1 and c['hint'] == 'stale':
                    out.append(('w', w, 1))
        if c['consumer'] == 'live' and ag[2] > 0:
            out.append(('consume1',))
        ph = rd[0]
        if ph == 'I' or (c['no_inflight'] and ph == 'C'):
            pend = any(rs[2 + b] == RETIRED for b in (0, 1))
            if ag[3] == 0:
                room = QE - ag[2] - reserve_agent(rs, ag)
                grants = [0, 1] if (room >= CAP or c['no_room']) else [0]
                lates = [0, 1] if pend else [0]
                for g in grants:
                    for l in lates:
                        out.append(('launch', g, l, 0, 0))
                        if c['scan_fail'] and (g or l):
                            out.append(('launch', g, l, 0, 1))
                if c['exit'] and ph == 'I':
                    out.append(('exit',))
            elif ag[3] == 1 and ph == 'I':
                if ag[4] < c['exit_max']:
                    out.append(('launch', 1, 1 if pend else 0, 1, 0))
                if ag[4] >= 1 and (rd[9] == 0 or ag[4] >= c['exit_max']):
                    out.append(('count',))
        elif ph == 'A':
            out.append(('act',))
        elif ph == 'R':
            out.append(('seal_write',))
        elif ph == 'S':
            live = [i for i, th in enumerate(rd[6]) if th[0] != S_END]
            for i in live:
                out.append(('scan', i))
            if not live:
                out.append(('scan_end',))
        elif ph == 'C':
            out.append(('consume',))
        return out

    def finish(left):
        left -= 1
        return (left, W1 if left else WIDLE, 0, 0, 0)

    def wstep(s, w, stale):
        word, slots, rs, ctr, wr, rd, ag, gh = s
        left, pc, b, i, l = wr[w]
        rid = rid_of(w, left)
        if pc == W1:
            if not stale and word[2]:
                pc = F2
            elif not stale and word[0] >= CAP:
                pc = F1
            else:
                pc = W2
            return (word, slots, rs, ctr, setl(wr, w, (left, pc, b, i, l)), rd, ag, gh)
        if pc in (F1, F2):
            ctr = (ctr[0] + 1, ctr[1]) if pc == F1 else (ctr[0], ctr[1] + 1)
            gh = (gh[0] + 1, gh[1], gh[2])
            return (word, slots, rs, ctr, setl(wr, w, finish(left)), rd, ag, gh)
        if pc == W2:
            o = word
            word = (o[0] + 1, o[1], o[2], o[3])
            gh = (gh[0] + 1, gh[1], gh[2])
            if o[2] or o[0] >= CAP:
                return (word, slots, rs, ctr, setl(wr, w, finish(left)), rd, ag, gh)
            b, i, l = o[3], o[0], o[1]
            sl = slots[b][i]
            if sl[2] != 0:
                raise Viol('dup_slot', 'b%d i%d already reserved by %d (taken %s), again by %d' % (b, i, sl[2], sl[3], rid))
            slots = set_slot(slots, b, i, (sl[0], sl[1], rid, False))
            return (word, slots, rs, ctr, setl(wr, w, (left, W3, b, i, l)), rd, ag, gh)
        if W3 <= pc < W3 + PW:
            k = pc - W3
            sl = slots[b][i]
            if sl[2] != rid:
                raise Viol('stale_store', 'writer %d stores into b%d i%d now held by %d' % (rid, b, i, sl[2]))
            slots = set_slot(slots, b, i, (sl[0], setl(sl[1], k, rid), sl[2], sl[3]))
            npc = pc + 1 if k + 1 < PW else W4
            return (word, slots, rs, ctr, setl(wr, w, (left, npc, b, i, l)), rd, ag, gh)
        if pc == W4:
            sl = slots[b][i]
            if sl[2] != rid:
                raise Viol('stale_store', 'writer %d commits b%d i%d now held by %d' % (rid, b, i, sl[2]))
            slots = set_slot(slots, b, i, ((l, i), sl[1], sl[2], sl[3]))
            return (word, slots, rs, ctr, setl(wr, w, finish(left)), rd, ag, gh)
        raise RuntimeError(pc)

    def launch(s, g, l, final, fail):
        word, slots, rs, ctr, wr, rd, ag, gh = s
        if rd[0] == 'C':
            # no_inflight control: the unconsumed pass is dropped
            if any(st is not None and st[0] for st in rd[7]):
                raise Viol('taken_record_lost', 'a pass started before the previous one was consumed')
        scan = 1 if (g or l or final) else 0
        if fail:
            return (word, slots, rs, ctr, wr, ('F',) + RD_IDLE[1:], ag, gh)
        rs = list(rs)
        for b in (0, 1):
            if rs[2 + b] == RETIRED and (rs[8 + b] == rs[6 + b] or c['noquiet']):
                rs[2 + b] = FREE
        rd = ('A', g, l if scan else 0, final, 0, word, (), (), scan, 0)
        return (word, slots, tuple(rs), ctr, wr, rd, ag, gh)

    def select_row(rs, peek, g, final):
        A, O, cc = rs[0], 1 - rs[0], peek[0]
        if rs[1]:
            return RC
        if final:
            return RX
        if rs[2 + O] == FREE and cc > 0 and g:
            return RS
        if cc == 0:
            return RE
        if rs[2 + O] == FREE:
            return RH
        return RB

    def offer_check(slots, wr, b):
        for i in range(CAP):
            sl = slots[b][i]
            if sl[2] != 0 and not sl[3]:
                raise Viol('early_offer', 'b%d i%d reserved by %d, not taken' % (b, i, sl[2]))
            if sl[0] != 0:
                raise Viol('dirty_offer', 'b%d i%d commit word %r' % (b, i, sl[0]))
        for (left, pc, wb, wi, wl) in wr:
            if (pc == W4 or W3 <= pc < W3 + PW) and wb == b:
                raise Viol('early_offer', 'a writer still holds a slot of b%d' % b)
        return setl(slots, b, tuple(EMPTY_SLOT for _ in range(CAP)))

    def act(s, old_from_read=None):
        """The row's action. old_from_read: the plain-seal control's second half."""
        word, slots, rs, ctr, wr, rd, ag, gh = s
        _, g, l, final, _, peek, _, _, scan, _ = rd
        rs = list(rs)
        row = select_row(rs, peek, g, final)
        A, O, cc = rs[0], 1 - rs[0], peek[0]
        job = (J_NONE, rs[11])
        exchanges = row in (RX, RS) or (row == RC and cc > 0)
        if exchanges and c['plain_seal'] and old_from_read is None:
            return (word, slots, tuple(rs), ctr, wr, ('R',) + rd[1:9] + (word,), ag, gh)
        old = old_from_read if old_from_read is not None else word
        copied = list(ag)
        if row in (RX, RS):
            n = min(old[0], CAP)
            rs[6 + A] = n
            rs[12] += n
            rs[13] += old[0] - n
            rs[2 + A] = RETIRED
            rs[8 + A] = 0
            copied[A] = 0
        if row == RX:
            word = (0, 0, 1, 0)
            rs[1] = 1
            job = (J_FIRST if n > 0 else J_NONE, A)
        elif row == RS:
            newlap = (rs[4 + O] + 1) % LAPM
            slots = offer_check(slots, wr, O)
            word = (0, newlap, 0, O)
            rs[4 + O] = newlap
            rs[2 + O] = ACTIVE
            rs[0] = O
            if c['s_closed']:
                rs[1] = 1
            job = (J_FIRST, A)
        elif row == RE:
            if rs[2 + O] == RETIRED and l:
                job = (J_RESCAN, O)
        elif row in (RH, RB):
            if cc > CAP:
                if c['plain_clamp']:
                    rs[13] += cc - CAP
                    word = (CAP, word[1], word[2], word[3])
                elif word == peek:
                    rs[13] += cc - CAP
                    word = (CAP, word[1], word[2], word[3])
            if row == RB and l:
                job = (J_RESCAN, O)
        elif row == RC:
            if cc > 0:
                rs[14] += old[0]
                word = (0, 0, 1, 0)
            pend = [b for b in (0, 1) if rs[2 + b] == RETIRED]
            if l and pend:
                job = (J_RESCAN, pend[0] if len(pend) == 1 else 1 - rs[11])
        rs[10], rs[11] = job
        rs = tuple(rs)
        if scan and job[0] != J_NONE:
            n = rs[6 + job[1]]
            rd2 = ('S', g, l, final, row, peek, tuple((S_LOAD, None) for _ in range(n)),
                   tuple(None for _ in range(n)), scan, 0)
        else:
            rd2 = ('C', g, l, final, row, peek, (), (), scan, 0)
        return (word, slots, rs, ctr, wr, rd2, tuple(copied), gh)

    def scan_step(s, i):
        word, slots, rs, ctr, wr, rd, ag, gh = s
        b = rs[11]
        L = rs[4 + b]
        threads, staged = list(rd[6]), list(rd[7])
        pc, x = threads[i]
        sl = slots[b][i]
        if pc == S_LOAD:
            x = sl[0]
            if x != 0 and x == (L, i):
                threads[i] = (S_COPY, x)
                staged[i] = (0, ())
            else:
                if x != 0:
                    raise Viol('CHAIN_FAULT', 'b%d i%d commit %r, lap %d' % (b, i, x, L))
                threads[i] = (S_END, None)
                staged[i] = (0, ())
        elif S_COPY <= pc < S_COPY + PW:
            v = sl[1][pc - S_COPY]
            if v == DEAD:
                raise Viol('dead_read', 'b%d i%d' % (b, i))
            staged[i] = (0, staged[i][1] + (v,))
            threads[i] = (pc + 1 if pc + 1 < S_COPY + PW else S_CAS, x)
        elif pc == S_CAS:
            if sl[0] != x:
                raise Viol('TAKE_FAULT', 'b%d i%d' % (b, i))
            if rs[2 + b] != RETIRED:
                raise Viol('take_not_retired', 'b%d' % b)
            rid = sl[2]
            if sl[3]:
                raise Viol('double_take', 'b%d i%d' % (b, i))
            if any(v != rid for v in staged[i][1]):
                raise Viol('torn_record', 'b%d i%d staged %r, reserver %d' % (b, i, staged[i][1], rid))
            slots = set_slot(slots, b, i, (0, (DEAD,) * PW, rid, True))
            staged[i] = (rid, staged[i][1])
            threads[i] = (S_ADD, x)
        elif pc == S_ADD:
            rs = setl(setl(rs, 8 + b, rs[8 + b] + 1), 15, rs[15] + 1)
            threads[i] = (S_END, None)
        rd = rd[:6] + (tuple(threads), tuple(staged)) + rd[8:]
        return (word, slots, rs, ctr, wr, rd, ag, gh)

    def consume(s):
        word, slots, rs, ctr, wr, rd, ag, gh = s
        ag = list(ag)
        delivered, enq = gh[1], gh[2]
        took = 0
        b = rs[11]
        exiting = ag[3] == 1
        for st in rd[7]:
            if st is None or st[0] == 0:
                continue
            rid = st[0]
            took += 1
            ag[b] += 1
            if rid in delivered:
                raise Viol('duplicate_delivery', str(rid))
            limit = QE
            if exiting and rd[4] == RX:
                o = 1 - b
                limit = QE - (rs[6 + o] - ag[o] if rs[2 + o] == RETIRED else 0)
            if ag[2] + 1 > limit:
                if exiting:
                    ag[5] += 1
                    continue
                raise Viol('DROP_NO_ROOM', 'queue holds %d of %d' % (ag[2], QE))
            ag[2] += 1
            delivered = delivered | {rid}
            enq += 1
        if exiting:
            ag[4] += 1
        return (word, slots, rs, ctr, wr, RD_IDLE[:9] + (took,), tuple(ag), (gh[0], delivered, enq))

    def apply(s, mv):
        k = mv[0]
        if k == 'w':
            return wstep(s, mv[1], mv[2])
        if k == 'consume1':
            return s[:6] + (setl(s[6], 2, s[6][2] - 1),) + s[7:]
        if k == 'launch':
            return launch(s, mv[1], mv[2], mv[3], mv[4])
        if k == 'act':
            return act(s)
        if k == 'seal_write':
            word, slots, rs, ctr, wr, rd, ag, gh = s
            old = rd[9]
            st = act((word, slots, rs, ctr, wr, ('A',) + rd[1:9] + (0,), ag, gh), old_from_read=old)
            return st
        if k == 'scan':
            return scan_step(s, mv[1])
        if k == 'scan_end':
            return s[:5] + (('C',) + s[5][1:],) + s[6:]
        if k == 'consume':
            return consume(s)
        if k == 'exit':
            return s[:6] + (setl(setl(s[6], 3, 1), 4, 0),) + s[7:]
        if k == 'count':
            word, slots, rs, ctr, wr, rd, ag, gh = s
            if word[2] and word[0] > 0:
                rs = setl(rs, 14, rs[14] + word[0])
                word = (0, 0, 1, 0)
            ag = setl(setl(ag, 6, pending_dev(rs)), 3, 2)
            if device_sum(word, rs, ctr) != gh[0]:
                raise Viol('ID1_exit', 'counted %d, device terms %d' % (gh[0], device_sum(word, rs, ctr)))
            if rs[12] != gh[2] + ag[5] + ag[6]:
                raise Viol('ID3_exit', 'reserved %d enq %d drop_exit %d lost %d' % (rs[12], gh[2], ag[5], ag[6]))
            return (word, slots, rs, ctr, wr, ('E',) + RD_IDLE[1:], ag, gh)
        raise RuntimeError(mv)

    def drained(s):
        word, slots, rs, ctr, wr, rd, ag, gh = s
        if rd[0] in ('E', 'F'):
            return True
        if rd[0] != 'I':
            return False
        return pending_dev(rs) == 0 and (rs[1] or min(word[0], CAP) == 0)

    m = type('M', (), {})()
    m.init, m.moves, m.apply, m.check, m.drained, m.c = init, moves, apply, check, drained, c
    return m


def search(m, cap_states=6_000_000, liveness=True):
    """Breadth-first search over every interleaving; states are numbered, edges kept as ids."""
    s0 = m.init()
    ids = {s0: 0}
    states = [s0]
    parent = [None]
    edges = [] if liveness else None
    q = deque([0])
    while q:
        sid = q.popleft()
        s = states[sid]
        try:
            m.check(s)
        except Viol as v:
            return dict(states=len(states), viol=(v, sid, None), parent=parent, states_list=states, capped=False)
        succ = []
        for mv in m.moves(s):
            try:
                t = m.apply(s, mv)
            except Skip:
                continue
            except Viol as v:
                return dict(states=len(states), viol=(v, sid, mv), parent=parent, states_list=states, capped=False)
            tid = ids.get(t)
            if tid is None:
                tid = len(states)
                ids[t] = tid
                states.append(t)
                parent.append((sid, mv))
                q.append(tid)
            succ.append(tid)
        if liveness:
            while len(edges) <= sid:
                edges.append(None)
            edges[sid] = succ
        if len(states) > cap_states:
            return dict(states=len(states), viol=None, parent=parent, states_list=states, capped=True)
    res = dict(states=len(states), viol=None, parent=parent, states_list=states, capped=False,
               transitions=sum(len(e) for e in edges) if liveness else None)
    if liveness:
        del ids
        rev = [[] for _ in range(len(states))]
        for sid, succ in enumerate(edges):
            for tid in succ:
                rev[tid].append(sid)
        del edges
        good = bytearray(len(states))
        stack = [i for i, s in enumerate(states) if m.drained(s)]
        for i in stack:
            good[i] = 1
        while stack:
            t = stack.pop()
            for p in rev[t]:
                if not good[p]:
                    good[p] = 1
                    stack.append(p)
        stuck = [i for i, s in enumerate(states) if not good[i] and all(w[1] == WIDLE for w in s[4])]
        res['liveness_bad'] = len(stuck)
        res['liveness_example'] = states[stuck[0]] if stuck else None
    return res


def trace(parent, sid):
    out = []
    while parent[sid] is not None:
        p, mv = parent[sid]
        out.append(mv)
        sid = p
    return list(reversed(out))
