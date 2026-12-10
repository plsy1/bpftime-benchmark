# Timer pause/restore records, 2026-12-08 .. 2026-12-10

Copies of `/home/y/src/bpftime-x86-runs/paper-20261124/timers-paused-*` on the NUC for the sessions run after the
12-07 results commit. Before each measurement chain, the maintenance timers that could wake up during a run were
stopped (never tailscale-watchdog); `active-before.txt` lists the timers that were active, `paused-at.txt` (when
present) the pause time, `RESTORE.sh` the script that started them again, and `restored-at.txt` the time it ran.

| dir | session(s) |
|---|---|
| timers-paused-20261208rw | 12-08 run (rw) |
| timers-paused-20261208calib | 12-08 calibration run |
| timers-paused-20261209k3 | K3 (kernel fault report, build Dsigpc), scripts/chain-K3.sh |
| timers-paused-20261209sig | 12-09 sig run |
| timers-paused-20261209bm3 | BM3 (three bare-metal sessions), scripts/chain-BM3.sh |
| timers-paused-20261209trap | 12-09 trap run |
| timers-paused-20261209cc | CC (record-content check), scripts/chain-CC.sh |
| timers-paused-20261209ly | LY (layout-perturbed rebuild DallpcL64), scripts/chain-LY.sh |
| timers-paused-20261210-0301eb | EB first attempt, aborted after 1 s (no measurement); the real EB run is ../EB-20261210/timers-paused-20261210-0302eb |

Every record has `restored-at.txt`, so all timers were restored. `RESTORE.sh` is the same script in every dir (its
comment still says "DS1 pause" because it was copied from the DS1 chain). Nothing was left out.
`timers-paused-20261210-0302eb` (the EB run, 03:02-04:25) is in ../EB-20261210/.
