# R2: the record stream's scan grid capped at the default size's (2026-12-13) - kept

User 12-13: "修扫描网格", after `gpu/rsx-20261213`. Rules before the build and every run:
`RULES-r2.md`. bpftime 4cdabd4c6 on `proto/map-model-70f7bc1f`; frozen `builds/r2-4cdabd4c6`.

## The change

`bpftime_rec_scan` strides over the records written by its grid's size; its grid was
(E + 255) / 256 blocks and is now `scan_blocks(E)` = min((E + 255) / 256, 128), the default
size's. Streams at or below the default size launch exactly the grid they did.

## Results (kernelretsnoop on our record stream, as `gpuext-port-20261213`; passes r2a / r2b)

| item | R1b | R2 | R2 - R1b |
|---|---:|---:|---|
| tg128, E = 2,162,688 | 6.46 / 6.55% | **0.37 / 0.44%** | -6.10 / -6.11 points, cheaper in both passes |
| tg128, E = 32,768 (default; same grid on both) | 0.17 / 0.64% | 0.43 / 0.36% | +0.26 / -0.27, mixed (opposite signs) |
| pp512, E = 2,162,688 (`krs-port-full`) | 8.93 / 8.66% | **5.73 / 6.54%** | -3.20 / -2.12, cheaper in both passes |

- Every record delivered in every item (tg 451,264, pp 2,162,688); 20 of 20 items valid.
- **Kept by its rule:** nothing dearer in both passes; the default-size row launches the same
  kernels with the same grid on both builds (its "mixed" is noise in R1b's 0.17 / 0.64%).
- With R2 a stream sized to deliver everything costs on tg what the default size does, and on pp
  5.7-6.5% against gpu_ext's 18.6% (`gpuext-port-20261213`).

## Checks

| check | result |
|---|---|
| unit test `scan_blocks` (1, 256, 257, 32,768, 32,769, 2,162,688, 0 records) | pass |
| record stream suites | 26 of 26 (the new case included) |
| other GPU suites + `[cuda-no-device]`; `bpftime_nv_attach_tests` | 81/81 + 1/1; 127 of 128 (only `[ptx-failure]`) |
| G2: nsys tg128 `-r 1`, E = 2,162,688 on R2 | scan grid 128, median 13.6 us per launch (R1b 401.8 us), 5.1 ms per run (R1b 156.9 ms), 65.7 t/s, every record delivered |

## Predictions against results

| prediction | result |
|---|---|
| tg128 at E = 2,162,688 to about the default size's 0.6-0.9% | 0.37 / 0.44% |
| tg128 at E = 32,768 within resolution | mixed, opposite signs (same grid) |
| pp512 at E = 2,162,688 within or cheaper | cheaper, -3.2 / -2.1 points |

## Files

`RULES-r2.md`; `scripts/` (`run_gx.sh` with `@r2` items, `read_g2.py`, `read_g3.py`, `nsys_rsx.sh`);
`out/` (`g2-r2.txt`, `g3-r2.txt`, `out-r2a.log`, `out-r2b.log`, `g1/`).
