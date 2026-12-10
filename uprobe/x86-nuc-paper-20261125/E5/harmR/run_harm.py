#!/usr/bin/env python3
"""E5-harm R runner (12-09; derived from e5/harm/run_harm.py): adds workloads R (runc ×NRUNC container starts,
nested cgroups, loopback-only netns) and G (cgo Go launcher, os/exec of /bin/echo); kernel truth filter uses the
level-1 ancestor cgroup so nested container cgroups count. Predictions: PREDICTIONS-R.md.

E5-harm runner: wrong records in real launchers (PREDICTIONS-harm.md). Derived from e5/real/run_e5real.py.

Differences from E5-real: three probes per item (libc write, execve, open64) against three tracepoints (sys_enter_write,
sys_enter_execve, sys_enter_openat), one loader per side (hrtool, several attach specs); workloads M (make -j4 of
libbpf, as E5-real), P (Python subprocess), J (OpenJDK ProcessBuilder from two named threads), B (bash loop, libc fork:
control); kernel view legs (BPFTIME_VIEW=1) start tern_viewd as run_e5.py does.

(E5-real's description follows; "write" now means the three probes.)

One item = (workload, leg, run). Each item runs as a child under the measurement lock
  flock -n -E 75 <lock> timeout --signal=TERM --kill-after=10 <budget> run_e5real.py --one ...
(retry every 60 s, at most 20 tries; lock held at most budget + 10 s <= 300 s), like run_e5.py.

Inside the child:
  1. a fresh cgroup v2 /sys/fs/cgroup/e5real_<pid>; its id (inode) filters the kernel programs;
  2. truth loader: src/e5rtool src/e5real_k.bpf.o truth (tracepoint sys_enter_write), plain (kernel);
  3. probe loader: Kc = e5rtool e5real_k.bpf.o probe_k on libc write (kernel uprobe, same cgroup filter);
     bpftime legs = e5rtool e5real_u.bpf.o probe_u on libc write under LD_PRELOAD=<build>/libbpftime-syscall-server.so
     (private shm name e5rshm_<pid>);
  4. the workload, started inside the cgroup (sh writes its pid to cgroup.procs, then execs), with
     LD_PRELOAD=<build>/libbpftime-agent.so on bpftime legs (children inherit it): N nginx + curl from outside the
     cgroup, M make -j4 of libbpf src, J java E5Threads;
  5. cgroup.kill, rmdir; SIGINT to both loaders (they dump); compare_harm.py; cleanup of our shm.
Rows (JSON lines, appended to --out): kind=item (status, metadata), then the comparer's summary/byproc rows.
"""
import argparse, datetime, hashlib, json, os, random, shutil, signal, subprocess, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
SRC = HERE / 'src'
R = Path('/home/y/src/bpftime-x86-runs/paper-20261124')
LOCK = R / '.measure.lock'
CFG = R / 'harness' / 'config-x86.json'
BUILDS = R / 'builds'
TOOL = str(SRC / 'hrtool')
KOBJ = str(SRC / 'harm_k.bpf.o')
UOBJ = str(SRC / 'harm_u.bpf.o')
W = HERE / 'w'
LIBC = '/usr/lib/x86_64-linux-gnu/libc.so.6'
NGINX = str(HERE / 'pkg' / 'root' / 'usr' / 'sbin' / 'nginx')
LIBBPF = Path('/home/y/src/bpftime-paper/official-4708f409/third_party/libbpf')
CERT = R / 'harness'
PORT = 14443
NREQ = 2000
LEG_ENV = {}
WORKLOADS = ('M', 'P', 'J', 'B', 'R', 'G')
NRUNC = 30
NSPAWN = 200
FUNCS = (('write', 'write'), ('exec', 'execve'), ('open', 'open64'))
VIEWD = '/home/y/src/bpftime-paper/dview-6b6b247e/tools/view/build/tern_viewd'
BPFFS = '/sys/fs/bpf'


class Budget(Exception):
    pass


def sh(cmd, timeout=15, **kw):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, errors='replace', timeout=timeout, **kw)
    except subprocess.TimeoutExpired as e:
        return subprocess.CompletedProcess(cmd, 124, e.stdout or '', e.stderr or '')


def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def build_dir(key):
    builds = json.load(open(CFG))['builds']
    if key not in builds:
        raise SystemExit(f'unknown build key {key}')
    return BUILDS / Path(builds[key]).name


def leg_parts(leg):
    name, *extra = leg.split('+')
    return name, dict(e.split('=', 1) for e in extra)


def shm_entries():
    return set(os.listdir('/dev/shm'))


def lock_is_held():
    return subprocess.run(['flock', '-n', '-E', '75', str(LOCK), 'true']).returncode == 75


def start_loader(env, args, log, deadline):
    f = open(log, 'w+')
    p = subprocess.Popen(['sudo', '-n', 'env', *env, TOOL, *args], stdout=f, stderr=subprocess.STDOUT,
                         start_new_session=True)
    end = min(time.time() + 30, deadline)
    while time.time() < end:
        f.seek(0)
        if any(l.strip() == 'attached' for l in f.read().splitlines()):
            return p, f
        if p.poll() is not None:
            break
        time.sleep(0.1)
    f.seek(0)
    text = f.read()[-600:]
    stop_loader(p, f, 2)
    raise RuntimeError(f'loader {args[1]} not ready: ' + text)


def stop_loader(p, f, wait):
    if p is None:
        return None, ''
    if p.poll() is None:
        sh(['sudo', '-n', 'kill', '-INT', '--', f'-{p.pid}'], timeout=5)
        try:
            p.wait(timeout=wait)
        except subprocess.TimeoutExpired:
            sh(['sudo', '-n', 'kill', '-9', '--', f'-{p.pid}'], timeout=5)
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
    f.seek(0)
    return p.returncode, f.read()


def cg_procs(cg):
    r = sh(['sudo', '-n', 'cat', f'{cg}/cgroup.procs'], timeout=5)
    return r.stdout.split() if r.returncode == 0 else []


def cg_destroy(cg):
    if sh(['sudo', '-n', 'test', '-d', cg], timeout=5).returncode != 0:
        return dict(existed=False)
    left = cg_procs(cg)
    sh(['sudo', '-n', 'sh', '-c', f'echo 1 > {cg}/cgroup.kill'], timeout=5)
    for _ in range(50):
        if not cg_procs(cg):
            break
        time.sleep(0.1)
    nested = sh(['sudo', '-n', 'find', cg, '-mindepth', '1', '-type', 'd'], timeout=5).stdout.split()
    for sub in sorted(nested, key=len, reverse=True):
        sh(['sudo', '-n', 'rmdir', sub], timeout=5)
    rr = sh(['sudo', '-n', 'rmdir', cg], timeout=5)
    return dict(existed=True, procs_at_kill=len(left), nested=len(nested), rmdir_rc=rr.returncode)


def in_cgroup(cg, env, cmd):
    """sudo'ed command list: a root sh joins the cgroup, then execs env ... cmd (so only cmd and its children carry
    the leg environment; the sh that writes cgroup.procs has no agent)."""
    return ['sudo', '-n', 'sh', '-c', f'echo $$ > {cg}/cgroup.procs && exec env "$@"', 'e5real-cg', *env, *cmd]


def nginx_conf(d):
    return f"""user nobody nogroup;
worker_processes 1;
master_process on;
daemon off;
pid {d}/nginx.pid;
error_log {d}/error.log notice;
events {{ worker_connections 256; }}
http {{
    access_log {d}/access.log;
    client_body_temp_path {d}/t-body;
    proxy_temp_path {d}/t-proxy;
    fastcgi_temp_path {d}/t-fcgi;
    uwsgi_temp_path {d}/t-uwsgi;
    scgi_temp_path {d}/t-scgi;
    server {{
        listen 127.0.0.1:{PORT} ssl;
        ssl_certificate {CERT}/test.cer;
        ssl_certificate_key {CERT}/test.key;
        location / {{ return 200 "e5\\n"; }}
    }}
}}
"""


def run_workload(w, d, cg, env, deadline, info):
    left = lambda: max(5, int(deadline - time.time()))
    if w == 'M':
        cmd = ['make', '-C', str(d / 'libbpf' / 'src'), '-j4', 'BUILD_STATIC_ONLY=1', f'OBJDIR={d}/obj']
    elif w == 'P':
        cmd = ['python3', str(W / 'spawn.py'), str(NSPAWN)]
    elif w == 'J':
        cmd = ['java', '-cp', str(W), 'Spawn', str(NSPAWN // 2)]
    elif w == 'R':
        cmd = ['sh', str(W / 'runc.sh'), str(NRUNC), str(d), cg]
    elif w == 'G':
        cmd = [str(W / 'gospawn'), str(NSPAWN)]
    else:
        cmd = ['bash', '-c', f'for i in $(seq {NSPAWN}); do true; /bin/true; x=$(echo a | tr a b); done']
    with open(d / 'workload.log', 'w') as log:
        try:
            r = subprocess.run(in_cgroup(cg, env, cmd), stdout=log, stderr=subprocess.STDOUT, timeout=left())
            info['rc'] = r.returncode
        except subprocess.TimeoutExpired:
            info['rc'] = 'timeout'
            info['hang'] = hang_snapshot(cg, d)
    for line in open(d / 'workload.log', errors='replace'):
        if line.startswith(('init_env_has_ld_preload=', 'init_env_names=', 'runc_starts=')):
            k, _, v = line.strip().partition('=')
            info[k] = v
    if w == 'R':
        lst = sh(['sudo', '-n', 'runc', '--root', str(d / 'runc-root'), 'list', '-q'], timeout=10)
        info['runc_left'] = lst.stdout.split()
        sh(['sudo', '-n', 'rm', '-rf', str(d / 'runc-root')] + [str(b) for b in d.glob('bundle-*')], timeout=30)
    return info['rc'] == 0 and not info.get('runc_left')


def hang_snapshot(cg, d):
    """On a workload timeout, before cgroup.kill: every task left in the cgroup with comm, state, wchan, kernel
    stack (written to hang.txt) and a gdb user-space backtrace of all threads if gdb is installed."""
    out, procs = [], cg_procs(cg)
    for pid in procs:
        for f in ('comm', 'status', 'wchan', 'stack', 'cmdline'):
            r = sh(['sudo', '-n', 'cat', f'/proc/{pid}/{f}'], timeout=5)
            out.append(f'=== {pid} {f}\n' + r.stdout.replace('\0', ' '))
        r = sh(['sudo', '-n', 'ls', f'/proc/{pid}/task'], timeout=5)
        for tid in r.stdout.split():
            rr = sh(['sudo', '-n', 'cat', f'/proc/{pid}/task/{tid}/stack'], timeout=5)
            out.append(f'--- task {tid} stack\n' + rr.stdout)
        if shutil.which('gdb'):
            rr = sh(['sudo', '-n', 'gdb', '-p', pid, '-batch', '-ex', 'thread apply all bt'], timeout=60)
            out.append(f'=== {pid} gdb\n' + rr.stdout[-20000:])
    (d / 'hang.txt').write_text('\n'.join(out))
    return dict(procs=procs, file='hang.txt')


def one(a):
    if os.environ.get('E5R_UNDER_LOCK') != '1' or not lock_is_held():
        print('refusing: --one must run under the measurement lock (started by run_harm.py)', file=sys.stderr)
        return 3
    t0 = time.time()
    deadline = t0 + a.budget - 25

    def on_term(signum, frame):
        raise Budget(f'signal {signum}')
    signal.signal(signal.SIGTERM, on_term)
    signal.signal(signal.SIGINT, on_term)
    w, leg, run = a.workload, a.one, a.run
    name, extra = leg_parts(leg)
    build = None if name == 'Kc' else build_dir(name)
    env_u = {**LEG_ENV.get(name, {}), **extra}
    d = Path(a.dir)
    pid = os.getpid()
    cg = f'/sys/fs/cgroup/e5harm_{pid}'
    shm_name = f'e5hshm_{pid}'
    view = env_u.get('BPFTIME_VIEW') == '1'
    view_pin = f'{BPFFS}/tern_view_e5h_{pid}'
    viewd_started = False
    shm_before = shm_entries()
    files = {'hrtool': TOOL, 'harm_k.bpf.o': KOBJ, 'harm_u.bpf.o': UOBJ, 'gospawn': str(W / 'gospawn'),
             'runc.sh': str(W / 'runc.sh'), 'config.tmpl.json': str(W / 'config.tmpl.json'),
             'rootfs/true': str(W / 'rootfs' / 'true')}
    if build:
        for so in ('libbpftime-agent.so', 'libbpftime-syscall-server.so'):
            files[so] = str(build / so)
    row = dict(kind='item', workload=w, leg=leg, run=run, build=str(build) if build else None, env=env_u,
               dir=str(d), cgroup=cg, shm_name=shm_name, sha256={k: sha256(v) for k, v in files.items()},
               kernel=os.uname().release,
               started=datetime.datetime.now().astimezone().isoformat(timespec='seconds'))
    tp = tf = pp = pf = None
    problems, rows, info = [], [], {}
    try:
        if w == 'M':
            sh(['rm', '-rf', str(d / 'libbpf'), str(d / 'obj')], timeout=30)
            (d / 'libbpf').mkdir()
            for sub in ('src', 'include'):
                if sh(['cp', '-a', str(LIBBPF / sub), str(d / 'libbpf' / sub)], timeout=30).returncode:
                    raise RuntimeError(f'copy libbpf {sub} failed')
        if sh(['sudo', '-n', 'mkdir', cg], timeout=5).returncode:
            raise RuntimeError(f'cannot create {cg}')
        cgid = sh(['sudo', '-n', 'stat', '-c', '%i', cg], timeout=5).stdout.strip()
        row['cgroup_id'] = cgid
        tp, tf = start_loader([], [KOBJ, str(d / 'truth.dump'), cgid, 'truth_write', 'truth_exec', 'truth_open'],
                              d / 'truth-tool.log', deadline)
        if view:
            r = sh(['sudo', '-n', VIEWD, 'start', '--pin-dir', view_pin, '--idfile', str(d / 'view.id')], timeout=15)
            viewd_started = True
            row['viewd_start'] = dict(rc=r.returncode, out=((r.stdout or '') + (r.stderr or ''))[-400:])
            if r.returncode != 0:
                raise RuntimeError('tern_viewd start failed: ' + row['viewd_start']['out'])
            row['viewd_status_pre'] = sh(['sudo', '-n', VIEWD, 'status', '--pin-dir', view_pin], timeout=8).stdout[-800:]
        wenv = []
        if build:
            common = [f'BPFTIME_GLOBAL_SHM_NAME={shm_name}', 'BPFTIME_LOG_OUTPUT=console',
                      *[f'{k}={v}' for k, v in env_u.items()]]
            pp, pf = start_loader([f'LD_PRELOAD={build}/libbpftime-syscall-server.so', 'BPFTIME_SHM_MEMORY_MB=256',
                                   *common], [UOBJ, str(d / 'probe.dump'), '0',
                                              *[f'probe_u_{k}:{LIBC}:{f}' for k, f in FUNCS]],
                                  d / 'probe-tool.log', deadline)
            # SPDLOG_LEVEL=off: the agent's own start-up log lines are write(2)s that exist only because of the
            # agent (seen in the smoke as ~13 unpaired truth records per process); the loader keeps its log.
            wenv = [f'LD_PRELOAD={build}/libbpftime-agent.so', *common, 'SPDLOG_LEVEL=off']
            if view:
                wenv += [f'BPFTIME_VIEW_PIN={view_pin}/view', f'BPFTIME_VIEW_ID_FILE={d}/view.id']
        else:
            pp, pf = start_loader([], [KOBJ, str(d / 'probe.dump'), cgid,
                                       *[f'probe_k_{k}:{LIBC}:{f}' for k, f in FUNCS]],
                                  d / 'probe-tool.log', deadline)
        tw = time.time()
        ok = run_workload(w, d, cg, wenv, deadline, info)
        info['seconds'] = round(time.time() - tw, 2)
        row['workload_info'] = info
        if not ok:
            problems.append(f'workload {w} not ok: {info}')
        row['cgroup_destroy'] = cg_destroy(cg)
        if view:
            row['viewd_status_post'] = sh(['sudo', '-n', VIEWD, 'status', '--pin-dir', view_pin], timeout=8).stdout[-800:]
        trc, ttext = stop_loader(tp, tf, 20)
        tp = None
        prc, ptext = stop_loader(pp, pf, 20)
        pp = None
        row['truth_tool'] = next((l for l in ttext.splitlines() if l.startswith('dumped')), None)
        row['probe_tool'] = next((l for l in ptext.splitlines() if l.startswith('dumped')), None)
        row['truth_rc'], row['probe_rc'] = trc, prc
        if trc != 0:
            problems.append(f'truth loader rc {trc}')
        if prc != 0:
            problems.append(f'probe loader rc {prc}')
        sh(['sudo', '-n', 'chown', '-R', f'{os.getuid()}:{os.getgid()}', str(d)], timeout=30)
        for side in ('truth', 'probe'):
            dump = d / f'{side}.dump'
            if not dump.exists() or dump.stat().st_mtime < t0:
                problems.append(f'{side} dump missing or stale')
        if not problems or all(not p.endswith('stale') for p in problems):
            if (d / 'truth.dump').exists() and (d / 'probe.dump').exists():
                c = sh([sys.executable, str(HERE / 'compare_harm.py'), '--truth', str(d / 'truth.dump'),
                        '--probe', str(d / 'probe.dump'), '--workload', w, '--leg', leg, '--run', str(run)],
                       timeout=120)
                if c.returncode != 0:
                    problems.append('compare failed: ' + c.stderr[-300:])
                else:
                    rows = [json.loads(l) for l in c.stdout.splitlines() if l.strip()]
                    s = rows[0]
                    for side in ('truth', 'probe'):
                        if s[f'{side}_stats']['fail']:
                            problems.append(f'{side} map inserts failed: {s[side + "_stats"]["fail"]}')
    except Exception as e:  # Budget (SIGTERM) included
        row['error'] = repr(e)
    finally:
        row.setdefault('cgroup_destroy', cg_destroy(cg))
        if viewd_started:
            r = sh(['sudo', '-n', VIEWD, 'stop', '--pin-dir', view_pin], timeout=8)
            row['viewd_stop'] = r.returncode
            if sh(['sudo', '-n', 'test', '-e', view_pin], timeout=5).returncode == 0:
                sh(['sudo', '-n', 'rm', '-rf', '--', view_pin], timeout=8)
            row['view_pin_left'] = sh(['sudo', '-n', 'test', '-e', view_pin], timeout=5).returncode == 0
        if tp:
            stop_loader(tp, tf, 2)
        if pp:
            stop_loader(pp, pf, 2)
        if build:
            sh(['sudo', '-n', 'env', f'BPFTIME_GLOBAL_SHM_NAME={shm_name}', str(build / 'bpftimetool'), 'remove'],
               timeout=10)
        new = sorted(shm_entries() - shm_before)
        for n in new:
            if n == shm_name:
                sh(['sudo', '-n', 'rm', '-f', f'/dev/shm/{n}'], timeout=5)
        row['leftover_shm'] = sorted(shm_entries() - shm_before)
        row['leftover_cgroup'] = sh(['test', '-d', cg], timeout=5).returncode == 0
        sh(['sudo', '-n', 'chown', '-R', f'{os.getuid()}:{os.getgid()}', str(d)], timeout=30)
        if w == 'M':
            sh(['rm', '-rf', str(d / 'libbpf'), str(d / 'obj')], timeout=30)
    row['problems'] = problems
    row['ok'] = (not row.get('error') and not problems and not row['leftover_shm'] and not row['leftover_cgroup']
                 and not row.get('view_pin_left'))
    row['seconds'] = round(time.time() - t0, 1)
    with open(d / 'rows.jsonl', 'w') as f:
        for r in [row] + rows:
            f.write(json.dumps(r) + '\n')
    return 0 if row['ok'] else 1


def run_locked(a, w, leg, run, outdir):
    d = outdir / f"{w}-{leg.replace('+', '_').replace('=', '-')}-r{run}"
    if d.exists():
        sh(['sudo', '-n', 'rm', '-rf', '--', str(d)], timeout=60)
    d.mkdir(parents=True)
    os.chmod(d, 0o777)
    child = [sys.executable, str(HERE / 'run_harm.py'), '--one', leg, '--workload', w, '--run', str(run),
             '--dir', str(d), '--budget', str(a.budget)]
    env = {**os.environ, 'E5R_UNDER_LOCK': '1'}
    rc = None
    for attempt in range(1, a.lock_tries + 1):
        rc = subprocess.run(['flock', '-n', '-E', '75', str(LOCK), 'timeout', '--signal=TERM', '--kill-after=10',
                             str(a.budget), *child], env=env).returncode
        if rc != 75:
            break
        print(f'run_harm: lock held (try {attempt}), waiting 60 s', file=sys.stderr, flush=True)
        time.sleep(60)
    rf = d / 'rows.jsonl'
    rows = [json.loads(l) for l in open(rf) if l.strip()] if rc != 75 and rf.exists() else []
    if not rows:
        rows = [dict(kind='item', workload=w, leg=leg, run=run, dir=str(d), ok=False,
                     error='lock not acquired' if rc == 75 else f'child exited {rc} without rows')]
    rows[0]['child_rc'] = rc
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--legs', default='Kc,Ol,Dallpc,Dallpc+BPFTIME_CAREFUL=1,Dviewpc+BPFTIME_CAREFUL=1+BPFTIME_VIEW=1,'
                    'Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1,Dallpc+BPFTIME_DIAG_EXACT=1')
    ap.add_argument('--workloads', default='R,G')
    ap.add_argument('--runs', type=int, default=3)
    ap.add_argument('--budget', type=int, default=280)
    ap.add_argument('--lock-tries', type=int, default=20)
    ap.add_argument('--seed', type=int, default=20261208)
    ap.add_argument('--outdir')
    ap.add_argument('--out')
    ap.add_argument('--one', help=argparse.SUPPRESS)
    ap.add_argument('--workload', help=argparse.SUPPRESS)
    ap.add_argument('--run', type=int, default=0, help=argparse.SUPPRESS)
    ap.add_argument('--dir', help=argparse.SUPPRESS)
    a = ap.parse_args()
    if a.budget > 290:
        raise SystemExit('--budget must be <= 290')
    if a.one:
        sys.exit(one(a))
    if not a.out:
        raise SystemExit('--out is required')
    legs, wls = a.legs.split(','), a.workloads.split(',')
    for w in wls:
        if w not in WORKLOADS:
            raise SystemExit(f'unknown workload {w}')
    for leg in legs:
        n, _ = leg_parts(leg)
        if n != 'Kc':
            build_dir(n)
    outdir = (Path(a.outdir) if a.outdir else HERE / 'runs' / time.strftime('%Y%m%d-%H%M%S')).resolve()
    outdir.mkdir(parents=True, exist_ok=True)
    rnd = random.Random(a.seed)
    for run in range(a.runs):
        for w in wls:
            order = legs[:]
            rnd.shuffle(order)
            for leg in order:
                rows = run_locked(a, w, leg, run, outdir)
                with open(a.out, 'a') as f:
                    for r in rows:
                        f.write(json.dumps(r) + '\n')
                r0 = rows[0]
                ks = {r['probe_kind']: [r['pairs'], r['truth'], r['unpaired_probe'], r['ambiguous'],
                                        r['records_with_id_mismatch'], r['mismatch']['comm']]
                      for r in rows if r.get('kind') == 'summary'}
                print(json.dumps(dict(w=w, leg=leg, run=run, ok=r0.get('ok'), err=r0.get('error'),
                                      problems=r0.get('problems'), kinds_pairs_truth_unp_amb_idwrong_commwrong=ks,
                                      secs=r0.get('seconds'))), flush=True)


if __name__ == '__main__':
    main()
