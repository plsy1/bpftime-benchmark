# The record stream with CUDA graphs on (2026-12-16)

User 12-16 ("行，那开始测吧"). Rules `RULES-graph.md` (written before any run). Build
`pace-fix-wip` (= bpftime 3d79fc533), bpftime host, block_sched port (record stream), llama-bench
`-r 5`, two passes g1, g2; `+g` = graphs on (llama.cpp's default), otherwise
`GGML_CUDA_DISABLE_GRAPHS=1`. No code changed.

## Which earlier rounds had graphs on

From the runners: graphs ON in the five maps' minimal probes (mbench, cum, acc), every
optimization-plan step, the real tools (rt), the gpu_ext port except launchlate (gx), and the
warp-combine round (wa). Graphs OFF in every Neutrino comparison, the record stream at high volume
(rsd, b1, b2, pace), the hash tool on llama.cpp, launchlate and the extraction steps' timing. The
earlier statement "every comparison had graphs off" was wrong; what was not measured with graphs
on is block_sched on the record stream, measured here.

## Result (added microseconds per token against the base of the same setting; overhead last)

| Cell | Pass | base off / on (t/s) | graphs off | graphs on |
|---|---|---|---|---|
| mul_mat_vec_q tg128 | g1 | 61.74 / 66.66 | +11,198 us (40.87%) | +10,940 us (42.17%) |
| mul_mat_vec_q tg128 | g2 | 61.69 / 66.98 | +10,954 us (40.33%) | +11,032 us (42.49%) |
| rope_norm tg128 | g1 | | +105 us (0.64%) | +127 us (0.84%) |
| rope_norm tg128 | g2 | | +130 us (0.80%) | +140 us (0.93%) |
| rope_norm pp512 | g1 | 2435.5 / 2457.3 | +8.9 us (2.13%) | +8.7 us (2.09%) |
| rope_norm pp512 | g2 | 2445.1 / 2456.3 | +10.6 us (2.53%) | +7.9 us (1.91%) |

Resolution (base vs base, no agent): tg 0.09-0.22% off, 0.26-0.29% on; pp not taken (no
`pp:base-aa` item).

- Graphs are used on generation: 61.7 -> 66.7-67.0 t/s with no tool.
- The probe adds the same time per token either way (mul_mat_vec_q 10.9-11.2 ms on both); the
  percent is 1.3-2.2 points higher with graphs on only because the token is shorter.
- Counts equal on and off (mul_mat_vec_q 490,975,232 records, rope tg 451,264, pp 2,162,688), every
  record delivered, `SYNCS_COVERED` equal (9,748).
- Traced run with graphs on (`mmvq-g.trace.gz`): 2,455 passes, largest 765,952 records (E/2 =
  4.47M never reached), 0 drops, delivery thread 18.3% of a core at 6.2 ns per record.
- Neutrino does not see graph launches (its own limit); its comparisons stay graphs-off.
