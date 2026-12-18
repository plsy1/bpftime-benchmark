# The scan copies a warp's records together (2026-12-19)

Rules: `RULES-sc.md` (written before the change). gpu-maps 60ee023 (code) + 1793a26 (README);
bpftime d87de86e5 (submodule, layout test, README note). Diff of the kernel: `recstream_reader.diff`.

## Correctness

| check | result |
|---|---|
| gpu-maps recwait cases (overflow slow stall gone partial drop words ptx unpub), control | all PASS, control CAUGHT (`recwait.log`) |
| record words through the scan, 3 / 5 / 36 words (drop case) | bad 0, dups 0, PASS |
| 36-word overflow case | PASS |
| bpftime: 71 reference probe objects' patched PTX | 71 / 71 byte-identical (`dump-compare.txt`) |
| bpftime suites | recstream 27/27, other 81/81, no-device 1/1, nv_attach 132/133 (known `test_ptx_failure.cpp:25`) (`suites.txt`) |
| hotspot, bpftime and Neutrino, old and new | 29,584,000 records, 0 drops in every run |

The first version stepped the copy by 32 words instead of the warp's lane count; bpftime's
`r-wide` device case (an 80-thread scan, so a 16-lane warp) failed with 3,056 torn records, all in
the partial warp, the upper half of each 32-word chunk never copied
(`first-version-rwide-debug.log`). A per-thread copy in the same structure passed, which located
it; the fix steps by `lanes`. All checks above are on the fixed version. The layout test now
counts two ballots, two `bar.warp.sync`s and one shuffle.

## Timing (two passes, order reversed; `run_sc.log`, `summary.txt`)

Microbenchmark `sb` (no host, no application), scan GPU time per record (nsys):

| record | old | new | per byte, new |
|---|---:|---:|---:|
| 16 B | 2.25 / 2.23 ns | 1.70 / 1.69 ns | 0.071 ns |
| 32 B | 5.40 / 5.40 ns | 2.86 / 2.85 ns | 0.071 ns |
| 288 B | 68.9 / 69.0 ns | 12.7 / 12.4 ns | 0.042 ns |

The 288-B cells drop about half their records in both builds (the stream's 1 GB byte cap holds
fewer 296-B slots than a launch writes); per record is over the records delivered.

hotspot, region (ms, 6 runs each):

| host | old | new | median change |
|---|---:|---:|---:|
| bpftime (kernelretsnoop port, 32 B) | 1,966.6-1,971.0 | 1,893.7-1,896.2 | -74.8 ms (-3.8%) |
| Neutrino (block_sched port, 16 B) | 2,079.1-2,100.5 | 2,062.7-2,066.1 | -15.4 ms (-0.7%) |

## By the rules

- Correctness 1-3: met (rule 3's "no drops" holds for hotspot; the sb 288-B drops are the
  stream's size in both builds, not the scan).
- S 32 per byte within 1.15x of S 16: met (0.071 against 0.071 ns, 1.0x).
- S 16 within 5% or faster: faster (-25%).
- S 288 falls the most: met (-82%).
- hotspot bpftime region down 50 ms or more: met (-74.8 ms). Neutrino not slower: met (-15.4 ms).
- No timed item slower by more than 3%: met. **Kept** by the rules.

The per-byte gap of gpu/hd-20261218 is gone: both record sizes now cost 0.071 ns per slot byte.
NVBit was not timed here; its memory trace writes 288-B records, the size that gains most.
