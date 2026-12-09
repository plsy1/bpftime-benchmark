# Rules: step S3, 1530's carry in a register (2026-12-09)

Written 12-09 22:10, before any code of this step. The user decided 12-09 ("做 S3", after S1) to
build plan step S3 (`gpu/opt-plan-20261207/PLAN.md`, section 4). Its check, K1
(`gpu/opt-checks-20261207`), passed by its rule on 12-07.

## What is built (on `proto/map-model-70f7bc1f`, from 8d6aa64d7 = S1 plus docs)

1. **The carry.** Today a kernel in the by-value form keeps the thread-local area's word in a
   `.local` slot of its own (`__bpftime_tv`). That is the form where every probe function reaches
   the area only by value (`nv_thread_local_routing.hpp`, "By value"). S3 keeps the word in a
   register, `.reg .b64 %bpftime_tv<N>`, with N = the area's words (at most 1 today):
   - at kernel start, `mov.u64 %bpftime_tvW, 0;` replaces the zeroing store;
   - before a call that takes the area, `mov.u64 %bpftime_tv_aW, %bpftime_tvW;` replaces the
     load, after the call site's label as today and unguarded;
   - after a call that writes the area, `mov.u64 %bpftime_tvW, %bpftime_tv_rW;` replaces the
     store, under the call's predicate as today.

   This is K1's `reg` rung (`make_ok.py`); only the register's name differs (`%ovtv0` there). The
   argument and return registers stay, as in the rung the bound was measured on.
2. **Unchanged.**
   - the memory form (the area's address passed);
   - the probe functions' side of the by-value form;
   - kernels whose probes never reach the area;
   - every other map.
3. **Documentation.** The header comment that describes the `.local` slot and the correctness
   argument is rewritten for the register.

## Gates, in order, before any timed run

- **G1 (tests).**
  - **`[tl-byvalue]`, updated to the register text:**
    - the declaration;
    - the zeroing move;
    - the argument move after a label;
    - the guarded write-back.

    The negative checks that look for `__bpftime_tv` (`memory_form` in
    `test_thread_local_byvalue.cpp`, `test_sum_map_routing.cpp`) are changed to look for
    `bpftime_tv`. With the old name they would pass without checking anything.
  - **A new GPU test, `[gpu-tl-byvalue]` (runtime tests).**
    - **The kernel.** It has an entry and an exit probe call on one thread-local map with a
      constant fd. The routing must report one by-value kernel, no fallback, and no `.local`
      carry left; the test checks all three.
    - **The probes.**
      - The entry writes a nonzero 64-bit value derived from the thread's linear number, as two
        32-bit stores.
      - The exit reads it back and writes it to the thread's word of an output buffer.
    - **The guard.** The entry call is guarded so that threads with `tid.x % 4 == 3` skip it.
    - **The launch** is 4 blocks of 256 threads. Every thread that called the entry must read its
      own value, and every thread that skipped it must read 0.
  - **The control.** The same test with the write-back move deleted from the routed text.
    - Which threads can show it: the threads that called the entry (768 of 1,024) now read 0
      instead of a nonzero value. The skipping threads read 0 either way and cannot show it.
    - It must fail on exactly the 768 calling threads.
    - It is committed as a test that requires this failure.
  - **Existing suites.**
    - nv_attach tests pass, except `[ptx-failure]`, which fails today already.
    - The runtime GPU suites pass, as at S1.
- **G2 (static, on dumps taken by untimed `dump` items).**
  - **Dumps.** Both builds:
    - ludi and tg: `empty2`, `mo1530l` and `mo1530`;
    - fsel: `mo1530l` and `mo1530`. The fsel `mo1530l` object is built from `pt_ok.bpf.c`
      (`OK_PROBE=1`, the `l2SelectMinK` name of `mbench/bpf/mo1530_fsel.bpf.o`).
  - **Required:**
    - (a) `empty2`'s patched PTX is byte-identical on both builds, in both cells.
    - (b) S3's `mo1530l` PTX equals K1's `reg` transformation of S1's `mo1530l` PTX, in both
      cells, with two renames: `%ovtv0` named `%bpftime_tv0`, and its declaration
      `.reg .b64 \t%bpftime_tv<1>;`. The transformation is `make_ok.py`'s, unchanged.
    - (c) In SASS (ptxas sm_87 -O3), S3's `mo1530` has no `STL` or `LDL` in the probed kernel and
      a 0 B stack, in both cells.
    - (d) On fsel, S3's `mo1530l` must not give `l2SelectMinK` fewer blocks per SM than S1's
      `mo1530l` (driver occupancy calculator, 128-thread blocks, as K11).
      - This is the one place the timed cells cannot show: there a live value in a register could
        cost a block, K11's mechanism.
      - If (d) fails, stop and report. The user decides.
  - **If (a) or (b) fails**, stop and report.
  - **Reported, not gated:** registers, stack and blocks per SM of every dumped probed kernel, on
    both builds.
- **G3 (semantics, in every run).**
  - The S3 build logs the by-value form for the probed module: "Thread-local area by value … 1
    kernels … 0 kernels kept the area in memory". So does the S1 build.
  - Every `mo1530l` run's check sum (`m_chk`, a sum map) is 0.

## Builds

- **The S1 baseline** is the frozen `builds/s1-efbc0cad3` (agent 9476c935…, server d342d2b7…).
  The commit after it, 8d6aa64d7, changed documentation only.
- **The S3 build.** S3 is built in `build-cuda` with only the needed targets: agent, server,
  nv_attach tests, runtime tests. It is frozen to `builds/s3-<sha>/`.
- The runner logs both builds' md5s before every unit.

## Timed passes (after G1-G3)

- **Cells, as K1:**
  - **ludi.** Rodinia `lud -s 2048`, `CUDA_MODULE_LOADING=EAGER`, probes on `lud_internal`. 10
    processes per item per pass. lud's own timer, in ms.
  - **tg.** llama-bench `-m tinyllama Q4_K_M -r 5 -o json -p 0 -n 128`, probes on
    `_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0E…` (`build_ok.sh`'s `KMMVQ`). One process per
    item per pass. The value is µs per token, from the median of samples 3-5 of tokens/s.
- **Objects.** `optck/bpf/{empty2,mo1530l,mo1530}_{ludi,tgk}.bpf.o`, unchanged since 12-07.
- **Items per cell:**
  - `e1`, `ea1`: `empty2` (empty entry and exit probes) on S1, twice: the A/A pair;
  - `e3`: `empty2` on S3;
  - `l1`, `l3`: `mo1530l` (the exit uses the value) on S1 and on S3;
  - `d1`, `d3`: `mo1530` (the exit does not use the value) on S1 and on S3.
- **Passes.**
  - `dump`: untimed, for G2.
  - `pre`: untimed (PRE=1). Every item runs once, for validity.
  - `p1` and `p2`: timed, each ludi then tg.

  The order inside a pass is shuffled by the pass label. Clocks are checked before every unit
  (cpu5 1,728,000 kHz, GPU 1,020 MHz, EMC as at the start). Every unit runs under the GPU lock
  and `timeout`, with no CPU-heavy work alongside.
- **Validity:**
  - rc 0 for client and server;
  - the right build's md5s;
  - no override and no dump lines in timed items;
  - G3's log line and check sum.

## Reading (committed now)

- **The cost of a probe on a build:**
  - ludi: `l - e` and `d - e`, in ms;
  - tg: the same differences in µs per token.

  Shares are given as a % of the probe's cost on S1 (`l1 - e1`, `d1 - e1`).
- **Resolution, per cell and pass:** the largest of
  - the A/A `|e1 - ea1|`;
  - `e1`'s pass shift;
  - the pass shifts of the two items compared;
  - for tg also the spread (max - min) of samples 3-5, in µs per token, of the two items compared.

  A difference is "beyond" only if it exceeds the resolution in both passes, with the same sign.
- **Statements:**
  1. **The empty probes unchanged:** `e3 - e1` within resolution, besides G2 (a).
  2. **S3 gains with a live value:** `l3` below `l1` beyond resolution, read per cell.
  3. **The dead value:** `d1 - d3` per cell, reported. Its bound is report-only: "up to 90%" of
     1530 on lud (12-06, `o1530-notv`, the carry removed, not a register form).
  4. **No regression:** on no cell is `l3` above `l1`, or `d3` above `d1`, beyond resolution. A
     regression anywhere stops the step: S3 is not kept as built, and the user is told.
- **The plan's bounds, set beside the results (K1 `reg`):**
  - ludi: 3.89-3.91 ms, 66-67% of `mo1530l`'s cost;
  - tg: 174-189 µs per token, 19-20%.

  A gain below its bound is reported. It is not a reason to revert.

## Not concluded here

- pp and other kernels (not timed).
- The acceptance of section 5 of the plan, after all steps.
- Kernels whose probes fall back to the memory form: nothing changes for them.

## G1 outcome and the S3 freeze (written 12-09 22:18, before `dump`)

- **G1 passes.**
  - `[tl-byvalue]`: 9 cases, 342 assertions. One assertion I added first was too broad:
    `.local .align 8 .b8` also matches the probe functions' llvmbpf frame. It now checks that the
    kernel's text holds no `.local`.
  - `[gpu-tl-byvalue]`: both cases.
    - The test: 768 of 1,024 threads read their own value, and 256 read 0.
    - The control: exactly the 768 calling threads read 0 instead of their value; the 256 that
      skipped the entry are right. This is as predicted above.
  - nv_attach tests: 106 of 107 pass. `[ptx-failure]` fails, as before.
  - Runtime GPU suites pass: `[gpu-device-array]`, `[cuda-host-call]`, `[cuda-ringbuf]`,
    `[gpu-map-host]`, `[gpu-recstream-device]`, `[gpu-recstream-cpu]`, `[gpu-devhash-cpu]`,
    `[gpu-devhash-device]`.
- **S3 is committed** on `proto/map-model-70f7bc1f` as 6fb19426b.
- **The S3 freeze.** It is in `builds/s3-6fb19426b`: agent md5 3abb12aa19fd8ce42dce49ff86703ab2,
  server 5747c3a782f717dd779491d2cea7b123. The server's md5 differs from S1's as well, because it
  was rebuilt in the same tree.

Next: `dump`, then G2.

## The first `dump` pass stopped; runner fixed (written 12-09 22:24, before any timed run)

- **What went wrong.** `run_s3.sh` set `CUDA_MODULE_LOADING=EAGER` for every cell. K1, and these
  rules ("Cells, as K1"), use EAGER on ludi only; tg runs with the driver's default.
- **What it did.** With EAGER, llama-bench loads every module. Its first unit, `tg:xd3`, was killed
  by the kernel's OOM killer (client rc 137, `Out of memory: Killed process … llama-bench`).
- **The fix.** I stopped the pass by hand. The runner now sets EAGER on ludi, LAZY on fsel (as
  S1), and nothing on tg. Its log: `out-s3-dump-oom.log`.
- **Cleanup.** The partial dumps were deleted, and the `dump` pass runs again from the start.
- Nothing else changes.

## G2 outcome (written 12-09 22:43, before `pre`)

`g2-s3.txt`, on the dumps of the second `dump` pass (all 16 units rc 0; `out-s3-dump.log`).

- **(a) passes.** `empty2`'s module is byte-identical on S1 and S3, on ludi and on tg.
- **(b) passes.** S3's `mo1530l` module equals K1's `reg` variant of S1's, renamed, on ludi and on
  tg.
- **(c) passes.** S3's `mo1530` has no `STL` or `LDL` and a 0 B stack, on ludi and on tg.
- **(d) passes.** `l2SelectMinK` with `mo1530l` holds 10 blocks per SM on both builds, at 48
  registers.

| probed kernel | S1 | S3 |
|---|---|---|
| ludi `empty2` | 34 regs, 0 B | 34 regs, 0 B |
| ludi `mo1530l` | 36 regs, 8 B, STL 2, LDL 1 | 34 regs, 0 B, no STL/LDL |
| ludi `mo1530` | 36 regs, 8 B, STL 2 | 34 regs, 0 B, no STL/LDL |
| tg `empty2` | 56 regs, 0 B | 56 regs, 0 B |
| tg `mo1530l` | 56 regs, 8 B, STL 2, LDL 1 | 56 regs, 0 B, no STL/LDL |
| tg `mo1530` | 56 regs, 8 B, STL 2 | 56 regs, 0 B, no STL/LDL |
| fsel `mo1530l` | 48 regs, 8 B, STL 2, LDL 1; 10 blocks | 48 regs, 0 B, no STL/LDL; 10 blocks |
| fsel `mo1530` | 48 regs, 8 B, STL 2; 10 blocks | 48 regs, 0 B, no STL/LDL; 10 blocks |

**About the tg kernel.** K1's `forms-tgk.txt` printed 168 registers for tg. That figure is not
this kernel's count. ptxas gives the probed `mul_mat_vec_q` instance 56 registers here, as S1's
G2 did.

Next: `pre`, then `p1`, `p2`.

## Pre-check outcome (written 12-09 22:52, before `p1`)

`s3-pre-20261209-224345`: all 14 units (7 items × 2 cells) were rc 0, with the right builds and no
override.
- Every `mo1530l` and `mo1530` unit logged one by-value kernel and none kept in memory, on both
  builds.
- Every `mo1530l` check sum was 0.

`analyze_s3.py` calls the pre pass INVALID as a pass: it has one ludi run per item, and one tg
sample, where the timed passes need 4 runs and 5 samples. That is by design. The per-unit checks
above are what `pre` is for.

No rule changes. Next: `p1`, `p2`.

## Correction after the runs (written 12-09 23:42)

The G2 outcome above calls K1's 168 registers for tg "not this kernel's count". That was stated
without a check. Checked now:
- In this dump, the module's first `mul_mat_vec_q` entry (`…ggml_type21ELi8…`) has 168 registers
  and a 0 B stack. That is what K1's tool printed in every form.
- The tool most likely found that entry by a match on part of the name.
- The probed instance has 56 registers.
