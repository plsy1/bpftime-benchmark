import sys
R = 'attach/nv_attach_impl/nv_thread_local_routing.cpp'
N = 'attach/nv_attach_impl/nv_attach_impl.cpp'
T = 'attach/nv_attach_impl/trampoline/default_trampoline.cu'
M = {
 'size-multiple-unchecked': [(R, '(uint64_t)size > s || size % 8 != 0)', '(uint64_t)size > s)')],
 'size-above-s-allowed': [(R, 'if (size <= 0 || (uint64_t)size > s || size % 8 != 0)', 'if (size <= 0 || size % 8 != 0)')],
 'record-offset-unchecked': [(R, '''	    !stack_slot(fbody, ptr, &sbase, &off) || sbase != "%SP" ||
	    off % 8 != 0)''', '''	    !stack_slot(fbody, ptr, &sbase, &off) || sbase != "%SP")''')],
 'depot-align-unchecked': [(R, 'if (!has_frame(fbody) || depot_align(fbody) < 8 ||', 'if (!has_frame(fbody) ||')],
 'local-address-taken': [(R, '!stack_slot(fbody, ptr, &sbase, &off) || sbase != "%SP" ||', '!stack_slot(fbody, ptr, &sbase, &off) ||')],
 'noring-ignored': [(R, '''	if (!info_has_buffers(d.packed))
		return count(CTR_NORING, "no buffers here (-ENOBUFS)");
''', '')],
 'refused-not-thrown': [(R, '''	if (d.base == 0)
		fail("bpf_perf_event_output on record stream map " +''', '''	if (d.base == 0)
		return "";
	if (false)
		fail("bpf_perf_event_output on record stream map " +''')],
 'nonconst-refused-not-thrown': [(R, '''		if (rr.any_refused)
			fail(''', '''		if (false)
			fail(''')],
 'plain-unchecked': [(R, 'if (!plain_call_block(block) || !constant_fd(fbody, block, &size, 4) ||', 'if (!constant_fd(fbody, block, &size, 4) ||')],
 'geom-words-of-s': [(R, 'imm64(make_geom(e, s / 8, (uint64_t)size / 8)),', 'imm64(make_geom(e, s / 8, s / 8)),')],
 'text-not-inserted': [(R, 'if (st.rec_emits + st.rec_counts > 0) {', 'if (false) {')],
 'helper25-not-routed': [(R, '''		if (id == 25) {
			const std::string r =''', '''		if (false) {
			const std::string r =''')],
 'size-from-param1': [(R, '!constant_fd(fbody, block, &size, 4) ||', '!constant_fd(fbody, block, &size, 1) ||')],
 'driver-without-recs': [(N, '''	auto out = route_thread_local_maps(ptx, kernels, descs, area, &st, sums,
					   hashes, recs);''', '''	auto out = route_thread_local_maps(ptx, kernels, descs, area, &st, sums,
					   hashes);''')],
 'driver-packed-zero': [(N, '			d.packed = m.max_thread_count;\n', '			d.packed = 0;\n')],
 'tramp-no-count': [(T, '''		if (map_info.extra_buffer != nullptr)
			atomicAdd(''', '''		if (false)
			atomicAdd(''')],
 'tramp-returns-1': [(T, '		return (uint64_t)bpftime_recstream::RET_EOPNOTSUPP;\n', '		return 1;\n')],
 'tramp-wrong-row': [(T, '''							       bpftime_recstream::
								       CTR_UNROUTED,''', '''							       bpftime_recstream::
								       CTR_FULL,''')],
}
name = sys.argv[1]
for f, o, n in M[name]:
    s = open(f).read()
    if s.count(o) != 1:
        print('pattern count', s.count(o), 'in', f, repr(o[:60]))
        sys.exit(1)
    open(f, 'w').write(s.replace(o, n))
