#!/usr/bin/env python3
"""Census detail (12-11): per distro, share of entries the kernel single-steps today vs with a +4 policy,
per key binary, and for functions that bcc/bpftrace tools commonly probe. usage: detail.py OUTDIR FSDIR"""
import glob, json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import census
from elftools.elf.elffile import ELFFile
OUT, FS = sys.argv[1], sys.argv[2]

def steps(t):
    f = t['funcs']; e = t.get('endbr', 0)
    plain_step = t.get('plain_stepped', 0) + t.get('plain_undecodable', 0)
    today = e + plain_step
    plus4 = (e - t.get('endbr_next_emul612', 0)) + plain_step
    return f, e, today, plus4

print('== distributions / images (all x86-64 ELF function symbols)')
print(f"{'set':28} {'files':>6} {'funcs':>9} {'endbr%':>7} {'stepped today%':>15} {'stepped with +4%':>17}")
for p in sorted(glob.glob(OUT + '/*.json')):
    d = json.load(open(p)); f, e, today, plus4 = steps(d['total'])
    print(f"{d['label']:28} {d['files']:>6} {f:>9} {100*e/f:>7.1f} {100*today/f:>15.1f} {100*plus4/f:>17.1f}")

KEY = ['libc.so.6', 'libssl.so.3', 'libcrypto.so.3', 'libpython3', 'libjvm.so', 'libstdc++.so.6', 'libz.so', 'libpq.so', 'libsqlite3']
BINS = ['nginx', 'postgres', 'redis-server', 'haproxy', 'node', 'python3.13', 'bash', 'java']
print('\n== key binaries (per file): endbr% / stepped today% / stepped with +4%')
for p in sorted(glob.glob(OUT + '/*.json')):
    d = json.load(open(p))
    for r in d['per_file']:
        b = os.path.basename(r['path'])
        if any(b.startswith(k) for k in KEY) or b in BINS:
            f, e, today, plus4 = steps(r)
            if f >= 50:
                print(f"  {d['label']:24} {r['path'][:52]:52} funcs {f:>6}  endbr {100*e/f:5.1f}  today {100*today/f:5.1f}  +4 {100*plus4/f:5.1f}")

# functions commonly probed by bcc/bpftrace tools
TOOLFN = {'libc.so.6': ['malloc', 'free', 'calloc', 'realloc', 'posix_memalign', 'aligned_alloc', 'getaddrinfo', 'gethostbyname',
                        'gethostbyname2', 'pthread_mutex_lock', 'pthread_mutex_unlock', 'pthread_create', 'open', 'openat', 'read', 'write',
                        'connect', 'accept4', 'mmap', 'fork', 'execve', 'system'],
          'libssl.so.3': ['SSL_read', 'SSL_write', 'SSL_read_ex', 'SSL_write_ex', 'SSL_do_handshake'],
          'libcrypto.so.3': ['EVP_EncryptUpdate', 'EVP_DecryptUpdate'],
          'bash': ['readline']}
print('\n== functions probed by common tools (memleak, sslsniff, gethostlatency, bashreadline, deadlock...)')
for img in sorted(os.listdir(FS)):
    for dp, dn, fn in os.walk(os.path.join(FS, img)):
        for x in fn:
            if x not in TOOLFN or os.path.islink(os.path.join(dp, x)):
                continue
            path = os.path.join(dp, x)
            try:
                with open(path, 'rb') as f:
                    e = ELFFile(f); want = set(TOOLFN[x]); got = {}
                    for sec in ('.dynsym', '.symtab'):
                        s = e.get_section_by_name(sec)
                        if s is None: continue
                        for sym in s.iter_symbols():
                            if sym.name in want and sym['st_info']['type'] == 'STT_FUNC' and sym['st_shndx'] != 'SHN_UNDEF' and sym.name not in got:
                                c = census.read_at(e, f, sym['st_value'])
                                if c[:4] == census.ENDBR:
                                    k, mn = census.classify(c[4:]); got[sym.name] = 'endbr+' + (mn + ('*' if k.startswith('emul') else ''))
                                else:
                                    k, mn = census.classify(c); got[sym.name] = mn + ('*' if k.startswith('emul') else '')
                    print(f"  {img:22} {os.path.relpath(path, os.path.join(FS, img))[:40]:40} " + ' '.join(f"{n}={got[n]}" for n in TOOLFN[x] if n in got))
            except Exception as ex:
                pass
print('\n(* = emulated by the kernel; endbr+X* = +4 probe would be emulated)')
