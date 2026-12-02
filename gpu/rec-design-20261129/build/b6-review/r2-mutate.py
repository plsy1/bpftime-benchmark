import sys
A = 'runtime/src/bpf_map/gpu/nv_gpu_record_stream_agent.cpp'
P = 'runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp'
M = {
 'fail-writes-owner-words': [(A, '''	if (r.has_buffers) {
		r.map->status_store(SW_READER_STATE, why);
		r.map->publish_status();
	}''', '''	{
		r.map->status_store(SW_READER_STATE, why);
		r.map->publish_status();
	}''')],
 'counters-only-publishes': [(A, '''	if (r.has_buffers)
		m->publish_status();''', '''	m->publish_status();''')],
 'launch-after-failure': [(A, '''	if (r.failed)
		return false; // no further pass (STAGE1 section 4)
''', ''), (A, '''						consume(*r, false, 0);
						if (r->failed)
							continue;''', '''						consume(*r, false, 0);''')],
 'sync-trigger-until-covered': [(A, '	if (syncs > r.syncs_before)\n', '	if (syncs != r.covered_syncs)\n')],
 'left-always-changed': [(A, 'changed |= d_res || d_over || d_closed || left != r.last_left;', 'changed |= d_res || d_over || d_closed || left != 0;')],
 'record-timer-without-room': [(A, '''	const bool room =
		r.has_buffers && grants(r.qe, used(r), r.reserve, r.e);''', '''	const bool room = r.has_buffers;''')],
 'claim-before-checks': [(A, '''		CUcontext cur = nullptr;
		if (cuCtxGetCurrent(&cur) != CUDA_SUCCESS || cur == nullptr)''', '''		claimed = map->claim_producer(pid, &seed);
		CUcontext cur = nullptr;
		if (cuCtxGetCurrent(&cur) != CUDA_SUCCESS || cur == nullptr)'''), (A, '''		claimed = map->claim_producer(pid, &seed);
		r->has_buffers = claimed;''', '''		r->has_buffers = claimed;''')],
 'other-ctx-unchecked': [(A, '''			if (s.ctx != nullptr && cur != s.ctx)
				return refuse("a context other than the delivery's");
''', '')],
 'consumers-unserialized': [(P, '	std::lock_guard<std::mutex> one_at_a_time(consumers);\n', '	(void)consumers;\n')],
 'cadence-by-time-since': [(A, '''	uint64_t due =
		r.last_pass_ns + (r.last_changed ? s.busy_ns : s.idle_ns);''', '''	uint64_t due = r.last_pass_ns +
		       (now_ns() - r.last_change_ns < s.busy_ns ? s.busy_ns :
								 s.idle_ns);''')],
 'noring-align-unrouted-swapped': [(A, '''		m->status_add(SW_NORING_ALIGN, d_rows[CTR_ALIGN]);
		m->status_add(SW_NORING_UNROUTED, d_rows[CTR_UNROUTED]);''', '''		m->status_add(SW_NORING_ALIGN, d_rows[CTR_UNROUTED]);
		m->status_add(SW_NORING_UNROUTED, d_rows[CTR_ALIGN]);''')],
}
name = sys.argv[1]
for f, o, n in M[name]:
    s = open(f).read()
    if s.count(o) != 1:
        print('pattern count', s.count(o), 'in', f, repr(o[:60]))
        sys.exit(1)
    open(f, 'w').write(s.replace(o, n))
