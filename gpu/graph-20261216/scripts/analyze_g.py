# analyze_g.py OUTDIR... (RULES-graph.md; from analyze_nb.py): per pass, per item: t/s, overhead vs base, validity.
import glob, json, os, re, statistics, sys
W = "/home/jetson/src/bpftime-gpu-work"
SMS = 8  # Orin here: cuDeviceGetAttribute(MULTIPROCESSOR_COUNT) = 8
def bench(run):
    t = open(os.path.join(run, "client.log"), errors="replace").read()
    m = re.search(r'"samples_ts":\s*\[([^\]]*)\]', t)
    return [float(x) for x in m.group(1).split(",")] if m else None
for od in sys.argv[1:]:
    drv = open(os.path.join(od, "driver.log")).read()
    stamp = os.path.basename(od.rstrip("/"))
    label, st = stamp.split("-", 1)
    print("== pass %s (%s)" % (label, st))
    res = {}
    for m in re.finditer(r"===== ITEM (\S+) \((\S+)\) start", drv):
        item, name = m.group(1), m.group(2)
        run = os.path.join(W, "runs", name)
        meta = open(os.path.join(run, "meta.txt")).read() if os.path.exists(os.path.join(run, "meta.txt")) else ""
        rc = re.search(r"client_rc=(\S+)", meta)
        s = bench(run) if os.path.isdir(run) else None
        r = {"rc": rc.group(1) if rc else None, "samples": s, "ts": statistics.median(s) if s else None, "notes": []}
        if item.split(":")[1].startswith("neut-"):
            try:
                nj = json.load(open(os.path.join(run, "neut.json")))
                ds = [d for d in nj["dirs"] if d["files"] > 0]
                r["launches"] = sum(d["files"] for d in ds); r["records"] = sum(d["records"] for d in ds)
                r["by_grid"] = {k: v for d in ds for k, v in d["by_grid"].items()}
                bad = sum(d["bad_size"] + d["bad_records"] for d in ds); mx = max(d["max_smid"] for d in ds)
                r["check"] = "files %d, records %d, checked %d, bad %d, max smid %d" % (
                    r["launches"], r["records"], sum(d["checked_records"] for d in ds), bad, mx)
                if bad or mx >= SMS: r["notes"].append("INVALID neutrino records")
            except Exception as e:
                r["notes"].append("no neut.json: %s" % e)
        if item.split(":")[1].startswith("port-"):
            try:
                rj = json.load(open(os.path.join(run, "rec.json")))
                stt = rj["status"]; drops = sum(v for k, v in stt.items() if k.startswith("DROP") or k.startswith("LOST"))
                r["records"] = rj["records"]; r["drops"] = drops
                r["check"] = "records %d, attempts %d, drops %d, faults %d" % (rj["records"], stt["ATTEMPTS"], drops, stt["FAULTS"])
                if drops or stt["FAULTS"] or rj["records"] != stt["ATTEMPTS"]: r["notes"].append("INVALID port drops/faults")
            except Exception as e:
                r["notes"].append("no rec.json: %s" % e)
        if r["rc"] != "0" or not s: r["notes"].append("INVALID run (rc %s, samples %s)" % (r["rc"], len(s) if s else 0))
        res[item] = r
    for wl in ("pp", "tg"):
      for g in ("", "+g"):
        b = res.get(wl + ":base" + g); a = res.get(wl + ":base-aa" + g)
        if not b or not b["ts"]: continue
        resol = abs(b["ts"] - a["ts"]) / b["ts"] * 100 if a and a["ts"] else None
        print("  %s%s base %.2f t/s (%.1f us/token), base-aa %s, resolution %s" % (wl, g, b["ts"], 1e6 / b["ts"], "%.2f" % a["ts"] if a and a["ts"] else "-", "%.3f%%" % resol if resol is not None else "-"))
        for item in sorted(k for k in res if k.startswith(wl + ":") and k.endswith(g) and (g or not k.endswith("+g")) and k.split(":")[1] not in ("base" + g, "base-aa" + g)):
            r = res[item]
            ov = (1 - r["ts"] / b["ts"]) * 100 if r["ts"] else None
            add = (1e6 / r["ts"] - 1e6 / b["ts"]) if r["ts"] else None
            print("    %-18s %8s t/s  added %8s us/token  overhead %8s  %s %s" % (item, "%.2f" % r["ts"] if r["ts"] else "-", "%.1f" % add if add is not None else "-", "%.2f%%" % ov if ov is not None else "-", r.get("check", ""), " ".join(r["notes"])))
            if "by_grid" in r: print("      grids %s" % r["by_grid"])
    print("  json %s" % json.dumps({k: {kk: v[kk] for kk in v if kk != "samples"} for k, v in res.items()}))
