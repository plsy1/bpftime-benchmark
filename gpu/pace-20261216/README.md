# The record stream's delivery pacing (2026-12-16)

User 12-16 ("先改交付节奏"). Rules `RULES-pace.md` (written before any code change). bpftime
ff75699ad (trace-only kick hook) + 3d79fc533 (the change); frozen builds `pace-kick-wip` (old
pacing + hook) and `pace-fix-wip` (the change; identical source to 3d79fc533).

## Cause (traced)

The guard (next pass no sooner than 4 x the last pass's work) makes the gap proportional to the
last pass's work, and the work grows with the records the gap lets in. On llama.cpp tg,
`mul_mat_vec_q` (33M records/s, about 6 ns each) the loop's gain is about 1: one slow pass (2.0
instead of 1.3 ms) started a doubling, 214k, 317k, 698k, 1.4M, 2.8M, 5.5M, 8.9M records per pass
(12.4-12.9 ns per record in the growing passes), the last a full buffer: 3.16M dropped
(`traces/tg-mmvq-L0.trace.gz`). Neutrino host, build x5f: drops in all 4 runs of 12-16 (0 of 11
on 12-15 under the shim of then; the old libraries do not run under today's shim, so the change
in frequency is not separated; the scheduling code is the same in both builds).

## Change

The guard counts the delivering thread's CPU time (launch + consume), and never puts a pass
later than the time at which, at the rate the last pass saw between its two switch launches,
half of E would be waiting (first form measured from the end of the consume: a kicked run still
reached 8.4M of 8.9M; measured from the switch launch: 4.5M, E/2). Records first: the thread keeps
to a fifth of a core only while that drops nothing.

## Checks

| Check | Old pacing | Change |
|---|---|---|
| Neutrino, 4 ms stall injected at pass 30 | runaway, 11,310,832 dropped (11.4%) | 0 dropped (twice); largest pass 4.47-4.53M = E/2, then shrinks back |
| bpftime, stall at pass 340 | recovers, 0 dropped | recovers, 0 dropped |
| Neutrino, no stall, trace off, 5 runs | (12-16: drops in 4 of 4) | 0 dropped in each, 222-245 deliveries |
| Delivery thread's CPU share (traces) | 16.6-17.6% | 17.6-18.3% |
| Patched PTX, 71 reference objects | | identical to x5f |
| Suites | | record stream 27/27, GPU 81/81, no-device 1/1, nv_attach 127/128 (known `[ptx-failure]`) |

## Timed, bpftime host, against x5f in the same pass (llama-bench `-r 5`, tokens/s, overhead vs no tool)

| Cell | Pass | resolution | x5f | change | change - x5f |
|---|---|---:|---:|---:|---:|
| rope_norm pp512 | t1 | 0.221% | 2378.72 (2.26%) | 2376.17 (2.37%) | +0.11 pts |
| rope_norm pp512 | t2 | 0.096% | 2389.33 (2.05%) | 2386.22 (2.18%) | **+0.13 pts** |
| rope_norm tg128 | t1 | 0.005% | 61.15 (0.59%) | 61.23 (0.46%) | -0.13 pts |
| rope_norm tg128 | t2 | 0.220% | 61.11 (0.67%) | 61.21 (0.51%) | -0.16 pts |
| mul_mat_vec_q tg128, E cap | t1 | 0.005% | 36.53 (40.62%) | 36.48 (40.70%) | **+0.08 pts** |
| mul_mat_vec_q tg128, E cap | t2 | 0.220% | 36.57 (40.55%) | 36.58 (40.55%) | 0.00 |
| mul_mat_vec_q tg128, E 262,144 | t1 | | 40.34%, 503,808 dropped | 40.02%, **2,532,953** dropped | |
| mul_mat_vec_q tg128, E 262,144 | t2 | | 40.36%, 1,187,910 dropped | 40.33%, 503,808 dropped | |

Every E-cap run delivered every record on both builds.

## Against the rules

- Drops at the cap: met (Neutrino 5 of 5, bpftime 4 of 4 with 0 drops).
- Timing: two cells are slower beyond resolution in one pass each (rope_norm pp t2 by 0.13 vs
  0.096%; mul_mat_vec_q t1 by 0.08 vs 0.005%), not in the other; the rules had no third pass.
  **Not met as written.**
- E = 262,144: more drops than x5f in t1, fewer in t2. **Not met as written.** At that size the
  fill bound (4 ms) is shorter than the record timer (5 ms), which it does not move, so the change
  does not act there; the drops come in bursts (503,808 occurs in both builds).

## Decision

Kept (user 12-16: "保留"), the timing rule not met as written.
