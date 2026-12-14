# count_neut.py TRACEDIR (RULES-nb.md): Neutrino block_sched trace -> counts and record checks.
# Files: header 8 x int32 (gridDim xyz, blockDim xyz, sharedMem, numProbes), then per probe
# a section (u32 size, u32 warpDiv, u64 offset); records of 16 B {u64 start, u32 elapsed, u32 smid}.
import glob, json, os, struct, sys
td = sys.argv[1]
out = {"dirs": []}
for d in sorted(glob.glob(os.path.join(td, "*"))):
    files = sorted(glob.glob(os.path.join(d, "result", "*.bin")),
                   key=lambda p: float(os.path.basename(p)[:-4]))
    if not files:
        continue
    info = {"dir": os.path.basename(d), "files": len(files), "records": 0, "bad_size": 0,
            "by_grid": {}, "checked_files": 0, "checked_records": 0, "bad_records": 0,
            "max_smid": -1, "min_elapsed": None}
    sample = {0, len(files) // 2, len(files) - 1}
    for i, p in enumerate(files):
        with open(p, "rb") as f:
            h = struct.unpack("8i", f.read(32))
            secs = [struct.unpack("IIQ", f.read(16)) for _ in range(h[7])]
            grid = h[0] * h[1] * h[2]; block = h[3] * h[4] * h[5]
            size, wdiv, off = secs[0]
            n = grid * (block // wdiv) * (size // 16)
            key = "%dx%d" % (grid, block)
            info["by_grid"][key] = info["by_grid"].get(key, 0) + 1
            info["records"] += n
            if os.path.getsize(p) < off + n * 16:
                info["bad_size"] += 1
            if i in sample:
                f.seek(off)
                buf = f.read(n * 16)
                info["checked_files"] += 1
                for s, e, sm in struct.iter_unpack("QII", buf):
                    info["checked_records"] += 1
                    if s == 0 or e == 0:
                        info["bad_records"] += 1
                    info["max_smid"] = max(info["max_smid"], sm)
                    info["min_elapsed"] = e if info["min_elapsed"] is None else min(info["min_elapsed"], e)
    out["dirs"].append(info)
print(json.dumps(out))
