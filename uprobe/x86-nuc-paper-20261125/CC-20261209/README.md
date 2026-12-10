# CC-20261209: record contents under per-CPU slot sharing (HAProxy, x86 NUC, 2026-12-09)

Question (reviewer A round 14 W2): are the records delivered correct in content, not only in number, when several
server threads share one CPU's per-CPU staging slot? Session run 2026-12-09 22:28:20 to 22:32:06 JST by
`scripts/chain-CC.sh` (maintenance timers paused, then restored) through the campaign harness `session.sh` with
`PAPER_IMAGE=bpftime-ssl-haproxy:x86-20261126` (image id in `log/image-id.txt`). Results and readings: `SUMMARY.md`;
checker output: `analysis.txt`.

Predictions: `plans/CC-PREDICTIONS.md`, hashed before any run in `plans/CC.sha256` together with the plan
`plans/CC.txt` (= `plan.txt`) and the new HAProxy config `harness/haproxy-t8o.cfg`. Check from this directory with
`sha256sum -c plans/CC.sha256`. `plans/CC-PREDICTIONS.md.notes` records the rerun after the wrong-image first attempt
(kept as `../CC-20261209-wrongimage`); the predictions were not changed.

Legs and builds (paths per the harness config; build commits from builds/<name>/source-state.txt on the NUC; every
build commit is tagged locally as `atc27-submission/<build>`):
- K = kernel sslsniff (batched wakeup, `SSLSNIFF_PB_WAKEUP=32`), stage S4 loader from `sslsniff-src/`.
- Dall / Dallpc = Tern unchecked / checked, builds `dall` / `dallpc`, commit ffd8e69b (branch ladder/dall-a8888d42).
- Olpc = current bpftime checked (per-CPU exec lock #730), build `olatestpc`, commit 70f7bc1f (ladder/olatest-70f7bc1f).
- Policies: H4 = 4 HAProxy threads pinned 1:1 to CPUs 2, 3, 6, 7 (`haproxy-t4.cfg`), H8O = 8 threads on CPUs 2-3 (`haproxy-t8o.cfg`).
  Switch X = sslsniff `-x`, stdout captured to `cap/<run>/sniff-stdout.txt`.

Files:
- `rows.jsonl` (24 rows, one per leg run), `console.log`, `plan.txt`, `SUMMARY.md`, `analysis.txt`.
- `log/`: session guards (check-before/after, frequency log, pin-state / pin-pinned / pin-restored, timers, kernel,
  image and container ids, exit status).
- `harness/analyze_cc.py`: the content checker. `harness/config-x86.json.pre-cc`: harness config before CC;
  `harness/config-x86.json.pre-ly`: the config as run by CC (pre-cc + policy H8O; the next change, for the LY session
  at 22:36, only added build DallpcL64). `harness/run_paper.py.pre-eb`: the row runner as run by CC (last edited 12-06; the next edit, 12-10 for EB, came
  after CC; same sha256 7962a972... as `../harness/run_paper.py` at commit 388470e8d). `session.sh` (unchanged since
  11-26, sha256 b914c186...) and `haproxy-t4.cfg` are the committed `../harness/session.sh` and `../harness/haproxy-t4.cfg`.
- `scripts/chain-CC.sh`; `logs/` (chain output, `CC-20261209.out` = `console.log`, timers restore record);
  `timers-paused-20261209cc/` (timers active before the pause, pause/restore times, RESTORE.sh).
- `cap-head-tail/`: first and last 100 lines of each run's sslsniff stdout (the full files are 114-307 MB each).

Not copied (see `NOT-COPIED.txt`, sha256 and size of each): the capture directory `cap/` (24 runs, 48 files,
4,729,682,311 bytes, stays on the NUC) and `logs/CC-net-before.txt` (network state). Build binaries are under
builds/ on the NUC and are not part of this directory.
