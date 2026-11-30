#!/usr/bin/env python3
# Arithmetic behind the figures of designs/DESIGN-v2.md, second revision (2026-11-30).
# Run:  python3 -I -B v2_figures.py > v2-figures.txt      (CPU only, well under a second)
# Nothing here is a measurement.  Every input is a figure quoted in DESIGN-v2.md with its source;
# every output is tagged [computed] there and names this file.  Sections are labelled as the
# document cites them (FIG-n).

MiB = 1 << 20


def rng(lo, hi, nd=3, unit=""):
    return f"{lo:.{nd}f}-{hi:.{nd}f}{unit}"


# --------------------------------------------------------------------------- inputs (sources)
# rec-current-20261128/analysis-llama.txt (seconds per timed run, pass 1 / pass 2)
PP_NONE_W_S = (0.21071, 0.20892)      # pp512 lane 0, zero point none-w: 2,429.92 / 2,450.68 tokens/s
PP_REC_W_TPS = (2113.02, 2115.13)     # today, pp512 lane 0
PP_BASE_TPS = (2521.39, 2509.19)
TG_NONE_W_TPS = (45.92, 46.68)        # tg128 lane 0 probe alone
TG_NONE_T_TPS = (47.00, 46.72)        # tg128 every thread probe alone
P32_NONE_TPS = (1350.55, 1353.63)     # p32 every thread, record built, not sent
# records per unit (shardload.md C.4, analysis-llama.txt)
PP_L0_PER_RUN = 360_448               # lane-0 attempts per timed pp512 run (512 tokens)
TG_L0_PER_TOKEN = 765_952
TG_ALL_PER_TOKEN = 24_510_464
P32_ALL_PER_RUN = 705_536             # per timed p32 run (32 tokens)
TG_ITEM_TOKENS = 641                  # 5 x 128 + 1 (delivery.md a3); 15,711,207,424 / 24,510,464
LAT_DELIVERIES_TG = (1842, 1845)      # map-model-proto README:219
SYNCS_TG, SYNCS_PP = 9749, 859        # map-model-proto README:148

# cost parts, ns (basis.md section 4; each with its basis in the document's table 3.5)
AR32_384UP = (33.16, 33.60)           # C4 l8 ar32_*, 384..8,192 warps per counter, ns per warp record
AR32_48 = (29.63, 29.91)              # same rows at 48 warps per counter
L8_STORE = 2.09                       # C4 l8 'rec': 8 B per lane, registered, ns per warp
ARSC_L8_48, ARSC_L8_8192 = 5.59, 3.07 # C4 l8 ar_sc: the lane-0 form at 48 and 8,192 warps per fence
RED_ONE_WORD = (0.99, 1.00)           # merge-cost, add alone, one word, ns per thread
RED_PER_SM = (0.26, 0.27)             # merge-cost, add alone, one word per SM
STORE8_DEV = 0.032                    # 8-B store per thread, device, anchor
REC32_DEV = 0.748                     # 32-B record per thread (4 stores), device, anchor
REL_FORM = (0.0199, 0.0275)           # acquire CAS + release store against relaxed forms, per thread
W1_LOAD = (0.034, 0.037)              # strong load with compare, real kernel, per thread
CALL = (0.0159, 0.0161)               # called function, real kernel, per thread
RED_SMLANE = (0.010, 0.015)           # red.global into (SM, lane) shards, real kernel, per thread
NOSYS = (3.22, 4.51)                  # C4 w32 nosys, ns per warp record (lane 0)
LANE0_RATIO = (5.7, 32.0)             # measured lane-0 cost over per-thread cost: 5.7 (atom, per-warp word) .. 32.5 (fence)

print("FIG-1  the '32 times' rule: measured ratios of one lane-0 instruction to the per-thread figure")
print(f"  fence.acq_rel.gpu: lane 0 1.016 ns per warp against 1.002 / 32 per thread = {1.016 / (1.002 / 32):.1f}")
print(f"  8-B store: lane-0 record of 4 stores 1.90 ns -> {1.90 / 4:.3f} per store, against 2.09 / 32 = "
      f"{2.09 / 32:.3f} per lane: {1.90 / 4 / (2.09 / 32):.1f}")
print(f"  atom on a per-warp word: 1.57 per warp (lane 0) against 0.275 per thread (all lanes): {1.57 / 0.275:.1f}")
print(f"  32-B record: 1.50 per warp (lane 0) against 0.748 per thread: {1.50 / 0.748:.1f}")

print("\nFIG-2  cost table 3.5, each row = sum of its parts (ns)")
A1w = ((AR32_384UP[0] - L8_STORE) / 32, RED_ONE_WORD[1])
A8w = (RED_PER_SM[0], (AR32_48[1] - L8_STORE) / 32)
print(f"  reservation atomic, one word:  low (ar32 384+ warps - store)/32 = ({AR32_384UP[0]} - {L8_STORE})/32 = "
      f"{A1w[0]:.3f}; the same from its upper end {(AR32_384UP[1] - L8_STORE) / 32:.3f}; red on one word {RED_ONE_WORD}; "
      f"part = {rng(*A1w)}")
print(f"  reservation atomic, 8 SM words: low red per SM {RED_PER_SM[0]}; high (ar32 at 48 warps - store)/32 = "
      f"{(AR32_48[0] - L8_STORE) / 32:.3f}-{(AR32_48[1] - L8_STORE) / 32:.3f}; part = {rng(*A8w)}")
ST = (3 * STORE8_DEV, 0.75 * REC32_DEV)
print(f"  three 8-B stores (two payload words and the commit word): low 3 x {STORE8_DEV} = {ST[0]:.3f}; "
      f"high 3/4 x {REC32_DEV} = {ST[1]:.3f}")
kept1 = (A1w[0] + ST[0] + REL_FORM[0] + W1_LOAD[0] + CALL[0], A1w[1] + ST[1] + REL_FORM[1] + W1_LOAD[1] + CALL[1])
kept8 = (A8w[0] + ST[0] + REL_FORM[0] + W1_LOAD[0] + CALL[0], A8w[1] + ST[1] + REL_FORM[1] + W1_LOAD[1] + CALL[1])
print(f"  kept, every thread, NSH = 1: {rng(*kept1)}  -> printed 1.1-1.6")
print(f"  kept, every thread, NSH = 8: {rng(*kept8)}  -> printed 0.4-1.5")
d_ar32 = ((AR32_384UP[0] - AR32_48[1]) / 32, (AR32_384UP[1] - AR32_48[0]) / 32)
d_ar32_nofence = ((33.40 - ARSC_L8_8192) - (29.91 - ARSC_L8_48)) / 32
d_red = (RED_ONE_WORD[0] - RED_PER_SM[1], RED_ONE_WORD[1] - RED_PER_SM[0])
print(f"  one word against 8 words, like for like: ar32 raw +{rng(*d_ar32)} per lane; with the completer's "
      f"system-fence share taken out (ar_sc l8 {ARSC_L8_48} at 48, {ARSC_L8_8192} at 8,192) +{d_ar32_nofence:.2f}; "
      f"red +{rng(*d_red, 2)}")
drop_all = (W1_LOAD[0] + RED_SMLANE[0] + CALL[0], W1_LOAD[1] + RED_SMLANE[1] + CALL[1])
print(f"  dropped, every thread: {W1_LOAD} + {RED_SMLANE} + {CALL} = {rng(*drop_all, 4)}  -> printed 0.060-0.068")
w1_l0 = (LANE0_RATIO[0] * W1_LOAD[0], LANE0_RATIO[1] * W1_LOAD[1])
call_l0 = (LANE0_RATIO[0] * CALL[0], LANE0_RATIO[1] * CALL[1])
kept_l0 = (NOSYS[0] + w1_l0[0] + call_l0[0], NOSYS[1] + w1_l0[1] + call_l0[1])
print(f"  lane 0: W1 as a one-lane instruction {rng(*w1_l0, 2)}; the call {rng(*call_l0, 2)}; nosys {NOSYS}")
print(f"  kept, one record per warp leader: {rng(*kept_l0, 2)}  -> printed 3.5-6.2")
drop_l0 = (LANE0_RATIO[0] * drop_all[0], LANE0_RATIO[1] * drop_all[1])
print(f"  dropped, one per warp leader: {LANE0_RATIO[0]} x {drop_all[0]:.4f} = {drop_l0[0]:.2f} .. "
      f"{LANE0_RATIO[1]} x {drop_all[1]:.4f} = {drop_l0[1]:.2f}  -> printed 0.3-2.2 (the upper end is the bound)")
KEPT_L0, DROP_L0 = (3.5, 6.2), (0.3, 2.2)
KEPT_ALL1, KEPT_ALL8, DROP_ALL = (1.1, 1.6), (0.4, 1.5), (0.060, 0.068)

print("\nFIG-3  the pass rate and the device budget (4.7): E / max(period, completion time, 4 x PASS_WORK_NS)")
for E in (32768, 65536):
    for label, per in (("2 ms period, completes in it, own work <= 0.5 ms", 2.0), ("own work 0.6 ms", 2.4),
                       ("own work 1.0 ms", 4.0), ("own work or completion 2.0 ms x 4", 8.0)):
        print(f"  E = {E:6d}: {label:48s} -> one pass per {per:.1f} ms: {E / per / 1000:.2f}M records/s")
# PASS_WORK_NS estimate: two launch calls + CPU walk and copy of tags and payload
LAUNCH_US = (8, 100)          # delivery.md b5: launch 8-80 us (GPU free), 54-100 us (behind kernels)
CPU_GBS = (5.2, 5.9)          # delivery.md b5 [computed there]: the CPU loop over hist's words
for E, S in ((32768, 16), (65536, 16), (32768, 56)):
    byts = E * (8 + S)
    lo = 2 * LAUNCH_US[0] + byts / (CPU_GBS[1] * 1e9) * 1e6
    hi = 2 * LAUNCH_US[1] + byts / (CPU_GBS[0] * 1e9) * 1e6
    print(f"  PASS_WORK_NS [estimate], E = {E}, S = {S}: 2 launches {2 * LAUNCH_US[0]}-{2 * LAUNCH_US[1]} us + "
          f"{byts:,} B at {CPU_GBS[0]}-{CPU_GBS[1]} GB/s = {lo:.0f}-{hi:.0f} us; guard 4 x = {4 * lo / 1000:.2f}-{4 * hi / 1000:.2f} ms")

print("\nFIG-4  passes per token on tg128")
tok_ms_w = tuple(1000 / t for t in TG_NONE_W_TPS)
tok_ms_t = tuple(1000 / t for t in TG_NONE_T_TPS)
print(f"  token at the probe-alone speed: lane 0 {tok_ms_w[1]:.2f}-{tok_ms_w[0]:.2f} ms; every thread "
      f"{tok_ms_t[0]:.2f}-{tok_ms_t[1]:.2f} ms")
b1 = (min(tok_ms_w) / 2, max(tok_ms_w) / 2)
b2 = (LAT_DELIVERIES_TG[0] / TG_ITEM_TOKENS, LAT_DELIVERIES_TG[1] / TG_ITEM_TOKENS)
print(f"  branch (i), one pass per 2 ms: {b1[0]:.1f}-{b1[1]:.1f} per token")
print(f"  branch (ii), lat's deliveries: {LAT_DELIVERIES_TG} / {TG_ITEM_TOKENS} = {b2[0]:.2f}-{b2[1]:.2f} per token "
      f"(SYNTHESIS: 2.4-2.9 from 768 or 640 tokens)")
print(f"  synchronize calls per token: {SYNCS_TG} / {TG_ITEM_TOKENS} = {SYNCS_TG / TG_ITEM_TOKENS:.1f}")

print("\nFIG-5  A1, pp512 lane 0 (writer only)")
w = (PP_L0_PER_RUN * KEPT_L0[0] * 1e-9, PP_L0_PER_RUN * KEPT_L0[1] * 1e-9)
print(f"  {PP_L0_PER_RUN:,} records x {KEPT_L0} ns = {w[0] * 1e3:.2f}-{w[1] * 1e3:.2f} ms per run of "
      f"{PP_NONE_W_S[1] * 1e3:.1f}-{PP_NONE_W_S[0] * 1e3:.1f} ms")
tps = [512 / (s + x) for s in PP_NONE_W_S for x in w]
zero = [512 / s for s in PP_NONE_W_S]
print(f"  zero point none-w {zero[0]:.1f} / {zero[1]:.1f} tokens/s; writer only {min(tps):.0f}-{max(tps):.0f} tokens/s, "
      f"{100 * w[0] / (PP_NONE_W_S[1] + w[0]):.1f}-{100 * w[1] / (PP_NONE_W_S[0] + w[1]):.1f}% below the zero point")
print(f"  with the pass term at C4's limit for pp512 (1%): {min(tps) * 0.99:.0f}-{max(tps) * 0.99:.0f} tokens/s")
print(f"  SYNTHESIS's back-computed zero point: 512 / (512/2113.02 - 360448 x 87.67e-9) = "
      f"{512 / (512 / 2113.02 - 360448 * 87.67e-9):.1f}, 512 / (512/2115.13 - 360448 x 91.95e-9) = "
      f"{512 / (512 / 2115.13 - 360448 * 91.95e-9):.1f}  (the measured none-w is used instead)")
print(f"  rate needed from the consumer: 16,384 per 9.4 ms = {16384 / 9.4e-3 / 1e6:.2f}M records/s; "
      f"pp512 synchronize calls: one per {PP_NONE_W_S[1] * 6 / SYNCS_PP * 1e3:.1f}-{512 / 2113.02 * 6 / SYNCS_PP * 1e3:.1f} ms")

print("\nFIG-6  A2, tg128 lane 0")
for E in (32768, 65536):
    s1 = (b1[0] * E / TG_L0_PER_TOKEN, b1[1] * E / TG_L0_PER_TOKEN)
    s2 = (b2[0] * E / TG_L0_PER_TOKEN, b2[1] * E / TG_L0_PER_TOKEN)
    print(f"  E = {E}: branch (i) {b1[0] * E:,.0f}-{b1[1] * E:,.0f} per token = {100 * s1[0]:.1f}-{100 * s1[1]:.1f}% "
          f"(device budget {E / 2e-3 / 1e6:.1f}M/s); branch (ii) {100 * s2[0]:.1f}-{100 * s2[1]:.1f}%")
att_rate = tuple(TG_L0_PER_TOKEN / (m * 1e-3) / 1e6 for m in tok_ms_w)
print(f"  attempt rate at the probe-alone speed: {min(att_rate):.1f}-{max(att_rate):.1f}M/s; a consumer at the "
      f"lower bound 19M/s takes {19e6 * min(tok_ms_w) * 1e-3:,.0f}-{19e6 * max(tok_ms_w) * 1e-3:,.0f} per token = "
      f"{100 * 19 / max(att_rate):.1f}-{100 * 19 / min(att_rate):.1f}%")


def tg_l0(share):
    lo = TG_L0_PER_TOKEN * (share * KEPT_L0[0] + (1 - share) * DROP_L0[0]) * 1e-6
    hi = TG_L0_PER_TOKEN * (share * KEPT_L0[1] + (1 - share) * DROP_L0[1]) * 1e-6
    return lo, hi, 1000 / (max(tok_ms_w) + hi), 1000 / (min(tok_ms_w) + lo)


for label, share in (("12.3% kept (branch ii)", 0.123), ("46% kept (branch i)", 0.46), ("nothing kept (no consumer)", 0.0)):
    lo, hi, tlo, thi = tg_l0(share)
    print(f"  writer only, {label}: {lo:.2f}-{hi:.2f} ms per token -> {tlo:.1f}-{thi:.1f} tokens/s; "
          f"at C4's limit for tg128 (2%): {tlo * 0.98:.1f}-{thi * 0.98:.1f}")

print("\nFIG-7  A3, tg128 every thread")
drop_ms = (TG_ALL_PER_TOKEN * DROP_ALL[0] * 1e-6, TG_ALL_PER_TOKEN * DROP_ALL[1] * 1e-6)
print(f"  drop path: {TG_ALL_PER_TOKEN:,} x {DROP_ALL} ns = {drop_ms[0]:.2f}-{drop_ms[1]:.2f} ms per token; "
      f"each 0.01 ns = {TG_ALL_PER_TOKEN * 0.01e-6:.3f} ms = {100 * TG_ALL_PER_TOKEN * 0.01e-6 / min(tok_ms_t):.2f}%")
out = []
for name, passes in (("branch (ii)", b2), ("branch (i)", None)):
    for i, (tm, dm) in enumerate(((min(tok_ms_t), drop_ms[0]), (max(tok_ms_t), drop_ms[1]))):
        if passes is None:
            p = (tm + dm) / 2
        else:
            p = passes[i]
        kept = p * 32768
        kms = kept * KEPT_ALL1[i] * 1e-6
        t = 1000 / (tm + dm + kms)
        out.append(t)
        print(f"  {name}: {p:.1f} passes per token, kept {kept:,.0f} = {100 * kept / TG_ALL_PER_TOKEN:.2f}%, "
              f"kept records {kms:.2f} ms -> {t:.2f} tokens/s")
print(f"  writer only: {min(out):.1f}-{max(out):.1f} tokens/s = {100 * (1 - max(out) / TG_NONE_T_TPS[0]):.1f}-"
      f"{100 * (1 - min(out) / TG_NONE_T_TPS[1]):.1f}% below the probe alone ({TG_NONE_T_TPS[1]}-{TG_NONE_T_TPS[0]})")
print(f"  with the pass term at C4's limit (2%): {min(out) * 0.98:.1f}-{max(out) * 0.98:.1f} tokens/s = "
      f"{100 * (1 - max(out) * 0.98 / TG_NONE_T_TPS[0]):.1f}-{100 * (1 - min(out) * 0.98 / TG_NONE_T_TPS[1]):.1f}% below")

print("\nFIG-8  A4, p32 every thread")
run_s = tuple(32 / t for t in P32_NONE_TPS)
for nm, k in (("NSH = 1", KEPT_ALL1), ("NSH = 8", KEPT_ALL8)):
    w = (P32_ALL_PER_RUN * k[0] * 1e-9, P32_ALL_PER_RUN * k[1] * 1e-9)
    t = [32 / (s + x) for s in run_s for x in w]
    print(f"  {nm}: {P32_ALL_PER_RUN:,} x {k} ns = {w[0] * 1e3:.2f}-{w[1] * 1e3:.2f} ms on "
          f"{min(run_s) * 1e3:.2f}-{max(run_s) * 1e3:.2f} ms -> {min(t):.0f}-{max(t):.0f} tokens/s (writer only, every record kept)")
RUN_MS = 32 / 1300 * 1e3
RATE = P32_ALL_PER_RUN / (RUN_MS * 1e-3)
print(f"  at 1,300 tokens/s a run lasts {RUN_MS:.1f} ms and produces {RATE / 1e6:.1f}M records/s = "
      f"{RATE * 2e-3:,.0f} per 2 ms = {RATE * 2e-3 / 16384:.1f} launches of 16,384")
print("  launches in a window (shardload.md D.5: any 1 ms holds 2, any 10 ms holds 19): any 2 ms holds at most "
      "2 x 2 = 4 and some 2 ms holds at least ceil(19 / 5) = 4 -> 65,536 records")
print(f"  default floor, pass every 2 ms: {16.384e6 / RATE * 100:.0f}% delivered")
for c in (19e6, 24e6, RATE):
    back = max(0.0, (RATE - c) * RUN_MS * 1e-3)
    print(f"  consumer at {c / 1e6:.1f}M/s: backlog at the end of the run {back:,.0f} records = "
          f"{(back * 16 + 48 * 12) / 1e6:.2f} MB in dense frames")
S, HDR, FIXED, FINAL = 16, 48, 256, 1024
WRAP = max(HDR + S, FIXED - 8)
for E, QB in ((65536, 2), (65536, 3), (65536, 4)):
    CAP = E
    G = 3 * HDR + CAP * (8 + S)
    Q = max(262144, QB * CAP * (8 + S) + 8192)
    stop = Q - FINAL - WRAP - G
    dev = 128 + 384 + 16384 + 2 * CAP * (8 + S)
    stg = 576 + 128 + CAP * (8 + S)
    shr = 4096 + 4096 + Q
    print(f"  E = {E}, QB = {QB}: Q = {Q:,} B; G = {G:,}; grants stop above {stop:,} B used "
          f"({stop / (HDR + CAP * S):.2f} dense buffers); total {dev + stg + shr:,} B = {(dev + stg + shr) / MiB:.2f} MiB")
# step simulation of one p32 run: producer RATE, a pass every 2 ms, consumer c, room rule 3
for QB in (3, 4):
    CAP = 65536
    G = 3 * HDR + CAP * (8 + S)
    Q = QB * CAP * (8 + S) + 8192
    for c in (19e6,):
        used = 0.0
        dev = 0.0
        refused = 0.0
        held = 0
        t = 0.0
        while t < RUN_MS + 20:
            prod = RATE * 2e-3 if t < RUN_MS else 0.0
            room = CAP - dev
            refused += max(0.0, prod - room)
            dev = min(CAP, dev + prod)
            used = max(0.0, used - c * 2e-3 * S)
            avail = Q - used - FINAL
            if avail - WRAP >= G:
                used += dev * S + HDR
                dev = 0.0
            elif dev > 0:
                held += 1
            t += 2.0
        print(f"  step simulation, QB = {QB}, consumer {c / 1e6:.0f}M/s, passes at 2 ms: held passes {held}, "
              f"refused {refused:,.0f} records = {100 * refused / P32_ALL_PER_RUN:.1f}%")

print("\nFIG-9  the queue and the byte cap")
CAP, S = 32768, 16
G = 3 * HDR + CAP * (8 + S)
Q = 2 * CAP * (8 + S) + 8192
stop = Q - FINAL - WRAP - G
print(f"  default: Q = {Q:,}; G = {G:,}; WRAP = {WRAP}; grants stop above {stop:,} B used = "
      f"{stop / (HDR + CAP * S):.2f} dense buffers ({(stop - HDR) // S:,} records)")
cap_b = 64 * MiB
for label, mult in (("pinned staging", 3), ("device staging", 4)):
    # mult x CAP x SLOT + NP x (2 CAP SLOT + 8192), NP = 1
    SLOT = 1032
    e = (cap_b - 8192) // ((mult + 2) * SLOT)
    tot = (mult + 2) * e * SLOT + 8192
    print(f"  byte cap 64 MiB, 1,032-B slots, {label}: {mult} + 2 buffers of E slots + 8,192 -> E = {e:,} "
          f"({tot:,} B; E + 1 gives {(mult + 2) * (e + 1) * SLOT + 8192:,} > {cap_b:,})")
print(f"  32,768 slots of 1,032 B, pinned staging: {(5 * 32768 * 1032 + 8192 + 128 + 384 + 16384 + 576 + 128 + 8192) / MiB:.2f} MiB")
print(f"  status words in the 1531 form, 64 words x value_size: S = 64: {64 * 64:,} B; S = 1,024: {64 * 1024:,} B; "
      f"NP = 16 and the map level at S = 1,024: {17 * 64 * 1024 / MiB:.2f} MiB")

print("\nFIG-10  closed mode and the stuck slot (4.5 cycles)")
print("  one slot that never commits, load below one buffer per period: closed 1 pass period in 3 or 4; "
      "a 72-us RoPE-K launch that lands in a closed period loses all 16,384 records: 25-33% of launches")
for E in (32768,):
    s = b1[0] * E / TG_L0_PER_TOKEN
    print(f"  under overload the cycle is B2, O1: one seal per two periods: A2 branch (i) {100 * s:.0f}% -> {100 * s / 2:.0f}%")

print("\nFIG-11  in-call delivery")
print(f"  floor measured for a 2,080-B delivery: 0.14-0.15 ms x {SYNCS_TG} = {0.14 * SYNCS_TG / 1e3:.2f}-{0.15 * SYNCS_TG / 1e3:.2f} s per tg128 item")
print(f"  consumer-first's estimate for a record-moving pass: 0.4-1.0 ms x {SYNCS_TG} = {0.4 * SYNCS_TG / 1e3:.1f}-"
      f"{1.0 * SYNCS_TG / 1e3:.1f} s on an item of {TG_ITEM_TOKENS / 45.4:.1f} s (641 tokens at lat's 45.4 tokens/s): "
      f"+{100 * 0.4 * SYNCS_TG / 1e3 / (TG_ITEM_TOKENS / 45.4):.0f}% to +{100 * 1.0 * SYNCS_TG / 1e3 / (TG_ITEM_TOKENS / 45.4):.0f}%")
print(f"  the cost judge's limit 0.2 ms per synchronize: {0.2 * SYNCS_TG / 1e3:.2f} s per item")

print("\nFIG-12  resolution of the timed method on the cells the checks use (analysis-llama.txt, bracketed values)")
print("  tg128 every thread: 0.02 ns per attempt (A/A, decl and none-t); probe-alone pass shift "
      f"{abs(128 / 47.00 - 128 / 46.72) / 3_137_339_392 * 1e9:.4f} ns per attempt")
print("  tg128 lane 0: 0.67 ns per attempt (A/A, none-w-aa)")
print("  pp512 every thread: 0.12-0.17 ns per attempt (none, none-aa, krs-def)")
print("  pp512 lane 0: 4.95-5.54 ns per record (rec-w, rec-gx)")
print("  p32 every thread: 0.19 (A/A) to 1.26 ns per attempt; rec 1.04")
print(f"  pp base pass shift on lane-0 records: (512/2509.19 - 512/2521.39) / 360,448 = "
      f"{(512 / 2509.19 - 512 / 2521.39) / 360448 * 1e9:.1f} ns per record")
print("  tokens/s of an llama-bench cell against no shim (step 0 e3 part B): noise 0.6%, passes within 0.4 points")
