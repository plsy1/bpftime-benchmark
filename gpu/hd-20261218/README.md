# Why bpftime's hotspot delivery costs more than Neutrino's (2026-12-18)

Rules: `RULES-hd.md` (written before the runs). One run per host under nsys, one without; the
layer's pass trace on in all four (`*.trace`). Builds: bpftime `builds/pw-wip`, Neutrino
`proto/neut-pw` on `builds/gm-dev`, both gpu_maps eeb01a8. Same cell (hotspot) and runners as
gpu/pwn-20261218 (`bpf_one.sh` got two optional hooks for this, `bpf_one-hooks.diff`).

| | bpftime (kernelretsnoop port) | Neutrino (block_sched port) |
|---|---:|---:|
| records delivered / dropped | 29,584,000 / 0 | 29,584,000 / 0 |
| record payload, slot (8 + S) | 32 B, 40 B | 16 B, 24 B |
| bytes through the stream | 1.18 GB | 0.71 GB |
| passes (nsys run / plain run) | 283 / 293 | 188 / 223 |
| scan kernels, GPU time (nsys) | 282, 168.1 ms | 187, 67.8 ms |
| switch kernels, GPU time (nsys) | 283, 12.3 ms | 188, 4.4 ms |
| layer GPU time per record / per byte | 6.10 ns / 0.152 ns | 2.44 ns / 0.102 ns |
| delivering thread CPU (plain / nsys) | 302 / 337 ms | 209 / 276 ms |
| CPU per byte (plain) | 0.255 ns | 0.294 ns |
| GPU + CPU per byte | 0.408 ns | 0.396 ns |
| application kernel GPU time (nsys) | 1,972.8 ms | 1,792.7 ms |
| region (nsys / plain) | 1,977 / 1,966 ms | 2,146 / 2,078 ms |

Findings.
1. The region growth of gpu/pwn-20261218 (+175 ms bpftime, +62 ms Neutrino) is the layer's GPU
   time: scan + switch kernels take 180 ms on bpftime and 72 ms on Neutrino. The difference is on
   the GPU side.
2. bpftime moves 1.67x the bytes (40-B slots against 24-B slots) and spends 2.5x the GPU time:
   per byte 1.5x Neutrino's, above the rules' 1.3x. Of the 108 ms more, record size explains
   48 ms (Neutrino's 0.102 ns/B on bpftime's 1.18 GB gives 120 ms); 60 ms is left.
3. The CPU side is not the cause: per byte bpftime's delivering thread costs less than
   Neutrino's (0.255 against 0.294 ns), and GPU + CPU together match (0.408 against 0.396 ns).
4. 268 of 282 scans (bpftime) and 178 of 187 (Neutrino) run while hotspot's kernel runs, so a
   scan's duration includes sharing the GPU with it. bpftime's probed kernel is itself heavier
   (1,973 against 1,793 ms GPU time: a different tool's probe), and bpftime runs more, smaller
   passes. Either can account for the rest; this check cannot separate them (the scans could not
   be paired with the trace's passes, and too few run alone).

Verdict by the rules: not record size alone (GPU per byte 1.5x). No bpftime-specific code shows up
on the CPU side; the remaining 60 ms is in the scans' GPU time while they share the GPU with a
heavier probed kernel, or in the pass count. To separate the two: the scan alone at S = 16 and 32
with the same records per pass (a microbenchmark), not done here.
