import sys
R = 'runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp'
I = 'runtime/src/bpftime_shm_internal.cpp'
M = {
 'lookup-no-zero-fill': [(R, '\tstd::memset(out, 0, value_size);\n', '')],
 'lookup-key-off-by-one': [(R, 'k - STATUS_KEY_BASE >= NUM_STATUS_WORDS', 'k - STATUS_KEY_BASE > NUM_STATUS_WORDS')],
 'state-no-probe': [(R, '\tif (pid == 0 || st != ST_LIVE || pid_alive(pid))\n\t\treturn st;', '\treturn st;')],
 'claim-no-gauge-reset': [(R, '\tstatus_store(SW_OPEN, 0);\n', '')],
 'claim-seed-off': [(R, '\t\t\t\t\t      __ATOMIC_ACQUIRE) +\n\t\t\t      1;', '\t\t\t\t\t      __ATOMIC_ACQUIRE);')],
 'release-no-owner-check': [(R, '''	if (pid == 0 || __atomic_load_n(word(PH_STATUS + SW_OWNER_PID),
					__ATOMIC_ACQUIRE) != pid)
		return false;
''', '')],
 'producer-claim-store': [(R, '''	if (pid == 0 ||
	    !__atomic_compare_exchange_n(word(PH_STATUS + SW_OWNER_PID),
					 &expected, pid, false,
					 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		return false;''', '''	(void)expected;
	if (pid == 0)
		return false;
	__atomic_store_n(word(PH_STATUS + SW_OWNER_PID), pid, __ATOMIC_RELEASE);''')],
 'entry-no-zero': [(R, '\tstd::memset(p + 8 + bytes, 0, s - bytes);\n', '')],
 'batch-ignores-late': [(R, 'const uint64_t key = h0 & ~QH_INDEX_MASK;', 'const uint64_t key = h0 & ~(QH_INDEX_MASK | QH_LATE);'), (R, '& ~QH_INDEX_MASK) ==', '& ~(QH_INDEX_MASK | QH_LATE)) ==')],
 'batch-wraps': [(R, '''		if (limit > qe - cons % qe)
			limit = qe - cons % qe; // no batch wraps the end
''', '')],
 'cons-released-at-end': [(R, '''		cons += n;
		__atomic_store_n(word(PH_CONS_POS), cons, __ATOMIC_RELEASE);''', '''		cons += n;'''), (R, '''	return (int64_t)handed;
}''', '''	__atomic_store_n(word(PH_CONS_POS), cons, __ATOMIC_RELEASE);
	return (int64_t)handed;
}''')],
 'consumed-not-added': [(R, '\t\tstatus_add(SW_CONSUMED, n);\n', '')],
 'max-records-ignored': [(R, '''		if (limit > max_records - handed)
			limit = max_records - handed;
''', ''), (R, 'while (cons < prod && handed < max_records) {', 'while (cons < prod) {')],
 'consumer-no-dead-takeover': [(R, 'if (cur != 0 && pid_alive(cur))', 'if (cur != 0)')],
 'consumer-ignores-holder': [(R, 'if (cur != 0 && pid_alive(cur))', 'if (false && cur != 0)')],
 'shim-hands-header': [(R, '''i * a->slot +
					      8,''', '''i * a->slot,''')],
 'old-symbol-not-dispatched': [(I, 'if (auto rs = map_handler.try_get_record_stream_map_impl(); rs) {', 'if (auto rs = map_handler.try_get_record_stream_map_impl(); false && rs) {')],
 'close-not-releasing': [(I, '\t(*rs)->release_consumer((uint64_t)getpid());\n', '')],
 'poll-not-registered': [(I, '\t\t\t__atomic_add_fetch(&w->waiters, 1, __ATOMIC_SEQ_CST);\n', ''), (I, '\t\t\t__atomic_sub_fetch(&w->waiters, 1, __ATOMIC_RELEASE);\n', '')],
 'poll-no-recheck': [(I, '\t\t\tif (!impl->has_entries())\n\t\t\t\tret = syscall', '\t\t\tret = syscall')],
 'geometry-env-ignored': [(R, '''	const uint64_t min_entries =
		env_u64("BPFTIME_GPU_REC_MIN_ENTRIES", DEFAULT_MIN_ENTRIES);''', '''	const uint64_t min_entries = DEFAULT_MIN_ENTRIES;''')],
}
name = sys.argv[1]
for f, o, n in M[name]:
    s = open(f).read()
    if s.count(o) != 1:
        print('pattern count', s.count(o), 'in', f, repr(o[:60]))
        sys.exit(1)
    open(f, 'w').write(s.replace(o, n))
