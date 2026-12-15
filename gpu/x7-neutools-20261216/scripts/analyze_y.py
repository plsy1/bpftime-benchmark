# analyze_y.py PASS...: RULES-x7 C2 and C3 from runs/PASS-*.
import glob, json, os, re, statistics, sys
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "runs")
def ts(n):
    try: s = open(os.path.join(R, n, "client.log")).read()
    except FileNotFoundError: return None
    m = re.findall(r'"samples_ts": \[([^\]]*)\]', s)
    return statistics.median(float(x) for x in m[-1].split(",")) if m else None
for P in sys.argv[1:]:
    print("==", P)
    base = {wl: (ts(f"{P}-base-base-x-{wl}"), ts(f"{P}-base-base-b-x-{wl}")) for wl in ("tg", "pp")}
    for c in ("tensorop:mmq14:pp", "gmem_bytes:ropeh:tg", "gmem_bytes:mmq14:pp", "program_progress:ropeh:tg", "dmat:ropeh:tg"):
        t, k, wl = c.split(":")
        b, bb = base[wl]; s = ts(f"{P}-{t}-stock-{k}-{wl}"); p = ts(f"{P}-{t}-port-{k}-{wl}")
        if None in (b, bb, s, p):
            print(f"  {c}: missing"); continue
        res = abs(b - bb) / b * 100; os_ = (b - s) / b * 100; op = (b - p) / b * 100
        g = {}
        try: g = json.load(open(os.path.join(R, f"{P}-{t}-port-{k}-{wl}", "gpumaps.json")))
        except Exception: pass
        if t in ("program_progress", "dmat"):
            c3 = g.get("attempts") == g.get("consumed") and g.get("drops", 0) == 0 and g.get("exit_delivery") == 1
            d = f"attempts {g.get('attempts')} consumed {g.get('consumed')} drops {g.get('drops', 0)}"
        else:
            c3 = True; d = "array"
        sk = open(os.path.join(R, f"{P}-{t}-port-{k}-{wl}", "sumk.txt")).read().split("\n")[-2] if t == "gmem_bytes" else ""
        print(f"  {c:28s} t/s base {b:8.2f} base-b {bb:8.2f} stock {s:8.2f} port {p:8.2f} | overhead stock {os_:6.2f}% port {op:6.2f}% res {res:.2f}% C2 {'holds' if op - os_ <= res else 'MISS'} | C3 {'holds' if c3 else 'MISS'} ({d}{' ' + sk if sk else ''})")
