#!/usr/bin/env python3
"""RULES-x4 C1/C2: the delivery's functions in gpu_maps/deliver/model_deliver.cpp against X3's
runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp (git 28652443f), after the listed call-target renames;
and the two snapshot PTX strings byte for byte. usage: c1_x4.py REPO"""
import re, subprocess, sys, difflib
repo = sys.argv[1]
old = subprocess.run(['git', '-C', repo, 'show', '28652443f:runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp'], capture_output=True, text=True, check=True).stdout
new = open(repo + '/gpu_maps/deliver/model_deliver.cpp').read()
REN = [('attach::probed_launch_activity::agent_launch(', 'host_own_launch('),
       ('attach::probed_launch_activity::agent_sync_scope agent_call;', 'own_sync_scope agent_call;'),
       ('attach::launch_activity().app_sync_count()', 'host_app_sync_count()'),
       ('attach::launch_activity().notes_since_last_sync()', 'host_launches_since_last_sync()'),
       ('attach::launch_activity().set_sync_listener(on_app_sync);', 'gpu_maps_add_sync_listener(on_app_sync);'),
       ('atexit(final_delivery_at_exit);', 'host_at_exit(final_delivery_at_exit);'),
       ('SPDLOG_ERROR(', 'GPU_MAPS_ERROR('), ('SPDLOG_WARN(', 'GPU_MAPS_WARN('), ('SPDLOG_INFO(', 'GPU_MAPS_INFO('),
       ('nv_gpu_device_array_map_impl *map;', 'array_view *map;'), ('nv_gpu_device_hash_map_impl *map;', 'hash_target *map;')]
def norm(t):
    for a, b in REN: t = t.replace(a, b)
    return t
def functions(t):
    out = {}; lines = t.split('\n'); i = 0
    while i < len(lines):
        m = re.match(r'^[A-Za-z_][\w:<>,\s\*&]*?\b([\w:~]+)\(', lines[i])
        if m and not lines[i].startswith(('return', 'namespace', 'using', 'static_assert')) and not lines[i].rstrip().endswith(';'):
            j = i
            while j < len(lines) and lines[j] != '}': j += 1
            out[m.group(1).split('::')[-1]] = '\n'.join(lines[i:j + 1]); i = j + 1
        else: i += 1
    return out
fo, fn = functions(norm(old)), functions(new)
diffs = 0
for name, body in fo.items():
    if name not in fn: continue
    d = list(difflib.unified_diff(body.split('\n'), fn[name].split('\n'), lineterm='', n=0))
    if d:
        diffs += 1; print('%-36s DIFFERS:' % name)
        for l in d[2:]: print('      ' + l)
    else: print('%-36s identical' % name)
print('moved functions compared: %d, with differences: %d' % (sum(1 for n in fo if n in fn), diffs))
print('not moved (stay in bpftime):', sorted(n for n in fo if n not in fn))
for var in ('snapshot_ptx', 'hash_snapshot_ptx'):
    pat = r'const char \*' + var + r' = R"PTX\((.*?)\)PTX";'
    a = re.search(pat, old, re.S).group(1); b = re.search(pat, new, re.S).group(1)
    print('%s: %d bytes, %s' % (var, len(a), 'byte-identical' if a == b else 'DIFFERS'))
