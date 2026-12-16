# Inlining the special-register helpers (2026-12-16), step 1: measured by PTX override

User 12-16 ("做 helper 内联"). Written before any timed unit.

## What is known

- In the patched module (block_sched on mul_mat_vec_q) helpers 0502 (global timer), 0509 (SM id)
  and 0511 (lane id) are real calls in the machine code (CALL.REL + RET around one S2R / CS2R).
- `make_inl.py` replaces each call sequence by the register read into the call's result
  register (0510, warp id, too). Offline ptxas sm_87 on the dumps: full 18 -> 13 calls, 64
  registers, 592 B stack both; lane-only 56 registers, stack 592 -> 0. In the no-write probe the
  inlined timer values are dead and ptxas removes them (its kernel is identical to lane-only), so
  the no-write step is not compared with inlining.

## Items (one pass, shuffled; build pace-fix-wip; graphs off; -r 5; E as port-mmvq)

`tg:base`, `tg:base-aa`, `tg:port-mmvq-lane`, `tg:port-mmvq-lane~inl`, `tg:port-mmvq`,
`tg:port-mmvq~inl`. `~inl` = `BPFTIME_CUDA_PTX_OVERRIDE_DIR` with the inlined module. Validity: an
override applied exactly when the item names one; no register cap applied (none as built).
Two passes i1, i2.

## Reported

Added microseconds per token against `tg:base`; gain of inlining = as built - inlined, per pass,
against resolution. Counts equal (full: every record delivered, records and attempts as built).

## Worth building (the rule)

Inlining gains beyond resolution in both passes on the full probe. Otherwise not built.

## Predictions

lane: 0.4-0.5 ms of its 0.5 ms recovered; full: 0.8-1.2 ms per token (two lane calls, two timer
calls, one SM id call).

## Addendum 1 (after passes i1, i2; before any latency-histogram unit)

i1/i2 on block_sched: the lane-only probe gains 0.43-0.59 ms per token with inlining (its stack
frame goes, 592 B -> 0); the full probe does not gain (-0.09 / +0.10 ms; its write keeps the
frame): the rule as written is not met for block_sched. Offline, the latency histogram's
mul_mat_vec_q module also loses its frame with inlining (592 B -> 0, 64 registers uncapped).
Second tool, reported against the same rule: latency histogram (`wa/run_wl.sh`), items
`tg/pp: base base-aa lat lat~same lat~inl` (`lat~inl` = the `lat~same` overrides, which carry
the agent's `.maxnreg 60` by hand, with the helpers inlined), two passes l1, l2. Gain = lat~same -
lat~inl beyond resolution in both passes on tg.

## Addendum 2 (after l1, l2; before the build's runs)

l1/l2: the latency histogram gains 1.09 ms per token on tg (5.4 points) and 0.42-0.47 points on
pp, beyond resolution in both passes, totals equal: the rule (addendum 1) is met for that tool.
Built: bpftime's routing pass replaces plain call blocks of 0502/0509/0510/0511 in probe
functions by the register read (test `[special-register-routing]`). Checks on the frozen build
`inl-wip`: (1) the 71 reference objects' patched PTX equals pace-fix-wip's with exactly those
call blocks replaced (script `cmp_inl.py`), (2) suites as before plus the new test, (3) timed, two
passes against pace-fix-wip in the same pass: latency histogram tg and pp (`lat` vs `lat@inl`,
as built, the agent's register cap applying as it decides), block_sched full and lane-only tg
(`port-mmvq` vs `port-mmvq@inl`, `port-mmvq-lane` vs `port-mmvq-lane@inl`). Kept if no cell is
slower beyond resolution in both passes and the latency histogram's tg gain holds in both.
