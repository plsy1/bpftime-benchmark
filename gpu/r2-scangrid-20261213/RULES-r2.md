# R2: the record stream's scan grid capped at the default size's (2026-12-13)

Written before the build and every run of this step. User 12-13: "修扫描网格", after
`gpu/rsx-20261213` found that every scanned delivery launches `bpftime_rec_scan` with (E + 255) / 256
blocks while the kernel only loops over the records written (13 us per delivery at E = 32,768,
402 us at E = 2,162,688; tg128 overhead 0.6% -> 7.0% with E).

## The change (bpftime, on R1b = c508f10d0 / d54b233ca)

The scan's grid is min((E + 255) / 256, (DEFAULT_MIN_ENTRIES + 255) / 256) = at most 128 blocks of
256 threads. The kernel strides over its records by the grid's size (unchanged), so any grid scans
every record. A stream at or below the default size launches exactly the grid it did; only larger
streams change. A pure helper (`scan_blocks`) with a unit test.

**Keep rule:** kept only if nothing it changes gets dearer beyond resolution in both passes, and
every record is still delivered where it was.

## Checks

- G1: the unit test; record stream suites 25/25 (they deliver and check records at several sizes),
  other GPU suites 81/81 + `[cuda-no-device]` 1/1, `bpftime_nv_attach_tests` with only `[ptx-failure]`.
- G2 (untimed): nsys of tg128 `-r 1` at E = 2,162,688 on R2: the scan's grid 128 and its median
  per launch near the default size's 13 us; every record delivered.
- G3 (timed, two passes, one process each; base, base-aa per workload): tg128 kernelretsnoop-port at
  E = 32,768 and 2,162,688 on R1b and R2; pp512 at E = 2,162,688 (`krs-port-full`) on R1b and R2 (a
  large scan: n up to 2,162,688 records in one delivery, now with 32,768 threads instead of 2,162,688).
  Default-size streams launch the same grid as before, so the 71 objects' and other cells' timing is
  not rerun.

## Predictions (for honesty)

- tg128 at E = 2,162,688: from 6.9-7.0% to about the default size's 0.6-0.9%.
- tg128 at E = 32,768: within resolution (same grid).
- pp512 at E = 2,162,688: within resolution or cheaper (the same scan work on fewer threads; the
  GPU runs at most a few waves of 256-thread blocks at once anyway).
