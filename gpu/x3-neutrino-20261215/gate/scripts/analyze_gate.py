#!/usr/bin/env python3
"""analyze_gate.py OUTDIR... (RULES-x3 Gate G, A1): per pass and item the llama-bench t/s (median),
overhead against the pass's base, validity; then leg 1 (ours on Neutrino vs ours on bpftime), leg 2
(ours on Neutrino vs stock Neutrino) and the layer's share per delivered record on mmvq."""
import glob, json, os, re, statistics, sys
W = "/home/jetson/src/bpftime-gpu-work"
def bench(run):
    t = open(os.path.join(run, "client.log"), errors="replace").read()
    m = re.search(r'"samples_ts":\s*\[([^\]]*)\]', t)
    return [float(x) for x in m.group(1).split(",")] if m else None
MARGIN = {"ropek": 1.5, "mmvq": 3.0}
for od in sys.argv[1:]:
    drv = open(os.path.join(od, "driver.log")).read()
    reps = int(re.search(r"reps=(\d+)", drv).group(1))
    print("== pass %s (REPS %d)" % (os.path.basename(od.rstrip("/")), reps))
    res = {}
    for m in re.finditer(r"===== ITEM (\S+) \((\S+)\) start", drv):
        item, name = m.group(1), m.group(2); run = os.path.join(W, "runs", name)
        meta = open(os.path.join(run, "meta.txt")).read() if os.path.exists(os.path.join(run, "meta.txt")) else ""
        rc = re.search(r"client_rc=(\S+)", meta); s = bench(run)
        r = {"rc": rc.group(1) if rc else None, "ts": statistics.median(s) if s else None, "notes": [], "check": ""}
        var = item.split(":")[1]
        try:
            if var.startswith("port-"):
                rj = json.load(open(os.path.join(run, "rec.json"))); st = rj["status"]
                drops = sum(v for k, v in st.items() if k.startswith("DROP") or k.startswith("LOST"))
                r["records"] = rj["records"]
                r["check"] = "records %d attempts %d drops %d E %d" % (rj["records"], st["ATTEMPTS"], drops, st.get("GEOMETRY", 0) & 0xffffff)
                if drops or rj["records"] != st["ATTEMPTS"]: r["notes"].append("INVALID drops")
            elif var.startswith("ours-"):
                g = json.load(open(os.path.join(run, "gpumaps.json")))
                r["records"] = g["records"]
                r["check"] = "records %d attempts %d drops %d E %d exit %d" % (g["records"], g["attempts"], g["drops"], g["E"], g["exit_delivery"])
                if g["drops"] or g["records"] != g["attempts"] or g["exit_delivery"] != 1: r["notes"].append("INVALID drops/exit")
            elif var.startswith("neut-"):
                nj = json.load(open(os.path.join(run, "neut.json"))); ds = [d for d in nj["dirs"] if d["files"] > 0]
                bad = sum(d["bad_size"] + d["bad_records"] for d in ds)
                r["records"] = sum(d["records"] for d in ds)
                r["check"] = "files %d records %d bad %d" % (sum(d["files"] for d in ds), r["records"], bad)
                if bad: r["notes"].append("INVALID neutrino records")
        except Exception as e:
            r["notes"].append("no counts: %s" % e)
        if r["rc"] != "0" or not s: r["notes"].append("INVALID run")
        res[item] = r
    ov = {}
    for wl in ("pp", "tg"):
        b = res.get(wl + ":base"); a = res.get(wl + ":base-aa")
        if not b or not b["ts"]: continue
        resol = abs(b["ts"] - a["ts"]) / b["ts"] * 100 if a and a["ts"] else None
        print("  %s base %.2f t/s, base-aa %.2f, resolution %.3f%%" % (wl, b["ts"], a["ts"], resol))
        for item in sorted(k for k in res if k.startswith(wl + ":") and k.split(":")[1] not in ("base", "base-aa")):
            r = res[item]; o = (1 - r["ts"] / b["ts"]) * 100 if r["ts"] else None; ov[item] = o
            print("    %-22s %9.2f t/s  overhead %7.2f%%  %s %s" % (item, r["ts"] or 0, o or 0, r["check"], " ".join(r["notes"])))
    print("  leg 1 (ours on Neutrino - ours on bpftime, points; one-sided margin) / leg 2 (ours on Neutrino - stock Neutrino):")
    for wl, k in (("tg", "ropek"), ("pp", "ropek"), ("tg", "mmvq")):
        n, p, st = ov.get("%s:ours-%s" % (wl, k)), ov.get("%s:port-%s" % (wl, k)), ov.get("%s:neut-%s" % (wl, k))
        if n is None or p is None: continue
        l1 = n - p
        print("    %s %-6s leg1 %+6.2f (margin %.1f: %s)   leg2 %s" % (wl, k, l1, MARGIN[k], "holds" if l1 <= MARGIN[k] else "MISS",
              ("%+6.2f (%s)" % (n - st, "holds" if n < st else "MISS")) if st is not None else "-"))
    toks = 128 * reps  # A3
    for host, w, wo in (("bpftime", "tg:port-mmvq", "tg:port-mmvq-nowrite"), ("Neutrino", "tg:ours-mmvq", "tg:ours-mmvq-nowrite")):
        if w in res and wo in res and res[w]["ts"] and res[wo]["ts"]:
            dt = 1 / res[w]["ts"] - 1 / res[wo]["ts"]; rpt = res[w]["records"] / toks
            print("  layer share on %-8s: %.3f ms/token over %.0f records/token = %.2f ns per record" % (host, dt * 1e3, rpt, dt / rpt * 1e9))
