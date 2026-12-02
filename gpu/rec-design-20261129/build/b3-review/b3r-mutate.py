# apply one named mutation for the review round of B3; exit 1 if a pattern
# is not found exactly once
import sys
R = 'attach/nv_attach_impl/recstream/recstream_reader.cu'
W = 'attach/nv_attach_impl/recstream/recstream.cu'
M = {
 'done-reset-weak': [(R, '\t\tr.set(rs_done(A), 0); // a strong store (SPEC 5.2)\n', '\t\tst_weak(g + rs_offset(rs_done(A)), 0);\n')],
 'harvest-plain': [(R, '\t\t\tconst u64 old = exch_acq_rel(wa, W_CLOSED_WORD);\n\t\t\tclosed_cur += count_of(old);',
                       '\t\t\tconst u64 old = ld_relaxed(wa);\n\t\t\tst_relaxed(wa, W_CLOSED_WORD);\n\t\t\tclosed_cur += count_of(old);')],
 'copy-before-acquire': [
   (R, '\t\t\tconst u64 x = ld_acquire(slot); // the commit word\n',
       '\t\t\tfor (u64 k = 1; k <= s / 8; k++)\n\t\t\t\tst_weak(tag + 8 * k, ld_weak(slot + 8 * k));\n\t\t\tconst u64 x = ld_acquire(slot); // the commit word\n'),
   (R, '\t\t\t\tfor (u64 k = 1; k <= w; k++)\n\t\t\t\t\tst_weak(tag + 8 * k, ld_weak(slot + 8 * k));\n', '')],
 'row-c-no-rescan': [(R, '\t\tif (late_ok) {\n\t\t\tconst bool p0', '\t\tif (false && late_ok) {\n\t\t\tconst bool p0')],
 'row-c-same-buf': [(R, 'job_buf = p0 && p1 ? 1 - (job_buf & 1) :', 'job_buf = p0 && p1 ? (job_buf & 1) :')],
 'left-after-clamp': [(R, '\t\t\t\tleft = cap;\n', '')],
 'no-epoch-inc': [(R, 'const u64 epoch = r.get(RS_EPOCH) + 1;', 'const u64 epoch = r.get(RS_EPOCH);')],
 'no-ep-store': [(R, '\t\tr.set(rs_ep(O), epoch);\n', '')],
 'no-lap-inc': [(R, 'const u64 lap = r.get(rs_lap(O)) + 1;', 'const u64 lap = r.get(rs_lap(O));')],
 'no-stride': [(R, 'for (u64 base = 0; base < n; base += T) {', 'for (u64 base = 0; base < (n < T ? n : T); base += T) {')],
 'full-mask-ballot': [(R, '__nvvm_vote_ballot_sync(warp_mask, took != 0)', '__nvvm_vote_ballot_sync(0xffffffffu, took != 0)')],
 'reader-fp-off': [(R, 'bpftime_rec_reader_layout_fp = RECSTREAM_LAYOUT_FP;', 'bpftime_rec_reader_layout_fp = RECSTREAM_LAYOUT_FP + 1;')],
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
