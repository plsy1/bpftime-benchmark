# K3smoke-20261209: smoke run before K3 (x86 NUC)

Date 2026-12-09, 00:09:18 to 00:10:49 JST, exit 0.

## Run
- Each of the 7 K3 legs ran once for 3 s: 16 B payload, policy M. The legs are listed in `plan.txt` (identical to `plans/K3smoke.txt` on the NUC).
- 7 rows in `rows.jsonl`, all valid (`console.log`).
- It was a gate only: the chain went on to the main session only if the smoke run exited 0. These rows are not used in any analysis.

## Builds
Same as `../K3-20261209-try1`:
- dall and dallpc: ffd8e69b.
- dsigpc: ffd8e69b + dsig.diff, now committed as 68aee53e (tag atc27-submission/dsigpc).
- K: kernel sslsniff.
- The build records are in `../K3-20261209-try1/build-dsigpc/`.

## Where the rest is
- Chain script, timer pause/restore records and predictions: `../K3-20261209-try1`, under scripts/, timers-paused-20261209k3/ and PREDICTIONS-k3.md.
- Pinning: `log/pin-*.txt`.

## Not copied
`cap/`: 7 sniff-stderr.txt files. See `NOT-COPIED.txt`.
