# Wait-when-full mode: checks (written before the code, 12-17; plan gpu/wait-plan-20261217)

## Correctness (gpu-maps test, a CUDA program on the C API and the CUDA C device forms)

T1 overflow: stream E = 32,768 (the floor), 32-byte records, overflow round 1 MiB; a producer
   kernel of 2048 x 128 threads, one record per thread with its unique id, 4 launches (1,048,576
   records, 32x E), a consumer polling every 10 ms: every id delivered exactly once (bitmap),
   drops 0, OF_WRITTEN > 0, attempts identity holds.
T2 slow consumer: the same with the consumer paused 2 s after its first batch: drops 0, the
   kernel waited (WAITS > 0), every id once.
T3 consumer gone: the consumer never polls; wait bound 1 s: the program ends, each launch's time
   under wait bound + 2 s, gone set, DROP_GONE > 0, attempts = delivered + drops.
T4 partial round: one launch of 1,000 records forced into the overflow (stream filled first),
   then a synchronize, then poll: all 1,000 delivered before exit (the flush after the sync).
T5 control: the wait variant built with the crosser's doorbell ring removed: T1 must fail (hang
   bounded by the wait bound, gone set, drops > 0) -> the test detects it.
T6 drop mode unchanged: a stream opened without the mode: the PTX headers of the existing
   device text byte-identical to before (git diff empty), and T1 run in drop mode shows drops > 0
   (the mode is what changes it).

## bpftime (later step)

B1 the 71 reference objects' patched PTX identical to gm2-wip (no map uses the flag).
B2 suites as before.

## Timed (later step, its own rules addendum before running)

## Amendment 1 (12-17, after T2 failed; written before the reruns)

T2 as written paused the consumer for 2 s, longer than the decided wait bound of 1 s, while
expecting no drops: the rule contradicted the decision, and the run did what the bound says
(GONE after 1.000 s of no progress, every later writer dropped and counted, the longest launch
1.015 s). Split:
T2a slow: the consumer pauses 0.5 s after its first batch: drops 0, every id once, WAITS > 0,
    and the longest launch at least 0.3 s (the writers did wait for the consumer).
T2b stall: the consumer pauses 2 s: GONE set, drops > 0, attempts = delivered + drops, the
    longest launch under 1 s + 2 s.
The first T2 run stays reported as failing the rule as written.
