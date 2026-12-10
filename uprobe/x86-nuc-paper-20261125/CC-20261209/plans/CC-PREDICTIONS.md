# Predictions: CC record-content check (2026-12-09, before any run; reviewer A round 14 W2)
Question: are the records Tern delivers correct in content, not only in number, when several server threads share a
CPU's per-CPU staging slot (sslsniff stages each record in a per-CPU array; Tern indexes per-CPU maps by the CPU read
once and does not stop migration or preemption, kind 2)?
Design: plans/CC.txt via harness/session.sh; HAProxy 16 B responses (deterministic: http-request return of a 16 B
file), wrk requests deterministic; sslsniff -x stdout captured. Policies H4 (4 threads pinned 1:1) and H8O (8 threads
on 2 CPUs). Legs: batched kernel, Tern checked (Dallpc), Tern unchecked (Dall), current bpftime checked (Olpc, per-CPU
lock); 3 reps x 3 s. Check: every WRITE record must equal the canonical response and every non-empty READ record the
canonical request (canonical = the kernel leg's most frequent payload per direction); len field must equal data length.
C1 kernel: 0 bad records in H4 and H8O.
C2 H4: Tern (both legs) and current bpftime 0 bad records (one thread per CPU, no shared slot).
C3 H8O: current bpftime 0 bad (its lock serialises a CPU's program runs); Tern 0 to 1% bad records (a thread preempted
   between staging and output can have its slot overwritten by another thread on the same CPU).
C4 audit: every run delivered or reported every event (as the harness checks).
Reading fixed in advance: if C3's Tern count is > 0, the paper reports content corruption under oversubscription as a
cost of kind-2 inexactness, with the rate; if 0, it says contents matched in both settings, preemption included.
