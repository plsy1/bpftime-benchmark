# The inline record write on a PTX host: measured before changing the emitter (rules, 2026-12-18)

User 12-18: fix problems 2 and 3 together (the record write: NVBit's inline register form matched
its channel, gpu/nw-20261218). Advisor: show the gain on a PTX host before changing the emitter.
Written before the override is timed.

## Form

bpftime, block_sched on mul_mat_vec_q (`nb/bpf/bs-mmvq.bpf.o`), build so-wip. The patched PTX
(dump) has the emitter's inline hint (W1) and then a call of `__bpftime_recstream_emit`, which
reads the word again and copies the record from the probe's stack. `make_iw.py` replaces only the
call with the same protocol inline, as the emit function's own PTX does it (dump lines of the
function): W2 `atom.acq_rel.gpu.global.add.u64` of 64 on the word; closed or index >= CAP: return
-11 / -28, counted by the word; W3 the record's words loaded (generic) from the same pointer and
stored weak into the slot; W4 `st.release.gpu.global.b64` of the commit (C_COMMITTED | lap << 44 |
words << 32 | index). Everything else in the module unchanged (the emit function stays defined).

## Checks

- ptxas on both modules: mul_mat_vec_q's registers, spills, and blocks per SM at its block size.
- One run: records 13,021,184 for tg 16 (as before), 0 dropped.

## Timed

llama-bench tg128 -r 5, graphs off, two passes, order reversed: base, as built, override
(E 67,108,864, every record delivered). Read: throughput lost; how much of block_sched's cost the
inline form removes. A form that is no slower and keeps the register count (or blocks per SM) is
the candidate for the emitter.
