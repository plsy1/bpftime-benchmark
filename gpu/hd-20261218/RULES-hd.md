# Why bpftime's hotspot delivery costs more than Neutrino's (2026-12-18)

Question. After the pre-waits, hotspot's region grew +175 ms on bpftime (kernelretsnoop port, 32-B
records) and +62 ms on Neutrino (block_sched port, record size read from the run), both delivering
the same 29.58 M records. Is bpftime's delivery dearer per record only because its records are
bigger, or is there something bpftime-specific?

Builds: bpftime builds/pw-wip (gpu_maps eeb01a8); Neutrino proto/neut-pw with builds/gm-dev
(eeb01a8). Same cell (hotspot), same runners as gpu/pwn-20261218 (bpf_one.sh hot krs-port,
neu_one.sh hot block_sched port with NO=neut-pw), clocks checked.

Runs (one each, untimed diagnosis):
1. each host under nsys (-t cuda), with the layer's pass trace (BPFTIME_GPU_REC_TRACE);
2. each host with the pass trace only (nsys may perturb).

Measures, per host: records delivered, record size, passes; GPU time of bpftime_rec_scan and
bpftime_rec_switch (nsys); the delivering thread's CPU time and wall time summed over passes
(trace `cpu`, `took`). Per record (ns) and per byte (ns/B) for GPU time, CPU time, and their sum.

Expectations: the layer's code is the same on both hosts, so its per-byte cost should match within
1.3x. If so, the gap is record size (plus record count per pass): one line in the paper, no fix.
If bpftime's per-byte cost is more than 1.3x Neutrino's, the difference is bpftime-specific
(its consumer, its E and pass pacing, or the agent's own work) and is looked into next.
The region difference itself is not a delivery cost: on bpftime part of the delivery moved into
the region (wall time unchanged), so it is reported but not used for the verdict.
