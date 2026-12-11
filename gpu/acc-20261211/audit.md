# PLAN §5 audit: counts, suites, mutation checks per step (read 12-11, no runs)

| step | suites | per-run counts / identities in its timed runs | controls (mutation checks) |
|---|---|---|---|
| S2 (`opt-checks2-20261208`) | `bpftime_nv_attach_tests` 99 of 100; the failure, `[ptx-failure]`, predates S2 (same with S2's files reverted) | patched PTX byte for byte K2's `o1531-cgate` rung on ludi and tg | end-to-end `detach_k.sh`; control `s2b-nogate` failed as it should |
| S1 (`s1-build-20261209`) | runtime GPU suites pass | G3: exact counts in every run of both builds | the inline text with `tid.x`/`tid.y` swapped: caught |
| S3 (`s3-build-20261209`) | runtime GPU suites pass | G3: semantics and check sums in every run | the write-back move deleted: caught on exactly the 768 calling threads |
| S5 (`s5-build-20261210`) | runtime GPU suites pass | G3 in every run | controls failed exactly as predicted |
| S6 (`s6-build-20261210`) | runtime GPU suites pass | all units VALID (accounting identities) | `ctl3` (FAULT=3) and the routed-text controls failed as predicted |
| S7 (`s7-build-20261210`) | devhash delivery tests; other runtime GPU suites pass | G3 in every run | `s7-ctl-order` behaved exactly as predicted |
| S8 (`s8-pass-sched-20261210`, reverted) | record stream 25 of 25; other GPU suites 82 of 82 | all units VALID | the wall-time control behaved as predicted |
| S10 (`s10-agent-launch-20261210`) | record stream 25 of 25; other GPU suites 81 of 81; `[cuda-no-device]` alone 1 of 1 | 93 of 93 units VALID per pass, every accounting identity | `hook-control` (plain launch) held until the release, as predicted |

Gaps:
- No step checked 12-03's exact counts on the eight application cells after S2. This round does
  (`RULES-acc.md`, counts).
- S10's lock test covers the wrapper. 1531's and 1533's launch sites never ran with the mutex
  held (S10 README).
- `[ptx-failure]` has failed since before S2: a PTX compile error does not reach the caller as an
  exception. Not looked into. It is relevant to L1 (patched modules refused by ptxas).
