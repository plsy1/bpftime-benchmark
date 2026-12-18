# The inline record write on a PTX host (bpftime): no gain (2026-12-18)

User 12-18: fix problems 2 and 3 together. NVBit's inline register form matched its channel
(`gpu/nw-20261218`); before changing gpu-maps' PTX emitter (used by bpftime and Neutrino), the same
form was tried on bpftime as a PTX override. Rules `RULES-iw.md`.

`make_iw.py` replaces the emitter's call of `__bpftime_recstream_emit` in block_sched's patched PTX
(mul_mat_vec_q, build so-wip) by the same protocol inline (W2 acq_rel add, W3 two loads from the
probe's record and two weak stores, W4 release commit), the hint (W1) as before.

| Check | Result |
|---|---|
| ptxas, mul_mat_vec_q | 64 registers, 592-byte stack frame, no spills, in both |
| one run, override loaded | 490,975,232 records, 0 dropped (as built) |

llama.cpp tg128 -r 5, graphs off, two passes (median t/s, throughput lost):

| Item | Pass 1 | Pass 2 |
|---|---:|---:|
| no tool | 61.52 | 61.58 |
| as built (call) | 38.65 (37.17%) | 38.93 (36.78%) |
| inline override | 38.68 (37.12%) | 38.81 (36.97%) |

Equal within 0.2 points. The inline form pays only under NVBit's 24-register cap, where the call
and the record in local memory cost 47 local-memory operations; a PTX host has no such cap here.
Decision by the rules: the PTX emitter keeps the call (the tested protocol); the CUDA C device form
for nvcc-compiled hosts gets the inline write.
