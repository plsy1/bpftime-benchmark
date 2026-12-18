# The record stream's scan alone: record size, records per pass, a busy GPU (2026-12-18)

Question (from gpu/hd-20261218). On hotspot bpftime's scans took 180 ms for 29.58 M records of
40-B slots (about 105 k records a pass), Neutrino's 72 ms for the same records of 24-B slots
(about 158 k a pass): 1.5x per byte. Record size explains 48 of the 108 ms. Is the other 60 ms
in the scan itself (slot size or records per pass) or in sharing the GPU with the application?

Microbenchmark `sb` (gpu-maps eeb01a8 C API, no host, no application): a producer kernel writes
R records of S bytes (one per thread), the stream is synchronized, 3 ms pause, repeat L times;
a consumer thread polls every 10 ms. Optional load: a second host thread keeps a spin kernel
(every SM full, 5 ms each, a non-blocking stream) running for the whole run. nsys (-t cuda)
gives the scans' GPU time; the layer's pass trace gives records per pass.

Pause 8 ms (tried before the runs: 3 ms batched 4 launches a pass, 8 ms gives one launch a pass).
Cells: S in {16, 32} x R in {105 k, 158 k} x load in {none, full}, L so each run writes about
16 M records. Two passes, the order reversed in the second.

Per cell: scan GPU time per record and per slot byte, mean records per pass, scans.

Reading:
- "hotspot-like" pairs: bpftime = (S 32, R 105 k), Neutrino = (S 16, R 158 k).
- Without load: if bpftime's per byte is 1.3x Neutrino's or more, the scan itself (its per-slot or
  per-pass cost) makes the gap; the other two cells say which (S at fixed R, R at fixed S).
  If within 1.3x, the scan is size-proportional and the gap is not in the scan alone.
- With load: the factor (load / none) per cell. If the factor is about equal across cells, a
  busy GPU slows every scan alike and cannot make a per-byte gap by itself; the hotspot gap then
  comes from the heavier probed kernel on bpftime, which this benchmark does not model.
Predictions: per record S 32 costs about 1.4x S 16 (a fixed part per slot: the commit word);
records per pass changes per-record cost by under 10%; the load factor is above 1 and about equal
across cells.
