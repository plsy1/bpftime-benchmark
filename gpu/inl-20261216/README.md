# Special-register helpers inline (2026-12-16)

User 12-16 ("做 helper 内联"). Rules `RULES-inl.md` (written before any timed unit; addendum 1
after the block_sched override passes, addendum 2 after the latency-histogram override passes).
bpftime 03e23ea7a; frozen build `inl-wip` (same source), compared against `pace-fix-wip`
(3d79fc533) in the same passes. llama.cpp, llama-bench `-r 5`.

## Mechanism

Helpers 0502 (global timer), 0509 (SM id), 0510 (warp id), 0511 (lane id) are one register read
in the trampoline but real calls in the machine code (CALL.REL + RET around one S2R/CS2R), and the
opaque call keeps the probe's 592-byte frame. The routing pass now replaces each plain call block
of them in a probe function by the read into the call's result register.

## Steps

1. Override passes i1/i2 (block_sched, graphs off): lane-only gains 0.43-0.59 ms per token; the
   full probe does not (-0.09 / +0.10 ms). Rule not met for block_sched.
2. Override passes l1/l2 (latency histogram, graphs on, `.maxnreg 60` by hand): tg 2.93-2.94 ->
   1.84-1.85 ms per token, pp -0.42/-0.47 points; totals equal. Rule met: built.
3. The build, against pace-fix-wip in the same passes b1/b2 (as built: the agent decides the cap):

| Cell | Pass | resolution | without inlining | inlined |
|---|---|---:|---:|---:|
| latency histogram tg128 (graphs on) | b1 | 0.004% | +3,020 us (16.73%) | +1,705 us (10.19%) |
| latency histogram tg128 | b2 | 0.043% | +2,922 us (16.29%) | +1,847 us (10.95%) |
| latency histogram pp512 | b1 | 0.235% | +4.0 us (0.97%) | +4.4 us (1.06%) |
| latency histogram pp512 | b2 | 0.102% | +5.6 us (1.36%) | +3.3 us (0.80%) |
| block_sched mul_mat_vec_q tg128, every record (graphs off) | b1 | 0.081% | +10,972 us (40.23%) | +9,546 us (36.93%) |
| block_sched | b2 | 0.265% | +11,080 us (40.62%) | +9,789 us (37.67%) |
| lane check only | b1 | | +1,155 us (6.62%) | +581 us (3.44%) |
| lane check only | b2 | | +1,211 us (6.95%) | +558 us (3.33%) |

- block_sched gains as built though not as an override: the built kernel's PTX equals the
  override's (up to the inlined lines' text), but the agent's register cap, which overrides skip,
  now applies (64 -> 56 registers, 8 -> 9 blocks per SM at 128 threads; before inlining the frame
  kept it from applying).
- Counts: block_sched delivered every record (490,975,232); histogram totals equal.
- The 71 reference objects call none of these helpers: their patched PTX is byte-identical.
- Suites: record stream 27/27, GPU 81/81, no-device 1/1, nv_attach 130 of 131 (the new
  `[special-register-routing]` 3/3; the known `[ptx-failure]`).

## Against the rules (addendum 2)

No cell slower beyond resolution in both passes (pp b1 +0.09 points within 0.235%); the latency
histogram's tg gain holds in both passes. Met.

## Decision

Kept (user 12-16: "保留并推送").
