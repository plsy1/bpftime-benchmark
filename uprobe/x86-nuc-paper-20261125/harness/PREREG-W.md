# W: kernel consumer policies and CPU per request (x86, exploratory), written 2026-12-02 before the run

Motivation: mock review 2026-12-01 (reviews-v2-zh.md): (A-W3/B-W6) Kb is one point (wakeup every 32 samples);
the kernel could use Tern's consumer policy; (B-W5) total CPU per request not reported.

Session W (one session, n = 20 measured reps after 1 warm-up, 10 s, 16 B, policy M, rotated order as usual):
B; K; K+PB_WAKEUP=32 (Kb); 64; 128; 256; Kwm = K@S4poll+PB_WATERMARK=32768 (epoll, wake at half of the 64 KiB
per-CPU buffer); Knap = K@S4poll+POLL_US=100+PB_WAKEUP=1000000 (napping consumer, no wakeups);
Knapwm = K@S4poll+POLL_US=100+PB_WATERMARK=32768 (napping + watermark backstop, Tern-like); Dnpc; Dn; Dxn+EXACT.
s4poll = s4's BPF object (objdump identical) + sslsniff-poll.c consumer.

Analysis (fixed now): for each kernel variant v, GMR of paired throughput Dnpc/v, Dxn+EXACT/v and v/Kb, 95 % t-CI on
log ratios over reps (estimator of analyze_c2.py). Best kernel variant = highest mean throughput among audit-valid
variants. CPU per request (descriptive, means and 95 % CI): nginx_cpu_ns/req, sniff_cpu_ns/req, and all-CPU busy
time per request (sum over CPUs of busy_all x wall_s / req_wrk). Losses: reported lost records per leg.
Exploratory: no multiplicity correction, no equivalence claims. Smoke (W-smoke, W-smoke2): napping legs report
small bursts of lost records on CPU 6 (reported, so audit-valid); they will be reported, not hidden.
