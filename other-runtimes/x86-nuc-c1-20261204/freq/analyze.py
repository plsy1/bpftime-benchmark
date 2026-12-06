#!/usr/bin/env python3
"""Frequency survey analysis: events per workload (own cgroup) and background by program.
Excluded: the harness (sudo of the wrapper: 34 setid_libc per workload cgroup; run-battery.sh, sudo, zsh outside) and
this measuring session's own processes (Claude Code: comm 2.1.335-*, hooks-*, ~/.claude/remote server)."""
import sys
from collections import Counter, defaultdict
D = sys.argv[1]
ids = {}
for l in open(f'{D}/workloads.txt'):
    p = l.split()
    if len(p) == 3 and p[1].isdigit(): ids[p[1]] = p[0]
SELF = ('2.1.335-', 'hooks-', 'server')
HARN = ('run-battery.sh', 'sudo', 'zsh')
DOCKER = ('dockerd', 'containerd', 'runc', 'docker', 'exe', 'memfd:runc')
w = defaultdict(Counter); bg = defaultdict(Counter)
for l in open(f'{D}/events.txt'):
    p = l.split()
    if len(p) < 6 or p[0] != 'EV': continue
    cls, cg, comm = p[1], p[2], p[5]
    if cg in ids:
        if comm == 'sudo' and cls in ('setid_libc', 'fork_libc'): continue
        w[ids[cg]][cls] += 1
    elif comm.startswith(SELF) or comm in HARN: continue
    elif comm.startswith(DOCKER): w['docker'][cls] += 1
    else: bg[comm][cls] += 1
CL = ['fork_libc', 'fork_nohandler', 'vm_child', 'vm_child_tls', 'vfork_sys', 'thread_libc', 'thread_raw',
      'rename_prctl', 'rename_proc', 'setid_libc', 'setid_raw']
print('| workload | ' + ' | '.join(CL) + ' |'); print('|---' * (len(CL) + 1) + '|')
for k in dict.fromkeys(list(ids.values()) + ['docker']):
    print(f'| {k} | ' + ' | '.join(str(w[k][c] or '') for c in CL) + ' |')
print('\nbackground (10 min idle; program: class counts)')
for comm, c in sorted(bg.items(), key=lambda kv: -sum(kv[1].values())):
    print(f'  {comm}: {dict(c)}')
