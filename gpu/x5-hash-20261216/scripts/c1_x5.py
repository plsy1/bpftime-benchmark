#!/usr/bin/env python3
"""RULES-x5 C1: the mirror functions (hash_store.cpp) and the copy's block builders (model_deliver.cpp)
against X4's bpftime sources (git 0b1abe8fa), after the call-target renames."""
import re, subprocess, sys, difflib
repo = sys.argv[1]
def old(p): return subprocess.run(['git','-C',repo,'show','0b1abe8fa:'+p],capture_output=True,text=True,check=True).stdout
def functions(t):
    out = {}; lines = t.split('\n'); i = 0
    while i < len(lines):
        m = re.match(r'^[A-Za-z_][\w:<>,\s\*&]*?\b([\w:~]+)\(', lines[i])
        if m and not lines[i].startswith(('return','namespace','using','static_assert')) and not lines[i].rstrip().endswith(';'):
            j = i
            while j < len(lines) and lines[j] != '}': j += 1
            out[m.group(1).split('::')[-1]] = '\n'.join(lines[i:j+1]); i = j + 1
        else: i += 1
    return out
REN = [('nv_gpu_device_hash_map_impl::', 'mirror_view::'),
       ('call_hook(devhash_hook_point::', 'call_mirror_hook(mirror_hook::'),
       ('SPDLOG_ERROR(', 'GPU_MAPS_ERROR('), ('SPDLOG_INFO(', 'GPU_MAPS_INFO(')]
def norm(t):
    for a, b in REN: t = t.replace(a, b)
    return t
pairs = [('runtime/src/bpf_map/gpu/nv_gpu_device_hash_map.cpp', 'gpu_maps/store/hash_store.cpp',
          ['mirror_find','mirror_live_header','takeover_image','seed_mirror','reset_mirror','apply_delivery','mirror_live_rows','apply_rows','delivery_count_read_hook','finish_delivery']),
         ('runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp', 'gpu_maps/deliver/model_deliver.cpp', ['device_shards','block_of'])]
for o, n, names in pairs:
    fo, fn = functions(norm(old(o))), functions(open(repo+'/'+n).read())
    for name in names:
        d = list(difflib.unified_diff(fo[name].split('\n'), fn[name].split('\n'), lineterm='', n=0))
        print('%-26s %s' % (name, 'identical' if not d else 'DIFFERS'))
        for l in d[2:]: print('      ' + l)
