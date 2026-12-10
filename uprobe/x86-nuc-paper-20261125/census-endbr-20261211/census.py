#!/usr/bin/env python3
"""Static census of uprobe entry instructions (12-11).

For every defined STT_FUNC symbol in .dynsym (and .symtab when present) of every x86-64 ELF under ROOT,
read the first instruction and classify it the way the kernel's x86 uprobe code does:
  emulated  -> handled by branch_xol_ops / push_xol_ops (no single step)
  stepped   -> executed out of line with a single step (second exception)
Rules follow arch/x86/kernel/uprobes.c of Linux 6.12 (branch: jmp rel8/rel32, call rel32, jcc rel8/rel32,
0x90 with prefixes; push: 50-57, optionally with REX.B) and, for 'k72', mainline 7.2, which adds
insn_is_nop() (mov %r,%r native size, lea 0(%r),%r, nopl 0f 1f /0, jmp +0). endbr64 (f3 0f 1e fa) is
stepped in both. For entries that start with endbr64 we also classify the instruction at +4.
usage: census.py ROOT LABEL OUT.json
"""
import collections, json, os, stat, sys
from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection
import capstone
from capstone import x86

md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64); md.detail = True
ENDBR = b'\xf3\x0f\x1e\xfa'
REG64 = None

def classify(code):
    """return (kind, mnemonic): kind in emul612, emul72, stepped, undecodable"""
    try:
        ins = next(md.disasm(code, 0, 1))
    except StopIteration:
        return 'undecodable', '?'
    b = bytes(ins.bytes); mn = ins.mnemonic
    pre = [p for p in ins.prefix if p]
    rex = ins.rex
    op = [o for o in ins.opcode if o] or [0]
    # strip legacy prefixes and REX to find the opcode byte as the kernel sees it
    i = 0
    while i < len(b) and b[i] in (0xf0, 0xf2, 0xf3, 0x2e, 0x36, 0x3e, 0x26, 0x64, 0x65, 0x66, 0x67):
        i += 1
    if i < len(b) and 0x40 <= b[i] <= 0x4f:
        i += 1
    o1 = b[i] if i < len(b) else 0
    o2 = b[i + 1] if i + 1 < len(b) else 0
    has66 = 0x66 in b[:i]
    if b[:4] == ENDBR:
        return 'stepped', 'endbr64'
    # push reg (6.12 push_setup_xol_ops: 50-57, length <= 2, REX only 0x41)
    if 0x50 <= o1 <= 0x57 and ins.size <= 2 and (i == 0 or (i == 1 and b[0] == 0x41)):
        return 'emul612', mn
    # branches (branch_setup_xol_ops)
    if not has66:
        if o1 in (0xeb, 0xe9, 0xe8) or 0x70 <= o1 <= 0x7f:
            return 'emul612', mn
        if o1 == 0x0f and 0x80 <= o2 <= 0x8f:
            return 'emul612', mn
    if o1 == 0x90 and not (rex & 1 if rex else 0):
        return 'emul612', mn
    # 7.2 insn_is_nop additions
    if o1 == 0x0f and o2 == 0x1f and len(ins.operands) >= 1:
        if ins.modrm is not None and ((ins.modrm >> 3) & 7) == 0:
            return 'emul72', mn
    if mn == 'mov' and o1 == 0x89 and len(ins.operands) == 2 and all(o.type == x86.X86_OP_REG for o in ins.operands) \
            and ins.operands[0].reg == ins.operands[1].reg and ins.operands[0].size in (8,):
        return 'emul72', mn
    if mn == 'lea' and len(ins.operands) == 2:
        d, s = ins.operands
        if s.type == x86.X86_OP_MEM and s.mem.disp == 0 and s.mem.index == 0 and d.reg == s.mem.base and d.size == 8 and ins.modrm is not None and (ins.modrm >> 6) not in (0, 3):
            return 'emul72', mn
    if o1 in (0xeb, 0xe9) and ins.operands and ins.operands[0].type == x86.X86_OP_IMM and ins.operands[0].imm == ins.size:
        return 'emul72', mn
    return 'stepped', mn

def func_addrs(elf):
    seen = set()
    for name in ('.dynsym', '.symtab'):
        s = elf.get_section_by_name(name)
        if not isinstance(s, SymbolTableSection):
            continue
        for sym in s.iter_symbols():
            if sym['st_info']['type'] != 'STT_FUNC' or sym['st_shndx'] == 'SHN_UNDEF' or sym['st_value'] == 0:
                continue
            seen.add(sym['st_value'])
    return seen

def read_at(elf, f, vaddr, n=16):
    for seg in elf.iter_segments():
        if seg['p_type'] == 'PT_LOAD' and seg['p_vaddr'] <= vaddr < seg['p_vaddr'] + seg['p_filesz'] and seg['p_flags'] & 1:
            f.seek(seg['p_offset'] + vaddr - seg['p_vaddr']); return f.read(n)
    return None

def main(root, label, out):
    files = {}; per = []; tot = collections.Counter(); after = collections.Counter(); first = collections.Counter()
    subs = os.environ.get('SUBDIRS', '').split(',') if os.environ.get('SUBDIRS') else ['']
    walk = [w for sd in subs for w in os.walk(os.path.join(root, sd))]
    for dp, dn, fn in walk:
        for x in fn:
            p = os.path.join(dp, x)
            try:
                st = os.lstat(p)
            except OSError:
                continue
            if not stat.S_ISREG(st.st_mode) or st.st_size < 1024:
                continue
            key = (st.st_dev, st.st_ino)
            if key in files:
                continue
            try:
                with open(p, 'rb') as f:
                    if f.read(4) != b'\x7fELF':
                        continue
                    f.seek(0); elf = ElfFile = ELFFile(f)
                    if elf['e_machine'] != 'EM_X86_64':
                        continue
                    files[key] = p
                    c = collections.Counter()
                    for a in func_addrs(elf):
                        code = read_at(elf, f, a)
                        if not code or len(code) < 8:
                            continue
                        if code[:4] == ENDBR:
                            k, mn = classify(code[4:])
                            c['endbr'] += 1; c['endbr_next_' + k] += 1; after[mn] += 1
                        else:
                            k, mn = classify(code)
                            c['plain_' + k] += 1; first[mn] += 1
                        c['funcs'] += 1
            except Exception as e:
                continue
            if c['funcs']:
                per.append({'path': os.path.relpath(p, root), **c}); tot.update(c)
    json.dump({'label': label, 'root': root, 'files': len(per), 'total': tot, 'after_endbr_top': after.most_common(25),
               'first_plain_top': first.most_common(25), 'per_file': per}, open(out, 'w'), indent=1)
    f_ = tot['funcs']; e = tot['endbr']
    e612 = tot['endbr_next_emul612']; e72 = e612 + tot['endbr_next_emul72']
    print(f"{label}: files {len(per)}, functions {f_}, endbr64 first {e} ({100*e/max(f_,1):.1f}%), "
          f"+4 emulated 6.12 {e612} ({100*e612/max(e,1):.1f}% of endbr), 7.2 {e72} ({100*e72/max(e,1):.1f}%); "
          f"plain entries emulated 6.12 {tot['plain_emul612']} of {f_-e}")

if __name__ == '__main__':
    main(*sys.argv[1:4])
