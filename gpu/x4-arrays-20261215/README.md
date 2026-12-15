# X4: the sum array, the per-thread array and their delivery in the layer (2026-12-15)

Step X4 of `gpu/extract-plan-20261214`. bpftime 29a2705ab (the move, frozen `builds/x4-29a2705ab`)
and 0b1abe8fa (the arrays' add emitter and C interfaces) on `proto/map-model-70f7bc1f`. Rules:
`RULES-x4.md` (with A1), written before the code and the runs. Control: the frozen P1 build
(`builds/p1-28652443f`).

## The cut moved

The plan split 1531/1532 (X4) from 1533 (X5), but the three share one delivery (one thread, stream,
run mutex and schedule; `deliver_locked` handles both kinds). So the whole delivery moved now
(`gpu_maps/deliver/model_deliver`), with its two snapshot kernels' PTX; the device hash map takes
part through `hash_target`, an interface with the seven calls the loop makes on it, which bpftime
implements over its object until X5 (the callback-suppression bracket around `still_holds_claim`
moved into bpftime's implementation). The 1531/1532 CPU object's operations are a view over its
buffers (`gpu_maps/store/model_store.hpp`, which also holds both status-word enums). The host
interface gained the launch count after the last synchronization and one sync listener fanned out
inside the layer to every delivery (the record stream's and this one).

## Checks

| Check | Result |
|---|---|
| C1 moved-lines diff (`out/c1-moved-lines.txt`) | **holds**: 27 functions compared, 24 identical; the 3 that differ are the planned ones (the suppression bracket moved into bpftime's target; two parameter types: `hash_target *`, `array_view *`). The device-copy function (`get_gpu_mem_buffer` -> `device_array_copy`) changed only in reaching the map through the view |
| C2 snapshot PTX; 71 objects' patched PTX against X0 | **holds**: both snapshot texts byte-identical (1,248 and 5,769 bytes); 71 of 71 files byte-identical |
| C3 suites | **holds**: record stream 27/27, other GPU 81/81, `[cuda-no-device]` 1/1, nv_attach 127/128 with only `[ptx-failure]` |
| C4 values, mo1531/1532/1533 on lud and tg, X4 against the control | **holds**: every map's values equal (sums 176,865,280 on lud, 3,161,849,856 on tg; 1532's nonzero words 4,129,024 / 720,896; 1533's key-value contents equal); deterministic status words equal (EXIT_DELIVERY 1, SYNCS_COVERED / SYNCS_AT_EXIT 2,580 / 2,580 for 1531 and 1533 on tg, 2,312 / 2,580 for 1532 on both builds, LAUNCHES_AFTER_LAST_SYNC 0); delivery counts and owner pids differ, as between any two runs |
| C5 one process with a 1531 and a 1534 map (`scripts/pt_fan.bpf.c`, rope_norm tg) | **holds**: the record stream covered 2,580 synchronizations and the sum array's delivery 2,580; the sum array counted 90,816, the record stream delivered 90,816 records |
| C6 timed on bpftime (`timing.txt`) | **holds**: pass 1 every cell; pass 2 four cells slower than the slower control beyond its resolution (lud 1532 +0.127 ms of 83.8; tg 1531 / 1532 / 1533 +1.8 / +4.7 / +3.7 us per token of 15,900-18,400); the third pass of those four: none slower (lud 1532 -0.095 ms; tg -78.7, -106.0, +0.2 us against resolutions 0.036 ms, 71, 35, 2.7 us) |
| C7 Neutrino (`scripts/count_*.toml`, rope_norm tg, REPS 1) | **holds**: the sum array counted 90,816 = warps x launches (as the record count of the same cell), EXIT_DELIVERY 1, 272 deliveries; the per-thread array has 32 nonzero slots of 2,838 each (rope_norm's launches), sum 90,816, EXIT_DELIVERY 1. The layer's add text equals the add in bpftime's reference dump of mo1531 (whitespace aside) |

On Neutrino the counters are TOML probes: Neutrino's Python front end drops an assignment of a
constant to a probe register, so a first run added an uninitialized register (huge sums at the right
slots); the TOML form writes the `mov` itself. Neutrino's patches for X3 and X4 together:
`patches/`.

X4 is kept (every check holds).
