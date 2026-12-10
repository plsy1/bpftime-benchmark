# The plan's result in one run: plan-start build against the current build (2026-12-10)

Written before any timed unit of this round. User 12-10 evening: the group meeting is on 12-11
and the plan's steps were each timed only against the step before; one table of each map's cost
before and after the plan is wanted ("明天就组会汇报进度了").

## What is measured

The plan's section-1 table (`gpu/opt-plan-20261207/PLAN.md`, from `gpu/ovr-20261206`) gave each
map's cost with its minimal probe (one map operation, every thread) against the empty probe, on
lud and tg. This round repeats exactly that table on two builds in the same passes:

- **p0** = `builds/p0-9cbfc34e1`: bpftime 9cbfc34e1, whose code is 08ff7993f (the record stream's
  stage one, the build of the 12-04 meeting and of the plan's table); 9cbfc34e1 changes only
  CLAUDE.md. Built 12-10 by `build_p0.sh` (checkout, `cmake --build build-cuda --target
  bpftime-agent bpftime-syscall-server`, copy, back to the branch head).
- **s10** = `builds/s10-92d68ce8c`: the current build (S1, S2, S3, S5 in part, S6, S7, S10;
  S8 reverted).

Runner `run_cum.sh` (from `run_ovr.sh`, unchanged per unit except the build): cells ludi
(Rodinia `lud -s 2048`, `CUDA_MODULE_LOADING=EAGER`, the timed region in ms, 10 processes per
item) and tg (llama.cpp tg128, `llama-bench -r 5`, tokens/s = median of samples 3-5, one
process per item). Objects `mbench/bpf/<probe>_<ludi|tgk>.bpf.o`; 1533 with `PT_PREFILL=m:1`;
1534 without a consumer (`mo1534-absent`, `PT_DRAIN_US=0`), as the plan's table.

Items, each on both builds: `empty`, `empty-aa` (A/A), `empty2` (1530's zero: its probe has an
entry and an exit), `mo1530`, `mo1531`, `mo1532`, `mo1533`, `mo1534-absent`. 16 items per cell.

Order: a pre-check pass (`PRE=1`, one process each, tg `-r 1`, read alone before p1, untimed),
then timed passes p1 and p2, each all (item, sample) units shuffled by the pass label, under the
GPU lock, with no build or other GPU work during them. Clocks: cpu5 1728000, GPU 1020000000,
EMC unchanged, checked before every unit.

Validity: a unit is valid with rc 0 and no PTX override applied. Only valid units are read.

## What is reported (no keep/revert decision: report only)

- A map's **cost** on a build = (time per unit with the map probe - time with that build's zero
  probe) / time with the map probe, i.e. the throughput lost against the empty probe
  (`analyze_ovr.py`'s `drop`, the measure of the plan's table and of the 12-04 meeting's table).
  Absolute added time too: ms per lud run, µs per tg token.
- Zero probe: `empty`; for 1530 `empty2`.
- **Gain** = p0's added time - s10's added time, per pass.
- Resolution per build and pass: |empty - empty-aa|. A cost within its build's resolution in
  both passes is reported as "within resolution", not as a number. A gain is reported as a gain
  only if it exceeds the sum of both builds' resolutions in both passes.
- The two builds' empty probes are compared too (framework difference); since S5 and S6 an empty
  probe has timed differently between builds with identical PTX, so costs are always taken
  against the same build's zero.

## Predictions (from the steps' own runs; for honesty, not a rule)

| map | expected on s10 against p0 | from |
|---|---|---|
| 1530 | cost within resolution of empty2 on both cells (the minimal probe's value is dead) | S3 |
| 1531 | lower by about the gate (lud 0.49-0.78 ms; tg 136-165 µs/token) | S2 |
| 1532 | tg about 24.5% to about 16.5%; lud lower (S1 did not time lud) | S1, S2 |
| 1533 | lud about 2.7-2.8 ms and tg about 510-525 µs/token lower, plus the gate | S5, S2 |
| 1534 (no consumer) | lud about 12.5 to 6.5 ms, tg about 1,500 to 1,320 µs/token, plus the gate | S6, S2 |

Any map whose cost is not lower on s10 beyond resolution is reported as such, with no rerun
chosen after seeing the numbers.

## Addendum 1 (12-10, before the pre-check; advisor review)

- **A live 1530 probe.** `mo1530` keeps the plan table's definition, but its value is dead, so
  after S3 it is expected to cost nothing; that row alone would say "thread-local state costs
  nothing now", which holds only for a probe that never reads its value. Added on both builds and
  both cells: `mo1530l` (`optck/bpf/mo1530l_<ludi|tgk>.bpf.o`, unchanged since 12-07; the exit
  reads the entry's value; S3's `l` items), zero `empty2` (byte-identical to `optck`'s). It is the
  row reported for thread-local state; `mo1530` is reported as "a probe whose value is never
  read". Expected: S3 removed 91-92% of it on lud (4.14-4.20 ms of about 4.5 ms per run) and
  32-35% on tg (237 µs of about 700 µs per token), plus S2's gate.
- **p0 must reproduce the plan's table.** p0 is rebuilt after the fact with no reference md5.
  Each p0 cost is checked against PLAN §1 (lud: 1530 6.70-6.79 ms, 1531 7.47-7.83, 1532
  28.03-28.06, 1533 10.46-10.50, 1534 12.75-12.79; tg: 1530 425-444 µs/token, 1531 736-760,
  1532 24.6-24.9%, 1533 1445-1455, 1534 1716-1733). A p0 cost that differs beyond this round's
  resolution plus the plan's range is flagged and not used as "before" until explained (first:
  one untimed p0 PTX dump of that probe against `mbench/dumpv`). Clock or day drift that moves
  the empties of both builds alike is not such a difference.
- The meeting note uses this round's same-pass numbers for both builds; where p0 differs from
  the 12-04 figures within the check above, the note says the numbers were measured again.

## Addendum 2 (12-10 21:50, after the first pre-check, before any timed unit)

- **The first pre-check could not be used.** Every p0 unit logged "could not be patched": ptxas
  "State space mismatch ... instruction 'ld'", and the kernels ran unprobed. Cause: the agent
  dlopens its PTX pass libraries (`ptxpass_kprobe_entry`, `ptxpass_kretprobe`,
  `ptxpass_kprobe_memcapture`) from build-cuda by absolute path (`DEFAULT_PTX_PASS_EXECUTABLE`),
  and a frozen build held only the agent and the server. p0's agent ran with the head's passes,
  whose gate loads the switch word with `ld.const` (S2) while p0 declares it `.global`. Kept as
  `out-pre1-shared-passes.log`.
- **Earlier steps are not affected.** Since 08ff7993f only S2 (c4982a786) changed the pass code
  (`git log 08ff7993f..HEAD -- attach/nv_attach_impl/pass/`), and every frozen-build comparison
  since S1 had both builds at or after S2, so both used the same pass code.
- **Fix.** Each frozen build now holds its own pass libraries (`build_passes.sh`: checkout, build
  the agent, server and the three passes, copy, back to the head; both agents' md5s reproduced:
  p0 d1e0aefc / c747c3f8, head f9a68152 / 2a02df2e). `run_cum.sh` sets
  `BPFTIME_PTXPASS_LIBRARIES` to the unit's build's copies. A unit is valid only with rc 0, no
  override, no "could not be patched", and its build's pass path in the client log.
- The pre-check is run again; the rest of the rules stand.

## Addendum 3 (12-11 00:10, after p1 and p2, before any PTX dump)

p1 and p2: 396 of 396 units valid, every clock line fixed. The p0 check of addendum 1, read
strictly (this round's p0 resolution 0.092 / 0.049 ms per lud run, 3.0 / 2.3 µs per tg token,
added to the plan's range), flags these p0 costs (p1 / p2):

- lud 1530 (`mo1530`): 6.580 / 6.927 ms against 6.70-6.79 (one pass low, one high; their mean
  6.75 is inside the range);
- lud 1534: 12.859 / 12.697 ms against 12.75-12.79 (p2 0.004 ms past);
- tg 1533: 1,480 / 1,468 µs/token against 1,445-1,455 (both high, 1-2%);
- tg 1534: 1,730 / 1,754 µs/token against 1,716-1,733 (p2 high, 1.2%);
- tg 1532: 24.91 / 24.92% against 24.6-24.9%.

The others reproduce (lud 1531, 1532, 1533; tg 1530, 1531). None is near the failure the check
was written for (the shared-pass break gave costs of about 0). As addendum 1 prescribes, the
first step is one untimed p0 dump of each probe's patched PTX (`run_cum.sh` with `DUMP=1 PRE=1`,
all seven p0 probes on both cells), compared byte for byte with `mbench/dumpv` (the 12-06 round's
dumps of the same objects; `mo1530l` has no 12-06 dump and is not compared). Identical PTX means
p0 runs the plan table's code and the differences are run-to-run spread; they are then used as
"before" with the note "measured again". Any difference in PTX is reported and that row is not
used as "before".
