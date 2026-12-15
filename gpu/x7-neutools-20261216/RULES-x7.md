# X7: Neutrino's own tools on the map model's maps, against stock Neutrino (2026-12-16)

User 12-16: "移植 Neutrino 工具". Written before the timed runs; the untimed runs that fixed the
tool forms (`runs/try*`) are listed under "Before the rules".

## Tools (`t/`), stock and port with the same probe bodies; only the map differs

| Tool | stock map (Neutrino's) | port map (the layer's) | cell(s) |
|---|---|---|---|
| tensorop (mma.sync count per thread) | thread array, 8 B | per-thread array (1532) | mul_mat_q (Q6_K, `mmq14`) pp512 |
| gmem_bytes (global ld/st and cp.async bytes) | thread array, 2 x u32 | keyed sum array (1531), keys 0/1 | rope_norm (half) tg128; mmq14 pp512 |
| program_progress (clock before each branch) | thread array, 128 x 8 B | record stream (1534), (clock, thread) 16 B | rope_norm tg128 |
| dmat (clock since start, address, per global access) | thread array, 5 x 16 B | record stream, (clock, address, thread) 24 B | rope_norm tg128 |

The ports write more per record than stock (the thread's index, implicit in stock's buffer
position) and accumulate over launches (stock: one file per launch).

## Before the rules (untimed, -r 1)

- Neutrino's `tensorop.py` and `gmem_bytes.py` do not compile as shipped (its compiler fails
  merging probe snippets); all tools are written as TOML.
- `program_progress` as shipped records nothing here: Neutrino places an after-snippet of a
  predicated branch under that branch's predicate (it runs only when the branch was taken, i.e.
  never). Both sides sample before the branch.
- `dmat`'s dynamic mode (stock) counts 0 from a kernel's second launch on, allocates 0 bytes and
  ends the application (`CUDA_ERROR_INVALID_VALUE`); stock uses a fixed 5 records per thread, the
  count its first counting pass measured (the port shows at most 5: 640 records per launch).
- C1 (counts) held on all five cells at -r 1: tensorop 1,929,379,840 both; gmem_bytes 7,265,280
  (rope tg) and 2,219,704,320 (mmq14 pp) both; program_progress 3,269,376 samples, per-thread
  counts identical (digest); dmat 1,816,320 records, per-thread counts and address multiset
  identical (digests).

## Timed passes

Items per pass: tg `base`, `base-b`, pp `base`, `base-b` (no Neutrino), and stock and port for
the five cells; one process each, shuffled; llama-bench `-r 5`, CUDA graphs off everywhere.
Overhead = (base - tool) / base on tokens/s medians; resolution |base - base-b| / base.
Passes y1, y2; a cell missing one pass gets a third (y3).

- C2: the port is **not more expensive than stock** beyond resolution in each cell.
- C3: every port run delivers everything (record stream: attempts = consumed, no drops; arrays:
  exit delivery done); a port run with drops is rerun with the per-pass trace on and the cell is
  reported as not delivering everything if it recurs.

## Predictions (not rules)

From -r 1 tokens/s (base about 61.4 tg, 2430 pp): rope tg cells (2,838 launches per run) stock
27-62% slower, port within 2-5%; mmq14 pp (40 launches) stock about 3%, port within about 1%.
