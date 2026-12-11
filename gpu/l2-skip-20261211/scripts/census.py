#!/usr/bin/env python3
"""L2 census (no runs): what the fatbins of the libraries FAISS loads hold. For each library's
.nv_fatbin section: the fatbins (magic 0xBA55ED50), their entries (kind 1 PTX, 2 ELF), whether an
entry's payload is compressed (entry flags & 0x2000; checked against the payload text), and
whether a probed kernel's name appears in the raw bytes of a PTX entry.
usage: census.py NAME... -- LIB..."""
import struct, sys
args = sys.argv[1:]
cut = args.index('--')
names = [n.encode() for n in args[:cut]]
libs = args[cut + 1:]

def section(path, want):
    b = open(path, 'rb').read()
    assert b[:4] == b'\x7fELF' and b[4] == 2
    shoff, = struct.unpack_from('<Q', b, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 0x3a)
    sh = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i * shentsize) for i in range(shnum)]
    stro = sh[shstrndx][4]
    for s in sh:
        nm = b[stro + s[0]: b.index(b'\0', stro + s[0])].decode()
        if nm == want:
            return b[s[4]: s[4] + s[5]]
    return None

for lib in libs:
    sec = section(lib, '.nv_fatbin')
    if sec is None:
        print('%s: no .nv_fatbin' % lib); continue
    off = 0; fatbins = 0; with_ptx = 0; ptx_entries = 0; ptx_compressed = 0; elf_entries = 0; elf_compressed = 0
    holders = {}; ptx_plain_visible = 0
    while off + 16 <= len(sec):
        magic, ver, hsz, size = struct.unpack_from('<IHHQ', sec, off)
        if magic != 0xBA55ED50:
            # padding between fatbins: advance to the next 8-byte aligned magic
            off += 8; continue
        fatbins += 1
        end = off + hsz + size
        e = off + hsz; has_ptx = False
        while e + 64 <= end:
            kind, _, ehsz, psize = struct.unpack_from('<HHIQ', sec, e)
            flags, = struct.unpack_from('<Q', sec, e + 40)
            payload = sec[e + ehsz: e + ehsz + psize]
            comp = bool(flags & 0x2000)
            if kind == 1:
                has_ptx = True; ptx_entries += 1; ptx_compressed += comp
                if b'.version' in payload[:4096]:
                    ptx_plain_visible += 1
                for n in names:
                    if n in payload:
                        holders.setdefault(n.decode()[:40], []).append((fatbins, 'PTX', comp))
            elif kind == 2:
                elf_entries += 1; elf_compressed += comp
                for n in names:
                    if n in payload:
                        holders.setdefault(n.decode()[:40], []).append((fatbins, 'ELF', comp))
            if ehsz == 0: break
            e += ehsz + psize
        with_ptx += has_ptx
        off = end
    print('%s: %d fatbins, %d with PTX; PTX entries %d (compressed flag %d, plain text visible %d); ELF entries %d (compressed %d)' % (
        lib.split('/')[-1], fatbins, with_ptx, ptx_entries, ptx_compressed, ptx_plain_visible, elf_entries, elf_compressed))
    for n, h in holders.items():
        print('   probed kernel %s... found in %d entries: %s' % (n, len(h), h[:6]))
