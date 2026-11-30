#!/usr/bin/env python3
"""
recmc.py -- explicit-state model checker for the control-word state machine of
proto/recdesign/designs/SYNTHESIS.md, sections 2.3, 2.4, 3.2, 4.2, 4.3, 4.4, 4.5.
This is the document's own check C3 (section 13, lines 1498-1508).  CPU only: nothing here
touches the GPU, bpftime or git.  Driver: recmc_runs.py.  How to run: README.md.

Written from the text of SYNTHESIS.md, independently of c3model.py / run_c3.py (an earlier,
unfinished model that was already in this directory and was left unedited); xcheck.py compares
the two.

Atomics are sequentially consistent: every step below is one atomic transition and the search
explores every interleaving of the steps.

  writer (3.2)          W1 hint load | F1 / F2 counter add | W2 add | W3 one step per payload
                        word | W4 commit.  A writer may stop for ever between any two steps
                        (every prefix of every interleaving is a reachable state).
  reader, per pass      LAUNCH  the CPU's choices of 4.2 P1-P4 (grant, late_ok, final, scan kernel
                                launched or not), then the switch thread's steps 1, 2 and the
                                peek of step 3 (4.3): steps 1 and 2 touch only rs[s], which no
                                other thread reads meanwhile, so the peek is the one shared access
                        ACT     the exchange, or the CLAMP compare-and-swap, of the selected row
                                (a separate atomic step after the peek), with its bookkeeping
                        SCAN    per slot below n[job_buf]: LOAD (ld.acquire of the commit word),
                                COPY (one step per payload word), CAS (the take), ADD (red on
                                done); the slots' threads interleave with each other and with
                                the writers at every step (4.4)
                        CONSUME the agent's P5 / P6; it may be delayed for any time ("a pass left
                                in flight", P0): no new pass starts before it
  exit (6.4)            closing passes with `final`, then a counting pass

The state carries no pass number, epoch or full-width lap: job_pass / scan_pass are reduced to
"the scan of the last job ran" (the only use the text makes of them, 4.3 step 1), rs.lap[b] is
kept modulo 2^LAP_BITS (the only bits the text uses: the LAP field and L, lines 157, 505), and
`hold` saturates at 2 (only "< 2" and ">= 2" are tested, lines 483-484).  The reachable set is
therefore finite for ANY number of passes, and with max_pass=None the search runs to closure.

Ghost state (names g.*; never read by the protocol): which attempt reserved each slot in the
buffer's current lap, whether it was taken, whether a commit word / a slot holder belongs to an
earlier lap of its buffer, which taken records sit unconsumed in staging, which attempts were
delivered, how many attempts performed their counting operation.

Readings: where the text does not decide, a switch selects the reading; the default of every
switch is the text as printed (READINGS below).  Mutations are controls (MUTATIONS below).
"""
from collections import defaultdict

FREE, ACTIVE, RETIRED = 0, 1, 2            # the zeroed block (2.2) must mean FREE: see README
STATE_NAME = ('FREE', 'ACTIVE', 'RETIRED')
J_NONE, J_FIRST, J_RESCAN = 0, 1, 2
JOB_NAME = ('NONE', 'FIRST', 'RESCAN')
ROW_NAME = ('-', 'X', 'R', 'S', 'E', 'H', 'B1', 'B2', 'O1', 'O2')
RX, RR, RS, RE, RH, RB1, RB2, RO1, RO2 = 1, 2, 3, 4, 5, 6, 7, 8, 9
IDLE, SWACT, SCANNING, CONSUME, ENDED = 0, 1, 2, 3, 4
PHASE_NAME = ('IDLE', 'SWITCH-ACT', 'SCAN', 'AWAIT-CONSUME', 'EXITED')
W_W1, W_F1, W_F2, W_W2, W_W3, W_W4, W_DONE = 0, 1, 2, 3, 4, 6, 7      # W_W3 + k for payload word k
S_END, S_LOAD, S_COPY, S_CAS, S_ADD = 0, 1, 2, 4, 5                   # S_COPY + k
WSZ = 6            # per writer: attempts finished, pc, buffer, index, LAP bits held, g.stale
DEAD = 255         # a payload word that was taken and not stored since: nobody may read it
PROBE_TOKEN = 15   # token of the liveness probes (not tracked in the delivered set)

READINGS = dict(
    o1='literal',         # row O1 (line 485) names no "lap[it]++, it ACTIVE" (row S, line 480, does);
                          #   'as_s' adds them
    open_gauge='peek',    # OPEN = "the switch thread's peek of open words" (line 778);
                          #   'post' = the COUNT the row's action left in the open word
    r_kind='first',       # row R (line 479): "the last FIRST job did not run";
                          #   'any' = step 1 (line 467): any job kind
    r_refresh=True,       # row R "the same job again": job_pass becomes this pass (True);
                          #   False = the job words are left untouched
    o2_late=False,        # row O2 (line 486) has no "if late_ok" (rows E, B1, O1 have it); True adds it
    hold_reset='S',       # `hold` is reset in row S only (line 480); 'B2' / 'O1' also reset it there
    co_scan=True,         # a counters-only pass (line 425) still enqueues the scan kernel (P3, line 430);
                          #   False = it launches the switch kernel only
)
MUTATIONS = dict(
    noquiet=False,        # RETIRED -> FREE without the done == n test (C6's control, line 1550)
    plain_take=False,     # the take is a plain store of 0 (C6's control, line 1550-1551)
    commit_first=False,   # W4 before W3
    no_inflight=False,    # the CPU drops an unconsumed pass and launches the next (today's MM:679-682)
    nolapcmp=False,       # the scan accepts a commit word whatever its LAP field
    plain_seal=False,     # the seal is a load followed by a store, not one exchange
)
DEFAULTS = dict(
    CAP=2, COUNT_BITS=3, LAP_BITS=2, PW=1,
    writers=(1, 1, 1),    # attempts per writer
    hint='sc',            # 'sc': W1 reads the current word; 'stale': W1 may also say "go" on a full
                          #   or closed word (a relaxed load has no freshness, line 602): every attempt
                          #   behaves like a new thread on a fresh stream; 'stale1': as 'stale', but not
                          #   for a writer whose own add already wrote COUNT >= CAP (or met a closed
                          #   word) since the reader last opened a buffer (5.5, first statement)
    max_pass=None,        # None: any number of passes (closure); k: at most k passes before exit
    grants=(1, 0),        # P1: credit for a seal, or not
    late0=False,          # also the counters-only pass: no grant and late_ok = 0 (line 425-426)
    scan_fail=0,          # 0: the scan kernel always launches; k: up to k launch errors (P4, line 436);
                          #   'any': any number
    exit=False,           # the exit sequence may start at any pass boundary (6.4)
    exit_extra=1,         # further closing passes "while PENDING > 0" (line 810)
    exit_nofit=False,     # at exit, staged records may not fit the queue (DROP_EXIT_QUEUE_FULL)
    past=(),              # violation kinds that are counted and explored past
)
DEFAULTS.update(READINGS)
DEFAULTS.update(MUTATIONS)

# kind -> (invariant of the task, the rule of SYNTHESIS.md it violates)
KINDS = {
    'dup_slot': ('1', 'one writer per (buffer, lap, slot): 3.2 W2 line 313, 5.2 line 603'),
    'stale_store': ('1,3', 'a writer stores into a slot of a later lap of its buffer: 4.5 line 535-538'),
    'early_offer': ('3', 'a buffer is offered again only when every slot reserved in its last lap was '
                         'taken: line 60-61, 535-537'),
    'dirty_offer': ('3', 'an offered buffer still holds a commit word of its last lap: 5.4 line 666-668'),
    'double_take': ('2', 'a slot is taken at most once per lap: 5.4 line 650-654, C3 line 1501-1502'),
    'torn_record': ('2', 'a taken record equals what its writer stored: 5.2 line 607'),
    'foreign_record': ('2', 'a taken record is the record of the slot\'s reserver in this lap: 5.2 line 607'),
    'other_lap_commit': ('2', 'the reader copies only slots whose commit word of that lap it read: '
                              'C3 line 1502-1503, 5.4 line 663-670'),
    'dead_read': ('2', 'the scan copies a payload that was taken earlier and not stored since'),
    'TAKE_FAULT': ('2', 'TAKE_FAULT "must stay 0": line 513'),
    'CHAIN_FAULT': ('2', 'CHAIN_FAULT "must stay 0 (5.4)": line 516'),
    'staging_overwritten': ('5', 'staging is read exactly once, no pass behind an unfinished one: 4.2 P0'),
    'staging_unread': ('5', 'a taken record is read by the consume of its pass: 4.2 P5'),
    'stale_tag_read': ('5', 'the CPU reads a tag this pass\'s scan did not write: 4.2 P5'),
    'taken_record_lost': ('5', 'a taken record is consumed before the next pass: 4.2 P0'),
    'duplicate_delivery': ('2', 'a record is delivered once'),
    'bad_record_delivered': ('2', 'a torn / foreign / other-lap record reaches the queue'),
    'count_wrap': ('7', 'COUNT wraps to 0: 2.3 line 166-170'),
    'D1': ('4', 'every attempt is in exactly one count: 6.1 line 748-756 (device words, every state)'),
    'D2': ('4', 'slots handed out = reserved + min(COUNT, CAP) of the open word: 5.2 seal, line 609'),
    'D3': ('4', 'reserved = takes counted in done + pending of retired buffers: 6.2 PENDING, line 783'),
    'D5': ('-', 'rs.closed mirrors the CLOSED bit: 4.3 step 3, line 472'),
    'done_gt_n': ('2', 'done[b] is "at most n[b] by 5.4": line 727'),
    'take_not_retired': ('3', 'a scan takes only from a sealed (RETIRED) buffer: 4.3 rows, line 478-486'),
    'ID3': ('4', 'RESERVED = ENQUEUED + PENDING + exit terms with no pass in flight: line 761, 768-769'),
    'ID1_complete': ('4', 'ATTEMPTS identity exact at a quiescent point (complete pass): line 759, 794-796'),
    'ID1_exit': ('4', 'the identity closes exactly after a completed exit delivery: line 813-814'),
    'ATT_overstated': ('4', 'published RESERVED + OPEN + drops exceeds the attempts made (each term "one '
                            'exact count", line 765-766)'),
    'A9_cover': ('-', 'a complete pass covers every record committed before it was enqueued: P6, A9'),
    'in_flight_bound': ('5', 'IN_FLIGHT_BOUND = granted shards x CAP + late reserve: line 439, 784'),
    'co_take': ('-', 'a counters-only pass (no grants, late_ok = 0) moves no record: line 425-426'),
}


class Viol(Exception):
    def __init__(self, kind, msg=''):
        Exception.__init__(self, kind + ': ' + msg)
        self.kind = kind
        self.msg = msg


class ModelError(Exception):
    pass


class Model(object):
    pass


def build(**kw):
    c = dict(DEFAULTS)
    for k in kw:
        if k not in c:
            raise KeyError(k)
    c.update(kw)
    CAP = c['CAP']; PW = c['PW']; ATT = tuple(c['writers']); NW = len(ATT); NS = 2 * CAP
    CB = c['COUNT_BITS']; LB = c['LAP_BITS']
    assert 1 <= PW <= 2 and 1 <= CAP <= 3
    # ---- the reservation word (2.3), narrowed:  COUNT (top) | LAP | CLOSED | BUF (one bit, two buffers).
    # COUNT sits on top, so a carry out of COUNT leaves the word and can never reach LAP, CLOSED or BUF.
    BUFM = 1; CLB = 2; LS = 2; LM = (1 << LB) - 1; CS = LS + LB; WBITS = CS + CB
    assert WBITS <= 8, 'the narrowed word must fit one state byte'
    WM = (1 << WBITS) - 1; LOW = (1 << CS) - 1; ADD = 1 << CS; CMAX = (1 << CB) - 1
    assert c['hint'] in ('sc', 'stale', 'stale1')
    STALE = c['hint'] != 'sc'
    STALE1 = c['hint'] == 'stale1'
    MAXPASS = c['max_pass']; BOUNDED = MAXPASS is not None
    GL = [(g, 1) for g in c['grants']]
    if c['late0']:
        GL.append((0, 0))
    SCANFAIL = c['scan_fail']; EXIT = c['exit']; EXIT_EXTRA = c['exit_extra']; NOFIT = c['exit_nofit']
    O1_AS_S = c['o1'] == 'as_s'; OPEN_PEEK = c['open_gauge'] == 'peek'; R_ANY = c['r_kind'] == 'any'
    R_REFRESH = c['r_refresh']; O2_LATE = c['o2_late']; HOLD_RESET = c['hold_reset']; CO_SCAN = c['co_scan']
    NOQUIET = c['noquiet']; PLAIN_TAKE = c['plain_take']; COMMIT_FIRST = c['commit_first']
    NOINFLIGHT = c['no_inflight']; NOLAPCMP = c['nolapcmp']; PLAIN_SEAL = c['plain_seal']
    PAST = frozenset(c['past'])
    for k in PAST:
        assert k in KINDS, k
    TOK0 = []
    t = 0
    for a in ATT:
        TOK0.append(t)
        t += a
    assert t < PROBE_TOKEN
    TOKOVR = [0]

    # ---------------------------------------------------------------- state layout (one byte per field)
    names = []

    def fld(name, n=1):
        off = len(names)
        if n == 1:
            names.append(name)
        else:
            names.extend('%s[%d]' % (name, k) for k in range(n))
        return off
    W = fld('W')                               # the reservation word
    CM = fld('commit', NS)                     # commit word: 0, or 1 + the LAP bits its writer was given
    PAY = fld('pay', NS * PW)                  # payload words: token of the attempt that stored them
    CF = fld('ctr.FULL'); CC = fld('ctr.CLOSED')
    CLOSED = fld('rs.closed'); HOLD = fld('rs.hold'); HELDQ = fld('rs.heldq')
    ST = fld('rs.state', 2); LAP = fld('rs.lap', 2); N = fld('rs.n', 2); DONE = fld('rs.done', 2)
    JKIND = fld('rs.job_kind'); JBUF = fld('rs.job_buf')
    JRUN = fld('rs.scan_pass==job_pass'); JFRESH = fld('rs.job_pass==this_pass')
    RES = fld('rs.reserved'); OVB = fld('rs.over_burst'); OVQ = fld('rs.over_queue')
    OVP = fld('rs.over_pending'); CLC = fld('rs.closed_cur')
    FTAKE = fld('TAKE_FAULT'); FCHAIN = fld('CHAIN_FAULT')
    TAG = fld('stg.tag', CAP); SPAY = fld('stg.pay', CAP * PW)
    HROW = fld('hdr.row'); HPEEK = fld('hdr.peek'); HPOST = fld('hdr.count_left_by_the_action')
    HF = fld('hdr.sum_FULL'); HC = fld('hdr.sum_CLOSED')
    PH = fld('phase'); PG = fld('pass.grant'); PL = fld('pass.late_ok'); PF = fld('pass.final')
    PS = fld('pass.scan_launched'); PK = fld('pass.kind')
    SPC = fld('scan.pc', CAP); SX = fld('scan.x', CAP); SEALX = fld('seal.loaded+1')
    PASSES = fld('cpu.passes'); FAILS = fld('cpu.scan_fails'); EXST = fld('cpu.exit_stage')
    EXTRA = fld('cpu.exit_extra'); EXBAD = fld('cpu.exit_scan_failed')
    ENQ = fld('ENQUEUED'); DROPX = fld('DROP_EXIT_QUEUE_FULL'); LOSTX = fld('LOST_PENDING_AT_EXIT')
    BOUND = fld('IN_FLIGHT_BOUND'); TKP = fld('g.taken_this_pass')
    GRES = fld('g.reserver', NS); GTK = fld('g.taken', NS); CST = fld('g.commit_of_earlier_lap', NS)
    UNC = fld('g.unconsumed', CAP); BAD = fld('g.bad', CAP); TW = fld('g.tag_written', CAP)
    GATT = fld('g.attempts_counted'); GRESV = fld('g.slots_handed_out'); GDONE = fld('g.done_adds')
    GDEL = fld('g.delivered', 2); A9M = fld('g.committed_at_launch'); MOVED = fld('g.counted_since_launch')
    WR = fld('writer', NW * WSZ)
    NG = fld('g.writer_knows_full', NW)     # hint 'stale1' only: this writer may not read "go" stale
    SIZE = len(names)

    cov = defaultdict(int)       # how often each branch executed (transitions)
    past = defaultdict(int)      # violations of kinds in PAST, counted and explored past
    gauge = {'max COUNT': 0}

    def viol(kind, msg=''):
        if kind in PAST:
            past[kind] += 1
            return
        raise Viol(kind, msg)

    def init():
        b = bytearray(SIZE)       # the zeroed block: open, buffer 0, lap 0, nothing reserved (line 162)
        for w in range(NW):
            b[WR + w * WSZ + 1] = W_W1 if ATT[w] > 0 else W_DONE
        return bytes(b)

    # ---------------------------------------------------------------- text
    def fw(v):
        if v & CLB:
            return '[CLOSED count=%d]' % (v >> CS)
        return '[open buf=%d lap=%d count=%d]' % (v & BUFM, (v >> LS) & LM, v >> CS)

    def pending(b):
        p = 0
        if b[ST] == RETIRED:
            p += b[N] - b[DONE]
        if b[ST + 1] == RETIRED:
            p += b[N + 1] - b[DONE + 1]
        return p

    def fmt(s):
        o = ['  W=%s   ctr FULL=%d CLOSED=%d' % (fw(s[W]), s[CF], s[CC])]
        for q in (0, 1):
            sl = []
            for i in range(CAP):
                k = q * CAP + i
                cm = s[CM + k]
                sl.append('slot%d{commit=%s%s pay=%s reserver=%d taken=%d}' % (
                    i, '0' if cm == 0 else 'lap%d' % (cm - 1), '(earlier lap)' if s[CST + k] else '',
                    ','.join('dead' if s[PAY + k * PW + j] == DEAD else str(s[PAY + k * PW + j])
                             for j in range(PW)), s[GRES + k], s[GTK + k]))
            o.append('  buf%d %-7s lap(mod %d)=%d n=%d done=%d | %s' % (
                q, STATE_NAME[s[ST + q]], LM + 1, s[LAP + q], s[N + q], s[DONE + q], ' '.join(sl)))
        o.append('  rs: closed=%d hold=%d heldq=%d job=%s(buf%d) scan_ran=%d | reserved=%d over_burst=%d '
                 'over_queue=%d over_pending=%d closed_cur=%d | TAKE_FAULT=%d CHAIN_FAULT=%d' % (
                     s[CLOSED], s[HOLD], s[HELDQ], JOB_NAME[s[JKIND]], s[JBUF], s[JRUN], s[RES], s[OVB],
                     s[OVQ], s[OVP], s[CLC], s[FTAKE], s[FCHAIN]))
        o.append('  reader: %s grant=%d late_ok=%d final=%d scan_launched=%d row=%s | staging tag=%s pay=%s | '
                 'ENQUEUED=%d DROP_EXIT_QUEUE_FULL=%d LOST_PENDING_AT_EXIT=%d' % (
                     PHASE_NAME[s[PH]], s[PG], s[PL], s[PF], s[PS], ROW_NAME[s[HROW]],
                     [s[TAG + i] for i in range(CAP)], [s[SPAY + i] for i in range(CAP * PW)],
                     s[ENQ], s[DROPX], s[LOSTX]))
        ws = []
        for w in range(NW):
            o_ = WR + w * WSZ
            pc = s[o_ + 1]
            if pc == W_DONE:
                ws.append('w%d done' % w)
            else:
                pn = {W_W1: 'W1', W_F1: 'F1', W_F2: 'F2', W_W2: 'W2', W_W4: 'W4'}.get(pc, 'W3')
                h = ''
                if pc >= W_W3:
                    h = ' holding (buf%d, slot%d, lap bits %d%s)' % (
                        s[o_ + 2], s[o_ + 3], s[o_ + 4], ', of an EARLIER lap' if s[o_ + 5] else '')
                ws.append('w%d attempt %d/%d before %s%s' % (w, s[o_] + 1, ATT[w], pn, h))
        o.append('  writers: ' + '; '.join(ws))
        o.append('  ghost: attempts counted=%d slots handed out=%d done adds=%d delivered=%s' % (
            s[GATT], s[GRESV], s[GDONE], [t_ for t_ in range(16) if s[GDEL + (t_ >> 3)] & (1 << (t_ & 7))]))
        return '\n'.join(o)

    # ---------------------------------------------------------------- writers (3.2)
    def end_attempt(b, o, w):
        a = b[o] + 1
        b[o] = a
        b[o + 1] = W_W1 if a < ATT[w] else W_DONE
        b[o + 2] = 0; b[o + 3] = 0; b[o + 4] = 0; b[o + 5] = 0

    def counted(b):
        b[GATT] += 1
        b[MOVED] = 1

    def store_word(b, o, w, j):
        if b[o + 5]:
            viol('stale_store', 'writer %d stores payload into (buf%d, slot%d), reserved in an earlier lap '
                 'of that buffer' % (w, b[o + 2], b[o + 3]))
        b[PAY + (b[o + 2] * CAP + b[o + 3]) * PW + j] = TOKOVR[0] or (TOK0[w] + b[o] + 1)

    def commit(b, o, w):
        k = b[o + 2] * CAP + b[o + 3]
        if b[o + 5]:
            viol('stale_store', 'writer %d commits into (buf%d, slot%d), reserved in an earlier lap of that '
                 'buffer' % (w, b[o + 2], b[o + 3]))
        b[CM + k] = 1 + b[o + 4]
        b[CST + k] = b[o + 5]
        cov['writer W4: commit'] += 1

    def wstep(b, w, stale):
        o = WR + w * WSZ
        pc = b[o + 1]
        if pc == W_W1:                         # W1: ld.relaxed.gpu, a hint (line 312)
            v = b[W]
            if stale:
                b[o + 1] = W_W2
                cov['writer W1: stale hint says go on a full or closed word'] += 1
            elif v & CLB:
                b[o + 1] = W_F2
            elif (v >> CS) >= CAP:
                b[o + 1] = W_F1
            else:
                b[o + 1] = W_W2
        elif pc == W_F1:                       # F1: red on ctr FULL (line 317)
            b[CF] += 1
            counted(b)
            cov['writer F1: counted in ctr FULL'] += 1
            end_attempt(b, o, w)
        elif pc == W_F2:                       # F2: red on ctr CLOSED (line 318)
            b[CC] += 1
            counted(b)
            cov['writer F2: counted in ctr CLOSED'] += 1
            end_attempt(b, o, w)
        elif pc == W_W2:                       # W2: atom.acq_rel.add, one read-modify-write (line 313)
            old = b[W]
            cnt = old >> CS
            if cnt == CMAX:
                viol('count_wrap', 'writer %d adds to %s: COUNT wraps to 0' % (w, fw(old)))
            b[W] = (old + ADD) & WM
            counted(b)
            if STALE1 and ((old & CLB) or cnt + 1 >= CAP):
                b[NG + w] = 1          # its own add wrote COUNT >= CAP: no later W1 of it reads older (5.5)
            if cnt + 1 > gauge['max COUNT']:
                gauge['max COUNT'] = cnt + 1
            if old & CLB:
                cov['writer W2: on a closed word, -EAGAIN, counted by the word'] += 1
                end_attempt(b, o, w)
            elif cnt >= CAP:
                cov['writer W2: index >= CAP, -ENOSPC, counted by the word (overshoot)'] += 1
                end_attempt(b, o, w)
            else:
                q = old & BUFM
                k = q * CAP + cnt
                tok = TOKOVR[0] or (TOK0[w] + b[o] + 1)
                if b[GRES + k]:
                    viol('dup_slot', 'writer %d (token %d) is given (buf%d, slot%d), which token %d already '
                         'holds in this lap' % (w, tok, q, cnt, b[GRES + k]))
                else:
                    b[GRES + k] = tok      # explored past a duplicate: the first holder stays the reserver
                b[GRESV] += 1
                b[o + 2] = q; b[o + 3] = cnt; b[o + 4] = (old >> LS) & LM; b[o + 5] = 0
                b[o + 1] = W_W4 if COMMIT_FIRST else W_W3
                cov['writer W2: reserved a slot'] += 1
        elif W_W3 <= pc < W_W3 + PW:           # W3: weak 8-byte stores (line 314)
            j = pc - W_W3
            store_word(b, o, w, j)
            if j + 1 < PW:
                b[o + 1] = pc + 1
            elif COMMIT_FIRST:
                end_attempt(b, o, w)
            else:
                b[o + 1] = W_W4
        elif pc == W_W4:                       # W4: st.release of the commit word (line 315)
            commit(b, o, w)
            if COMMIT_FIRST:
                b[o + 1] = W_W3
            else:
                end_attempt(b, o, w)
        else:
            raise ModelError('writer pc %d' % pc)

    # ---------------------------------------------------------------- switch kernel (4.3)
    def set_job(b, kind, buf):
        b[JKIND] = kind
        if kind != J_NONE:
            b[JBUF] = buf
        elif not b[CLOSED]:
            b[JBUF] = 0            # dead value; kept only while closed, for row O2's "alternating"
        b[JRUN] = 0                # job_pass = this pass; scan_pass is older until the scan stores it
        b[JFRESH] = 1

    def offer(b, q, what):
        # ghost: buffer q is offered to writers; its next lap starts
        for i in range(CAP):
            k = q * CAP + i
            if b[GRES + k] and not b[GTK + k]:
                viol('early_offer', '%s offers buf%d, but slot%d of its last lap (reserved by token %d) '
                     'was not taken' % (what, q, i, b[GRES + k]))
            if b[CM + k]:
                viol('dirty_offer', '%s offers buf%d, whose slot%d still holds a commit word of its last '
                     'lap' % (what, q, i))
                b[CST + k] = 1
            b[GRES + k] = 0
            b[GTK + k] = 0
        for w in range(NW):
            o = WR + w * WSZ
            if b[o + 1] >= W_W3 and b[o + 1] != W_DONE and b[o + 2] == q:
                b[o + 5] = 1
        cov['offer by ' + what] += 1

    def o2_job(b):                 # "job RESCAN of a pending buffer, alternating" (line 486)
        if O2_LATE and not b[PL]:
            set_job(b, J_NONE, 0)
            return
        p0 = b[ST] == RETIRED and b[DONE] < b[N]
        p1 = b[ST + 1] == RETIRED and b[DONE + 1] < b[N + 1]
        if p0 and p1:
            set_job(b, J_RESCAN, 1 - b[JBUF])
        elif p0:
            set_job(b, J_RESCAN, 0)
        elif p1:
            set_job(b, J_RESCAN, 1)
        else:
            set_job(b, J_NONE, 0)

    def launch(b, g, l, f, sc, pk):
        # ---- CPU, 4.2 P1-P4 (the choices)
        if BOUNDED:
            b[PASSES] += 1
        if not sc:
            if SCANFAIL != 'any':
                b[FAILS] += 1      # counted only when the number of launch errors is bounded
            if pk:
                b[EXBAD] = 1
        elif not CO_SCAN and not g and not l and not f:
            sc = 0                 # reading co_scan=False: a counters-only pass has no scan kernel
        if pk and b[EXST] == 0:
            b[EXST] = 1
        b[PG] = g; b[PL] = l; b[PF] = f; b[PS] = sc; b[PK] = pk
        b[BOUND] = (CAP if (g or f) else 0) + pending(b)      # line 439: granted shards x CAP + late reserve
        b[TKP] = 0
        m = 0
        for k in range(NS):
            if b[CM + k]:
                m |= 1 << k
        b[A9M] = m                 # ghost: records committed before the pass was enqueued (P2 before P3)
        b[MOVED] = 0
        b[JFRESH] = 0
        # ---- switch thread, step 1 (line 467): did the last job's scan run?
        jk = b[JKIND]
        notrun = jk != J_NONE and not b[JRUN]
        rapp = notrun and (jk == J_FIRST or R_ANY)
        # ---- step 2, the quiet test (line 469)
        for q in (0, 1):
            if b[ST + q] == RETIRED and (NOQUIET or b[DONE + q] == b[N + q]):
                b[ST + q] = FREE
                cov['quiet test: RETIRED -> FREE'] += 1
        # ---- step 3: the peek (line 470); the 64 counter threads' sums are taken at the same instant
        peek = b[W]
        b[HPEEK] = peek
        b[HF] = b[CF]; b[HC] = b[CC]
        cnt = peek >> CS
        closed = b[CLOSED]
        A = peek & BUFM            # "A = the open buffer": the word names it
        O = 1 - A
        so = b[ST + O]
        pend_o = so == RETIRED and b[DONE + O] < b[N + O]
        hold = b[HOLD]
        # ---- first matching row, in the order of the table (lines 478-486), each with its own condition
        if not closed and f:
            row = RX
        elif rapp:
            row = RR
        elif not closed and so == FREE and cnt > 0 and g:
            row = RS
        elif not closed and cnt == 0:
            row = RE
        elif not closed and so == FREE and not g:
            row = RH
        elif not closed and pend_o and ((cnt < CAP and hold < 2) or not g):
            row = RB1
        elif not closed and pend_o and g and (cnt >= CAP or hold >= 2):
            row = RB2
        elif closed and (b[ST] == FREE or b[ST + 1] == FREE) and not f:
            row = RO1
        elif closed and ((b[ST] != FREE and b[ST + 1] != FREE) or f):
            row = RO2
        else:
            raise ModelError('no row of 4.3 matches: closed=%d other buffer %s done=%d n=%d COUNT=%d grant=%d '
                             'hold=%d final=%d' % (closed, STATE_NAME[so], b[DONE + O], b[N + O], cnt, g, hold, f))
        b[HROW] = row
        cov['row ' + ROW_NAME[row]] += 1
        if row == RX and jk == J_FIRST and notrun:
            cov['row X seals while an earlier FIRST job is unscanned (line 495-496: "nothing is sealed")'] += 1
        if (row == RX or row == RS or row == RB2 or row == RO1
                or ((row == RH or row == RB1) and cnt > CAP) or (row == RO2 and cnt > 0)):
            b[PH] = SWACT          # the row writes the word: a separate atomic step after the peek
            return
        apply_row(b, row, peek, peek)

    def act(b):
        row = b[HROW]
        if PLAIN_SEAL and (row == RS or row == RB2 or row == RX):
            if b[SEALX] == 0:      # mutation: the seal's load ...
                b[SEALX] = b[W] + 1
                return
            cur = b[SEALX] - 1     # ... and its store, which loses the adds in between
            b[SEALX] = 0
        else:
            cur = b[W]
        apply_row(b, row, b[HPEEK], cur)

    def apply_row(b, row, peek, cur):
        g = b[PG]; l = b[PL]
        A = peek & BUFM
        O = 1 - A
        cp = peek >> CS            # COUNT of the peek: only for the conditions (line 472-474)
        oc = cur >> CS             # COUNT of the old word of the exchange: the authority for every count
        post = 0
        if row == RS or row == RB2 or row == RX:
            nA = oc if oc < CAP else CAP              # n[A] = min(COUNT(old), CAP)
            ov = oc - nA
            b[N + A] = nA
            b[RES] += nA
            if row == RS:
                if b[HELDQ]:
                    b[OVQ] += ov
                else:
                    b[OVB] += ov
            else:
                b[OVP] += ov                          # B2, and X "as B2"
            b[ST + A] = RETIRED
            b[DONE + A] = 0
            if row == RS:                             # SWITCH: open, BUF = O, LAP = lap[O] + 1, COUNT 0
                b[W] = O | (((b[LAP + O] + 1) & LM) << LS)
                offer(b, O, 'SWITCH (row S)')
                for w in range(NW):
                    b[NG + w] = 0      # a value newer than every writer's own add is "go" again
                b[LAP + O] = (b[LAP + O] + 1) & LM
                b[ST + O] = ACTIVE
                b[HOLD] = 0
                b[HELDQ] = 0
            else:                                     # CLOSE: CLOSED, COUNT 0
                b[W] = CLB
                b[CLOSED] = 1
                if HOLD_RESET == 'B2':
                    b[HOLD] = 0
            set_job(b, J_FIRST, A)
        elif row == RH or row == RB1:
            post = cp
            if cp > CAP:                              # CLAMP (line 488-491): cas [W], peek, peek with COUNT = CAP
                if cur == peek:
                    b[W] = (peek & LOW) | (CAP << CS)
                    if row == RB1 and g:
                        b[OVP] += cp - CAP
                    else:
                        b[OVQ] += cp - CAP
                    post = CAP
                    cov['CLAMP: succeeded'] += 1
                else:
                    cov['CLAMP: failed, an add landed after the peek'] += 1
            if row == RH:
                b[HELDQ] = 1
                set_job(b, J_NONE, 0)
            else:
                if b[HOLD] < 2:
                    b[HOLD] += 1
                if l:
                    set_job(b, J_RESCAN, O)
                else:
                    set_job(b, J_NONE, 0)
        elif row == RE:
            if b[ST + O] == RETIRED and b[DONE + O] < b[N + O] and l:
                set_job(b, J_RESCAN, O)
            else:
                set_job(b, J_NONE, 0)
        elif row == RR:                               # "no seal; the same job again"
            if R_REFRESH:
                b[JRUN] = 0
                b[JFRESH] = 1
            post = 0 if b[CLOSED] else cp
        elif row == RO1:                              # REOPEN: open, BUF = it, LAP = its lap + 1, COUNT 0
            f0 = b[ST] == FREE
            f1 = b[ST + 1] == FREE
            if f0 and f1:
                cov['row O1 with BOTH buffers FREE (the text does not say which is reopened)'] += 1
            it = 0 if f0 else 1
            other = 1 - it
            b[W] = it | (((b[LAP + it] + 1) & LM) << LS)
            b[CLC] += oc
            b[CLOSED] = 0
            offer(b, it, 'REOPEN (row O1)')
            for w in range(NW):
                b[NG + w] = 0
            if O1_AS_S:
                b[LAP + it] = (b[LAP + it] + 1) & LM
                b[ST + it] = ACTIVE
            if HOLD_RESET == 'O1':
                b[HOLD] = 0
            if b[ST + other] == RETIRED and b[DONE + other] < b[N + other] and l:
                set_job(b, J_RESCAN, other)
            else:
                set_job(b, J_NONE, 0)
        elif row == RO2:                              # STAY; when COUNT(peek) > 0, harvest
            if cp > 0:
                b[W] = CLB
                b[CLC] += oc
            o2_job(b)
        else:
            raise ModelError('row %d' % row)
        b[HPOST] = post
        start_scan(b)

    def start_scan(b):
        if not b[PS]:                                 # P4: the scan kernel was not launched
            cov['scan kernel not launched'] += 1
            b[PH] = CONSUME
            return
        nj = b[N + b[JBUF]] if b[JKIND] != J_NONE else 0
        for i in range(CAP):
            b[SX + i] = 0
            b[TW + i] = 0
            b[SPC + i] = S_LOAD if i < nj else S_END
        if nj:
            b[PH] = SCANNING
        else:
            end_scan(b)

    def end_scan(b):
        if b[JFRESH]:
            b[JRUN] = 1            # the thread for (s, 0) stored scan_pass = this pass (line 520)
        b[PH] = CONSUME

    # ---------------------------------------------------------------- scan kernel (4.4)
    def stg_write(b, i):
        if b[UNC + i]:
            viol('staging_overwritten', 'the scan writes staging slot %d, which holds a taken record the CPU '
                 'has not read' % i)
            b[UNC + i] = 0

    def fault(b, f, name):
        if b[f] < 3:
            b[f] += 1
        cov['scan: ' + name] += 1

    def scan(b, i):
        pc = b[SPC + i]
        q = b[JBUF]
        k = q * CAP + i
        if pc == S_LOAD:                              # x = ld.acquire of the commit word (line 508)
            x = b[CM + k]
            if x and (x == 1 + b[LAP + q] or NOLAPCMP):
                b[SX + i] = x
                b[SPC + i] = S_COPY
                cov['scan: commit word of this lap read'] += 1
            elif x == 0:                              # not committed yet, or taken earlier: never wait
                stg_write(b, i)
                b[TAG + i] = 0
                b[TW + i] = 1
                b[SPC + i] = S_END
                cov['scan: commit word 0 (hole, or taken earlier)'] += 1
            else:                                     # committed, LAP field differs (line 515-516)
                stg_write(b, i)
                b[TAG + i] = 0
                b[TW + i] = 1
                fault(b, FCHAIN, 'CHAIN_FAULT')
                b[SPC + i] = S_END
        elif S_COPY <= pc < S_COPY + PW:              # copy the payload words to staging (line 510)
            j = pc - S_COPY
            if j == 0:
                stg_write(b, i)
            v = b[PAY + k * PW + j]
            if v == DEAD:
                viol('dead_read', 'the scan copies payload word %d of (buf%d, slot%d), taken earlier and not '
                     'stored since' % (j, q, i))
            b[SPAY + i * PW + j] = v
            b[SPC + i] = pc + 1 if j + 1 < PW else S_CAS
        elif pc == S_CAS:                             # y = atom.cas [slot], x, 0: the take (line 511)
            if PLAIN_TAKE or b[CM + k] == b[SX + i]:
                words = [b[SPAY + i * PW + j] for j in range(PW)]
                bad = 0
                if b[GTK + k]:
                    bad = 1
                    viol('double_take', '(buf%d, slot%d) is taken a second time in one lap' % (q, i))
                if min(words) != max(words):
                    bad = 1
                    viol('torn_record', 'the record taken from (buf%d, slot%d) has payload words of '
                         'different attempts: %s' % (q, i, words))
                elif words[0] != b[GRES + k]:
                    bad = 1
                    viol('foreign_record', 'the record taken from (buf%d, slot%d) carries token %s; the slot\'s '
                         'reserver in this lap is token %d' % (
                             q, i, 'DEAD' if words[0] == DEAD else words[0], b[GRES + k]))
                if b[ST + q] != RETIRED:
                    viol('take_not_retired', 'the take of (buf%d, slot%d) hits a buffer that is %s' % (
                        q, i, STATE_NAME[b[ST + q]]))
                if b[CST + k]:
                    bad = 1
                    viol('other_lap_commit', 'the take of (buf%d, slot%d) accepted a commit word written by a '
                         'holder of an earlier lap (LAP bits equal, CHAIN_FAULT=%d)' % (q, i, b[FCHAIN]))
                b[CM + k] = 0
                b[CST + k] = 0
                b[GTK + k] = 1
                b[TAG + i] = 1
                b[TW + i] = 1
                b[UNC + i] = 1
                b[BAD + i] = bad
                b[A9M] &= ~(1 << k)
                for j in range(PW):
                    b[PAY + k * PW + j] = DEAD
                b[TKP] += 1
                if b[TKP] > b[BOUND]:
                    viol('in_flight_bound', 'this pass took %d records, IN_FLIGHT_BOUND is %d' % (b[TKP], b[BOUND]))
                if not b[PG] and not b[PL] and not b[PF]:
                    viol('co_take', 'a pass with no grant and late_ok = 0 took a record: row %s, job %s(buf%d)' % (
                        ROW_NAME[b[HROW]], JOB_NAME[b[JKIND]], q))
                cov['scan: take succeeded'] += 1
                b[SPC + i] = S_ADD
            else:                                     # line 513
                b[TAG + i] = 0
                b[TW + i] = 1
                fault(b, FTAKE, 'TAKE_FAULT')
                b[SPC + i] = S_END
        elif pc == S_ADD:                             # red on done[s][b] (line 512)
            if b[DONE + q] < 250:
                b[DONE + q] += 1
            b[GDONE] += 1
            b[SPC + i] = S_END
        else:
            raise ModelError('scan pc %d' % pc)
        for t_ in range(CAP):
            if b[SPC + t_] != S_END:
                return
        end_scan(b)

    # ---------------------------------------------------------------- CPU consume (4.2 P5, P6)
    def published(b):
        peek = b[HPEEK]
        if OPEN_PEEK:
            opn = 0 if (peek & CLB) else (peek >> CS)
        else:
            opn = b[HPOST]
        return b[RES] + opn + b[OVB] + b[OVQ] + b[OVP] + b[HF] + b[CLC] + b[HC], opn

    def consume(b, fit, more):
        row = b[HROW]
        ran = b[PS]
        q = b[JBUF]
        got = 0
        if ran and b[JKIND] != J_NONE:                # the tags 0 .. n-1 of the job in this pass's header
            for i in range(b[N + q]):
                if not b[TW + i]:
                    viol('stale_tag_read', 'the CPU reads staging tag %d, which this pass\'s scan did not write' % i)
                if b[TAG + i]:
                    got += 1
                    tok = b[SPAY + i * PW]
                    if b[BAD + i]:
                        viol('bad_record_delivered', 'the CPU enqueues the record of staging slot %d (payload %s) with '
                             'TAKE_FAULT=%d CHAIN_FAULT=%d' % (
                                 i, [b[SPAY + i * PW + j] for j in range(PW)], b[FTAKE], b[FCHAIN]))
                    if tok < PROBE_TOKEN:
                        if b[GDEL + (tok >> 3)] & (1 << (tok & 7)):
                            viol('duplicate_delivery', 'the record of token %d is delivered a second time, '
                                 'TAKE_FAULT=%d CHAIN_FAULT=%d' % (tok, b[FTAKE], b[FCHAIN]))
                        b[GDEL + (tok >> 3)] |= 1 << (tok & 7)
                    b[UNC + i] = 0
                    b[BAD + i] = 0
            if fit:
                if b[ENQ] < 250:
                    b[ENQ] += got
            else:
                b[DROPX] += got
        for i in range(CAP):
            if b[UNC + i]:
                viol('staging_unread', 'staging slot %d holds a taken record this consume did not read' % i)
                b[UNC + i] = 0
        pend = pending(b)
        if b[RES] != b[ENQ] + b[DROPX] + pend:
            viol('ID3', 'RESERVED=%d, but ENQUEUED=%d + DROP_EXIT_QUEUE_FULL=%d + PENDING=%d, with no pass in '
                 'flight' % (b[RES], b[ENQ], b[DROPX], pend))
        peek = b[HPEEK]
        was_open = not (peek & CLB)
        cp = peek >> CS
        pub, opn = published(b)
        att = b[GATT]
        sealed = row == RS or row == RB2 or row == RX
        complete = (bool(ran) and ((was_open and cp == 0) or (sealed and got == b[N + q]))
                    and not b[CLOSED] and row != RH and row != RB1 and pend == 0)        # P6, line 451-455
        if complete:
            cov['complete pass (P6), row ' + ROW_NAME[row]] += 1
            if b[A9M]:
                viol('A9_cover', 'the pass is complete by P6, but a record committed before it was enqueued is '
                     'still on the device (slot mask %d)' % b[A9M])
        if pub > att:
            cov['published ATTEMPTS above the attempts made, row ' + ROW_NAME[row]] += 1
        if complete and not b[MOVED] and pub != att:
            viol('ID1_complete', 'complete pass (row %s), no attempt counted since it was launched, but '
                 'RESERVED=%d + OPEN=%d + DROP_FULL=%d + DROP_CLOSED=%d = %d and %d attempts were made' % (
                     ROW_NAME[row], b[RES], opn, b[OVB] + b[OVQ] + b[OVP] + b[HF], b[CLC] + b[HC], pub, att))
        elif pub > att:
            viol('ATT_overstated', 'row %s: published RESERVED=%d + OPEN=%d + DROP_FULL=%d + DROP_CLOSED=%d = %d, '
                 'but only %d attempts were made' % (
                     ROW_NAME[row], b[RES], opn, b[OVB] + b[OVQ] + b[OVP] + b[HF], b[CLC] + b[HC], pub, att))
        if not complete and not b[MOVED]:
            cov['quiet pass that is not complete, row %-2s: published ATTEMPTS %s' % (
                ROW_NAME[row], 'exact' if pub == att else 'NOT exact')] += 1
        if not ran:
            cov['consume: headers only'] += 1
        # the pass is over: its parameters, header and staging are dead values
        for i in range(CAP):
            b[TAG + i] = 0; b[SX + i] = 0; b[TW + i] = 0
        for i in range(CAP * PW):
            b[SPAY + i] = 0
        b[HPEEK] = 0; b[HPOST] = 0; b[HROW] = 0; b[HF] = 0; b[HC] = 0
        b[PG] = 0; b[PL] = 0; b[PF] = 0; b[PS] = 0; b[BOUND] = 0; b[TKP] = 0; b[A9M] = 0; b[JFRESH] = 0
        pk = b[PK]
        b[PK] = 0
        if pk == 1:                                   # a closing pass (line 809-811)
            b[MOVED] = 0
            if more:
                b[EXST] = 1
                b[EXTRA] += 1
            else:
                b[EXST] = 2
            b[PH] = IDLE
        elif pk == 2:                                 # the counting pass (line 812)
            b[LOSTX] = pend
            b[EXST] = 3
            b[PH] = ENDED
            cov['exit sequence finished'] += 1
            if not b[EXBAD] and not b[MOVED]:         # "then the identity closes exactly" (line 813-814)
                tot = b[RES] + b[OVB] + b[OVQ] + b[OVP] + b[CF] + b[CLC] + b[CC]
                if tot != att or pub != att:
                    viol('ID1_exit', 'after a completed exit delivery RESERVED + drops = %d (published %d), '
                         'attempts made = %d, word %s' % (tot, pub, att, fw(b[W])))
            b[MOVED] = 0
        else:
            b[MOVED] = 0
            b[PH] = IDLE

    def abandon(b, g):
        # mutation no_inflight: the CPU gives up on an unconsumed pass and launches the next one
        for i in range(CAP):
            if b[UNC + i]:
                viol('taken_record_lost', 'the CPU launches a pass without having consumed the previous one; '
                     'staging slot %d holds a taken record' % i)
                b[UNC + i] = 0
        launch(b, g, 1, 0, 1, 0)

    # ---------------------------------------------------------------- invariants of every state
    def check(b):
        w = b[W]
        cnt = w >> CS
        closed = w & CLB
        if b[SEALX] == 0:
            tot = b[RES] + b[OVB] + b[OVQ] + b[OVP] + b[CLC] + cnt + b[CF] + b[CC]
            if b[GATT] != tot:
                viol('D1', '%d attempts performed their counting operation, but reserved + overshoot + closed_cur '
                     '+ COUNT(W) + ctr = %d' % (b[GATT], tot))
            h = b[RES] + (0 if closed else (cnt if cnt < CAP else CAP))
            if b[GRESV] != h:
                viol('D2', '%d slots were handed out, but reserved + min(COUNT, CAP) of the open word = %d' % (
                    b[GRESV], h))
        if b[RES] != b[GDONE] + pending(b):
            viol('D3', 'reserved = %d, but done adds + pending of retired buffers = %d + %d' % (
                b[RES], b[GDONE], pending(b)))
        if b[FTAKE]:
            viol('TAKE_FAULT', 'TAKE_FAULT = %d' % b[FTAKE])
        if b[FCHAIN]:
            viol('CHAIN_FAULT', 'CHAIN_FAULT = %d' % b[FCHAIN])
        if (closed != 0) != (b[CLOSED] != 0):
            viol('D5', 'rs.closed = %d, word %s' % (b[CLOSED], fw(w)))
        if b[DONE] > b[N] or b[DONE + 1] > b[N + 1]:
            viol('done_gt_n', 'done = (%d, %d), n = (%d, %d)' % (b[DONE], b[DONE + 1], b[N], b[N + 1]))

    # ---------------------------------------------------------------- moves
    def moves(s):
        mv = []
        ph = s[PH]
        if ph == ENDED:
            return mv
        o = WR
        for w in range(NW):
            pc = s[o + 1]
            if pc != W_DONE:
                mv.append((0, w, 0))
                if STALE and pc == W_W1 and not s[NG + w]:
                    v = s[W]
                    if (v & CLB) or (v >> CS) >= CAP:
                        mv.append((0, w, 1))
            o += WSZ
        if ph == IDLE:
            ex = s[EXST]
            fail = SCANFAIL == 'any' or (SCANFAIL and s[FAILS] < SCANFAIL)
            if ex == 0:
                if not BOUNDED or s[PASSES] < MAXPASS:
                    for g, l in GL:
                        mv.append((1, g, l, 0, 1, 0))
                        if fail:
                            mv.append((1, g, l, 0, 0, 0))
                if EXIT:
                    mv.append((1, 1, 1, 1, 1, 1))
                    if fail:
                        mv.append((1, 1, 1, 1, 0, 1))
            elif ex == 1:
                mv.append((1, 1, 1, 1, 1, 1))
                if fail:
                    mv.append((1, 1, 1, 1, 0, 1))
            elif ex == 2:
                mv.append((1, 1, 1, 1, 1, 2))
                if fail:
                    mv.append((1, 1, 1, 1, 0, 2))
        elif ph == SWACT:
            mv.append((2,))
        elif ph == SCANNING:
            for i in range(CAP):
                if s[SPC + i] != S_END:
                    mv.append((3, i))
        elif ph == CONSUME:
            pk = s[PK]
            fits = (1,)
            if pk and NOFIT and s[PS]:
                for i in range(CAP):
                    if s[UNC + i]:
                        fits = (1, 0)
                        break
            for fit in fits:
                mv.append((4, fit, 0))
                if pk == 1 and s[EXTRA] < EXIT_EXTRA and pending(s) > 0:
                    mv.append((4, fit, 1))
            if NOINFLIGHT and s[EXST] == 0 and (not BOUNDED or s[PASSES] < MAXPASS):
                for g, l in GL:
                    if l:
                        mv.append((5, g))
        return mv

    def apply(s, mv):
        b = bytearray(s)
        k = mv[0]
        if k == 0:
            wstep(b, mv[1], mv[2])
        elif k == 1:
            launch(b, mv[1], mv[2], mv[3], mv[4], mv[5])
        elif k == 2:
            act(b)
        elif k == 3:
            scan(b, mv[1])
        elif k == 4:
            consume(b, mv[1], mv[2])
        else:
            abandon(b, mv[1])
        check(b)
        return bytes(b)

    # ---------------------------------------------------------------- trace text
    def describe(mv, s, s2):
        k = mv[0]
        if k == 0:
            w = mv[1]
            o = WR + w * WSZ
            pc = s[o + 1]
            who = 'writer%d attempt %d' % (w, s[o] + 1)
            tok = TOKOVR[0] or (TOK0[w] + s[o] + 1)
            if pc == W_W1:
                v = s[W]
                if mv[2]:
                    return '%s  W1: the hint is stale (the word is %s) and says go' % (who, fw(v))
                return '%s  W1: hint load reads %s -> %s' % (
                    who, fw(v), 'F2' if v & CLB else ('F1' if (v >> CS) >= CAP else 'W2'))
            if pc == W_F1:
                return '%s  F1: ctr FULL += 1, returns -ENOSPC' % who
            if pc == W_F2:
                return '%s  F2: ctr CLOSED += 1, returns -EAGAIN' % who
            if pc == W_W2:
                old = s[W]
                r = 'word becomes %s' % fw((old + ADD) & WM)
                if old & CLB:
                    return '%s  W2: add on %s -> -EAGAIN, counted by the word; %s' % (who, fw(old), r)
                i = old >> CS
                if i >= CAP:
                    return '%s  W2: add on %s -> index %d >= CAP, -ENOSPC, counted by the word; %s' % (who, fw(old), i, r)
                return '%s  W2: add on %s -> reserves (buf%d, slot%d) with lap bits %d (token %d); %s' % (
                    who, fw(old), old & BUFM, i, (old >> LS) & LM, tok, r)
            if pc == W_W4:
                return '%s  W4: commit word of (buf%d, slot%d) := committed, lap bits %d' % (
                    who, s[o + 2], s[o + 3], s[o + 4])
            return '%s  W3: payload word %d of (buf%d, slot%d) := token %d' % (
                who, pc - W_W3, s[o + 2], s[o + 3], tok)
        if k == 1 or k == 5:
            if k == 5:
                g, l, f, sc, pkd = mv[1], 1, 0, 1, 0
                pre = 'CPU DROPS the unconsumed pass and launches a pass'
            else:
                g, l, f, sc, pkd = mv[1:]
                pre = 'CPU launches a pass'
            t_ = '%s (grant=%d late_ok=%d final=%d%s%s); switch kernel peeks %s' % (
                pre, g, l, f, '' if sc else ', scan kernel NOT launched',
                {0: '', 1: ', closing pass', 2: ', counting pass'}[pkd], fw(s[W]))
            if s2 is not None:
                for q in (0, 1):
                    if s[ST + q] == RETIRED and s2[ST + q] == FREE and s2[HROW]:
                        t_ += '; quiet test: buf%d done=%d == n=%d -> FREE' % (q, s[DONE + q], s[N + q])
                t_ += ' -> row %s' % ROW_NAME[s2[HROW]]
                if s2[PH] != SWACT:
                    t_ += '; job %s(buf%d)' % (JOB_NAME[s2[JKIND]], s2[JBUF])
            return t_
        if k == 2:
            row = s[HROW]
            t_ = 'switch kernel acts, row %s: ' % ROW_NAME[row]
            if PLAIN_SEAL and row in (RS, RB2, RX):
                if s[SEALX] == 0:
                    return t_ + '(mutation) loads the word %s' % fw(s[W])
                return t_ + '(mutation) stores the new word over %s, using the COUNT loaded earlier (%d)' % (
                    fw(s[W]), (s[SEALX] - 1) >> CS)
            if row in (RH, RB1):
                if s[W] == s[HPEEK]:
                    t_ += 'CLAMP cas succeeds, %s -> %s' % (fw(s[W]), fw(s2[W]) if s2 is not None else '?')
                else:
                    t_ += 'CLAMP cas fails (peek %s, word now %s)' % (fw(s[HPEEK]), fw(s[W]))
            else:
                t_ += 'exchange, old word %s' % fw(s[W])
                if s2 is not None:
                    t_ += ', new word %s' % fw(s2[W])
            if s2 is not None:
                t_ += '; job %s(buf%d)' % (JOB_NAME[s2[JKIND]], s2[JBUF])
                if row in (RS, RB2, RX):
                    A = s[HPEEK] & BUFM
                    t_ += '; n[%d]=%d, reserved=%d' % (A, s2[N + A], s2[RES])
            return t_
        if k == 3:
            i = mv[1]
            pc = s[SPC + i]
            q = s[JBUF]
            kk = q * CAP + i
            who = 'scan thread (buf%d, slot%d)' % (q, i)
            if pc == S_LOAD:
                x = s[CM + kk]
                if x == 0:
                    return '%s  LOAD: commit word is 0 -> tag 0, no wait' % who
                if x == 1 + s[LAP + q] or NOLAPCMP:
                    return '%s  LOAD: commit word = committed with lap bits %d (L = %d)' % (who, x - 1, s[LAP + q])
                return '%s  LOAD: commit word has lap bits %d, L = %d -> CHAIN_FAULT' % (who, x - 1, s[LAP + q])
            if pc == S_CAS:
                if PLAIN_TAKE or s[CM + kk] == s[SX + i]:
                    return '%s  TAKE: %s succeeds; staging payload %s' % (
                        who, 'plain store of 0' if PLAIN_TAKE else 'cas',
                        [s[SPAY + i * PW + j] for j in range(PW)])
                return '%s  TAKE: cas fails -> TAKE_FAULT' % who
            if pc == S_ADD:
                return '%s  ADD: done[%d] += 1' % (who, q)
            v = s[PAY + kk * PW + pc - S_COPY]
            return '%s  COPY: payload word %d = %s -> staging' % (who, pc - S_COPY, 'DEAD' if v == DEAD else v)
        if k == 4:
            t_ = 'CPU consumes the pass (row %s, job %s(buf%d)%s)' % (
                ROW_NAME[s[HROW]], JOB_NAME[s[JKIND]], s[JBUF], '' if s[PS] else ', headers only')
            if s2 is not None:
                t_ += ': ENQUEUED %d -> %d' % (s[ENQ], s2[ENQ])
                if s2[DROPX] != s[DROPX]:
                    t_ += ', DROP_EXIT_QUEUE_FULL -> %d' % s2[DROPX]
            if s[PK] == 1:
                t_ += '; next: another closing pass' if mv[2] else '; next: the counting pass'
            return t_
        return str(mv)

    m = Model()
    m.cfg = c; m.names = names; m.SIZE = SIZE; m.cov = cov; m.past = past; m.gauge = gauge
    m.init = init; m.moves = moves; m.apply = apply; m.describe = describe; m.fmt = fmt; m.fw = fw
    m.pending = pending
    m.NW = NW; m.CAP = CAP; m.PW = PW; m.ATT = ATT; m.TOKOVR = TOKOVR; m.TOK0 = TOK0
    m.CLB = CLB; m.CS = CS; m.LS = LS; m.LM = LM; m.BUFM = BUFM
    m.F = dict((n, i) for i, n in enumerate(names))
    for nm, off in (('W', W), ('CM', CM), ('PAY', PAY), ('CF', CF), ('CC', CC), ('CLOSED', CLOSED),
                    ('HOLD', HOLD), ('HELDQ', HELDQ), ('ST', ST), ('LAP', LAP), ('N', N), ('DONE', DONE),
                    ('JKIND', JKIND), ('JBUF', JBUF), ('JRUN', JRUN), ('RES', RES), ('OVB', OVB),
                    ('OVQ', OVQ), ('OVP', OVP), ('CLC', CLC), ('FTAKE', FTAKE), ('FCHAIN', FCHAIN),
                    ('PH', PH), ('HROW', HROW), ('PS', PS), ('EXST', EXST), ('ENQ', ENQ), ('DROPX', DROPX),
                    ('LOSTX', LOSTX), ('GRESV', GRESV), ('GATT', GATT), ('GDONE', GDONE), ('WR', WR),
                    ('TAG', TAG), ('SPAY', SPAY), ('PASSES', PASSES), ('GRES', GRES), ('GTK', GTK),
                    ('GDEL', GDEL), ('UNC', UNC), ('HPEEK', HPEEK), ('SPC', SPC)):
        setattr(m, nm, off)
    return m
