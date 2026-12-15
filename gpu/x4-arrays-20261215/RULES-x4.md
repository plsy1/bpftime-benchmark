# X4: the sum array (1531), the per-thread array (1532) and their delivery in the layer (2026-12-15)

Plan gpu/extract-plan-20261214, step X4. Written before any code of this step and before any run.
Layer at 28652443f (X3 + the opt-in trace). User 12-15: "接着做".

## The cut, shifted (amendment to the plan's X4/X5 split)

The deliveries of 1531/1532 and of 1533 are one machine in `nv_gpu_model_maps.cpp`: one thread,
one stream, one run mutex, one schedule, and `deliver_locked` handles both kinds. Splitting it is a
behaviour change, not a move. So X4 moves the whole delivery loop (with the arrays' and the hash
map's snapshot PTX, byte-identical), and the hash map enters it as an opaque participant: an
interface (`hash_target`) with exactly the methods the loop calls on it (`still_holds_claim`,
`delivery_count_read_hook`, `apply_rows`, `apply_delivery`, `mirror_live_rows`, `status_word`,
`finish_delivery`), implemented by bpftime's `nv_gpu_device_hash_map_impl` until X5. The callback
suppression bracket around `still_holds_claim` moves into bpftime's implementation (it is a bpftime
concern). `make_device_hash_copy`, the seal, the claim and phase 0 stay in bpftime (X5).

## What moves

- store: the 1531/1532 CPU object's operations as a view over its two host buffers (values, status
  words) and its `shards` word; `thread_count` and `per_thread` passed in. The owner claim (status
  word OWNER_PID, kill(pid, 0)) and the device-copy cache keyed by the object's address (host
  obligation: the object lives as long as the process uses the copy; bpftime: the handler's
  reference) move to the layer.
- deliver: the delivery loop, its schedule, the exit delivery, the in-sync delivery (opt-in
  BPFTIME_GPU_DELIVERY_AT_SYNC), the arrays' snapshot and the hash snapshot PTX.
- host interface additions: `launches_since_last_sync` (feeds LAUNCHES_AFTER_LAST_SYNC; default:
  a value that never reads as complete, UINT64_MAX), and one application-sync listener fanned out
  inside the layer to every delivery (record stream and arrays/hash): the host keeps one slot.
- emit: an emitter for the 64-bit add on a sum-array or per-thread-array slot (what bpftime's
  generic-to-global rewrite produces), so a host other than bpftime emits the add with the layer.
- Stays in bpftime: the map objects' buffers in the segment, bpf() semantics, the llvmbpf
  recognizers and the add rewrite on llvmbpf's text, `get_open_type`, the hash map's copy.

## Checks (any miss: not kept, cause found first)

- C1 moved-lines diff as X2 (bodies unchanged but for call targets and the listed interface calls).
- C2 the two snapshot PTX texts byte-identical; the 71 objects' patched PTX byte-identical to X0.
- C3 suites as X2 (record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 127/128 only
  [ptx-failure]).
- C4 values: the minimal 1531 and 1532 probes (mbench mo1531/mo1532) and 1533 (mo1533) on lud and
  tg, one run each on X4 and on the control: delivered values and deterministic status words equal
  (the loader's maps.json).
- C5 one process with a 1531 map and a 1534 map: both SYNCS_COVERED advance (the fan-out).
- C6 timed on bpftime: mo1531, mo1532, mo1533 on lud and tg, X4 against the frozen P1 build
  (`builds/p1-28652443f`) run twice per pass as the control; resolution = the spread between the
  two controls of the cell; two passes; a cell fails if X4 is slower than both controls beyond
  resolution in both passes; one pass only: a third pass of that cell decides.
- C7 Neutrino: a counter tool on 1531 (warp-level, constant key: expected sum = warps x launches
  of the probed kernel) and one on 1532 (per thread: each slot = the launches that ran it), on
  rope_norm tg, hand-checked against the launch log; the add emitted by the layer equals the add in
  bpftime's reference dump of mo1531 (the instruction text).

## Amendment A1 (12-15, before the timed passes; C1-C5 and C7 already read)

- C6 runner: `x4/run_cum_r1.sh` (the cum runner, timed mode: lud 10 processes per item, tg one
  process of llama-bench -r 5), items {ludi, tg} x {mo1531, mo1532, mo1533} x {x4, p1, p1b}, where
  p1 and p1b are both the frozen P1 build (the control run twice). Metric: lud the timed region's
  ms (median over the item's processes), tg microseconds per token from the median of samples 3-5.
  Resolution of a cell = |p1 - p1b|. A cell misses if x4 is slower than the slower of p1 and p1b
  by more than the resolution; analysis `x4/analyze_x4t.py`.
- C7's Neutrino counters are TOML probes (`x4/c7/count_*.toml`): Neutrino's Python front end drops
  an assignment of a constant to a probe register (a first run added an uninitialized register).
