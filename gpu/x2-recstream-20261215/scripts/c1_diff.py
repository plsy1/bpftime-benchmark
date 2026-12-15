#!/usr/bin/env python3
"""RULES-x2 C1: the moved bodies differ from X1's only in their call targets.
Old = X1 (git 88edf5788) agent and map sources; new = gpu_maps/deliver and gpu_maps/store.
The old text is normalized by the listed call-target renames; then each old function body is
looked up in the new file and diffed. usage: c1_diff.py REPO"""
import re, subprocess, sys, difflib
repo = sys.argv[1]
def old(path):
    return subprocess.run(['git', '-C', repo, 'show', '88edf5788:' + path], capture_output=True,
                          text=True, check=True).stdout
def new(path):
    return open(repo + '/' + path).read()
REN = [('attach::launch_activity().app_sync_count()', 'host_app_sync_count()'),
       ('attach::launch_activity()\n\t\t\t\t\t\t.app_sync_count()', 'host_app_sync_count()'),
       ('attach::probed_launch_activity::agent_launch(', 'host_own_launch('),
       ('attach::probed_launch_activity::agent_sync_scope a;', 'own_sync_scope a;'),
       ('shm_holder.global_shared_memory.notify_perf_event_consumers();', 'host_wake_consumers();'),
       ('attach::launch_activity().set_record_sync_listener(on_sync);', 'host_set_app_sync_listener(on_sync);'),
       ('atexit(exit_handler);', 'host_at_exit(exit_handler);'),
       ('SPDLOG_ERROR(', 'GPU_MAPS_ERROR('), ('SPDLOG_WARN(', 'GPU_MAPS_WARN('), ('SPDLOG_INFO(', 'GPU_MAPS_INFO('),
       ('nv_gpu_record_stream_map_impl::', 'area_view::'),
       ('nv_gpu_record_stream_map_impl *map = nullptr;', 'area_view *map = nullptr;'),
       ('bpftime_gpu_stream_batch', 'record_batch'), ('BPFTIME_GPU_STREAM_LATE', 'RECORD_BATCH_LATE')]
def norm(t):
    for a, b in REN:
        t = t.replace(a, b)
    return t
def functions(t):
    """name -> text of each top-level function definition (a line starting a definition, to its
    closing brace at column 0)."""
    out = {}
    lines = t.split('\n')
    i = 0
    while i < len(lines):
        m = re.match(r'^[A-Za-z_][\w:<>,\s\*&]*?\b([\w:~]+)\(', lines[i])
        if m and not lines[i].startswith(('return', 'namespace', 'using', 'static_assert')) and not lines[i].rstrip().endswith(';'):
            j = i
            while j < len(lines) and lines[j] != '}':
                j += 1
            out[m.group(1).split('::')[-1]] = '\n'.join(lines[i:j + 1])
            i = j + 1
        else:
            i += 1
    return out
pairs = [('runtime/src/bpf_map/gpu/nv_gpu_record_stream_agent.cpp', 'gpu_maps/deliver/recstream_deliver.cpp'),
         ('runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp', 'gpu_maps/store/recstream_store.cpp'),
         ('runtime/src/bpf_map/gpu/nv_gpu_record_stream_agent.hpp', 'gpu_maps/deliver/recstream_deliver.hpp')]
total = 0
for o, n in pairs:
    fo, fn = functions(norm(old(o))), functions(new(n))
    print('== %s -> %s' % (o, n))
    for name, body in fo.items():
        if name not in fn:
            print('  %-24s not moved (stays in bpftime or removed)' % name)
            continue
        d = list(difflib.unified_diff(body.split('\n'), fn[name].split('\n'), lineterm='', n=0))
        if d:
            total += 1
            print('  %-24s DIFFERS:' % name)
            for l in d[2:]:
                print('      ' + l)
        else:
            print('  %-24s identical' % name)
print('functions with differences: %d' % total)
