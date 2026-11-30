#!/usr/bin/env python3
"""
v2_runs.py -- the state model of check C3 brought in line with designs/DESIGN-v2.md (2026-11-30).

Nothing in this directory is edited: recmc.py and recmc_runs.py are imported as they are.  The
rules of DESIGN-v2.md section 4.3 come from two places:

  (1) switches recmc.py already has (its "readings"): o1='as_s', open_gauge='post', o2_late=True,
      co_scan=False, hold_reset='B2', r_kind='first', r_refresh=True;
  (2) rules the model lacks.  For these the text of recmc.py is read into memory, a short list of
      exact-once substitutions (SUBS below) is applied to that text and the result is executed as
      a second module, `recmc_v2`.  Every substitution sits behind a NEW switch whose default is
      the old behaviour, so the patched module with all defaults must reproduce the unpatched
      model state for state; the runs of group A check exactly that (state and transition counts
      of M1, the counterexample depth of T0b) before any v2 run is trusted.

New switches (V2RULES; the default of each is the text of SYNTHESIS.md as recmc.py models it):
  row_order='RX'          row R is tested before row X (DESIGN-v2 4.3: an owed FIRST job runs
                          before the exit closes the shard)
  r_clamp=True            row R clamps an open word above CAP and harvests a closed word
  close_resets_heldq=True rows B2 and X clear heldq (hold is cleared there by hold_reset='B2')
  x_over='by_state'       row X books its overshoot as over_pending only when the other buffer
                          is pending, else over_queue / over_burst as row S
  selfcheck=True          rs.taken (cumulative, never reset), copied into the header by the switch
                          thread; at every consume: header value == tags copied in earlier passes
                          (kind SELFCHECK; DESIGN-v2 6.2)
  id1_quiet=True          the ATTEMPTS identity must be exact at EVERY consumed pass during which
                          no attempt was counted, complete or not (kind ID1_quiet; DESIGN-v2 6.2)
  exit_until_closed=True  closing passes repeat while the word is open or a FIRST job is owed
                          (DESIGN-v2 6.4); only then the counting pass

    python3 -I -B v2_runs.py list
    python3 -I -B v2_runs.py quick            # regression layer and the short v2 runs (about 2 minutes)
    python3 -I -B v2_runs.py all  > v2-output.txt
    python3 -I -B v2_runs.py room             # arithmetic of the room rules only (no interleaving)

One process, one core, no GPU, no bpftime.  Check with ps first that no benchmark runs.
"""
import hashlib
import os
import sys
import time
import types

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import recmc                       # noqa: E402  (unmodified)
import recmc_runs                  # noqa: E402  (unmodified)
from recmc_runs import explore, run, scripted, drive, attempt, Live, PASS, NOGRANT   # noqa: E402

# ------------------------------------------------------------------------------------ the substitutions
V2RULES = dict(row_order='XR', r_clamp=False, close_resets_heldq=False, x_over='pending',
               selfcheck=False, id1_quiet=False, exit_until_closed=False)

SUBS = [
    ('read the new switches',
     "    PAST = frozenset(c['past'])\n",
     "    ROW_RX = c['row_order'] == 'RX'; R_CLAMP = c['r_clamp']; CLOSE_HELDQ = c['close_resets_heldq']\n"
     "    X_BY_STATE = c['x_over'] == 'by_state'; SELFCHECK = c['selfcheck']; ID1_QUIET = c['id1_quiet']\n"
     "    EXIT_UNTIL = c['exit_until_closed']\n"
     "    PAST = frozenset(c['past'])\n"),

    ('two new state bytes at the end of the layout: rs.taken, hdr.taken',
     "    NG = fld('g.writer_knows_full', NW)     # hint 'stale1' only: this writer may not read \"go\" stale\n",
     "    NG = fld('g.writer_knows_full', NW)     # hint 'stale1' only: this writer may not read \"go\" stale\n"
     "    TAKEN = fld('rs.taken'); HTAKEN = fld('hdr.taken')\n"),

    ('row order: R before X',
     "        if not closed and f:\n"
     "            row = RX\n"
     "        elif rapp:\n"
     "            row = RR\n",
     "        if ROW_RX and rapp:\n"
     "            row = RR\n"
     "        elif not closed and f:\n"
     "            row = RX\n"
     "        elif rapp:\n"
     "            row = RR\n"),

    ('row R writes the word (CLAMP or harvest): a separate atomic step after the peek',
     "                or ((row == RH or row == RB1) and cnt > CAP) or (row == RO2 and cnt > 0)):\n",
     "                or ((row == RH or row == RB1) and cnt > CAP) or (row == RO2 and cnt > 0)\n"
     "                or (R_CLAMP and row == RR and ((not closed and cnt > CAP) or (closed and cnt > 0)))):\n"),

    ('row R: CLAMP on an open word above CAP, harvest of a closed word',
     "            post = 0 if b[CLOSED] else cp\n",
     "            post = 0 if b[CLOSED] else cp\n"
     "            if R_CLAMP:\n"
     "                if b[CLOSED]:\n"
     "                    if cp > 0:                        # harvest, as row O2\n"
     "                        b[W] = CLB\n"
     "                        b[CLC] += oc\n"
     "                        cov['row R: harvest of a closed word'] += 1\n"
     "                elif cp > CAP:                        # CLAMP, as rows H and B1\n"
     "                    if cur == peek:\n"
     "                        b[W] = (peek & LOW) | (CAP << CS)\n"
     "                        b[OVP] += cp - CAP\n"
     "                        post = CAP\n"
     "                        cov['row R: CLAMP succeeded'] += 1\n"
     "                    else:\n"
     "                        cov['row R: CLAMP failed, an add landed after the peek'] += 1\n"),

    ('row X: the reason of its overshoot follows the other buffer and heldq',
     "            else:\n"
     "                b[OVP] += ov                          # B2, and X \"as B2\"\n",
     "            elif (row == RX and X_BY_STATE\n"
     "                  and not (b[ST + O] == RETIRED and b[DONE + O] < b[N + O])):\n"
     "                if b[HELDQ]:\n"
     "                    b[OVQ] += ov\n"
     "                else:\n"
     "                    b[OVB] += ov\n"
     "            else:\n"
     "                b[OVP] += ov                          # B2, and X \"as B2\"\n"),

    ('rows B2 and X clear heldq',
     "                b[CLOSED] = 1\n"
     "                if HOLD_RESET == 'B2':\n"
     "                    b[HOLD] = 0\n",
     "                b[CLOSED] = 1\n"
     "                if HOLD_RESET == 'B2':\n"
     "                    b[HOLD] = 0\n"
     "                if CLOSE_HELDQ:\n"
     "                    b[HELDQ] = 0\n"),

    ('scan thread: red on rs.taken beside done',
     "            b[GDONE] += 1\n"
     "            b[SPC + i] = S_END\n",
     "            b[GDONE] += 1\n"
     "            if SELFCHECK and b[TAKEN] < 250:\n"
     "                b[TAKEN] += 1\n"
     "            b[SPC + i] = S_END\n"),

    ('switch thread: the header carries rs.taken as it is before this pass\'s scan',
     "        b[HF] = b[CF]; b[HC] = b[CC]\n",
     "        b[HF] = b[CF]; b[HC] = b[CC]\n"
     "        if SELFCHECK:\n"
     "            b[HTAKEN] = b[TAKEN]\n"),

    ('consume: the self-check, one pass late',
     "        got = 0\n"
     "        if ran and b[JKIND] != J_NONE:                # the tags 0 .. n-1 of the job in this pass's header\n",
     "        got = 0\n"
     "        if SELFCHECK and b[HTAKEN] != b[ENQ] + b[DROPX]:\n"
     "            viol('SELFCHECK', 'header: rs.taken = %d before this pass\\'s scan, but the CPU copied %d taken tags '\n"
     "                 'in the passes consumed so far' % (b[HTAKEN], b[ENQ] + b[DROPX]))\n"
     "        if ran and b[JKIND] != J_NONE:                # the tags 0 .. n-1 of the job in this pass's header\n"),

    ('consume: the identity at every quiet pass',
     "        if not complete and not b[MOVED]:\n",
     "        if ID1_QUIET and not b[MOVED] and pub != att:\n"
     "            viol('ID1_quiet', 'row %s, %s pass, no attempt counted since it was launched, but RESERVED=%d + '\n"
     "                 'OPEN=%d + DROP_FULL=%d + DROP_CLOSED=%d = %d and %d attempts were made' % (\n"
     "                     ROW_NAME[row], 'complete' if complete else 'incomplete', b[RES], opn,\n"
     "                     b[OVB] + b[OVQ] + b[OVP] + b[HF], b[CLC] + b[HC], pub, att))\n"
     "        if not complete and not b[MOVED]:\n"),

    ('consume: the header byte is a dead value after the pass',
     "        b[HPEEK] = 0; b[HPOST] = 0; b[HROW] = 0; b[HF] = 0; b[HC] = 0\n",
     "        b[HPEEK] = 0; b[HPOST] = 0; b[HROW] = 0; b[HF] = 0; b[HC] = 0; b[HTAKEN] = 0\n"),

    ('exit: a closing pass that left the word open, or a FIRST job owed, is followed by another closing pass',
     "            if more:\n"
     "                b[EXST] = 1\n"
     "                b[EXTRA] += 1\n",
     "            if more == 2:\n"
     "                b[EXST] = 1\n"
     "                cov['exit: one more closing pass because the word is open or a FIRST job is owed'] += 1\n"
     "            elif more:\n"
     "                b[EXST] = 1\n"
     "                b[EXTRA] += 1\n"),

    ('exit: the move that asks for that closing pass',
     "            for fit in fits:\n"
     "                mv.append((4, fit, 0))\n",
     "            for fit in fits:\n"
     "                if EXIT_UNTIL and pk == 1 and (not s[CLOSED] or (s[JKIND] == J_FIRST and not s[JRUN])):\n"
     "                    mv.append((4, fit, 2))\n"
     "                    continue\n"
     "                mv.append((4, fit, 0))\n"),

    ('exit: coverage of the declared after-exit term (attempts counted after the counting pass was launched)',
     "            b[MOVED] = 0\n"
     "        else:\n"
     "            b[MOVED] = 0\n"
     "            b[PH] = IDLE\n",
     "            if b[MOVED]:\n"
     "                cov['exit finished; attempts were counted after the counting pass was launched'] += 1\n"
     "                if pub != att:\n"
     "                    cov['exit finished; such attempts are in no published word (published %s attempts made)' % (\n"
     "                        'BELOW' if pub < att else 'ABOVE')] += 1\n"
     "            b[MOVED] = 0\n"
     "        else:\n"
     "            b[MOVED] = 0\n"
     "            b[PH] = IDLE\n"),
]

NEW_KINDS = {
    'SELFCHECK': ('4,5', 'the device\'s cumulative count of takes, read one pass late, equals the taken tags the '
                         'CPU copied: DESIGN-v2 6.2 (UNACCOUNTED_MAX "must be 0")'),
    'ID1_quiet': ('4', 'the ATTEMPTS identity is exact at every consumed pass during which no attempt was '
                       'counted: DESIGN-v2 6.1, 6.2'),
}


def load_v2():
    path = os.path.join(HERE, 'recmc.py')
    with open(path, 'rb') as f:
        raw = f.read()
    sha = hashlib.sha256(raw).hexdigest()
    src = raw.decode('utf-8')
    applied = []
    for name, old, new in SUBS:
        n = src.count(old)
        if n != 1:
            raise SystemExit('substitution %r: the anchor occurs %d times in recmc.py (must be 1)' % (name, n))
        src = src.replace(old, new)
        applied.append((name, old.count('\n'), new.count('\n')))
    mod = types.ModuleType('recmc_v2')
    mod.__file__ = path + ' + SUBS of v2_runs.py (in memory)'
    exec(compile(src, 'recmc.py+v2', 'exec'), mod.__dict__)
    # the patched text raises the SAME exception classes as recmc.py, so that recmc_runs catches them
    mod.Viol = recmc.Viol
    mod.ModelError = recmc.ModelError
    mod.DEFAULTS.update(V2RULES)
    mod.KINDS.update(NEW_KINDS)
    return mod, sha, applied


V2MOD, RECMC_SHA, APPLIED = load_v2()


def use(mod):
    """point recmc_runs.run() at one of the two modules"""
    recmc_runs.build = mod.build
    recmc_runs.KINDS = mod.KINDS
    recmc_runs.DEFAULTS = mod.DEFAULTS
    rd = dict(mod.READINGS)
    if mod is V2MOD:
        rd.update(V2RULES)
    recmc_runs.READINGS = rd


# ------------------------------------------------------------------------------------ settings
FIX = dict(recmc_runs.FIX)                    # o1='as_s', open_gauge='post', o2_late=True, co_scan=False
V2 = dict(FIX)
V2.update(hold_reset='B2', row_order='RX', r_clamp=True, close_resets_heldq=True, x_over='by_state',
          selfcheck=True, id1_quiet=True, exit_until_closed=True)
SW = dict(FIX)                                # the part of V2 the unmodified model has
SW.update(hold_reset='B2')


def v2(**kw):
    d = dict(V2)
    d.update(kw)
    return d


def all_but(*keep):
    return tuple(k for k in sorted(V2MOD.KINDS) if k not in keep)


RUNS = []


def R(name, mod, desc, expect, cfg, **opt):
    RUNS.append((name, mod, desc, expect, cfg, opt))


# ---- A: is the patched module the same model?  (all new switches at their defaults)
R('A1-regress-M1', 'v2mod',
  'REGRESSION: the patched module with every new switch at its default and the settings of recmc_runs M1.\n'
  'Must give M1\'s counts in recmc-output.txt: states=235142 transitions=573585, no violation.',
  None, dict(FIX, writers=(1, 1, 1)), live=True, must=(235142, 573585))
R('A2-regress-T0b', 'v2mod',
  'REGRESSION: the patched module, the text of SYNTHESIS.md as printed (T0b): CHAIN_FAULT at depth 34 and the\n'
  'liveness failure must still be found; states=239114 transitions=582150.',
  ['CHAIN_FAULT', 'LIVENESS'],
  dict(writers=(1, 1, 1), past=('ATT_overstated', 'ID1_complete')), live=True, must=(239114, 582150),
  must_depth=('CHAIN_FAULT', 34))
R('A3-regress-M3-exit', 'v2mod',
  'REGRESSION: the patched module, defaults, the settings of M3 (exit at any pass boundary):\n'
  'states=2797196 transitions=6327151, no violation.',
  None, dict(FIX, writers=(1, 1, 1), exit=True, exit_nofit=True, scan_fail=1), live=True,
  must=(2797196, 6327151))
R('A4-unmodified-model-v2-switches', 'recmc',
  'FIRST LAYER: the UNMODIFIED recmc.py with the v2 rules it has switches for (row O1 as S, OPEN after the\n'
  'action, row O2 under late_ok, no scan kernel in a counters-only pass, hold cleared at a close).\n'
  'Writers (1,1,1), any number of passes, every CPU choice, any number of scan launch errors.',
  None, dict(SW, writers=(1, 1, 1), late0=True, scan_fail='any'), live=True)

# ---- V: the rules of DESIGN-v2.md; invariants (1)-(6) of the README plus SELFCHECK and ID1_quiet
R('V1-closure-111', 'v2mod',
  'Main run: writers (1,1,1), any number of passes, credit granted or not.',
  None, v2(writers=(1, 1, 1)), live=True)
R('V2-closure-111-cpu', 'v2mod',
  'Writers (1,1,1), any number of passes, every CPU choice: grant or not, the counters-only pass, any number\n'
  'of scan kernels that fail to launch (row R, with its CLAMP and harvest).',
  None, v2(writers=(1, 1, 1), late0=True, scan_fail='any'), live=True)
R('V3-closure-111-exit', 'v2mod',
  'EXIT: writers (1,1,1), any number of passes, the exit sequence at any pass boundary (row R before row X,\n'
  'closing passes until the word is closed and no FIRST job is owed, then the counting pass), staged records\n'
  'that may not fit the queue, one scan kernel that fails to launch.',
  None, v2(writers=(1, 1, 1), exit=True, exit_nofit=True, scan_fail=1), live=True)
R('V3b-closure-111-exit-cpu', 'v2mod',
  'EXIT with every CPU choice: as V3 with the counters-only pass and any number of scan launch errors.',
  None, v2(writers=(1, 1, 1), exit=True, exit_nofit=True, scan_fail='any', late0=True), live=False,
  digest=True, max_states=24000000)
R('V4-closure-121', 'v2mod',
  'Writers (1,2,1), any number of passes, credit granted or not.',
  None, v2(writers=(1, 2, 1)), live=True)
R('V5-closure-pw2', 'v2mod',
  'Two payload words stored and copied in separate steps: writers (1,1,1), any number of passes.',
  None, v2(writers=(1, 1, 1), PW=2), live=True)
R('V6-closure-stale-hint', 'v2mod',
  'W1 may be stale (it may say "go" on a full or closed word): writers (1,1,1), any number of passes, every\n'
  'CPU choice, any number of scan launch errors (row R meets COUNT > CAP here).',
  None, v2(writers=(1, 1, 1), hint='stale', late0=True, scan_fail='any'), live=True)
R('V6b-closure-112-row-R-clamp', 'v2mod',
  'Row R with COUNT above CAP: writers (1,1,2), stale hints, credit granted or not, one scan kernel that fails\n'
  'to launch: one record is sealed and its scan is owed while three adds land on the other buffer (the CLAMP of\n'
  'row R must fire and the identity must stay exact).',
  None, v2(writers=(1, 1, 2), hint='stale', scan_fail=1), live=True, max_states=12000000)
R('V7-closure-211', 'v2mod',
  'Writers (2,1,1): writer 0, the one that stays stopped in the liveness check, may stop in its second attempt.',
  None, v2(writers=(2, 1, 1)), live=True)
R('V9-absent-consumer', 'v2mod',
  'ABSENT CONSUMER: no credit ever (grant 0 in every pass), late_ok 1 or 0, any number of passes, any number\n'
  'of scan launch errors: writers (2,2,1).  Nothing may be taken that was not sealed (nothing is sealed), the\n'
  'identity must stay exact at every quiet pass, the drop words must advance.',
  None, v2(writers=(2, 2, 1), grants=(0,), late0=True, scan_fail='any'), live=False)
R('V9b-absent-consumer-then-exit', 'v2mod',
  'ABSENT CONSUMER, THEN EXIT: no credit in any pass before the exit (grant 0), the exit sequence at any pass\n'
  'boundary with records that may not fit the queue (DROP_EXIT_QUEUE_FULL), stale hints: writers (2,2,1).',
  None, v2(writers=(2, 2, 1), grants=(0,), late0=True, exit=True, exit_nofit=True, hint='stale'), live=False,
  digest=True, max_states=24000000)
R('V10-late-credit', 'v2mod',
  'A consumer that comes and goes: grant or not, late_ok or not, stale hints, one scan launch error, the exit:\n'
  'writers (1,1,1).',
  None, v2(writers=(1, 1, 1), late0=True, scan_fail=1, exit=True, exit_nofit=True, hint='stale'), live=False,
  digest=True, max_states=24000000)
R('V8-closure-122', 'v2mod',
  'The largest bounds run: writers (1,2,2), any number of passes, credit granted or not (96-bit digests).',
  None, v2(writers=(1, 2, 2)), live=True, digest=True, max_states=34000000)

# ---- COUNT and LAP under the v2 rules
R('VW1-count3-stale-once-reader-clamps', 'v2mod',
  'COUNT 3 bits; W1 may be stale, but not for a writer whose own add already wrote COUNT >= CAP since the\n'
  'reader last opened a buffer (5.5, first statement); writers (3,3,3); the reader runs any number of passes\n'
  'without credit.',
  None, v2(writers=(3, 3, 3), hint='stale1', grants=(0,)))
R('VW2-count3-stale-reader-clamps', 'v2mod',
  'DECLARED EXCLUSION (2.3): COUNT 3 bits, unrestricted stale hints, writers (3,3,3), passes without credit\n'
  'with CLAMP in rows H, B1 and R: a wrap is still reachable between two reader operations.',
  ['count_wrap'], v2(writers=(3, 3, 3), hint='stale', grants=(0,)))
R('VW3-count2-past-the-wrap', 'v2mod',
  'DECLARED EXCLUSION (2.3): COUNT 2 bits, two payload words, up to two passes with credit, exploring past the\n'
  'wrap and every intermediate check: a bad record is delivered (the one way found to deliver one).',
  ['bad_record_delivered'],
  v2(writers=(2, 2, 1), max_pass=2, COUNT_BITS=2, PW=2, grants=(1,), past=all_but('bad_record_delivered')))
R('VP1-lap-repeat-switch', 'v2mod',
  'LAP 2 bits.  One writer with 10 attempts, passes with credit: the buffers alternate through every LAP value\n'
  'several times.',
  None, v2(writers=(10,), grants=(1,)), live=False)
R('VP2-lap-repeat-reopen', 'v2mod',
  'LAP 2 bits.  Writer 0 holds a slot of buffer 0 for ever; writer 1 makes 6 attempts; passes with credit: buffer\n'
  '1 is closed, scanned and reopened through every LAP value.',
  None, v2(writers=(1, 6), grants=(1,)), live=True)

R('VP3-no-lap-bits', 'v2mod',
  'As V1 with LAP narrowed to 0 bits: does any invariant rest on the lap bits under sequential consistency?',
  None, v2(writers=(1, 1, 1), LAP_BITS=0), live=True)
R('VM1-no-lap-compare', 'v2mod',
  'MUTATION, not expected to fail: the scan accepts a committed word whatever its LAP field.  Same bounds as V1.\n'
  'If this is clean, this search cannot tell the lap compare from its absence.',
  None, v2(writers=(1, 1, 1), nolapcmp=True), live=True)
R('VM2-plain-store-take', 'v2mod',
  'MUTATION, not expected to fail: the take is an unconditional store of 0 instead of the compare-and-swap.\n'
  'Same bounds as V1.  If this is clean, this search cannot tell the two takes apart.',
  None, v2(writers=(1, 1, 1), plain_take=True), live=True)

# ---- controls on the patched model with the v2 rules: each must fail
R('VC1-no-quiet-test', 'v2mod',
  'CONTROL: RETIRED -> FREE without the done == n test.',
  ['early_offer', 'ID3'], v2(writers=(1, 1, 1), noquiet=True, max_pass=4, past=('D3',)))
R('VC2-row-O1-as-printed', 'v2mod',
  'CONTROL: every v2 rule except row O1, which is left as SYNTHESIS.md printed it (no lap[it]++).',
  ['CHAIN_FAULT', 'LIVENESS'], v2(writers=(1, 1, 1), o1='literal'), live=True)
R('VC3-no-in-flight-rule', 'v2mod',
  'CONTROL: the CPU may drop an unconsumed pass and launch the next one.  Explored past the direct kinds, to\n'
  'see whether the self-check of 6.2 notices on its own.',
  ['SELFCHECK'],
  v2(writers=(1, 1), no_inflight=True, grants=(1,), max_pass=3,
     past=('taken_record_lost', 'staging_overwritten', 'staging_unread', 'ID3', 'stale_tag_read')))
R('VC4-seal-not-atomic', 'v2mod',
  'CONTROL: the seal is a load followed by a store instead of one exchange.',
  ['D1'], v2(writers=(1, 1, 1), plain_seal=True, grants=(1,), max_pass=2))
R('VC5-open-gauge-as-printed', 'v2mod',
  'CONTROL: every v2 rule except OPEN, which is published as the peek (SYNTHESIS.md 6.2).',
  ['ATT_overstated', 'ID1_complete'], v2(writers=(1, 1, 1), open_gauge='peek'))
R('VC6-row-R-without-harvest', 'v2mod',
  'CONTROL: every v2 rule except r_clamp (row R as SYNTHESIS.md printed it: no CLAMP, no harvest), with\n'
  'scan launch errors: the identity at a quiet pass.',
  ['ID1_quiet'], v2(writers=(1, 1, 1), r_clamp=False, late0=True, scan_fail='any'))

QUICK = ['A1-regress-M1', 'A2-regress-T0b', 'A4-unmodified-model-v2-switches', 'V1-closure-111',
         'V2-closure-111-cpu', 'V3-closure-111-exit', 'V9-absent-consumer', 'VC1-no-quiet-test',
         'VC2-row-O1-as-printed', 'VC3-no-in-flight-rule', 'VC5-open-gauge-as-printed',
         'VC6-row-R-without-harvest']


# ------------------------------------------------------------------------------------ scripted scenarios
def scenario_cycle(out):
    out('')
    out('-' * 110)
    out('SCENARIO v2 cycle of 4.5: writer 0 holds (buf0, slot0) for ever; PER attempts of writer 1 are run to their')
    out('  end before every pass (or every second pass); every pass has credit.  "closed" = share of the last 12')
    out('  pass periods that begin with the word closed.')
    for per in (1, 2):
        for skip in (0, 1):
            m = V2MOD.build(**v2(writers=(1, 1)))
            lv = Live(m)
            s = m.init()
            s = m.apply(m.apply(s, (0, 0, 0)), (0, 0, 0))
            seq = []
            closed = []
            for p in range(20):
                outs = []
                closed.append(1 if s[m.W] & m.CLB else 0)
                if skip == 0 or p % 2 == 0:
                    for _ in range(per):
                        s, o = lv.probe(s)
                        outs.append(o)
                s, row = drive(m, s, PASS)
                seq.append('%s/%s' % ('+'.join(outs) if outs else 'none', row))
            out('  %d attempt(s) before %-12s pass | closed %2d/12 | %s' % (
                per, 'every' if skip == 0 else 'every second', sum(closed[-12:]), '  '.join(seq[:14])))


def scenario_exit_over_owed_job(out):
    for order in ('XR', 'RX'):
        m = V2MOD.build(**v2(writers=(1, 1), exit=True, scan_fail=1, row_order=order,
                             exit_until_closed=(order == 'RX')))
        CLOSING = (1, 1, 1, 1, 1, 1)
        script = [(0, 0, 0)] * 4                           # writer 0 commits (buf0, slot0)
        script += [(1, 1, 1, 0, 0, 0), (2,), (4, 1, 0)]    # pass 1: grant, row S, scan kernel NOT launched
        script += [(0, 1, 0)] * 4                          # writer 1 commits (buf1, slot0)
        if order == 'XR':
            script += [CLOSING, (2,), (3, 0), (3, 0), (3, 0), (3, 0), (4, 1, 1),      # row X over the owed job
                       CLOSING, (3, 0), (3, 0), (3, 0), (3, 0), (4, 1, 0)]            # row O2: RESCAN(buf0)
        else:
            script += [CLOSING, (3, 0), (3, 0), (3, 0), (3, 0), (4, 1, 2),            # row R: the owed FIRST(buf0)
                       CLOSING, (2,), (3, 0), (3, 0), (3, 0), (3, 0), (4, 1, 0)]      # row X: FIRST(buf1)
        scripted(m, 'exit over an owed FIRST job, row order %s (%s)' % (
            order, 'SYNTHESIS.md: the older lap arrives second, as a RESCAN' if order == 'XR'
            else 'DESIGN-v2: the owed job first, then row X'), script, out, dump=False)


def scenario_selfcheck(out):
    out('')
    out('-' * 110)
    out('SCENARIO v2 self-check (6.2): the header of pass p carries rs.taken as it is before the scan of pass p;')
    out('  the CPU compares it with the taken tags it copied in passes 1 .. p-1.  Three writers, three passes.')
    m = V2MOD.build(**v2(writers=(1, 1, 1)))
    T = m.F['rs.taken']
    H = m.F['hdr.taken']
    s = m.init()
    s = attempt(m, attempt(m, s, 0), 1)
    copied = 0
    for p in (1, 2, 3):
        if p == 2:
            s = attempt(m, s, 2)
        s = m.apply(s, PASS)
        row = recmc.ROW_NAME[s[m.HROW]]
        while s[m.PH] == recmc.SWACT:
            s = m.apply(s, (2,))
        hdr = s[H]
        while s[m.PH] == 2:
            s = m.apply(s, [x for x in m.moves(s) if x[0] == 3][0])
        tags = sum(s[m.TAG + i] for i in range(m.CAP))
        out('  pass %d row %s: header rs.taken=%d | tags copied in earlier passes=%d  => difference %d | '
            'this pass takes %d (rs.taken after its scan: %d)' % (p, row, hdr, copied, hdr - copied, tags, s[T]))
        copied += tags
        s = m.apply(s, (4, 1, 0))


def scenario_row_r_clamp(out):
    m = V2MOD.build(**v2(writers=(1, 1, 3), hint='stale', scan_fail=2))
    S1 = (0, 2, 1)
    scripted(m, 'row R with COUNT above CAP (v2: CLAMP in row R): pass 1 seals buf0 and its scan kernel is not '
             'launched; two stale adds overshoot buf1; pass 2 is row R  (recmc.py prints the word write of row R as '
             '"exchange": here it is the CLAMP compare-and-swap, COUNT 4 -> 2, overshoot 2 -> over_pending)',
             [(0, 0, 0)] * 4 +                                  # w0 commits (buf0, slot0)
             [(1, 1, 1, 0, 0, 0), (2,), (4, 1, 0)] +            # pass 1: row S, scan NOT launched (job owed)
             [(0, 1, 0)] * 4 +                                  # w1 commits (buf1, slot0): COUNT 1
             [(0, 2, 0), (0, 2, 0), (0, 2, 0), (0, 2, 0)] +     # w2 commits (buf1, slot1): COUNT 2 = CAP
             [S1, (0, 2, 0), S1, (0, 2, 0)] +                   # two stale adds: COUNT 4
             [(1, 0, 1, 0, 1, 0), (2,)] +                       # pass 2: row R, CLAMP
             [(3, 0)] * 4 + [(4, 1, 0)], out)


# ------------------------------------------------------------------------------------ room rules (arithmetic)
def room_enumerate(S, CAP, FIXED, slack, cap_states=4000000):
    """One narrowed geometry.  Agent state: (off, used, bufs, tl) with
         off   write offset in the queue (bytes, multiple of 8)
         used  prod_pos - cons_pos
         bufs  sorted tuple of sealed buffers that still hold records: ('P', p) = p slots pending after a
               consumed first scan, ('O', n) = a FIRST job of n slots is owed (at most 3 buffers, as if they
               belonged to several shards, so that one pass may carry several jobs)
         tl    1 = the last frame this owner wrote is a LOSS frame the consumer has not passed
    Moves: the consumer frees 8 bytes or everything (a superset of freeing whole frames); one pass with
    every choice the rules leave open."""
    HDR = 48
    REC = 8 + S
    LOSSLEN = FIXED
    STATELEN = 56
    WRAP = max(HDR + S, FIXED - 8)
    FINAL = LOSSLEN + 2 * STATELEN + (FIXED - 8)        # final LOSS, EXITED, the next owner's START, one pad
    FINAL += (-FINAL) % 8
    G = 3 * HDR + CAP * REC
    Q = FINAL + WRAP + 2 * G + slack
    assert Q % 8 == 0

    def late_reserve(bufs):
        t = 0
        for kind, v in bufs:
            t += (HDR + v * REC) if kind == 'P' else (3 * HDR + v * REC)
        return t

    def place(off, length, recsz, nrec, splittable):
        """-> (new offset, bytes consumed, bytes beyond the frame itself, crossed)"""
        tail = Q - off
        if length <= tail:
            return (off + length) % Q, length, 0, 0
        if splittable and tail >= HDR + recsz:
            k = (tail - HDR) // recsz
            assert 1 <= k < nrec
            first = HDR + k * recsz
            pad = tail - first
            assert pad == 0 or pad >= 8
            rest = HDR + (nrec - k) * recsz
            return rest % Q, first + pad + rest, pad + HDR, 1
        assert tail >= 8
        return length % Q, tail + length, tail, 1

    def job_outcomes(buf):
        """every (frames, new buffer state) a scanned job can produce; frames = list of (len, recsz, nrec)"""
        kind, v = buf
        res = []
        for m in range(0, v + 1):
            rest = v - m
            nb = ('P', rest) if rest else None
            if m == 0:
                res.append(([], nb))
                continue
            if kind == 'P':                              # RESCAN: one SPARSE frame with the LATE flag
                res.append(([(HDR + m * REC, REC, m)], nb))
            else:                                        # FIRST: one DENSE frame, or a DENSE and a SPARSE frame
                res.append(([(HDR + m * S, S, m)], nb))
                if m >= 2:
                    res.append(([(HDR + 1 * S, S, 1), (HDR + (m - 1) * REC, REC, m - 1)], nb))
                res.append(([(HDR + m * REC, REC, m)], nb))
        return res

    init = (0, 0, (), 0)
    seen = {init}
    stack = [init]
    n = 0
    stat = dict(minavail=None, maxextra=0, crossings=0, loss=0, grants=0, owedruns=0, rescans=0, nolaunch=0)
    while stack:
        st = stack.pop()
        n += 1
        if n > cap_states:
            return dict(Q=Q, G=G, WRAP=WRAP, FINAL=FINAL, states=n, capped=True, **stat)
        off, used, bufs, tl = st
        late = late_reserve(bufs)
        avail = Q - used - FINAL - late
        assert avail >= 0, ('room rule 6: avail < 0 at a pass boundary', st, avail)
        assert Q - used >= LOSSLEN + STATELEN + (FIXED - 8), ('the final frames do not fit', st)
        if stat['minavail'] is None or avail < stat['minavail']:
            stat['minavail'] = avail
        nxt = []
        if used:
            nxt.append((off, used - 8, bufs, tl if used - 8 > 0 else 0))
            nxt.append((off, 0, bufs, 0))
        pend = [i for i, b in enumerate(bufs) if b[0] == 'P']
        owed = [i for i, b in enumerate(bufs) if b[0] == 'O']
        # ---- one pass: every subset of the pending buffers may be "due" (the late set, room rule 2)
        for mask in range(1 << len(pend)):
            due = [pend[i] for i in range(len(pend)) if mask & (1 << i)]
            npb = len(due)
            late_ok = avail >= WRAP + HDR * npb
            room = avail - WRAP - HDR * npb
            max_grants = 0
            while late_ok and len(bufs) + max_grants < 3 and room - G * max_grants >= G:
                max_grants += 1
            for ngr in range(0, max_grants + 1):
                scan = ngr > 0 or (late_ok and (due or owed))
                if not scan:
                    grant_sets = [()]
                else:
                    # the slots each granted seal turned out to hold: 1 .. CAP
                    grant_sets = [()]
                    for _ in range(ngr):
                        grant_sets = [g + (k,) for g in grant_sets for k in range(1, CAP + 1)]
                for gs in grant_sets:
                    # (1) the scan kernel is not launched: granted seals become owed jobs, nothing is written
                    if scan and ngr:
                        nb = tuple(sorted(list(bufs) + [('O', k) for k in gs]))
                        stat['nolaunch'] += 1
                        variants = [(off, used, nb, tl, 0, 0)]
                    else:
                        variants = []
                    # (2) the scan kernel runs: every outcome of every job
                    if scan:
                        jobs = [bufs[i] for i in due] + [bufs[i] for i in owed] + [('O', k) for k in gs]
                        keep = [bufs[i] for i in range(len(bufs)) if i not in due and i not in owed]
                        combos = [([], [])]
                        for jb in jobs:
                            combos = [(fr + f2, nbs + ([nb2] if nb2 else []))
                                      for fr, nbs in combos for f2, nb2 in job_outcomes(jb)]
                        stat['grants'] += ngr
                        stat['owedruns'] += len(owed)
                        stat['rescans'] += len(due)
                        for frames, nbs in combos:
                            o2, u2, extra, crossed = off, used, 0, 0
                            for length, recsz, nrec in frames:
                                o2, w, e, c = place(o2, length, recsz, nrec, True)
                                u2 += w
                                extra += e
                                crossed += c
                                assert u2 <= Q - FINAL, ('a taken record finds no room outside FINAL_RESERVE', st)
                            assert crossed <= 1 and extra <= WRAP, ('room rule 4: crossing', st, crossed, extra)
                            variants.append((o2, u2, tuple(sorted(keep + nbs)), 0 if frames else tl, extra, crossed))
                    else:
                        variants.append((off, used, bufs, tl, 0, 0))
                    # (3) the LOSS frame of room rule 5, written or not (a word may or may not have changed)
                    for o2, u2, nb, tl2, extra, crossed in variants:
                        if extra > stat['maxextra']:
                            stat['maxextra'] = extra
                        stat['crossings'] += crossed
                        nxt.append((o2, u2, nb, tl2))
                        av2 = Q - u2 - FINAL - late_reserve(nb)
                        if not tl2 and av2 >= WRAP + FIXED:
                            o3, w, e, c = place(o2, LOSSLEN, 0, 0, False)
                            assert crossed + c <= 1 and extra + e <= WRAP, ('room rule 4 with the LOSS frame', st)
                            stat['loss'] += 1
                            nxt.append((o3, u2 + w, nb, 1))
        for s2 in nxt:
            if s2 not in seen:
                seen.add(s2)
                stack.append(s2)
    return dict(Q=Q, G=G, WRAP=WRAP, FINAL=FINAL, states=n, capped=False, **stat)


def room_check(out):
    """DESIGN-v2 4.2 PS1, room rules 1-7: a sequential enumeration of the AGENT's byte arithmetic on a
    narrowed queue.  This is arithmetic, not interleaving: the device is reduced to "a scanned job takes
    m of its slots now and leaves the rest pending", with every m, every framing, every choice of due
    buffers and grants, a scan kernel that may fail to launch, and a consumer that frees any amount or
    nothing.  Asserted in every state: avail >= 0 at the pass boundary (rule 6); every taken record is
    placed outside FINAL_RESERVE in its own pass; no frame wraps; a pass crosses the queue end at most
    once and pays at most WRAP for it (rule 4); the final frames fit; a LOSS frame is written only
    when none of this owner lies unread at the end (rule 5)."""
    out('')
    out('=' * 110)
    out('ROOM: byte arithmetic of DESIGN-v2 4.2 PS1 (room rules 1-7) on narrowed queues; NOT an interleaving search')
    out('  narrowed: frame header 48 B as designed; S, CAP, the largest fixed frame and the queue length reduced;')
    out('  Q = FINAL_RESERVE + WRAP + 2 G + slack; up to three sealed buffers at once (as if from several shards)')
    t0 = time.time()
    ok = True
    for S, CAP, FIXED, slack in ((8, 2, 64, 0), (8, 2, 64, 8), (8, 2, 64, 40), (8, 2, 128, 16), (16, 2, 64, 24),
                                 (8, 3, 64, 32), (16, 3, 128, 0)):
        try:
            r = room_enumerate(S, CAP, FIXED, slack)
        except AssertionError as e:
            ok = False
            out('  S=%d CAP=%d FIXED=%d slack=%d: RULE BROKEN: %r' % (S, CAP, FIXED, slack, e.args))
            continue
        out('  S=%-2d CAP=%d FIXED=%-3d Q=%-4d (G=%d WRAP=%d FINAL_RESERVE=%d): %7d agent states%s; smallest avail at a '
            'pass boundary %d B; dearest crossing %d B (WRAP %d); passes explored with: grants %d, owed jobs run %d, '
            'rescans %d, scan not launched %d, LOSS frames %d, crossings %d' % (
                S, CAP, FIXED, r['Q'], r['G'], r['WRAP'], r['FINAL'], r['states'],
                ' (STATE CAP HIT)' if r['capped'] else '', r['minavail'], r['maxextra'], r['WRAP'], r['grants'],
                r['owedruns'], r['rescans'], r['nolaunch'], r['loss'], r['crossings']))
        ok = ok and not r['capped']
    out('  ROOM RESULT: %s  (%.0f s)' % ('no rule broken in any state' if ok else 'SEE ABOVE', time.time() - t0))
    # ---- the reviewers' own numbers under the v2 formulas (default geometry, 16-B records)
    HDR = 48
    S = 16; CAP = 32768; REC = 8 + S; Q = max(262144, 2 * CAP * (8 + S) + 8192)
    FIXED = 256
    WRAP = max(HDR + S, FIXED - 8); FINAL = 1024; G = 3 * HDR + CAP * REC
    out('  the reviewers\' cases at the default geometry: S=%d CAP=%d Q=%d REC=%d WRAP=%d G=%d FINAL_RESERVE=%d' % (
        S, CAP, Q, REC, WRAP, G, FINAL))
    used = 700000; off = 1100000
    avail = Q - used - FINAL
    out('  F1 (write offset 1,100,000, consumer 700,000 B behind): avail=%d >= WRAP + G = %d: the seal is granted' % (
        avail, WRAP + G))
    dense = HDR + CAP * S
    tail = Q - off
    k = (tail - HDR) // S
    first = HDR + k * S
    pad = tail - first
    rest = HDR + (CAP - k) * S
    out('    a full DENSE frame is %d B, the room to the queue end %d B: split after %d records (%d B), pad %d B, '
        'the other %d records (%d B) at offset 0' % (dense, tail, k, first, pad, CAP - k, rest))
    out('    bytes written %d <= free %d: nothing unread is overrun (SYNTHESIS.md: PAD %d + frame %d = %d against '
        '%d free)' % (first + pad + rest, Q - used, tail, dense, tail + dense, Q - used))
    stop = Q - FINAL - WRAP - G
    out('  F7: grants stop when used > Q - FINAL_RESERVE - WRAP - G = %d B = %.2f dense buffers of %d B' % (
        stop, stop / float(dense), dense))
    a0 = WRAP + G
    late = 3 * HDR + CAP * REC
    out('  IL-5: a seal granted at exactly avail = WRAP + G = %d whose scan kernel is not launched: LATE_RESERVE of '
        'the owed job %d, avail after it %d (SYNTHESIS.md: -120); the job issued again needs at most %d plus one '
        'crossing %d' % (a0, late, a0 - late, 2 * HDR + CAP * REC, WRAP))
    loss = 176
    out('  IL-6 / R4 / CC-2: consumer absent, load continuing: two seals (%d B of DENSE frames), then no grant '
        '(avail %d < %d); at most ONE unread LOSS frame (%d B) at the end of the queue however many passes follow '
        '(SYNTHESIS.md: one per pass, 3,160 passes to fill the queue)' % (
            2 * dense, Q - 2 * dense - FINAL, WRAP + G, loss))
    return ok


# ------------------------------------------------------------------------------------ main
def main(argv):
    lines = []

    def out(x=''):
        print(x)
        sys.stdout.flush()
        lines.append(x)
    names = argv[1:]
    if not names or names == ['list']:
        for name, mod, desc, expect, cfg, opt in RUNS:
            print('%-38s %s' % (name, desc.split('\n')[0]))
        print('%-38s %s' % ('scenarios', 'scripted: the cycle of 4.5, exit over an owed job (both row orders), '
                                         'the self-check, CLAMP in row R'))
        print('%-38s %s' % ('room', 'byte arithmetic of the room rules (no interleaving)'))
        return 0
    if names == ['all']:
        todo = ['subs', 'scenarios', 'room'] + [r[0] for r in RUNS]
    elif names == ['quick']:
        todo = ['subs', 'scenarios', 'room'] + QUICK
    else:
        todo = ['subs'] + names
    out('v2_runs: the state model of check C3 under the rules of designs/DESIGN-v2.md')
    out('python %s; MemAvailable %d MB at start; one process, one core' % (
        sys.version.split()[0], recmc_runs.avail_mb()))
    t0 = time.time()
    summary = []
    for nm in todo:
        if nm == 'subs':
            out('recmc.py sha256 %s (read, not written)' % RECMC_SHA)
            out('substitutions applied in memory, each behind a switch whose default is the old behaviour:')
            for name, a, b in APPLIED:
                out('  - %s (%d line(s) -> %d)' % (name, a, b))
            out('v2 settings (V2): %s' % ', '.join('%s=%r' % kv for kv in sorted(V2.items())))
            continue
        if nm == 'scenarios':
            scenario_cycle(out)
            scenario_exit_over_owed_job(out)
            scenario_selfcheck(out)
            scenario_row_r_clamp(out)
            continue
        if nm == 'room':
            room_check(out)
            continue
        found = [r for r in RUNS if r[0] == nm]
        if not found:
            out('unknown run %s' % nm)
            return 2
        name, modname, desc, expect, cfg, opt = found[0]
        opt = dict(opt)
        must = opt.pop('must', None)
        must_depth = opt.pop('must_depth', None)
        if recmc_runs.avail_mb() < 1200:
            out('RUN %s SKIPPED: MemAvailable %d MB' % (name, recmc_runs.avail_mb()))
            summary.append((name, 'SKIPPED (memory)', False, 0, 0))
            continue
        use(V2MOD if modname == 'v2mod' else recmc)
        res = run(name, desc, expect, cfg, out, **opt)
        ok = res['ok']
        verdict = res['verdict']
        if must is not None:
            same = (res['states'], res['trans']) == must
            out('  REGRESSION %s: states=%d transitions=%d, recmc-output.txt has states=%d transitions=%d: %s' % (
                name, res['states'], res['trans'], must[0], must[1], 'IDENTICAL' if same else 'DIFFERENT'))
            ok = ok and same
            verdict += '; counts %s' % ('identical to recmc-output.txt' if same else 'DIFFER from recmc-output.txt')
        if must_depth is not None:
            d = res['viols'].get(must_depth[0], {}).get('depth')
            same = d == must_depth[1]
            out('  REGRESSION %s: %s at depth %s, recmc-output.txt has depth %d: %s' % (
                name, must_depth[0], d, must_depth[1], 'IDENTICAL' if same else 'DIFFERENT'))
            ok = ok and same
        cov = res['m'].cov
        for key in sorted(cov):
            if key.startswith('row X seals while'):
                out('  NOTE %s: "%s" = %d' % (name, key, cov[key]))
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
