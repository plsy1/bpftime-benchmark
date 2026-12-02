# apply one named B3 mutation to the restored sources; exit 1 if a pattern
# is not found exactly once
import sys
R = 'attach/nv_attach_impl/recstream/recstream_reader.cu'
W = 'attach/nv_attach_impl/recstream/recstream.cu'
M = {
 'done-reset-removed': [(R, '\t\tr.set(rs_done(A), 0); // a strong store (SPEC 5.2)\n', '')],
 'open-not-updated': [(R, '\t\tr.set(RS_OPEN, O);\n', '')],
 'clamp-over-dropped': [(R, '\t\t\t\tover += c - cap;\n', '')],
 'harvest-dropped': [(R, '\t\t\tclosed_cur += count_of(old);\n', '\t\t\t(void)old;\n')],
 'take-no-clear': [(R, 'if (cas_relaxed(slot, x, 0) == x) {', 'if (true) {')],
 'ballot-count-1': [(R, 'const u64 nt = (u64)__builtin_popcount(mask);', 'const u64 nt = 1;')],
 'seal-uses-peek': [(R, 'make_word(0, lap, false, O));\n\t\tseal_a(old);', 'make_word(0, lap, false, O));\n\t\t(void)old;\n\t\tseal_a(peek);')],
 'rescan-b-removed': [(R, 'if (row == ROW_B && late_ok) {', 'if (false && row == ROW_B && late_ok) {')],
 'n-uncapped': [(R, 'const u64 na = cnt < cap ? cnt : cap;', 'const u64 na = cnt;')],
 'scan-acquire-relaxed': [(R, 'asm volatile("ld.acquire.gpu.global.b64 %0, [%1];"', 'asm volatile("ld.relaxed.gpu.global.b64 %0, [%1];"')],
 'w4-before-w3': [
   (W, '\tfor (u64 k = 0; k < words; k++)\n\t\tst_weak(slot + 8 + 8 * k, ld_generic(ptr + 8 * k));\n',
       '\tst_release(slot, make_commit(lap_of(o), words, i));\n\tfor (u64 k = 0; k < words; k++)\n\t\tst_weak(slot + 8 + 8 * k, ld_generic(ptr + 8 * k));\n'),
   (W, '\t// W4: the commit\n\tst_release(slot, make_commit(lap_of(o), words, i));\n', '')],
}
name = sys.argv[1]
for f, o, n in M[name]:
    s = open(f).read()
    if s.count(o) != 1:
        print('pattern count', s.count(o), 'in', f, repr(o[:60]))
        sys.exit(1)
    open(f, 'w').write(s.replace(o, n))
