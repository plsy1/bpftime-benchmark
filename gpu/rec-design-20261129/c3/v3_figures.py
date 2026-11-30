#!/usr/bin/env python3
# Arithmetic behind the figures that the verification round of designs/DESIGN-v2.md (marks [v3]) added or
# corrected, 2026-12-01.  v2_figures.py and v2-figures.txt are not changed; labels here continue them.
# Run:  python3 -I -B v3_figures.py > v3-figures.txt      (CPU only, well under a second)
# Nothing here is a measurement.  Every input is a figure quoted in DESIGN-v2.md with its source.

# --------------------------------------------------------------------------- inputs (as in v2_figures.py)
TG_NONE_T_TPS = (47.00, 46.72)        # tg128 every thread, probe alone (analysis-llama.txt)
TG_ALL_PER_TOKEN = 24_510_464
TG_ITEM_TOKENS = 641
LAT_DELIVERIES_TG = (1842, 1845)      # map-model-proto README:219
KEPT_ALL1 = (1.1, 1.6)                # 3.5, kept every thread, NSH = 1 (ns per record)
W1_LOAD = (0.034, 0.037)              # basis.md 4.3, real kernel, per thread
CALL = (0.0159, 0.0161)               # hash-round1 README:47, real kernel, per thread
RED_SMLANE = (0.010, 0.015)           # probe-cost README:203
NOSYS = (3.22, 4.51)                  # C4 w32 nosys, ns per warp record (lane 0)
LAUNCH_US = (8, 100)                  # delivery.md b5: 8-80 us (GPU free), 54-100 us (behind kernels)
CPU_GBS = (5.2, 5.9)                  # delivery.md b5
LAT_LONGEST_MS = (15.9, 16.3)         # basis.md 4.7 / map-model-proto README:218-219

print("FIG-13  [v3] F5: the lane-0 ratio of one atom on a per-warp word, at the three shapes of basis.md 4.1")
LANE0 = (1.57, 2.06, 5.56)            # lane 0 on one word per warp, atom, ns per warp (anchor / large / full)
ALL32 = (0.275, 0.465, 0.445)         # all 32 lanes on one word per warp, ns per thread
for nm, a, b in zip(("anchor", "large", "full"), LANE0, ALL32):
    print(f"  {nm:6s}: {a} / {b} = {a / b:.2f}")
r = min(a / b for a, b in zip(LANE0, ALL32))
print(f"  smallest measured ratio of a single instruction: {r:.2f} (large shape); 3.5 printed 5.7 (anchor)")
drop_all = (W1_LOAD[0] + RED_SMLANE[0] + CALL[0], W1_LOAD[1] + RED_SMLANE[1] + CALL[1])
for nm, R in (("5.7 (anchor, as printed)", 5.7), ("4.4 (large)", 4.4)):
    w1 = R * W1_LOAD[0]
    call = R * CALL[0]
    kept = NOSYS[0] + w1 + call
    print(f"  lower ends at {nm}: W1 {w1:.3f}, call {call:.3f}, kept lane 0 {kept:.2f}, dropped lane 0 "
          f"{R * drop_all[0]:.3f} ns")
print(f"  the fence: lane 0 1.016 ns per warp against 1.002 / 32 per thread = {1.016 / (1.002 / 32):.1f} > 32")

print("\nFIG-14  [v3] figures-1: A3 (tg128 every thread) writer only at a measured drop-path cost d, FIG-7's method")
tok_ms_t = tuple(1000 / t for t in TG_NONE_T_TPS)
b2 = (LAT_DELIVERIES_TG[0] / TG_ITEM_TOKENS, LAT_DELIVERIES_TG[1] / TG_ITEM_TOKENS)


def a3(dlo, dhi):
    drop_ms = (TG_ALL_PER_TOKEN * dlo * 1e-6, TG_ALL_PER_TOKEN * dhi * 1e-6)
    out = []
    for passes in (b2, None):
        for i, (tm, dm) in enumerate(((min(tok_ms_t), drop_ms[0]), (max(tok_ms_t), drop_ms[1]))):
            p = (tm + dm) / 2 if passes is None else passes[i]
            kms = p * 32768 * KEPT_ALL1[i] * 1e-6
            out.append(1000 / (tm + dm + kms))
    lo = 100 * (1 - max(out) / TG_NONE_T_TPS[0])
    hi = 100 * (1 - min(out) / TG_NONE_T_TPS[1])
    return min(out), max(out), lo, hi


for d in ((0.060, 0.068), (0.05, 0.05), (0.07, 0.07), (0.08, 0.08), (0.09, 0.09), (0.10, 0.10), (0.12, 0.12)):
    tlo, thi, lo, hi = a3(*d)
    lab = f"{d[0]:.3f}-{d[1]:.3f}" if d[0] != d[1] else f"{d[0]:.3f}"
    print(f"  d = {lab:11s} ns: writer only {tlo:.1f}-{thi:.1f} tokens/s = {lo:.1f}-{hi:.1f}% below the probe alone; "
          f"with the pass term at C4's limit (2%) {tlo * 0.98:.1f}-{thi * 0.98:.1f}")
print("  regions with r = 0.02: clearly at or below 0.09 <=> d <= 0.07; clearly above 0.10 <=> d > 0.12;"
      " otherwise 0.07 < d <= 0.12")

print("\nFIG-15  [v3] figures-10: PASS_WORK_NS [estimate] for both staging variants (4.6, 4.7)")
for E, S in ((32768, 16), (65536, 16), (32768, 56)):
    byts = E * (8 + S)
    cpu = (byts / (CPU_GBS[1] * 1e9) * 1e6, byts / (CPU_GBS[0] * 1e9) * 1e6)
    for nm, k in (("pinned staging, 2 enqueue calls", 2), ("device staging, 3 enqueue calls", 3)):
        lo = k * LAUNCH_US[0] + cpu[0]
        hi = k * LAUNCH_US[1] + cpu[1]
        print(f"  E = {E}, S = {S}, {nm}: {k * LAUNCH_US[0]}-{k * LAUNCH_US[1]} us + {byts:,} B at "
              f"{CPU_GBS[0]}-{CPU_GBS[1]} GB/s = {lo:.0f}-{hi:.0f} us; period by the guard max(2, 4 x) = "
              f"{max(2.0, 4 * lo / 1000):.2f}-{max(2.0, 4 * hi / 1000):.2f} ms")

print("\nFIG-16  [v3] figures-11: FIG-3's last row, relabelled")
for E in (32768, 65536):
    print(f"  E = {E}: own work 2.0 ms (guard 4 x 2.0 = 8 ms), or a completion time of 8 ms -> one pass per 8.0 ms: "
          f"{E / 8.0 / 1000:.2f}M records/s; a completion time of 2 ms with own work <= 0.5 ms: {E / 2.0 / 1000:.2f}M/s")

print("\nFIG-17  [v3] figures-14: device against registered memory, hand-written per-thread stores (basis.md 4.4)")
for nm, dev, reg in (("8-B store per thread", (0.032, 0.060, 0.174), (0.065, 0.060, 0.215)),
                     ("32-B record per thread", (0.748, 0.739, 0.867), (2.99, 2.93, 3.01))):
    rs = [b / a for a, b in zip(dev, reg)]
    print(f"  {nm}: registered / device at anchor / large / full = " + " / ".join(f"{x:.2f}" for x in rs) +
          f"  -> {min(rs):.1f}-{max(rs):.1f} times")

print("\nFIG-18  [v3] the exit deadline's reserve for the counting passes (6.4)")
print(f"  0.2 s against lat's longest delivery {LAT_LONGEST_MS[0]}-{LAT_LONGEST_MS[1]} ms: "
      f"{200 / LAT_LONGEST_MS[1]:.1f}-{200 / LAT_LONGEST_MS[0]:.1f} such deliveries; closing passes up to 0.8 s of 1 s")

print("\nFIG-19  [v3] LOST_WITH_OWNER and the kill bound (6.4)")
print("  known part per death (LOST_WITH_OWNER): min(OPEN, NSH x CAP) + PENDING <= NSH x CAP + NSH x CAP = 2 NSH CAP;"
      " default (NSH 1, CAP 32,768): at most 65,536 records; the kill term's stored part, known part included, is at"
      " most 2 NSH CAP per death, so OWNERS_DIED x 2 NSH CAP bounds the records lost with owners")
print("  a lost claim (LOST_WITH_CLAIM): the pass's taken records + sum over shards of min(left, CAP) + PENDING")
print("  the successor's avail before its first grant: Q - used - 1,024 with used <= Q - 1,024 + 176 + 80 + 248 + 80"
      f" -> avail >= {-(176 + 80 + 248 + 80)} B (room rule 6)")
