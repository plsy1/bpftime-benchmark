#!/usr/bin/env python3
"""C1 fair-baseline session inside the VM (2026-12-07). Mirrors harness/run_paper.py's nginx legs:
B nginx alone; kernel legs: nginx, then the stage-4 counting loader with -p <worker>; bpftime legs: the loader under
LD_PRELOAD=libbpftime-syscall-server.so, then nginx under LD_PRELOAD=libbpftime-agent.so. The kernel legs set
/sys/module/uprobes/parameters/emulate_endbr (0 = stock single step, 1 = endbr64 emulated as a NOP) before attaching.
vCPUs: nginx 0-1, loader 2, wrk 3-6 (-t4 -c100). One CSV row per run.
Usage: guest_run.py <rounds> <secs> <out.csv> <leg,leg,...>"""
import os, re, signal, subprocess, sys, time

ROUNDS, SECS, OUT, LEGS = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3], sys.argv[4].split(',')
R = '/home/y/src/bpftime-x86-runs/paper-20261124'
NGINX = '/usr/sbin/nginx'   # the harness image's nginx 1.24 + OpenSSL (host Debian 13 OpenSSL makes bpftime double-count)
CONF = '/home/y/src/vmkernel/guest/nginx.conf'
LOADER = f'{R}/sslsniff/sslsniff-s4'
URL = 'https://127.0.0.1:4043/index.html'
EMU = '/sys/module/uprobes/parameters/emulate_endbr'
CS = {'BPFTIME_CAREFUL': '1', 'BPFTIME_SECCOMP_NOTIFY': '1'}
SPEC = {  # leg: (kind, build, env, emulate_endbr)
    'B': ('B', None, {}, 0),
    'Kb0': ('K', None, {'SSLSNIFF_PB_WAKEUP': '32'}, 0),
    'Kb1': ('K', None, {'SSLSNIFF_PB_WAKEUP': '32'}, 1),
    'K0': ('K', None, {}, 0),
    'K1': ('K', None, {}, 1),
    'Dall': ('U', 'dall', {}, 0),
    'Dallpc': ('U', 'dallpc', {}, 0),
    'DallpcCS': ('U', 'dallpc', CS, 0),
    'DallpcX': ('U', 'dallpc', {'BPFTIME_DIAG_EXACT': '1'}, 0),
    'Olpc': ('U', 'olatestpc', {}, 0),
    'DsigpcS': ('U', 'dsigpc', {'BPFTIME_PROBE_READ_SIGNAL': '1'}, 0),
    'DsigpcCSS': ('U', 'dsigpc', dict(CS, BPFTIME_PROBE_READ_SIGNAL='1'), 0),
}


def aff(cpus):
    """CPU affinity set in the child before exec (no taskset wrapper: an LD_PRELOAD would load bpftime into it)."""
    return {'preexec_fn': lambda: os.sched_setaffinity(0, cpus)}


def sh(*a, **kw):
    return subprocess.run(list(a), capture_output=True, text=True, **kw)


def cleanup():
    for name in ('nginx', 'sslsniff-s4', 'wrk', 'bpftime-notify-'):
        sh('pkill', '-9', name)
    time.sleep(0.3)
    for f in os.listdir('/dev/shm'):
        try:
            os.remove(f'/dev/shm/{f}')
        except OSError:
            pass
    sh('rm', '-rf', '/tmp/ng')
    for d in ('/tmp/ng', '/tmp/ng/body', '/tmp/ng/www'):
        os.makedirs(d, exist_ok=True)
    with open('/tmp/ng/www/index.html', 'w') as f:   # served from tmpfs, not the 9p root
        f.write('0123456789abcde\n')


def start_nginx(env):
    p = subprocess.Popen([NGINX, '-c', CONF, '-p', '/tmp/ng/'], env=env, **aff({0, 1}),
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    for _ in range(100):
        if sh('curl', '-k', '-s', '-o', '/dev/null', '-w', '%{http_code}', URL).stdout == '200':
            master = sh('pgrep', '-o', '-x', 'nginx').stdout.split()
            w = sh('pgrep', '-P', master[0], '-x', 'nginx').stdout.split() if master else []
            return p, int(w[0]) if w else None
        time.sleep(0.2)
    return p, None


def one(leg, rnd):
    kind, build, lenv, emu = SPEC[leg]
    cleanup()
    with open(EMU, 'w') as f:
        f.write('Y' if emu else 'N')
    base = dict(os.environ)
    sniff = None
    errf = open('/tmp/sniff-err.txt', 'w')
    if kind == 'B':
        nginx, worker = start_nginx(base)
    elif kind == 'K':
        nginx, worker = start_nginx(base)
        sniff = subprocess.Popen([LOADER, '-p', str(worker)], env=dict(base, **lenv), **aff({2}),
                                 stdout=subprocess.DEVNULL, stderr=errf, start_new_session=True)
        time.sleep(2)
    else:
        b = f'{R}/builds/{build}'
        sniff = subprocess.Popen([LOADER], **aff({2}),
                                 env=dict(base, LD_PRELOAD=f'{b}/libbpftime-syscall-server.so', **lenv),
                                 stdout=subprocess.DEVNULL, stderr=errf, start_new_session=True)
        time.sleep(2)
        nginx, worker = start_nginx(dict(base, LD_PRELOAD=f'{b}/libbpftime-agent.so', **lenv))
    rps = None
    if worker:
        out = sh('taskset', '-c', '3-6', 'wrk', '-t4', '-c100', f'-d{SECS}', URL).stdout
        m = re.search(r'Requests/sec:\s+([0-9.]+)', out)
        rps = float(m.group(1)) if m else None
    sh('pkill', '-QUIT', '-x', 'nginx')
    for _ in range(50):
        if nginx.poll() is not None:
            break
        time.sleep(0.1)
    if sniff:
        sniff.send_signal(signal.SIGINT)
        try:
            sniff.wait(10)
        except subprocess.TimeoutExpired:
            sniff.kill()
    errf.close()
    cnt = re.search(r'SSLSNIFF_CNT (\{.*\})', open('/tmp/sniff-err.txt').read())
    try:
        reqs = sum(1 for _ in open('/tmp/ng/access.log'))
    except OSError:
        reqs = None
    seccomp = ''
    return dict(round=rnd, leg=leg, rps=rps, requests=reqs, cnt=cnt.group(1) if cnt else '', worker=worker)


def main():
    with open(OUT, 'w') as f:
        f.write('round|leg|rps|requests|sslsniff_cnt\n')
    for r in range(ROUNDS):
        order = LEGS[r % len(LEGS):] + LEGS[:r % len(LEGS)]   # rotated per round
        for leg in order:
            row = one(leg, r)
            with open(OUT, 'a') as f:
                f.write(f"{row['round']}|{row['leg']}|{row['rps']}|{row['requests']}|{row['cnt']}\n")
            print(row, flush=True)


if __name__ == '__main__':
    main()
