# CC: record contents, HAProxy (x86 NUC, 2026-12-09; reviewer A round 14 W2)
Predictions plans/CC-PREDICTIONS.md (hashed in plans/CC.sha256 before any run; verified). First attempt used the nginx
image by mistake (sslsniff could not attach; kept as raw/CC-20261209-wrongimage); rerun with the HAProxy image as H7
(plans/CC-PREDICTIONS.md.notes). chain-CC.sh: timers paused and restored; network identical before/after.
Design: sslsniff -x stdout captured, HAProxy 16 B, H4 (4 threads pinned 1:1, the paper's runs) and H8O (8 threads on
CPUs 2-3), legs Kb, Tern checked (Dallpc), Tern unchecked (Dall), current bpftime checked (Olpc); 3 reps x 3 s; 24/24
valid. Checker harness/analyze_cc.py: every WRITE must equal the canonical response (91 B), every non-empty READ the
canonical request (47 B); canonical = the kernel leg's most frequent payload.
## Results (3 reps summed)
| leg | H4 records / corrupted | H8O records / corrupted |
|---|---|---|
| batched kernel | 3,408,638 / 0 | 1,777,445 / 0 |
| Tern checked | 4,298,283 / 0 | 2,209,121 / 159 (0.007%) |
| Tern unchecked | 4,757,633 / 0 | 2,418,985 / 39 (0.002%) |
| current bpftime checked (per-CPU lock) | 3,744,683 / 0 | 1,954,967 / 0 |
Excluded as legitimate: one HTTP/2 preface per bpftime run (the harness's readiness probe, which kernel sslsniff, attached
later, does not see) and 12-13 records per leg truncated at the consumer (data a prefix of the canonical payload).
Corrupted records are responses (WRITE, len 95) whose bytes are partly another thread's request or response: the
per-CPU staging slot (sslsniff's percpu ssl_data) overwritten by another thread on the same CPU between staging and
output (kind 2).
## Against predictions: C1, C2, C3 (0-1%) held; C4 held (24/24 valid).
