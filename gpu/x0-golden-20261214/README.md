# X0: golden capture on B2 (2026-12-14)

Step X0 of the extraction plan (`gpu/extract-plan-20261214`): the reference every later move is
checked against. Build `builds/b2-ab730e285` (bpftime ab730e285, B2). Untimed. Rules:
`RULES-x0.md`, written before the runs.

| Check | Result |
|---|---|
| G1 PTX: the 71 probe objects (16 cum items on lud and tg, 55 acc items), dumped twice with empty module caches | **holds**: every item ran with 0 overrides, 0 patch failures and the build's pass libraries; the two dumps are byte-identical, 71 of 71 files. Checksums: `ptx-sha256-acc-b2.txt`, `ptx-sha256-cum-b2.txt` (the dumps themselves, 253 MB, stay in `proto/x0`) |
| G2 records, block_sched port | **holds**: rope tg 90,816 records, rope pp 720,896 (as the baseline), all decoded with start > 0, 0 < elapsed < 10 ms (max 2,848 ns tg, 15,968 ns pp), SM < 8; mmvq tg (one llama-bench repetition) 98,807,808 attempts, 98,807,808 enqueued and delivered, DROP_FULL 0, DROP_CLOSED 0 |
| G3 suites | B2's outcome is the reference (record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 127/128 with only `[ptx-failure]`); not rerun |

The first record run (`out/out-x0.log`, `rec rc=1`) stopped on an unset variable in the raw dump's
file name after the mmvq item; fixed and rerun as `x0rec2` (`out/out-rec2.log`), which the table
reports.
