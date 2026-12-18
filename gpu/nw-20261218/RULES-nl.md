# block_sched on lud under Neutrino: why gpu-maps is slower (rules, 2026-12-18)

Note: this text was written before the runs, but the command that would have saved it was
refused (it also held a directory removal), so the file is saved after the runs, unchanged.

Plan `gpu/rs-plan-20261218` step 5 (P3: 698-738 ms against Neutrino's own 606-610, both lossless).
One nsys run (-t cuda,osrt) per storage, lud -s 2048:
- lud_internal's GPU time per launch with each storage (the probe's cost in the kernel);
- the layer's own kernels (switch, scan): count, GPU time, and whether they overlap lud's;
- long API calls on any thread (a blocked launch, as on hotspot), and lud's own stopwatch.
Read: whichever of these accounts for the 90-130 ms.
