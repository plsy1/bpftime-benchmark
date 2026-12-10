# CC-20261209-wrongimage: discarded first attempt of CC (x86 NUC, 2026-12-09)

DISCARDED. This is the first attempt of the CC record-content session (2026-12-09 22:21:47 to 22:23:49 JST), kept
only for the record; none of its rows is used. It ran the same plan (`plan.txt`, identical to `plans/CC.txt` in
`../CC-20261209`, sha256 5740b7d9...) and the same hashed predictions (`../CC-20261209/plans/CC-PREDICTIONS.md`).

Why discarded (from `plans/CC-PREDICTIONS.md.notes` in the CC session): the session was started without
`PAPER_IMAGE`, so `session.sh` used its default nginx image (bpftime-ssl-nginx:x86-20261026; image id
`log/image-id.txt` = sha256:a12d5400..., the valid run used sha256:e8183a86...). The HAProxy policies H4/H8O need
HAProxy, which that image does not contain, so sslsniff had nothing to attach to: all 24 rows are invalid with
`FileNotFoundError(2, 'No such file or directory')` (`invalid_reason: exception`), and every sslsniff run that started
reported zero events. The session was rerun at 22:28 with `PAPER_IMAGE=bpftime-ssl-haproxy:x86-20261126` as
`../CC-20261209` (24/24 valid); the predictions were not changed.

Builds named in the plan: Dall / Dallpc = Tern build `dall` / `dallpc`, commit ffd8e69b (ladder/dall-a8888d42);
Olpc = build `olatestpc`, commit 70f7bc1f; K = kernel sslsniff. Each build commit is tagged locally as
`atc27-submission/<build>`. Maintenance timers were already paused during this attempt (`log/timers.txt`).

Files: `rows.jsonl`, `console.log`, `plan.txt`, `log/` (session guards, pin-state / pin-pinned / pin-restored,
timers, image and container ids). Not copied: the capture directory `cap/` (24 runs, 48 files, all < 300 bytes: empty
or sslsniff start-up lines with zero counters), listed with sha256 and size in `NOT-COPIED.txt`.
