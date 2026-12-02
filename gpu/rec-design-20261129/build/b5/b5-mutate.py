import sys
A = 'runtime/src/bpf_map/gpu/nv_gpu_record_stream_agent.cpp'
M = {
 'late-flag-never': [(A, 'make_entry_header(ep, kind == JOB_RESCAN,', 'make_entry_header(ep, false,')],
 'no-late-ok': [(A, '	if (r.reserve > 0 && now >= r.next_rescan_ns)\n		f |= SW_LATE_OK;\n', '')],
 'grant-ignores-room': [(A, '	if (r.qe >= u + r.reserve + r.e)\n		f |= SW_GRANT;', '	(void)u;\n	f |= SW_GRANT;')],
 'reserve-ignores-takes': [(A, '		done_after[jb] += took;\n', '		(void)took;\n')],
 'full-without-over': [(A, 'm->status_add(SW_DROP_FULL, d_over + d_rows[CTR_FULL]);', 'm->status_add(SW_DROP_FULL, d_rows[CTR_FULL]);')],
 'entries-not-published': [(A, '	if (enq)\n		m->publish_entries(r.prod);\n', '')],
 'open-not-stored': [(A, '		m->status_store(SW_OPEN, H(r, SH_LEFT));\n', '')],
 'syncs-never-covered': [(A, '			m->status_store(SW_SYNCS_COVERED, r.syncs_before);\n', '')],
 'exit-without-row-x': [(A, '''	if (!launch(s, r, SW_FINAL | SW_LATE_OK) || !wait_pass(r, deadline_ns))
		return;
	consume(r, true, r.reserve);''', '')],
 'exit-delivery-not-set': [(A, '	r.map->status_store(SW_EXIT_DELIVERY, 1);\n', '')],
 'lost-not-counted': [(A, '	r.map->status_add(SW_LOST_PENDING_AT_EXIT, r.reserve);\n', '')],
 'claim-not-released': [(A, '''			if (r->has_buffers &&
			    !r->map->release_producer((uint64_t)getpid(),
						      r->last_epoch))''', '''			if (false)''')],
 'noring-into-producer-words': [(A, '		m->status_add(SW_DROP_NORING, d_rows[CTR_NORING]);\n		m->status_add(SW_NORING_SIZE, d_rows[CTR_SIZE]);', '		m->status_add(SW_DROP_NORING, d_rows[CTR_NORING]);\n		m->status_add(SW_DROP_SIZE, d_rows[CTR_SIZE]);')],
 'refusal-keeps-claim': [(A, '		if (claimed)\n			map->release_producer(pid, seed - 1);\n', '')],
 'seed-not-written': [(A, '			words.push_back({ rs_offset(RS_EPOCH), seed });\n			words.push_back({ rs_offset(rs_ep(0)), seed });\n', '')],
 'copied-not-counted': [(A, '	r.copied += took;\n', '')],
 'held-not-counted': [(A, '		m->status_add(SW_HELD_PASSES, row == ROW_H);\n', '')],
}
name = sys.argv[1]
for f, o, n in M[name]:
    s = open(f).read()
    if s.count(o) != 1:
        print('pattern count', s.count(o), 'in', f, repr(o[:60]))
        sys.exit(1)
    open(f, 'w').write(s.replace(o, n))
