# HM (12-11): per-hit cost of an empty uprobe, kernel at entry vs +4 vs bpftime userspace hook, one session
Setup: tb (gcc -O2 -fcf-protection=full; target = endbr64; lea; ...; target_push = endbr64; push %rbp; ...),
2M calls per run after a 10% warm-up, tb on CPU 2, loader/server on CPU 4, CPUs 2/4/6 pinned at 3.5 GHz
(harness pin-cpus.sh), measure lock held. Same loader binary `ub` (libbpf, empty SEC("uprobe") program) for
kernel runs (root) and bpftime runs (LD_PRELOAD syscall-server for ub, agent for tb), official bpftime 4708f409
build-paper-official. 10 rounds; variant order shuffled per round. Per-hit cost = ns/call minus the 'none' run
of the same round. Variants: none; K0 = kernel target+0 (endbr64); K0p = kernel target_push+0 (endbr64);
K4p = kernel target_push+4 (push, emulated); U0 = bpftime target+0; U0p = bpftime target_push+0.
Statistics: per-variant median over rounds; ratio CIs = bootstrap (10,000) over rounds of median ratios.
Predictions:
- H1: K0 per hit in [1,300, 1,500] ns (12-06: 1,392).
- H2: K4p per hit in [430, 530] ns (12-06: 479).
- H3: U0 per hit in [110, 200] ns (4.4 GHz E3: 122.8 ns).
- H4: K0/U0 >= 7 and K4p/U0 <= 4.
- H5: U0p within +-15% of U0 (the userspace hook does not depend on the first instruction).
- H6: K0p within +-5% of K0 (both endbr64, both single-stepped).
