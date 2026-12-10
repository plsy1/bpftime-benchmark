#!/usr/bin/env python3
"""E5-harm comparer (derived from e5/real/compare_e5real.py). Pairs probe records with truth records of the same kind
WITHOUT using any identity field: same arguments (write: fd, buf, count; execve: filename, argv, envp pointers; open:
filename pointer, flags), truth time in [t_probe - SLACK, t_probe + WINDOW], earliest unused truth record wins. A probe
record whose window holds unused candidates from >= 2 different truth threads counts as ambiguous (vfork children
share their parent's pointers, so exec records often are; the Kc leg measures mispairing). Wrong-ID records are also
counted among unambiguous pairs only, and by whether the probe's tgid is a process of the workload (expected: the
spawning parent).

Fields compared on pairs: tgid, tid, uid, gid, comm. Output (JSON lines):
  kind=summary  one per probe kind (write/exec/open): counts, pairs, unpaired, ambiguous, mismatches per field, records
                with any ID mismatch (tgid/tid/uid/gid) and with any mismatch, distinct truth processes among wrong pairs
  kind=byproc   per probe kind and truth comm: truth records, pairs, mismatches per field, one example per field
Usage: compare_harm.py --truth T.dump --probe P.dump --workload W --leg L --run N
"""
import argparse, bisect, collections, json, sys

WINDOW_NS = 20_000_000
SLACK_NS = 50_000
FIELDS = ('tgid', 'tid', 'uid', 'gid', 'comm')
IDS = ('tgid', 'tid', 'uid', 'gid')
KINDS = {0: 'write', 1: 'exec', 2: 'open'}


def load(path):
    recs = []
    with open(path) as f:
        head = f.readline().split()
        stats = dict(calls=int(head[3]), fail=int(head[5]))
        for line in f:
            p = line.split()
            if len(p) != 8:
                continue
            t, pt, ug, kind, a0, a1, a2 = (int(x) for x in p[:7])
            comm = bytes.fromhex(p[7]).split(b'\0', 1)[0].decode('latin-1')
            key = (a0, a1) if kind == 2 else (a0, a1, a2)
            recs.append(dict(t=t, tgid=pt >> 32, tid=pt & 0xffffffff, uid=ug & 0xffffffff, gid=ug >> 32,
                             kind=KINDS.get(kind, str(kind)), key=key, comm=comm))
    recs.sort(key=lambda r: r['t'])
    return recs, stats


def compare(truth, probe):
    idx = collections.defaultdict(list)
    for i, r in enumerate(truth):
        idx[r['key']].append((r['t'], i))
    times = {k: [t for t, _ in v] for k, v in idx.items()}
    used = [False] * len(truth)
    pairs, unpaired, ambiguous = [], 0, 0   # pairs: (truth, probe, ambiguous?)
    for pr in probe:
        lst = idx.get(pr['key'])
        if not lst:
            unpaired += 1
            continue
        ts = times[pr['key']]
        lo = bisect.bisect_left(ts, pr['t'] - SLACK_NS)
        hi = bisect.bisect_right(ts, pr['t'] + WINDOW_NS)
        cands = [lst[j][1] for j in range(lo, hi) if not used[lst[j][1]]]
        if not cands:
            unpaired += 1
            continue
        amb = len({truth[c]['tid'] for c in cands}) > 1
        ambiguous += amb
        c = cands[0]
        used[c] = True
        pairs.append((truth[c], pr, amb))
    return pairs, unpaired, ambiguous


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--truth', required=True)
    ap.add_argument('--probe', required=True)
    ap.add_argument('--workload', required=True)
    ap.add_argument('--leg', required=True)
    ap.add_argument('--run', type=int, required=True)
    a = ap.parse_args()
    truth_all, tst = load(a.truth)
    probe_all, pst = load(a.probe)
    base = dict(workload=a.workload, leg=a.leg, run=a.run)
    out = []
    for kind in KINDS.values():
        truth = [r for r in truth_all if r['kind'] == kind]
        probe = [r for r in probe_all if r['kind'] == kind]
        pairs, unpaired, ambiguous = compare(truth, probe)
        mism = collections.Counter()
        byproc = {}
        for tr in truth:
            b = byproc.setdefault(tr['comm'], dict(truth=0, pairs=0, mism=collections.Counter(), examples={}))
            b['truth'] += 1
        wrong_id_procs = set()
        n_id = n_any = n_id_unamb = n_id_real = 0
        truth_tgids = {r['tgid'] for r in truth_all}
        for tr, pr, amb in pairs:
            b = byproc[tr['comm']]
            b['pairs'] += 1
            bad = [f for f in FIELDS if tr[f] != pr[f]]
            for f in bad:
                mism[f] += 1
                b['mism'][f] += 1
                b['examples'].setdefault(f, [tr[f], pr[f]])
            if any(f in IDS for f in bad):
                n_id += 1
                n_id_unamb += not amb
                n_id_real += pr['tgid'] in truth_tgids
                wrong_id_procs.add(tr['tgid'])
            if bad:
                n_any += 1
        out.append(dict(kind='summary', probe_kind=kind, **base, truth=len(truth), probe=len(probe),
                        pairs=len(pairs), unpaired_probe=unpaired, ambiguous=ambiguous,
                        truth_unpaired=len(truth) - len(pairs), records_with_id_mismatch=n_id,
                        id_mismatch_unambiguous=n_id_unamb, id_mismatch_probe_tgid_is_workload_process=n_id_real,
                        records_with_any_mismatch=n_any, mismatch={f: mism[f] for f in FIELDS},
                        processes_truth=len({r['tgid'] for r in truth}),
                        processes_paired=len({tr['tgid'] for tr, _, _ in pairs}),
                        processes_with_wrong_id=len(wrong_id_procs),
                        truth_stats=tst, probe_stats=pst))
        for comm, b in sorted(byproc.items(), key=lambda kv: -kv[1]['truth']):
            out.append(dict(kind='byproc', probe_kind=kind, **base, comm=comm, truth=b['truth'], pairs=b['pairs'],
                            mismatch={f: b['mism'][f] for f in FIELDS}, examples=b['examples']))
    for r in out:
        print(json.dumps(r))


if __name__ == '__main__':
    sys.exit(main())
