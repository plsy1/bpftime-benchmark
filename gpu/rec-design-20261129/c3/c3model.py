#!/usr/bin/env python3
"""
c3model.py -- the state machine of proto/recdesign/designs/SYNTHESIS.md, sections 2.3, 2.4,
3.2, 4.2, 4.3, 4.4, 4.5, as an explicit-state model with sequentially consistent atomics.

This is the document's own check C3 (section 13, lines 1498-1508), written by a reviewer.
Nothing here touches the GPU or bpftime.  Run it through run_c3.py (see README.md).

One shard (NSH = 1), two buffers, CAP slots per buffer, a reservation word with the bit order
of 2.3 narrowed to COUNT_BITS | LAP_BITS | CLOSED | BUF (COUNT on top, so a carry out of COUNT
leaves the word, as in 2.3 line 164-165).

Threads:
  writers   3.2:  W1 hint load -> (F1 | F2 | W2 add -> W3 payload store(s) -> W4 commit)
  reader    4.3:  switch kernel = PEEK (steps 1, 2 and the peek of step 3; only the peek is a
                  shared access) then ACT (the exchange or the CLAMP compare-and-swap, a separate
                  atomic step) ; 4.4: one scan thread per slot: LOAD, COPY (per payload word),
                  CAS (the take), ADD (the red on done)
  CPU       4.2:  reduced to: grant yes/no, late_ok, a scan kernel that is not launched (P4),
                  consume (P5, P6), exit (final, 6.4).  The CPU never touches device words.

A state is a bytes object; fields are listed in build().  Fields named g_* are ghost state
(full width, never read by the protocol): the true lap of each buffer, a unique token per
attempt, who reserved each slot in the current true lap, what was taken, what was delivered.

Every place where the text and its evident intent differ has a switch whose default is the
text as written (see READINGS).  Every mutation used as a control is in MUTATIONS.
"""
from collections import defaultdict

FREE, ACTIVE, RETIRED = 0, 1, 2          # all-zero block = FREE (2.2 "zeroed"; 2.3 line 162)
STN = ('FREE', 'ACTIVE', 'RETIRED')
J_NONE, J_FIRST, J_RESCAN = 0, 1, 2
JN = ('NONE', 'FIRST', 'RESCAN')
R_X, R_R, R_S, R_E, R_H, R_B1, R_B2, R_O1, R_O2 = 1, 2, 3, 4, 5, 6, 7, 8, 9
ROWN = ('-', 'X', 'R', 'S', 'E', 'H', 'B1', 'B2', 'O1', 'O2')
PH_IDLE, PH_ACT, PH_SCAN, PH_CONS, PH_END = 0, 1, 2, 3, 4
PHN = ('IDLE', 'ACT', 'SCAN', 'CONSUME', 'EXITED')
PC_W1, PC_F1, PC_F2, PC_W2, PC_W3, PC_W4, PC_DONE = 0, 1, 2, 3, 4, 6, 7   # PC_W3 + k, k < PW <= 2
SC_END, SC_LOAD, SC_COPY, SC_CAS, SC_ADD = 0, 1, 2, 4, 5                  # SC_COPY + k
WSZ = 6                                   # per writer: attempt, pc, buf, idx, lap bits, g_lap
POISON = 255                              # a payload word nobody may read any more

READINGS = dict(
    # False / 'peek' = SYNTHESIS.md exactly as written; the other value = the evident intent.
    o1_as_s=False,      # row O1 (line 485) lists no "lap[it]++, it ACTIVE"; row S (line 480) does
    open_gauge='peek',  # OPEN = "the switch thread's peek of open words" (line 778); 'post' =
                        # the count the row's action left in the word
    r_any=False,        # row R fires for "the last FIRST job" (line 479); step 1 (line 467) says
                        # any job kind
    o2_late=False,      # row O2 (line 486) has no "if late_ok"; rows E, B1, O1 have it
    hold_reset=False,   # hold is reset only in row S (line 480); "two to four" (line 541) needs
                        # a reset at B2
    co_noscan=False,    # "a counters-only pass" (line 425) still enqueues the scan kernel (P3,
                        # line 430); True = such a pass launches the switch kernel only
)
MUTATIONS = dict(
    mut_noquiet=False,       # RETIRED -> FREE without the done == n test (C6 control, line 1550)
    mut_plain_take=False,    # take by an unconditional store of 0 instead of the CAS
    mut_commit_first=False,  # W4 before W3
    mut_no_inflight=False,   # the CPU may drop an unconsumed pass and launch the next (MM:679-682)
    mut_nolapcmp=False,      # the scan accepts any committed word, whatever its LAP field
    mut_plain_seal=False,    # the seal is a load followed by a store (two steps), not an exchange
)
DEFAULTS = dict(
    CAP=2, COUNT_BITS=3, LAP_BITS=2,
    writers=(1, 2, 2),   # attempts per writer; writer 0 is the one parked for the liveness check
    PW=1,                # payload words per record
    hint='sc',           # 'sc': W1 returns the current word; 'stale': W1 may also say "go" when
                         # the current word is full or closed (line 602: nothing rests on freshness)
    fine=True,           # full step granularity; False = the reduced mode (README)
    T=2,                 # scan threads: 2 = one per slot, concurrent; 1 = one strided thread
    max_pass=3,          # passes launched before exit passes
    grants=(1, 0),       # credit granted or not, chosen by the CPU per pass
    late0=False,         # also allow late_ok = 0 (with no grant: "counters-only pass", line 425)
    scan_fail=0,         # how many times the scan kernel may fail to launch (P4, line 436)
    exit=False,          # allow the exit sequence (final) at any pass boundary
    exit_extra=1,        # extra closing passes "while PENDING > 0" (line 810)
    exit_nofit=False,    # at exit, staged records may not fit the queue (DROP_EXIT_QUEUE_FULL)
    ignore=(),           # violation kinds that are counted and explored past
    normalize=True,      # dead-value elimination (README): after a take the slot's payload is
                         # replaced by POISON, and at consume the pass-scoped words and staging
                         # are zeroed.  A read of a dead value is itself reported as a violation
                         # (dead_payload_read, stale_tag_read), so nothing can hide behind it.
    a9=True,             # keep the ghost needed for the A9 check (committed-at-peek mask)
)
DEFAULTS.update(READINGS)
DEFAULTS.update(MUTATIONS)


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
    CAP = c['CAP']; PW = c['PW']; ATT = tuple(c['writers']); NW = len(ATT); NB = 2
    COUNT_BITS = c['COUNT_BITS']; LAP_BITS = c['LAP_BITS']
    assert 1 <= PW <= 2 and CAP >= 1
    # ---- the reservation word, 2.3:  COUNT | LAP | CLOSED | BUF  (BUF narrowed to one bit)
    BUFMASK = 1
    CLOSEDBIT = 2
    LAP_SHIFT = 2
    LAPMASK = (1 << LAP_BITS) - 1
    COUNT_SHIFT = LAP_SHIFT + LAP_BITS
    WBITS = COUNT_SHIFT + COUNT_BITS
    assert WBITS <= 8, 'the word must fit one state byte'
    assert not (c['mut_plain_seal'] and WBITS > 7)
    WMASK = (1 << WBITS) - 1              # a carry out of COUNT leaves the word
    LOWMASK = (1 << COUNT_SHIFT) - 1
    ADD = 1 << COUNT_SHIFT                # the writer's 0x10000
    FINE = c['fine']; STALE = c['hint'] == 'stale'; T = c['T']
    MAXPASS = c['max_pass']; GRANTS = tuple(c['grants']); LATE0 = c['late0']
    SCANFAIL = c['scan_fail']; EXIT = c['exit']; EXIT_EXTRA = c['exit_extra']; NOFIT = c['exit_nofit']
    O1_AS_S = c['o1_as_s']; OPEN_PEEK = c['open_gauge'] == 'peek'; R_ANY = c['r_any']
    O2_LATE = c['o2_late']; HOLD_RESET = c['hold_reset']; CO_NOSCAN = c['co_noscan']
    NOQUIET = c['mut_noquiet']; PLAIN_TAKE = c['mut_plain_take']; COMMIT_FIRST = c['mut_commit_first']
    NOINFLIGHT = c['mut_no_inflight']; NOLAPCMP = c['mut_nolapcmp']; PLAIN_SEAL = c['mut_plain_seal']
    IGN = frozenset(c['ignore'])
    NORM = c['normalize']; A9 = c['a9']
    TOK = []
    t0 = 0
    for a in ATT:
        TOK.append(t0)
        t0 += a
    NTOK = t0
    assert NTOK < 16, 'the delivered-token ghost holds 16 tokens'
    TOKOVR = [0]                           # token override for probe attempts (liveness only)

    # ---- state layout
    names = []

    def fld(name, n=1):
        off = len(names)
        if n == 1:
            names.append(name)
        else:
            names.extend('%s[%d]' % (name, k) for k in range(n))
        return off
    W = fld('W')
    CM = fld('commit', NB * CAP)            # 0, or 1 + the LAP bits the reservation returned
    PY = fld('pay', NB * CAP * PW)          # token of the storing attempt
    CF = fld('ctr_FULL'); CC = fld('ctr_CLOSED')
    CLOSED = fld('rs.closed'); HOLD = fld('rs.hold'); HELDQ = fld('rs.heldq')
    ST = fld('rs.state', NB); LAP = fld('rs.lap', NB); N = fld('rs.n', NB)
    DONE = fld('rs.done', NB); EP = fld('rs.ep', NB); EPOCH = fld('rs.epoch')
    JPASS = fld('rs.job_pass'); JBUF = fld('rs.job_buf'); JKIND = fld('rs.job_kind')
    SPASS = fld('rs.scan_pass')
    RES = fld('rs.reserved'); OVB = fld('rs.over_burst'); OVQ = fld('rs.over_queue')
    OVP = fld('rs.over_pending'); CLC = fld('rs.closed_cur')
    FTAKE = fld('TAKE_FAULT'); FCHAIN = fld('CHAIN_FAULT'); FTAG = fld('TAG_MISMATCH')
    STAG = fld('stg.tag', CAP); SPAY = fld('stg.pay', CAP * PW)
    HROW = fld('hdr.row'); HPEEK = fld('hdr.peek'); HPOST = fld('hdr.count_after_action')
    PHASE = fld('phase'); PASSNO = fld('pass'); PG = fld('p.grant'); PL = fld('p.late_ok')
    PF = fld('p.final'); PS = fld('p.scan_enqueued'); PKIND = fld('p.kind')
    SCPC = fld('scan.pc', CAP); SCX = fld('scan.x', CAP)
    SEALX = fld('seal.loaded')              # mut_plain_seal only: the word the seal loaded, + 1
    FAILS = fld('cpu.scan_fails'); EXST = fld('cpu.exit_stage'); EXTRA = fld('cpu.exit_extra')
    EXBAD = fld('cpu.exit_scan_failed')
    ENQ = fld('ENQUEUED'); DROPX = fld('DROP_EXIT_QUEUE_FULL'); LOSTX = fld('LOST_PENDING_AT_EXIT')
    LASTEP = fld('cpu.last_first_epoch+1'); BOUND = fld('IN_FLIGHT_BOUND'); TKP = fld('g.taken_this_pass')
    GLAP = fld('g.lap', NB); GRES = fld('g.reserver', NB * CAP); GTK = fld('g.taken', NB * CAP)
    GMARK = fld('g.committed_at_peek'); GMOVED = fld('g.counted_since_peek')
    GATT = fld('g.attempts'); GRESV = fld('g.reservations'); GTAKES = fld('g.takes')
    GUNC = fld('g.unconsumed', CAP); GBAD = fld('g.bad', CAP); GDEL = fld('g.delivered', 2)
    GWR = fld('g.tag_written_this_pass', CAP)
    WR = fld('writer', NW * WSZ)
    SIZE = len(names)

    cov = defaultdict(int)
    stats = defaultdict(int)

    def viol(kind, msg=''):
        if kind in IGN:
            stats[kind] += 1
            return
        raise Viol(kind, msg)

    def init():
        b = bytearray(SIZE)
        for w in range(NW):
            b[WR + w * WSZ + 1] = PC_W1 if ATT[w] > 0 else PC_DONE
        return bytes(b)

    # ------------------------------------------------------------------ formatting
    def fw(v):
        cnt = v >> COUNT_SHIFT
        if v & CLOSEDBIT:
            return '[CLOSED count=%d]' % cnt
        return '[open buf=%d lapbits=%d count=%d]' % (v & BUFMASK, (v >> LAP_SHIFT) & LAPMASK, cnt)

    def fmt(s):
        o = []
        o.append('  W=%s  ctr FULL=%d CLOSED=%d' % (fw(s[W]), s[CF], s[CC]))
        for q in range(NB):
            sl = []
            for i in range(CAP):
                k = q * CAP + i
                cm = s[CM + k]
                sl.append('slot%d{commit=%s pay=%s}' % (
                    i, '0' if cm == 0 else 'lapbits%d' % (cm - 1),
                    ','.join('dead' if s[PY + k * PW + j] == POISON else str(s[PY + k * PW + j])
                             for j in range(PW))))
            o.append('  buf%d %-7s lap=%d n=%d done=%d ep=%d | true lap=%d reservers=%s taken=%s | %s' % (
                q, STN[s[ST + q]], s[LAP + q], s[N + q], s[DONE + q], s[EP + q], s[GLAP + q],
                [s[GRES + q * CAP + i] for i in range(CAP)],
                [s[GTK + q * CAP + i] for i in range(CAP)], ' '.join(sl)))
        o.append('  rs: closed=%d hold=%d heldq=%d epoch=%d job=%s(buf%d) job_pass=%d scan_pass=%d | '
                 'reserved=%d over_burst=%d over_queue=%d over_pending=%d closed_cur=%d | '
                 'TAKE_FAULT=%d CHAIN_FAULT=%d' % (
                     s[CLOSED], s[HOLD], s[HELDQ], s[EPOCH], JN[s[JKIND]], s[JBUF], s[JPASS],
                     s[SPASS], s[RES], s[OVB], s[OVQ], s[OVP], s[CLC], s[FTAKE], s[FCHAIN]))
        o.append('  reader: phase=%s pass=%d grant=%d late_ok=%d final=%d scan_enqueued=%d row=%s '
                 'staging tags=%s pay=%s | CPU: ENQUEUED=%d DROP_EXIT=%d LOST_AT_EXIT=%d exit_stage=%d' % (
                     PHN[s[PHASE]], s[PASSNO], s[PG], s[PL], s[PF], s[PS], ROWN[s[HROW]],
                     [s[STAG + i] for i in range(CAP)],
                     [s[SPAY + i] for i in range(CAP * PW)], s[ENQ], s[DROPX], s[LOSTX], s[EXST]))
        ws = []
        for w in range(NW):
            base = WR + w * WSZ
            pc = s[base + 1]
            if pc == PC_DONE:
                ws.append('w%d done' % w)
            else:
                pn = {PC_W1: 'W1', PC_F1: 'F1', PC_F2: 'F2', PC_W2: 'W2', PC_W4: 'W4'}.get(pc, 'W3')
                h = ''
                if pc >= PC_W3:
                    h = ' holds (buf%d, slot%d, lapbits%d, true lap %d)' % (
                        s[base + 2], s[base + 3], s[base + 4], s[base + 5])
                ws.append('w%d attempt %d/%d at %s%s' % (w, s[base] + 1, ATT[w], pn, h))
        o.append('  writers: ' + '; '.join(ws))
        o.append('  ghost: attempts counted=%d reservations=%d takes=%d delivered tokens=%s' % (
            s[GATT], s[GRESV], s[GTAKES],
            [t for t in range(16) if s[GDEL + (t >> 3)] & (1 << (t & 7))]))
        return '\n'.join(o)

    # ------------------------------------------------------------------ writers (3.2)
    def end_attempt(b, base, w):
        a = b[base] + 1
        b[base] = a
        b[base + 1] = PC_W1 if a < ATT[w] else PC_DONE
        b[base + 2] = 0; b[base + 3] = 0; b[base + 4] = 0; b[base + 5] = 0

    def count_op(b):
        b[GATT] += 1
        if b[PHASE] != PH_IDLE:
            b[GMOVED] = 1

    def do_f(b, base, w, pc):
        if pc == PC_F1:
            b[CF] += 1                      # F1: red on ctr FULL (line 317)
            cov['writer: F1 counted FULL'] += 1
        else:
            b[CC] += 1                      # F2: red on ctr CLOSED (line 318)
            cov['writer: F2 counted CLOSED'] += 1
        count_op(b)
        end_attempt(b, base, w)

    def store_payload(b, base, w, j):
        bf = b[base + 2]
        k = bf * CAP + b[base + 3]
        if b[base + 5] != b[GLAP + bf]:
            viol('stale_store', 'writer %d stores payload into (buf%d, slot%d) reserved in true lap %d, '
                 'but the buffer is now in true lap %d' % (w, bf, b[base + 3], b[base + 5], b[GLAP + bf]))
        b[PY + k * PW + j] = TOKOVR[0] or (TOK[w] + b[base] + 1)

    def wstep(b, w, stale):
        base = WR + w * WSZ
        pc = b[base + 1]
        if pc == PC_W1:                     # W1: ld.relaxed.gpu, a hint (line 312)
            v = b[W]
            if stale:
                nxt = PC_W2
                cov['writer: W1 stale hint says go although the word is full or closed'] += 1
            elif v & CLOSEDBIT:
                nxt = PC_F2
            elif (v >> COUNT_SHIFT) >= CAP:
                nxt = PC_F1
            else:
                nxt = PC_W2
            if FINE or nxt == PC_W2:
                b[base + 1] = nxt
            else:
                do_f(b, base, w, nxt)
        elif pc == PC_F1 or pc == PC_F2:
            do_f(b, base, w, pc)
        elif pc == PC_W2:                   # W2: atom.acq_rel.add, one read-modify-write (line 313)
            o = b[W]
            b[W] = (o + ADD) & WMASK
            count_op(b)
            if o & CLOSEDBIT:
                cov['writer: W2 on a closed word (-EAGAIN, counted by the word)'] += 1
                end_attempt(b, base, w)
            else:
                i = o >> COUNT_SHIFT
                if i >= CAP:
                    cov['writer: W2 overshoot (-ENOSPC, counted by the word)'] += 1
                    end_attempt(b, base, w)
                else:
                    bf = o & BUFMASK
                    k = bf * CAP + i
                    tok = TOKOVR[0] or (TOK[w] + b[base] + 1)
                    if b[GRES + k]:
                        viol('dup_slot', 'writer %d (token %d) reserves (buf%d, true lap %d, slot%d), '
                             'already reserved in that lap by token %d' % (
                                 w, tok, bf, b[GLAP + bf], i, b[GRES + k]))
                    b[GRES + k] = tok
                    b[GRESV] += 1
                    b[base + 2] = bf; b[base + 3] = i
                    b[base + 4] = (o >> LAP_SHIFT) & LAPMASK
                    b[base + 5] = b[GLAP + bf]
                    b[base + 1] = PC_W4 if (COMMIT_FIRST or not FINE) else PC_W3
                    cov['writer: W2 reserved a slot'] += 1
        elif PC_W3 <= pc < PC_W3 + PW:      # W3: weak 8-byte stores (line 314)
            j = pc - PC_W3
            store_payload(b, base, w, j)
            if j + 1 < PW:
                b[base + 1] = pc + 1
            elif COMMIT_FIRST:
                end_attempt(b, base, w)
            else:
                b[base + 1] = PC_W4
        elif pc == PC_W4:                   # W4: st.release of the commit word (line 315)
            bf = b[base + 2]
            k = bf * CAP + b[base + 3]
            if not FINE:
                for j in range(PW):
                    store_payload(b, base, w, j)
            elif b[base + 5] != b[GLAP + bf]:
                viol('stale_store', 'writer %d commits into (buf%d, slot%d) reserved in true lap %d, '
                     'but the buffer is now in true lap %d' % (w, bf, b[base + 3], b[base + 5], b[GLAP + bf]))
            b[CM + k] = 1 + b[base + 4]
            cov['writer: W4 commit'] += 1
            if COMMIT_FIRST and FINE:
                b[base + 1] = PC_W3
            else:
                end_attempt(b, base, w)
        else:
            raise ModelError('writer pc %d' % pc)

    # ------------------------------------------------------------------ switch kernel (4.3)
    def set_job(b, kind, buf):
        b[JKIND] = kind
        b[JBUF] = buf if kind else 0
        b[JPASS] = b[PASSNO]

    def o2_job(b):                          # "RESCAN of a pending buffer, alternating" (line 486)
        if O2_LATE and not b[PL]:
            return J_NONE, 0
        p0 = b[ST] == RETIRED and b[DONE] < b[N]
        p1 = b[ST + 1] == RETIRED and b[DONE + 1] < b[N + 1]
        if p0 and p1:
            last = b[JBUF] if b[JKIND] != J_NONE else 1
            return J_RESCAN, 1 - last
        if p0:
            return J_RESCAN, 0
        if p1:
            return J_RESCAN, 1
        return J_NONE, 0

    def offer(b, q, what):                  # ghost: a buffer is offered to writers
        for i in range(CAP):
            k = q * CAP + i
            if b[GRES + k] and not b[GTK + k]:
                viol('early_offer', '%s offers buf%d although slot%d of its last lap (reserved by '
                     'token %d) was not taken' % (what, q, i, b[GRES + k]))
            if b[CM + k]:
                viol('dirty_offer', '%s offers buf%d although the commit word of slot%d is not 0' % (what, q, i))
            b[GRES + k] = 0
            b[GTK + k] = 0
        b[GLAP + q] += 1

    def launch(b, g, l, f, sc, pkind):
        # CPU P1-P3 (the choices), then the switch thread's steps 1, 2 and the peek of step 3.
        b[PASSNO] += 1
        if not sc:
            b[FAILS] += 1
            if pkind:
                b[EXBAD] = 1
        elif CO_NOSCAN and not g and not l and not f:
            sc = 0                           # reading co_noscan: no scan kernel in a counters-only pass
        b[PG] = g; b[PL] = l; b[PF] = f; b[PS] = sc; b[PKIND] = pkind
        if pkind and b[EXST] == 0:
            b[EXST] = 1
        bound = CAP if (g or f) else 0      # IN_FLIGHT_BOUND (line 439): granted shards x CAP + late reserve
        if b[ST] == RETIRED:
            bound += b[N] - b[DONE]
        if b[ST + 1] == RETIRED:
            bound += b[N + 1] - b[DONE + 1]
        b[BOUND] = bound
        b[TKP] = 0
        jk = b[JKIND]                        # step 1 (line 467)
        notrun = jk != J_NONE and b[SPASS] != b[JPASS]
        rapp = notrun and (jk == J_FIRST or R_ANY)
        for q in (0, 1):                     # step 2, the quiet test (line 469)
            if b[ST + q] == RETIRED and (NOQUIET or b[DONE + q] == b[N + q]):
                b[ST + q] = FREE
        pk = b[W]                            # step 3: peek = ld.relaxed.gpu of W[s] (line 470)
        b[HPEEK] = pk
        cnt = pk >> COUNT_SHIFT
        if A9:
            m = 0
            for k in range(NB * CAP):
                if b[CM + k]:
                    m |= 1 << k
            b[GMARK] = m
        b[GMOVED] = 0
        if not b[CLOSED]:
            A = pk & BUFMASK
            O = 1 - A
            so = b[ST + O]
            pend_o = so == RETIRED           # after step 2 a RETIRED buffer has done < n
            if f:
                row = R_X
            elif rapp:
                row = R_R
            elif so == FREE and cnt > 0 and g:
                row = R_S
            elif cnt == 0:
                row = R_E
            elif so == FREE and not g:
                row = R_H
            elif pend_o and ((cnt < CAP and b[HOLD] < 2) or not g):
                row = R_B1
            elif pend_o and g and (cnt >= CAP or b[HOLD] >= 2):
                row = R_B2
            else:
                raise ModelError('no row of 4.3 matches an open word: other buffer %s cnt=%d grant=%d' % (
                    STN[so], cnt, g))
        else:
            if rapp:
                row = R_R
            elif (b[ST] == FREE or b[ST + 1] == FREE) and not f:
                row = R_O1
            else:
                row = R_O2
        b[HROW] = row
        cov['row ' + ROWN[row]] += 1
        if (row == R_X or row == R_S or row == R_B2 or row == R_O1
                or ((row == R_H or row == R_B1) and cnt > CAP) or (row == R_O2 and cnt > 0)):
            b[PHASE] = PH_ACT                # the exchange / the CLAMP is a separate atomic step
            return
        # rows that do not write the word: bookkeeping is local to the switch thread
        A = pk & BUFMASK
        O = 1 - A
        if row == R_R:                       # "no seal; the same job again" (line 479)
            b[JPASS] = b[PASSNO]
        elif row == R_E:
            if b[ST + O] == RETIRED and l:
                set_job(b, J_RESCAN, O)
            else:
                set_job(b, J_NONE, 0)
        elif row == R_H:
            b[HELDQ] = 1
            set_job(b, J_NONE, 0)
        elif row == R_B1:
            if b[HOLD] < 2:
                b[HOLD] += 1                 # saturates at 2: only "< 2" and ">= 2" are tested
            if l:
                set_job(b, J_RESCAN, O)
            else:
                set_job(b, J_NONE, 0)
        else:                                # R_O2 with COUNT(peek) = 0
            k, q = o2_job(b)
            set_job(b, k, q)
        b[HPOST] = 0 if b[CLOSED] else cnt
        start_scan(b)

    def act(b):
        row = b[HROW]
        pk = b[HPEEK]
        A = pk & BUFMASK
        O = 1 - A
        if PLAIN_SEAL and (row == R_S or row == R_B2 or row == R_X):
            if b[SEALX] == 0:                # mutation: first half, a load
                b[SEALX] = b[W] + 1
                return
            cur = b[SEALX] - 1               # second half, a store: adds in between are lost
            b[SEALX] = 0
        else:
            cur = b[W]
        oc = cur >> COUNT_SHIFT
        post = 0
        if row == R_S or row == R_B2 or row == R_X:
            if row == R_S:                   # SWITCH: open, BUF = O, LAP = lap[O] + 1, COUNT 0
                b[W] = O | (((b[LAP + O] + 1) & LAPMASK) << LAP_SHIFT)
            else:                            # CLOSE: CLOSED, COUNT 0
                b[W] = (cur & LOWMASK) | CLOSEDBIT
            nA = oc if oc < CAP else CAP
            ov = oc - nA
            b[N + A] = nA
            b[RES] += nA
            if row == R_S:
                if b[HELDQ]:
                    b[OVQ] += ov
                else:
                    b[OVB] += ov
            else:
                b[OVP] += ov
            b[ST + A] = RETIRED
            b[EP + A] = b[EPOCH]
            b[DONE + A] = 0
            if row == R_S:
                offer(b, O, 'SWITCH (row S)')
                b[LAP + O] += 1
                b[ST + O] = ACTIVE
                b[EPOCH] += 1
                b[HOLD] = 0
                b[HELDQ] = 0
            else:
                b[CLOSED] = 1
                if HOLD_RESET:
                    b[HOLD] = 0
                    b[HELDQ] = 0
            set_job(b, J_FIRST, A)
        elif row == R_H or row == R_B1:      # CLAMP (line 488): cas [W], peek, peek with COUNT = CAP
            cp = pk >> COUNT_SHIFT
            if cur == pk:
                b[W] = (pk & LOWMASK) | (CAP << COUNT_SHIFT)
                if row == R_B1 and b[PG]:
                    b[OVP] += cp - CAP
                else:
                    b[OVQ] += cp - CAP
                post = CAP
                cov['CLAMP succeeded'] += 1
            else:
                post = cp
                cov['CLAMP failed (an add landed after the peek)'] += 1
            if row == R_H:
                b[HELDQ] = 1
                set_job(b, J_NONE, 0)
            else:
                if b[HOLD] < 2:
                    b[HOLD] += 1
                if b[PL]:
                    set_job(b, J_RESCAN, O)
                else:
                    set_job(b, J_NONE, 0)
        elif row == R_O1:                    # REOPEN: open, BUF = it, LAP = its lap + 1, COUNT 0
            f0 = b[ST] == FREE
            f1 = b[ST + 1] == FREE
            if f0 and f1:
                cov['row O1 with both buffers FREE (the choice is not specified)'] += 1
            it = 0 if f0 else 1
            other = 1 - it
            b[W] = it | (((b[LAP + it] + 1) & LAPMASK) << LAP_SHIFT)
            b[CLC] += oc
            b[EPOCH] += 1
            b[CLOSED] = 0
            offer(b, it, 'REOPEN (row O1)')
            if O1_AS_S:
                b[LAP + it] += 1
                b[ST + it] = ACTIVE
            if b[ST + other] == RETIRED and b[PL]:
                set_job(b, J_RESCAN, other)
            else:
                set_job(b, J_NONE, 0)
        elif row == R_O2:                    # STAY, harvest: CLOSED, COUNT 0
            b[W] = cur & LOWMASK
            b[CLC] += oc
            k, q = o2_job(b)
            set_job(b, k, q)
        else:
            raise ModelError('act on row %s' % ROWN[row])
        b[HPOST] = post
        start_scan(b)

    def start_scan(b):
        if not b[PS]:                        # P4: the scan kernel was not launched
            cov['scan kernel not launched (P4)'] += 1
            b[PHASE] = PH_CONS
            return
        nj = b[N + b[JBUF]] if b[JKIND] else 0
        anyw = False
        for i in range(CAP):
            b[SCX + i] = 0
            b[GWR + i] = 0
            if i < nj:
                b[SCPC + i] = SC_LOAD
                anyw = True
            else:
                b[SCPC + i] = SC_END
        if anyw:
            b[PHASE] = PH_SCAN
        else:
            b[SPASS] = b[PASSNO]             # the thread for (s, 0) stores scan_pass (line 520)
            b[PHASE] = PH_CONS

    # ------------------------------------------------------------------ scan kernel (4.4)
    def stg_touch(b, i):
        if b[GUNC + i]:
            viol('staging_overwritten', 'the scan writes staging slot %d, which still holds a taken '
                 'record the CPU has not read' % i)
            b[GUNC + i] = 0

    def copy_word(b, i, k, j):
        v = b[PY + k * PW + j]
        if v == POISON:
            viol('dead_payload_read', 'the scan copies payload word %d of slot %d, which was taken earlier '
                 'and not stored since' % (j, i))
        b[SPAY + i * PW + j] = v

    def scan(b, i):
        pc = b[SCPC + i]
        q = b[JBUF]
        k = q * CAP + i
        if pc == SC_LOAD:                    # x = ld.acquire of the commit word (line 508)
            x = b[CM + k]
            if x == 1 + (b[LAP + q] & LAPMASK) or (NOLAPCMP and x):
                b[SCX + i] = x
                cov['scan: read a commit word of this lap'] += 1
                if FINE:
                    b[SCPC + i] = SC_COPY
                else:
                    stg_touch(b, i)
                    for j in range(PW):
                        copy_word(b, i, k, j)
                    b[SCPC + i] = SC_CAS
            elif x == 0:                     # not committed yet, or taken earlier: never wait
                stg_touch(b, i)
                b[STAG + i] = 0
                b[GWR + i] = 1
                b[SCPC + i] = SC_END
                cov['scan: commit word 0 (hole, or taken earlier)'] += 1
            else:                            # bit 63 set and the LAP field differs (line 515)
                stg_touch(b, i)
                b[STAG + i] = 0
                b[GWR + i] = 1
                if b[FCHAIN] < 9:
                    b[FCHAIN] += 1
                b[SCPC + i] = SC_END
                cov['scan: CHAIN_FAULT'] += 1
        elif SC_COPY <= pc < SC_COPY + PW:   # copy w payload words to staging (line 510)
            j = pc - SC_COPY
            stg_touch(b, i)
            copy_word(b, i, k, j)
            b[SCPC + i] = pc + 1 if j + 1 < PW else SC_CAS
        elif pc == SC_CAS:                   # y = atom.cas [slot], x, 0: the take (line 511)
            if PLAIN_TAKE or b[CM + k] == b[SCX + i]:
                b[CM + k] = 0
                if b[GTK + k]:
                    viol('double_take', '(buf%d, slot%d) is taken a second time in true lap %d' % (q, i, b[GLAP + q]))
                tok = b[GRES + k]
                p0 = b[SPAY + i * PW]
                bad = 0
                for j in range(1, PW):
                    if b[SPAY + i * PW + j] != p0:
                        bad = 1
                if bad:
                    viol('torn_record', 'the record taken from (buf%d, slot%d) has payload words of '
                         'different attempts: %s' % (q, i, [b[SPAY + i * PW + j] for j in range(PW)]))
                elif p0 != tok:
                    bad = 1
                    viol('foreign_record', 'the record taken from (buf%d, slot%d) carries token %d; the '
                         'reserver of that slot in true lap %d is token %d' % (q, i, p0, b[GLAP + q], tok))
                b[GTK + k] = 1
                b[STAG + i] = 1
                b[GWR + i] = 1
                b[GUNC + i] = 1
                b[GBAD + i] = bad
                b[GMARK] &= ~(1 << k)
                if NORM:
                    for j in range(PW):
                        b[PY + k * PW + j] = POISON
                b[TKP] += 1
                if b[TKP] > b[BOUND]:
                    viol('in_flight_bound', 'this pass took %d records, IN_FLIGHT_BOUND is %d' % (b[TKP], b[BOUND]))
                if not b[PL] and not b[PG] and not b[PF]:
                    viol('counters_only_pass_takes', 'a pass launched with no grant and late_ok = 0 ("a counters-only '
                         'pass", 4.2 P1) took a record: row %s, job %s(buf%d)' % (ROWN[b[HROW]], JN[b[JKIND]], q))
                cov['scan: take succeeded'] += 1
                if FINE:
                    b[SCPC + i] = SC_ADD
                else:
                    b[DONE + q] += 1
                    b[GTAKES] += 1
                    b[SCPC + i] = SC_END
            else:                            # TAKE_FAULT (line 513)
                stg_touch(b, i)
                b[STAG + i] = 0
                b[GWR + i] = 1
                if b[FTAKE] < 9:
                    b[FTAKE] += 1
                b[SCPC + i] = SC_END
                cov['scan: TAKE_FAULT'] += 1
        elif pc == SC_ADD:                   # red on done[s][b] (line 512)
            b[DONE + q] += 1
            b[GTAKES] += 1
            b[SCPC + i] = SC_END
        else:
            raise ModelError('scan pc %d' % pc)
        for t in range(CAP):
            if b[SCPC + t] != SC_END:
                return
        b[SPASS] = b[PASSNO]
        b[PHASE] = PH_CONS

    # ------------------------------------------------------------------ CPU consume (4.2 P5, P6)
    def pending_now(b):
        p = 0
        if b[ST] == RETIRED:
            p += b[N] - b[DONE]
        if b[ST + 1] == RETIRED:
            p += b[N + 1] - b[DONE + 1]
        return p

    def published_attempts(b):
        pk = b[HPEEK]
        if OPEN_PEEK:
            opn = 0 if (pk & CLOSEDBIT) else (pk >> COUNT_SHIFT)
        else:
            opn = b[HPOST]
        return b[RES] + opn + b[OVB] + b[OVQ] + b[OVP] + b[CF] + b[CLC] + b[CC], opn

    def consume(b, fit, rep):
        row = b[HROW]
        ran = b[PS]
        q = b[JBUF]
        got = 0
        if ran and b[JKIND] != J_NONE:       # tags 0 .. n-1 of the job named in this pass's header
            for i in range(b[N + q]):
                if not b[GWR + i]:
                    viol('stale_tag_read', 'the CPU reads staging tag %d, which this pass\'s scan did not write' % i)
                if b[STAG + i]:
                    got += 1
                    tok = b[SPAY + i * PW]
                    if b[GBAD + i]:
                        viol('bad_record_delivered', 'the CPU enqueues the record of staging slot %d, payload %s, '
                             'TAKE_FAULT=%d CHAIN_FAULT=%d' % (
                                 i, [b[SPAY + i * PW + j] for j in range(PW)], b[FTAKE], b[FCHAIN]))
                    if tok < 16:
                        if b[GDEL + (tok >> 3)] & (1 << (tok & 7)):
                            viol('duplicate_delivery', 'the record of token %d is delivered a second time, '
                                 'TAKE_FAULT=%d CHAIN_FAULT=%d' % (tok, b[FTAKE], b[FCHAIN]))
                        b[GDEL + (tok >> 3)] |= 1 << (tok & 7)
                    b[GUNC + i] = 0
                    b[GBAD + i] = 0
            if b[JKIND] == J_FIRST and got:
                e1 = b[EP + q] + 1
                if e1 <= b[LASTEP]:
                    viol('frame_order', 'a FIRST frame of epoch %d follows one of epoch %d' % (e1 - 1, b[LASTEP] - 1))
                b[LASTEP] = e1
            if fit:
                b[ENQ] += got
            else:
                b[DROPX] += got
        for i in range(CAP):
            if b[GUNC + i]:
                viol('staging_unread', 'staging slot %d holds a taken record that this consume did not read' % i)
                b[GUNC + i] = 0
        pend = pending_now(b)
        if b[RES] != b[ENQ] + b[DROPX] + pend:
            viol('ID3', 'RESERVED=%d but ENQUEUED=%d + DROP_EXIT_QUEUE_FULL=%d + PENDING=%d with no pass in flight' % (
                b[RES], b[ENQ], b[DROPX], pend))
        pk = b[HPEEK]
        was_open = not (pk & CLOSEDBIT)
        cnt = pk >> COUNT_SHIFT
        sealed = row == R_S or row == R_B2 or row == R_X
        complete = (bool(ran) and ((was_open and cnt == 0) or (sealed and got == b[N + q]))
                    and not b[CLOSED] and row != R_H and row != R_B1 and pend == 0)
        pub, opn = published_attempts(b)
        if complete:                         # P6 (line 451-455)
            cov['complete pass (P6), row ' + ROWN[row]] += 1
            if b[GMARK]:
                viol('A9_cover', 'the pass is complete by P6 but a record committed before its peek is not taken '
                     '(mask %d)' % b[GMARK])
            if not b[GMOVED] and pub != b[GATT]:
                viol('ID1_complete', 'no attempt was counted since the peek and the pass is complete (row %s), but '
                     'RESERVED=%d + OPEN=%d + DROP_FULL=%d + DROP_CLOSED=%d = %d and the attempts made are %d' % (
                         ROWN[row], b[RES], opn, b[OVB] + b[OVQ] + b[OVP] + b[CF], b[CLC] + b[CC], pub, b[GATT]))
        elif not b[GMOVED]:
            if pub != b[GATT]:
                cov['note: published ATTEMPTS inexact after a quiet pass that is not complete (row %s)' % ROWN[row]] += 1
            else:
                cov['note: published ATTEMPTS exact after a quiet pass that is not complete (row %s)' % ROWN[row]] += 1
        if not ran:
            cov['consume: headers only (scan not launched)'] += 1
        b[GMARK] = 0
        if NORM:                             # the pass is over: its parameters and staging are dead
            for i in range(CAP):
                b[STAG + i] = 0
                b[SCX + i] = 0
                b[GWR + i] = 0
            for i in range(CAP * PW):
                b[SPAY + i] = 0
            b[HPEEK] = 0; b[HPOST] = 0; b[HROW] = 0
            b[PG] = 0; b[PL] = 0; b[PF] = 0; b[PS] = 0; b[BOUND] = 0; b[TKP] = 0
        pkd = b[PKIND]
        if pkd == 1:                         # a closing pass (6.4, line 809-811)
            b[GMOVED] = 0
            if rep:
                b[EXST] = 1
                b[EXTRA] += 1
            else:
                b[EXST] = 2
            b[PHASE] = PH_IDLE
            if NORM:
                b[PKIND] = 0
        elif pkd == 2:                       # the counting pass
            b[LOSTX] = pend
            b[EXST] = 4
            b[PHASE] = PH_END
            cov['exit sequence finished'] += 1
            if not b[EXBAD]:                 # "then the identity closes exactly" (line 813-814)
                tot = b[RES] + b[OVB] + b[OVQ] + b[OVP] + b[CF] + b[CLC] + b[CC]
                if not b[GMOVED] and tot != b[GATT]:
                    viol('ID1_exit', 'after a completed exit delivery RESERVED + drops = %d, attempts made = %d, '
                         'word %s' % (tot, b[GATT], fw(b[W])))
            b[GMOVED] = 0
        else:
            b[GMOVED] = 0
            b[PHASE] = PH_IDLE

    def abandon(b, g):
        # mutation mut_no_inflight: the CPU gives up on the unconsumed pass and launches the next
        for i in range(CAP):
            if b[GUNC + i]:
                viol('taken_record_lost', 'the CPU launches pass %d without having read pass %d; staging slot %d '
                     'holds a taken record' % (b[PASSNO] + 1, b[PASSNO], i))
                b[GUNC + i] = 0
        launch(b, g, 1, 0, 1, 0)

    # ------------------------------------------------------------------ invariants in every state
    def check(b):
        w = b[W]
        cnt = w >> COUNT_SHIFT
        closed = w & CLOSEDBIT
        if b[SEALX] == 0 and b[GATT] != b[RES] + b[OVB] + b[OVQ] + b[OVP] + b[CLC] + cnt + b[CF] + b[CC]:
            viol('D1', 'attempts counted by writers = %d, but reserved + overshoot + closed_cur + COUNT(W) + ctr = %d' % (
                b[GATT], b[RES] + b[OVB] + b[OVQ] + b[OVP] + b[CLC] + cnt + b[CF] + b[CC]))
        if b[SEALX] == 0 and b[GRESV] != b[RES] + (0 if closed else (cnt if cnt < CAP else CAP)):
            viol('D2', 'slots handed out = %d, but reserved + min(COUNT, CAP) of the open word = %d' % (
                b[GRESV], b[RES] + (0 if closed else (cnt if cnt < CAP else CAP))))
        p = 0
        if b[ST] == RETIRED:
            p += b[N] - b[DONE]
        if b[ST + 1] == RETIRED:
            p += b[N + 1] - b[DONE + 1]
        if b[RES] != b[GTAKES] + p:
            viol('D3', 'reserved = %d, but takes + pending of retired buffers = %d + %d' % (b[RES], b[GTAKES], p))
        if b[FTAKE]:
            viol('TAKE_FAULT', 'TAKE_FAULT = %d' % b[FTAKE])
        if b[FCHAIN]:
            viol('CHAIN_FAULT', 'CHAIN_FAULT = %d' % b[FCHAIN])
        if (closed != 0) != (b[CLOSED] != 0):
            viol('D5', 'rs.closed disagrees with the word')
        if not closed:
            bf = w & BUFMASK
            if ((w >> LAP_SHIFT) & LAPMASK) != (b[GLAP + bf] & LAPMASK):
                viol('D5', 'the LAP bits of the word are not those of the open buffer\'s true lap')

    # ------------------------------------------------------------------ moves
    def moves(s):
        mv = []
        ph = s[PHASE]
        if ph == PH_END:
            return mv
        base = WR
        for w in range(NW):
            pc = s[base + 1]
            if pc != PC_DONE:
                mv.append((0, w, 0))
                if STALE and pc == PC_W1:
                    v = s[W]
                    if (v & CLOSEDBIT) or (v >> COUNT_SHIFT) >= CAP:
                        mv.append((0, w, 1))
            base += WSZ
        if ph == PH_IDLE:
            ex = s[EXST]
            fail = s[FAILS] < SCANFAIL
            if ex == 0:
                if s[PASSNO] < MAXPASS:
                    for g in GRANTS:
                        mv.append((1, g, 1, 0, 1, 0))
                        if LATE0 and g == 0:
                            mv.append((1, 0, 0, 0, 1, 0))
                    if fail:
                        for g in GRANTS:
                            mv.append((1, g, 1, 0, 0, 0))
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
        elif ph == PH_ACT:
            mv.append((2,))
        elif ph == PH_SCAN:
            for i in range(CAP):
                if s[SCPC + i] != SC_END:
                    mv.append((3, i))
                    if T == 1:
                        break
        elif ph == PH_CONS:
            pkd = s[PKIND]
            fits = (1,)
            if pkd and NOFIT and s[PS]:
                for i in range(CAP):
                    if s[GUNC + i]:
                        fits = (1, 0)
                        break
            for fit in fits:
                mv.append((4, fit, 0))
                if pkd == 1 and s[EXTRA] < EXIT_EXTRA:
                    p = 0
                    if s[ST] == RETIRED:
                        p += s[N] - s[DONE]
                    if s[ST + 1] == RETIRED:
                        p += s[N + 1] - s[DONE + 1]
                    if p > 0:
                        mv.append((4, fit, 1))
            if NOINFLIGHT and s[EXST] == 0 and s[PASSNO] < MAXPASS:
                for g in GRANTS:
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

    # ------------------------------------------------------------------ trace text
    def describe(mv, s, s2):
        k = mv[0]
        if k == 0:
            w = mv[1]
            base = WR + w * WSZ
            pc = s[base + 1]
            who = 'writer%d attempt %d' % (w, s[base] + 1)
            if pc == PC_W1:
                v = s[W]
                if mv[2]:
                    return '%s  W1: the hint is stale (the word is %s) and says go' % (who, fw(v))
                if FINE or s2 is None or s2[base + 1] == PC_W2:
                    r = 'go to W2' if not (v & CLOSEDBIT) and (v >> COUNT_SHIFT) < CAP else (
                        'go to F2' if v & CLOSEDBIT else 'go to F1')
                    return '%s  W1: hint load reads %s -> %s' % (who, fw(v), r)
                return '%s  W1+F: hint load reads %s; counted in ctr %s' % (
                    who, fw(v), 'CLOSED' if v & CLOSEDBIT else 'FULL')
            if pc == PC_F1:
                return '%s  F1: ctr FULL += 1, returns -ENOSPC' % who
            if pc == PC_F2:
                return '%s  F2: ctr CLOSED += 1, returns -EAGAIN' % who
            if pc == PC_W2:
                o = s[W]
                r = 'word becomes %s' % fw((o + ADD) & WMASK)
                if o & CLOSEDBIT:
                    return '%s  W2: add on %s -> -EAGAIN (counted by the word); %s' % (who, fw(o), r)
                i = o >> COUNT_SHIFT
                if i >= CAP:
                    return '%s  W2: add on %s -> index %d >= CAP, -ENOSPC (counted by the word); %s' % (who, fw(o), i, r)
                return '%s  W2: add on %s -> reserves (buf%d, slot%d) with lap bits %d; %s' % (
                    who, fw(o), o & BUFMASK, i, (o >> LAP_SHIFT) & LAPMASK, r)
            if pc == PC_W4:
                return '%s  %s: commit word of (buf%d, slot%d) := committed, lap bits %d' % (
                    who, 'W4' if FINE else 'W3+W4 (payload, then commit)', s[base + 2], s[base + 3], s[base + 4])
            return '%s  W3: payload word %d of (buf%d, slot%d) := token %d' % (
                who, pc - PC_W3, s[base + 2], s[base + 3], TOKOVR[0] or (TOK[w] + s[base] + 1))
        if k == 1 or k == 5:
            if k == 5:
                g, l, f, sc, pkd = mv[1], 1, 0, 1, 0
                pre = 'CPU drops unconsumed pass %d and launches' % s[PASSNO]
            else:
                g, l, f, sc, pkd = mv[1:]
                pre = 'CPU launches'
            t = '%s pass %d (grant=%d late_ok=%d final=%d%s%s); switch kernel peeks %s' % (
                pre, s[PASSNO] + 1, g, l, f, '' if sc else ', scan kernel NOT launched',
                {0: '', 1: ', closing pass', 2: ', counting pass'}[pkd], fw(s[W]))
            if s2 is not None:
                t += ' -> row %s' % ROWN[s2[HROW]]
                if s2[PHASE] != PH_ACT:
                    t += '; job %s(buf%d)' % (JN[s2[JKIND]], s2[JBUF])
                for q in (0, 1):
                    if s[ST + q] == RETIRED and s2[ST + q] == FREE:
                        t += '; quiet test: buf%d done=%d == n=%d -> FREE' % (q, s[DONE + q], s[N + q])
            return t
        if k == 2:
            row = s[HROW]
            t = 'switch kernel acts, row %s: ' % ROWN[row]
            if PLAIN_SEAL and row in (R_S, R_B2, R_X):
                if s[SEALX] == 0:
                    return t + '(mutation) loads the word %s' % fw(s[W])
                return t + '(mutation) stores the new word over %s, using the count loaded earlier (%d)' % (
                    fw(s[W]), (s[SEALX] - 1) >> COUNT_SHIFT)
            if row in (R_H, R_B1):
                if s[W] == s[HPEEK]:
                    t += 'CLAMP cas succeeds, %s -> %s' % (fw(s[W]), fw(s2[W]) if s2 is not None else '?')
                else:
                    t += 'CLAMP cas fails (peek %s, word now %s)' % (fw(s[HPEEK]), fw(s[W]))
            else:
                t += 'exchange, old word %s' % fw(s[W])
                if s2 is not None:
                    t += ', new word %s' % fw(s2[W])
            if s2 is not None:
                t += '; job %s(buf%d)' % (JN[s2[JKIND]], s2[JBUF])
                if row in (R_S, R_B2, R_X):
                    A = s[HPEEK] & BUFMASK
                    t += '; n[%d]=%d, reserved=%d' % (A, s2[N + A], s2[RES])
            return t
        if k == 3:
            i = mv[1]
            pc = s[SCPC + i]
            q = s[JBUF]
            kk = q * CAP + i
            who = 'scan thread for (buf%d, slot%d)' % (q, i)
            if pc == SC_LOAD:
                x = s[CM + kk]
                L = s[LAP + q] & LAPMASK
                if x == 0:
                    return '%s  LOAD: commit word is 0 -> tag 0, no wait' % who
                if x == 1 + L or NOLAPCMP:
                    return '%s  LOAD: commit word = committed, lap bits %d (expected %d)' % (who, x - 1, L)
                return '%s  LOAD: commit word has lap bits %d, expected %d -> CHAIN_FAULT' % (who, x - 1, L)
            if pc == SC_CAS:
                if PLAIN_TAKE or s[CM + kk] == s[SCX + i]:
                    return '%s  TAKE: %s succeeds; staging payload %s' % (
                        who, 'plain store of 0' if PLAIN_TAKE else 'cas',
                        [(s2 if s2 is not None else s)[SPAY + i * PW + j] for j in range(PW)])
                return '%s  TAKE: cas fails -> TAKE_FAULT' % who
            if pc == SC_ADD:
                return '%s  ADD: done[%d] += 1' % (who, q)
            return '%s  COPY: payload word %d = %d -> staging' % (who, pc - SC_COPY, s[PY + kk * PW + pc - SC_COPY])
        if k == 4:
            t = 'CPU consumes pass %d (row %s, job %s(buf%d)%s)' % (
                s[PASSNO], ROWN[s[HROW]], JN[s[JKIND]], s[JBUF], '' if s[PS] else ', headers only')
            if s2 is not None:
                t += ': ENQUEUED %d -> %d' % (s[ENQ], s2[ENQ])
                if s2[DROPX] != s[DROPX]:
                    t += ', DROP_EXIT_QUEUE_FULL -> %d' % s2[DROPX]
            if s[PKIND] == 1:
                t += '; next: another closing pass' if mv[2] else '; next: the counting pass'
            return t
        return str(mv)

    m = Model()
    m.cfg = c; m.names = names; m.SIZE = SIZE; m.cov = cov; m.stats = stats
    m.init = init; m.moves = moves; m.apply = apply; m.describe = describe; m.fmt = fmt; m.fw = fw
    m.NW = NW; m.CAP = CAP; m.PW = PW; m.ATT = ATT; m.TOKOVR = TOKOVR
    m.F = dict((n, i) for i, n in enumerate(names))
    m.WR = WR; m.PHASE = PHASE; m.EXST = EXST; m.W = W; m.CLOSEDBIT = CLOSEDBIT; m.COUNT_SHIFT = COUNT_SHIFT
    m.ENQ = ENQ; m.DROPX = DROPX; m.GRESV = GRESV; m.HROW = HROW; m.CM = CM; m.PASSNO = PASSNO
    m.GATT = GATT; m.CC = CC; m.CF = CF; m.DONE = DONE; m.N = N; m.ST = ST; m.STAG = STAG; m.JKIND = JKIND
    m.JBUF = JBUF; m.HOLD = HOLD; m.PS = PS; m.SPAY = SPAY; m.RES = RES; m.CLC = CLC; m.OVP = OVP
    m.OVB = OVB; m.OVQ = OVQ; m.HPEEK = HPEEK; m.LAP = LAP; m.GLAP = GLAP; m.GTAKES = GTAKES
    return m
