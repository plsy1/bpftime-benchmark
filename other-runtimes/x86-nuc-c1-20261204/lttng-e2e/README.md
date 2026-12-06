# LTTng-UST end to end: the price of exact context fields (2026-12-04)

nginx 1.26.3 (one worker, TLS on 4043, 16 B page, access log), wrk -t4 -c100 10 s per run.
Probe: `probe/libsslprobe.so` (LD_PRELOAD wrapper of SSL_read/SSL_write, tracepoint `sslp:rw`), linked to the
patched LTTng-UST 2.13.10 in `install/`. Session: snapshot (overwrite) channel, 1 MiB x 16, contexts vtid, vpid,
procname, vuid. Every request gives 3 events (SSL_read 50 B, SSL_read EAGAIN, SSL_write 252 B; full-trace trial:
963,519 events / 321,137 requests, no discarded events, ids are the worker's).

Configs (`e2e-run.sh`): B nginx alone; P0 probe preloaded, no session; Lown LTTng's own context caches; Lcache libidc
cache (fork handler + set*id wrappers, mode 0); Lsys libidc, a system call per query (mode 2); Lsec libidc cache kept
exact by seccomp change notification (mode 1, helper `../seccomp/helper-dbg`); SEC the seccomp filter alone, no probe.
The script prints the libidc mode read from the worker (`idc-state.py`) so a silent fallback shows.

Run: `run-pinned.sh 10 10 r10.csv` (measure lock, CPUs 2,4,6 at 3.5 GHz, nginx on 2,6, sessiond/consumerd on 4,
wrk on 8-11, config order rotated per round). Analysis: `analyze.py r10.csv` -> `analysis-r10.txt`.

## Results (10 rounds, paired GMR, 95% CI; ns per event from paired request times / 3)

| | rps | vs | ratio | ns/event |
|---|---|---|---|---|
| B | 93,176 ± 319 | | | |
| P0 | 91,214 | B | 0.979 [0.975, 0.983] | +77 |
| Lown (LTTng as shipped) | 86,290 | B | 0.926 [0.919, 0.933] | +286 |
| Lcache | 85,802 | Lown | 0.994 [0.987, 1.002] | +22 ± 29 |
| Lsys (exact by system calls) | 75,966 | Lcache | 0.885 [0.878, 0.892] | +503 ± 32 |
| Lsec (exact by notification) | 84,164 | Lcache | 0.981 [0.975, 0.987] | +76 ± 25 |
| SEC (filter alone) | 91,644 | B | 0.984 [0.976, 0.991] | +60 ± 29 |

- Exact fields by system calls cost 11.5% of nginx's throughput on top of tracing (0.5 us per event: four
  queries); exact by change notification 1.9% (76 ns per event), about what the filter alone costs nginx (SEC/B 1.65%:
  its ~10 other system calls per request pay the filter check). Lcache ~ Lown: libidc's cache costs what LTTng's does.
- Exactness of these configs (exact/): lttng-own wrong in scenarios 4-8 (tid/pid), 9-11 (comm), 12 (uid);
  idc-syscall and idc-seccomp none (idc-seccomp's raw-thread-clone case is masked: the test process stays uncached).

## Problems found on the way
1. LTTng-UST caches `getenv` results as pointers into the environment (`src/common/getenv.c`). nginx reuses that
   memory for its process title, so the worker, re-running LTTng's constructor after fork, built its per-user
   sessiond path from garbage (`/.lttng/lttng-ust-sock-8`) and never registered (0 events; it registered only with
   a root sessiond, through the global socket). Patched here to copy the values (`getenv.c.orig` is the original).
   An unpatched LTTng-UST 2.13 traces no nginx worker under a per-user session daemon.
2. LD_PRELOAD must apply to nginx, not to `taskset`: preloaded into taskset, libidc installed the filter and its
   listener there, nginx's own install then failed (EBUSY: one listener per filter chain) and libidc fell back to
   mode 2 silently (first Lsec smoke 88k rps, slower than Lsys). Fixed in e2e-run.sh; the mode column guards it.
