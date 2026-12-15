# read_out.py TOOL VAR TRACEDIR RUNDIR: one run's tool output as counts (RULES-x7 C1).
# Stock files: header 8 x int32 (grid xyz, block xyz, smem, numProbes), per probe (u32 size per
# thread, u32 warpDiv, u64 offset), then the per-thread buffers (size bytes each, buffer index =
# block x blockSize + thread). Port: gpumaps.json, sumk.txt, raw.bin (records back to back).
import glob, json, os, struct, sys, collections, hashlib
tool, var, td, rd = sys.argv[1:5]
out = {"tool": tool, "var": var}
if var == "stock":
    files = sorted(glob.glob(os.path.join(td, "*", "result", "*.bin")))
    out["files"] = len(files)
    tot = collections.Counter(); per_thread = collections.Counter(); at_cap = 0; addrs = collections.Counter(); bad = 0
    for p in files:
        with open(p, "rb") as f:
            h = struct.unpack("8i", f.read(32))
            secs = [struct.unpack("IIQ", f.read(16)) for _ in range(h[7])]
            size, wdiv, off = secs[0]
            threads = h[0] * h[1] * h[2] * h[3] * h[4] * h[5]
            f.seek(off); buf = f.read(threads * size)
        if len(buf) < threads * size: bad += 1
        if tool == "tensorop":
            for t, (v,) in enumerate(struct.iter_unpack("Q", buf)):
                tot["count"] += v; per_thread[t] += v
        elif tool == "gmem_bytes":
            for s, a in struct.iter_unpack("II", buf):
                tot["sync"] += s; tot["async"] += a
        elif tool == "program_progress":
            cap = size // 8
            for t in range(threads):
                vals = struct.unpack_from("%dQ" % cap, buf, t * size)
                n = sum(1 for v in vals if v)
                per_thread[t] += n; tot["samples"] += n
                if n == cap: at_cap += 1
        elif tool == "dmat":
            n = size // 16
            for t in range(threads):
                for c, a in struct.iter_unpack("QQ", buf[t * size:(t + 1) * size]):
                    if c == 0 and a == 0: continue  # unused slot of a dynamic buffer
                    tot["records"] += 1; per_thread[t] += 1; addrs[a] += 1
                    if a == 0: tot["addr0"] += 1
    out["totals"] = dict(tot); out["short_files"] = bad
    if per_thread:
        out["threads_nonzero"] = sum(1 for v in per_thread.values() if v)
        out["per_thread_digest"] = hashlib.sha256(json.dumps(sorted(per_thread.items())).encode()).hexdigest()[:16]
    if tool == "program_progress": out["thread_launches_at_cap"] = at_cap
    if addrs: out["addr_digest"] = hashlib.sha256(json.dumps(sorted(addrs.items())).encode()).hexdigest()[:16]; out["distinct_addrs"] = len(addrs)
else:
    g = {}
    try: g = json.load(open(os.path.join(rd, "gpumaps.json")))
    except Exception as e: out["gpumaps_err"] = str(e)
    out["gpumaps"] = {k: v for k, v in g.items() if v}
    if tool == "gmem_bytes":
        L = open(os.path.join(rd, "sumk.txt")).read().split("\n")
        out["totals"] = {"sync": int(L[0]), "async": int(L[1])}; out["sumk_status"] = L[2]
    elif tool == "tensorop":
        out["totals"] = {"count": g.get("pt_sum")}; out["threads_nonzero"] = g.get("pt_nonzero")
    else:
        S = 16 if tool == "program_progress" else 24
        per_thread = collections.Counter(); addrs = collections.Counter(); n = 0; a0 = 0
        with open(os.path.join(td, "raw.bin"), "rb") as f:
            while True:
                b = f.read(S * 65536)
                if not b: break
                for r in struct.iter_unpack("%dQ" % (S // 8), b):
                    n += 1; per_thread[r[-1]] += 1
                    if tool == "dmat":
                        addrs[r[1]] += 1
                        if r[1] == 0: a0 += 1
        key = "samples" if tool == "program_progress" else "records"
        out["totals"] = {key: n}
        if tool == "dmat": out["totals"]["addr0"] = a0
        out["threads_nonzero"] = sum(1 for v in per_thread.values() if v)
        out["per_thread_digest"] = "n/a (per thread summed over launches: compare by thread index)"
        out["per_thread_sum_digest"] = hashlib.sha256(json.dumps(sorted(per_thread.items())).encode()).hexdigest()[:16]
        if addrs: out["addr_digest"] = hashlib.sha256(json.dumps(sorted(addrs.items())).encode()).hexdigest()[:16]; out["distinct_addrs"] = len(addrs)
print(json.dumps(out))
