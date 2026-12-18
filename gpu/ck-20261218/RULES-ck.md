# Constant-key sum lookups shard by SM only (rules, 2026-12-18)

User 12-18 ("那就做"), after SOSP to-do item 4 (results gpu/sosp-todo-20261218): lane shards are
the cheapest for a real tool whose keys vary within a warp (latency histogram tg 16.4-16.6%
against 21.0-21.7% per SM), but the dearest for a constant key on lud (+15.3 ms against +2.3 ms
per SM). Written before the change is built.

## Change

- gpu-maps `sum_lookup` gains `key_constant` (default false = unchanged code). When true the
  shard is (SM mod slots) x 32 + 0: one counter per key and SM group (the item-4 `persm` form).
  Totals are unchanged (the CPU side sums every shard of a row).
- bpftime's routing sets it when the forwarded key is a patch-time constant: a literal stored
  into the key slot, or a register whose only definition in the function is
  `mov.u32 reg, <decimal>`. Anything else keeps lane shards.
- Correctness does not depend on how the adds are combined: each add is still an atomic
  reduction on a global address. The speed gain (a warp's adds to one address issued as one
  atomic) is a measured compiler behaviour, not a documented guarantee; the paper states it as
  measured.

## Checks (all must hold to keep it)

1. gpu-maps and bpftime suites as before (record stream 27/27, other GPU 81/81, no device 1/1,
   nv_attach 131/132 with the known failure); a new routing test: a constant key gets the
   per-SM form, a loaded or computed key keeps lane shards.
2. The 71 reference objects: each changed object differs only in its sum lookups with a
   constant key (the `%laneid` lines gone), every other object byte-identical. List them.
3. Timed, two passes, same items as item 4 (`o1531`, `o1531k` on lud and tg; the latency
   histogram on pp and tg), against the build before:
   - constant key on lud: the added time falls to within 1 ms of item 4's `persm` (2.3-2.4 ms);
   - constant key on tg: no worse than 1 point against the build before;
   - `o1531k` and the latency histogram: within 1 point / 2 ms of the build before (their keys
     are not constant, so their code must be unchanged; check 2 already says so).
4. Counts: the constant-key probe's total equals the kernel's thread count x launches, as
   before.

Not kept if check 1, 2 or 4 fails, or if constant key on tg is worse by more than 1 point.
