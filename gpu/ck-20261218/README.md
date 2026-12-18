# Constant-key sum lookups shard by SM only (2026-12-18)

User 12-18 ("那就做"), after the SOSP to-do item 4 (`gpu/sosp-todo-20261218`): keep lane shards,
but give a key that is constant at patch time one shard per SM. Rules `RULES-ck.md` (written
before the build). gpu-maps e2bb885 (`sum_lookup`'s `key_constant`), bpftime 9063814ec (routing:
`constant_key` plus a guard check; submodule moved), both local.

## Checks

| Check | Result |
|---|---|
| suites (`g-*.log`) | record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 132/133 (the known `[ptx-failure]`; the new routing test passes) |
| 71 reference objects (`dump-compare.txt`, `compare.py`) | 59 byte-identical; 12 changed, each by the two lane lines only (the objects with a constant-key 1531 lookup: `mo1531` on all ten cells, `mo1530l` on lud and tg) |
| counts | the constant-key probe's total equal in every run of both builds: lud 176,865,280, tg 15,711,207,424 |

The first build-check run (`build_check-1` in the work dir) failed two of its own checks: its
dump comparison paired files by name (they are named by content hash), and the new test caught
a guarded `mov` taken as a constant (the existing `constant_key` does not see guards; a
`guarded_def` check was added at the sum lookup). Both fixed before the timed passes.

## Timed (two passes, build order reversed in the second; each item as built, no override)

| Item | build before (wf-wip) | constant key by SM (ck-wip) |
|---|---:|---:|
| constant key, lud (ms over 56.5-56.6) | +15.3 / +15.4 | **+2.3 / +2.4** |
| constant key, tg (throughput lost) | 3.61 / 4.17% | 3.42 / 4.73% |
| 16 keys per warp, lud (ms) | +97.2 / +97.4 | +97.5 / +97.3 |
| 16 keys per warp, tg | 31.38 / 30.10% | 30.86 / 31.43% |
| latency histogram, tg | 11.25 / 10.79% | 11.15 / 10.73% |
| latency histogram, pp512 | 0.96 / 1.64% | 0.88 / 0.95% |

Rule check: constant key on lud within 1 ms of item 4's per-SM form (2.3-2.4): yes. Constant key on
tg no worse than 1 point: pass 1 -0.19, pass 2 +0.56. Varying keys and the latency histogram within
1 point / 2 ms: yes (their patched code is unchanged). **Kept.**

(The latency histogram here is 10.7-11.3% on tg against item 4's 16.4-16.6%: item 4 ran on the x5f
build with PTX overrides, this round on wf-wip as built, which has the 12-16 inlined helpers.)
