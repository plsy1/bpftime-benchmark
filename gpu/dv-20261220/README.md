# gpu-maps: the name leak fixed, the device sources refactored (2026-12-20/21)

Rules: [RULES-dv.md](RULES-dv.md) (written before the changes; D2 amended before any timing).
gpu-maps 8c92dfc -> 1f19dcd, four commits; bpftime 3afe884b8 moves its submodule.

**Kept by the rule as written. Decision: kept (user 12-21: "保留并推送").**

## What changed

| | before | after |
|---|---|---|
| names in an nvcc host | `device/gpu_maps.cuh` includes `recstream.cu`, whose file-scope `using namespace recstream_impl;` put `u64`, `u32`, `smid`, `laneid`, `to_global`, `MAGIC`, `WORD_OFF`, `RET_*`, `CTR_*`, `HDR_*` and the rest of the layout into the host's global namespace | the C-linkage functions inside their namespaces in all four device sources; no file-scope using-directive in any of them; new `test/no_leak` |
| PTX instruction wrappers | four copies (recstream.cu, recstream_reader.cu, devhash.cu, recwait.cu; recwait's under other names), and the clang shim four times | `layout/ptx_forms.cuh`: one wrapper per exact form (`st.global.b64` and `st.global.u64`, nanosleep with and without the memory clobber stay separate) |
| `gpu_maps.cuh` | the SM-group refusal count written four times, the drop-mode hint twice, W2-W4 three times (with recstream.cu's emit) | `count_refusal`, `drop_mode_output`, `emit_reserved`; W2 (`reserve`, with its test control) shared with recstream.cu's emit |
| the reader's switch kernel | 170 lines in numbered phases | unchanged: split into functions it kept its state in a struct in local memory (PTX: depot 48 -> 136 bytes), reverted as D1 requires |

The device sources and `gpu_maps.cuh`: 542 lines out, 398 in (`ptx_forms.cuh`'s 209 included).

## Checks

| | result |
|---|---|
| baseline: the checked-in `*_ptx.h` reproduce with clang 16.0.6 (`make -B`, scratch copy) | 5 of 5 byte-identical, before any change |
| L1 `test/no_leak` (host globals named like the layer's, used unqualified) | fails against 8c92dfc (`u64`, `smid`, `laneid` ambiguous), passes after |
| L2, D1 regenerated `*_ptx.h` after each commit | 5 of 5 byte-identical (`out/regen-final.txt`) |
| D2 NVBit tools' machine code (`cuobjdump -sass`, per function; `out/sass-compare.txt`) | icx identical; bsx, mtx, gm_smoke identical except the pointer form of the drop-mode write (`record_output`: bsx's diagnostic `bsx_exit_gmp`, mtx's `mtx_gm`, gm_smoke's entry), same instruction count, the hint now one combined test as the words form's (`out/sass-mtx_gm.diff`); bsx's default drop and wait modes and both wait forms byte-identical; registers 24 everywhere, no new local memory |
| D3 gpu-maps tests | recwait 10 PASS, control CAUGHT; device_forms 8 cases, 0 threads differ; no_leak PASS; emit_golden PASS |
| D4 bpftime: 71 probe objects | 71 of 71 identical to rf |
| D4 bpftime suites | record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 132 of 133 (the known `[ptx-failure]` case), as rf |

The shared `count_refusal` keeps `gpu_maps.cuh`'s own form of the counter address (the same
address as recstream.cu's `count_row`): with `count_row`'s form nvcc laid out the hint
differently. Computing the record's word count before the reservation (a first draft) made
nvcc spill to local memory under NVBit's 24-register cap; the count is taken after it, as before.

## Timing (D2, amended: the tools whose machine code changed)

NVBit tools built against 8c92dfc (before) and 1f19dcd's device code (after), the same
libraries; two passes of 3, the second reversed, clocks checked before every unit. Region ms,
median of all samples; after vs before in each pass.

| tool | cell | before | after | after vs before | pass 1 | pass 2 |
|---|---|---:|---:|---:|---:|---:|
| mtx (memtrace), drop mode | hotspot (small form) | 4,818 | 4,809 | -0.2% | +0.0% | -0.5% |
| mtx (memtrace), drop mode | lud (small form) | 965 | 967 | +0.2% | +0.6% | +0.1% |
| bsx, pointer form (diagnostic) | hotspot | 7,427 | 7,479 | +0.7% | -0.0% | +1.3% |
| bsx, pointer form (diagnostic) | lud | 1,501 | 1,507 | +0.4% | +3.0% | +0.0% |

Every mtx hotspot run, before and after, delivered all 11,587,640 records with the same checksum
(`03f65070dd9324ee`); mtx lud drops records in both (its 262,144-entry stream), between 241,815
and 339,148 of 2,166,528 per run. bsx delivered every record (hotspot 29,584,000; lud 5,527,040).
The bsx lud +3.0% in pass 1 comes from two after samples (1,544 and 1,545 ms against 1,495-1,508
for the rest).

`run_dv.sh` wrote its rows with one placeholder too few (the value on the next line of
`out/dv.tsv`); the analysis reads the same values from `out/dv-{1,2}.log`. The script is fixed
here.

## Against the rules

| | result |
|---|---|
| L1-L3 | met |
| D1 (any part that changes PTX reverted) | met: the switch kernel split reverted |
| D2: machine code identical or, where not, no cell more than 2% slower in both passes | met (worst cell's better pass: +0.1%) |
| D3, D4 | met |
| prediction: step 1 and D1 byte-identical | met |
| prediction: the gpu_maps.cuh change may move nvcc's allocation | partly: only the pointer form's hint moved; registers unchanged |

## Files

- `RULES-dv.md`, `build_check.sh` (D3, D4), `run_dv.sh` (D2 timing),
  `scripts/` (NVBit tool builds against a gpu-maps tree, the per-function SASS comparison, the
  header regeneration)
- `out/`: `out-build-check.log` and the suites' logs, `recwait/`, `sass-compare.txt`,
  `sass-mtx_gm.diff`, `regen-final.txt`, `dv-{0,1,2}.log`, `dv.tsv`, `analysis.txt`
