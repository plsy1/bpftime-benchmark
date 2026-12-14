// The record stream's CPU side (1534, stage one; results
// gpu/rec-design-20261129, STAGE1.md sections 2, 5, 7, 8, build step B4):
// the map object in the shared segment (geometry from the declaration, the
// status words and their lookups, the producer and consumer claims, the
// queue), the batch poll and the old per-record symbol, and a consuming
// child process woken through the segment's futex. The producer here is the
// test, as the agent will be (step B5). No GPU.
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
#include <boost/interprocess/managed_shared_memory.hpp>
#include <bpf_map/gpu/nv_gpu_record_stream_map.hpp>
#include <bpf_map/gpu/nv_gpu_record_stream_agent.hpp>
#include <bpftime_shm.hpp>
#include <bpftime_shm_internal.hpp>
#include <handler/map_handler.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cuda.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace boost::interprocess;
using namespace bpftime;
using namespace bpftime_recstream;

namespace
{
using clk = std::chrono::steady_clock;

// An environment variable set for a scope (restored after).
struct scoped_env {
	std::string name, previous;
	bool had;
	scoped_env(const char *n, const char *v) : name(n)
	{
		const char *was = getenv(n);
		had = was != nullptr;
		previous = was ? was : "";
		if (v)
			setenv(n, v, 1);
		else
			unsetenv(n);
	}
	~scoped_env()
	{
		if (had)
			setenv(name.c_str(), previous.c_str(), 1);
		else
			unsetenv(name.c_str());
	}
};

// The global segment of this test, created as the syscall server does.
struct global_segment {
	std::string name;
	scoped_env env;
	explicit global_segment(const char *what)
		: name(std::string("bpftime-recstream-") + what + "-" +
		       std::to_string(getpid())),
		  env("BPFTIME_GLOBAL_SHM_NAME", nullptr)
	{
		bpftime_destroy_global_shm();
		setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
		bpftime_initialize_global_shm(
			shm_open_type::SHM_REMOVE_AND_CREATE);
	}
	~global_segment()
	{
		bpftime_destroy_global_shm();
		shared_memory_object::remove(name.c_str());
		bpftime_initialize_global_shm(shm_open_type::SHM_NO_CREATE);
	}
};

int create_stream(int fd, uint32_t value_size, uint32_t max_entries,
		  uint32_t key_size = 4)
{
	return bpftime_maps_create(
		fd, "stream",
		{ .type = (int)bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP,
		  .key_size = key_size,
		  .value_size = value_size,
		  .max_ents = max_entries });
}

nv_gpu_record_stream_map_impl *impl_of(int fd)
{
	auto &h = std::get<bpf_map_handler>(
		shm_holder.global_shared_memory.get_handler(fd));
	auto rs = h.try_get_record_stream_map_impl();
	REQUIRE(rs.has_value());
	return *rs;
}

// Status word w through the bpf() lookup path; value_size bytes. The
// per-thread lookup buffer is dirtied first: the zeros must be the
// lookup's.
std::vector<uint8_t> lookup_status(int fd, uint32_t w, uint32_t value_size)
{
	std::memset(percpu_userspace_buffer(value_size), 0xa5, value_size);
	const uint32_t key = STATUS_KEY_BASE + w;
	const void *p = bpftime_map_lookup_elem(fd, &key);
	REQUIRE(p != nullptr);
	REQUIRE(bpftime_map_value_size_from_syscall(fd) == value_size);
	std::vector<uint8_t> out(value_size);
	std::memcpy(out.data(), p, value_size);
	return out;
}
uint64_t word_of(const std::vector<uint8_t> &v)
{
	uint64_t x;
	std::memcpy(&x, v.data(), 8);
	return x;
}

pid_t dead_pid()
{
	const pid_t p = fork();
	if (p == 0)
		_exit(0);
	int st = 0;
	waitpid(p, &st, 0);
	return p;
}

// Record word j of the record at (epoch, index).
uint64_t rec_word(uint64_t epoch, uint64_t index, uint64_t j)
{
	return epoch * 0x9e3779b97f4a7c15ull + index * 0x632be59bd9b4e019ull +
	       j * 0x2545f4914f6cdd1dull + 1;
}

// The test as the producer: entries, then one publish and a wake-up.
struct producer {
	nv_gpu_record_stream_map_impl *rs;
	uint64_t pos = 0;
	explicit producer(nv_gpu_record_stream_map_impl *r) : rs(r)
	{
		pos = rs->producer_position();
	}
	// waits (bounded) for room, as the agent's room rule would hold
	bool put(uint64_t epoch, bool late, uint64_t words, uint64_t index)
	{
		const auto end = clk::now() + std::chrono::seconds(20);
		while (pos - rs->consumer_position() >= rs->queue_entries()) {
			if (clk::now() > end)
				return false;
			std::this_thread::yield();
		}
		uint64_t rec[MAX_RECORD_WORDS];
		for (uint64_t j = 0; j < words; j++)
			rec[j] = rec_word(epoch, index, j);
		rs->write_entry(pos, make_entry_header(epoch, late, words, index),
				rec, words);
		pos++;
		return true;
	}
	void publish()
	{
		rs->publish_entries(pos);
		shm_holder.global_shared_memory.notify_perf_event_consumers();
	}
};

struct seen_batch {
	uint64_t epoch;
	uint32_t first_idx, count, rec_bytes, flags;
	const void *data;
	uint64_t cons_at_call; // cons_pos while the callback ran
	std::vector<uint64_t> headers;
	std::vector<uint64_t> words; // every record's words, in order
};
struct collector {
	std::vector<seen_batch> batches;
	uint64_t slot = 0;
	nv_gpu_record_stream_map_impl *rs = nullptr;
	int stop_after = -1; // return 1 from this batch on
	static int cb(void *p, const bpftime_gpu_stream_batch *b)
	{
		auto *c = (collector *)p;
		seen_batch s{ b->epoch,	   b->first_idx, b->count,
			      b->rec_bytes, b->flags,	  b->data,
			      c->rs ? c->rs->consumer_position() : 0,
			      {},	   {} };
		for (uint32_t i = 0; i < b->count; i++) {
			const uint64_t *e = (const uint64_t *)((const uint8_t *)
								       b->data +
							       i * c->slot);
			s.headers.push_back(e[0]);
			for (uint32_t j = 0; j < b->rec_bytes / 8; j++)
				s.words.push_back(e[1 + j]);
		}
		c->batches.push_back(std::move(s));
		return c->stop_after >= 0 &&
		       (int)c->batches.size() > c->stop_after;
	}
};

// ------------------------------------------------- children
const char *CHILD_ENV = "BPFTIME_RECSTREAM_CPU_CHILD";

struct child_result {
	int status; // exit status; -1 killed at the deadline, -2 a signal
	std::string output;
};

pid_t start_child(const std::string &what, int out[2])
{
	REQUIRE(pipe(out) == 0);
	const pid_t pid = fork();
	REQUIRE(pid >= 0);
	if (pid == 0) {
		dup2(out[1], STDOUT_FILENO);
		close(out[0]);
		close(out[1]);
		setenv(CHILD_ENV, what.c_str(), 1);
		setenv("SPDLOG_LEVEL", "off", 1);
		execl("/proc/self/exe", "bpftime_runtime_tests",
		      "[.recstream-cpu-child]", "-o", "/dev/null", nullptr);
		_exit(127);
	}
	close(out[1]);
	return pid;
}

child_result finish_child(pid_t pid, int fd, std::chrono::seconds deadline)
{
	child_result r{ -1, "" };
	const auto end = clk::now() + deadline;
	char buf[4096];
	for (;;) {
		const auto left =
			std::chrono::duration_cast<std::chrono::milliseconds>(
				end - clk::now());
		if (left.count() <= 0)
			break;
		struct pollfd pfd = { fd, POLLIN, 0 };
		if (poll(&pfd, 1, (int)std::min<long>(left.count(), 1000)) > 0) {
			const ssize_t n = read(fd, buf, sizeof(buf));
			if (n <= 0)
				break;
			r.output.append(buf, (size_t)n);
		}
	}
	int st = 0;
	if (waitpid(pid, &st, WNOHANG) != pid) {
		const auto grace = clk::now() + std::chrono::milliseconds(200);
		while (waitpid(pid, &st, WNOHANG) != pid) {
			if (clk::now() > grace) {
				kill(pid, SIGKILL);
				waitpid(pid, &st, 0);
				close(fd);
				return r;
			}
			usleep(5000);
		}
	}
	close(fd);
	r.status = WIFEXITED(st) ? WEXITSTATUS(st) : -2;
	return r;
}

// The consuming child's stream: PASSES passes, pass p of epoch p + 1 with
// records_in(p) records of words_in(p) words, LATE when p % 7 == 3.
constexpr int PASSES = 200;
uint64_t records_in(int p)
{
	return 1 + (uint64_t)(p * 37) % 150;
}
uint64_t words_in(int p)
{
	return 1 + (uint64_t)p % 4;
}
bool late_in(int p)
{
	return p % 7 == 3;
}
uint64_t total_records()
{
	uint64_t n = 0;
	for (int p = 0; p < PASSES; p++)
		n += records_in(p);
	return n;
}
constexpr int STREAM_FD = 100;

// The child: opens the segment, polls until every record arrived (each
// poll waits up to 1 s for the producer's wake-up), checks each in order.
int consume_child()
{
	bpftime_initialize_global_shm(shm_open_type::SHM_OPEN_ONLY);
	struct state {
		int pass = 0;
		uint64_t index = 0, records = 0, slot = 0;
		uint64_t bad = 0;
	} st;
	st.slot = impl_of(STREAM_FD)->slot_bytes();
	const uint64_t total = total_records();
	auto cb = [](void *p, const bpftime_gpu_stream_batch *b) -> int {
		auto *s = (state *)p;
		for (uint32_t i = 0; i < b->count; i++) {
			if (s->pass >= PASSES) {
				s->bad++;
				return 1;
			}
			const uint64_t epoch = (uint64_t)s->pass + 1;
			const uint64_t w = words_in(s->pass);
			const bool late = late_in(s->pass);
			const uint64_t *e = (const uint64_t *)((const uint8_t *)
								       b->data +
							       i * s->slot);
			bool ok = b->epoch == epoch && b->rec_bytes == 8 * w &&
				  (b->flags != 0) == late &&
				  e[0] == make_entry_header(epoch, late, w,
							    s->index) &&
				  (i > 0 || b->first_idx == s->index);
			for (uint64_t j = 0; ok && j < w; j++)
				ok = e[1 + j] == rec_word(epoch, s->index, j);
			s->bad += !ok;
			s->records++;
			if (++s->index == records_in(s->pass)) {
				s->index = 0;
				s->pass++;
			}
		}
		return 0;
	};
	const auto end = clk::now() + std::chrono::seconds(30);
	int waits = 0;
	while (st.records < total && clk::now() < end) {
		const int n =
			bpftime_poll_gpu_stream(STREAM_FD, &st, cb, 0, 1000);
		if (n < 0) {
			printf("poll failed: errno %d\n", errno);
			return 2;
		}
		waits += n == 0;
	}
	printf("records %llu of %llu, bad %llu, empty polls %d\n",
	       (unsigned long long)st.records, (unsigned long long)total,
	       (unsigned long long)st.bad, waits);
	fflush(stdout);
	return st.records == total && st.bad == 0 ? 0 : 1;
}

// The child of "creation makes no CUDA call": nobody initialized the
// driver before or after the map was made.
int no_cuda_child()
{
	int count = 0;
	if (cuDeviceGetCount(&count) != CUDA_ERROR_NOT_INITIALIZED) {
		printf("the driver was initialized before\n");
		return 3;
	}
	global_segment seg("nocuda");
	if (create_stream(STREAM_FD, 16, 100) != STREAM_FD) {
		printf("no map\n");
		return 4;
	}
	const CUresult r = cuDeviceGetCount(&count);
	printf("cuDeviceGetCount after the map: %d\n", (int)r);
	return r == CUDA_ERROR_NOT_INITIALIZED ? 0 : 1;
}
} // namespace

TEST_CASE("Record stream GPU-free child", "[.recstream-cpu-child]")
{
	const char *what = getenv(CHILD_ENV);
	if (what == nullptr)
		return;
	const std::string w = what;
	int rc = 99;
	if (w == "consume")
		rc = consume_child();
	else if (w == "nocuda")
		rc = no_cuda_child();
	fflush(stdout);
	_exit(rc);
}

TEST_CASE("Record stream maps are made from the declaration alone",
	  "[gpu-recstream-cpu]")
{
	global_segment seg("create");
	SECTION("refusals")
	{
		struct {
			const char *what;
			uint32_t key, value, entries;
			int error;
		} cases[] = {
			{ "key of 8 bytes", 8, 16, 100, EINVAL },
			{ "value of 0 bytes", 4, 0, 100, EINVAL },
			{ "value not a multiple of 8", 4, 12, 100, EINVAL },
			{ "value above 1024", 4, 1032, 100, EINVAL },
			{ "no entries", 4, 16, 0, EINVAL },
			{ "entries at 2^24", 4, 16, 1u << 24, E2BIG },
			// 5 x 20,000 x 1,032 B = 103 MB above the 64 MB cap
			{ "the declaration above the byte cap", 4, 1024, 20000,
			  E2BIG },
		};
		for (auto &c : cases) {
			INFO(c.what);
			errno = 0;
			CHECK(create_stream(STREAM_FD, c.value, c.entries,
					    c.key) == -1);
			CHECK(errno == c.error);
		}
	}
	SECTION("a queue larger than the segment")
	{
		scoped_env cap("BPFTIME_GPU_REC_MAX_MB", "1024");
		errno = 0;
		// queue 2 x 70,000 x 1,032 B = 144 MB, segment 128 MB
		CHECK(create_stream(STREAM_FD, 1024, 70000) == -1);
		CHECK(errno == ENOMEM);
	}
	SECTION("the floor, a larger declaration, a lowered floor")
	{
		REQUIRE(create_stream(STREAM_FD, 16, 100) == STREAM_FD);
		auto *rs = impl_of(STREAM_FD);
		CHECK(rs->entries() == DEFAULT_MIN_ENTRIES);
		CHECK(rs->queue_entries() == 2 * DEFAULT_MIN_ENTRIES);
		CHECK(rs->slot_bytes() == 24);
		CHECK(word_of(lookup_status(STREAM_FD, SW_GEOMETRY, 16)) ==
		      geometry_word(DEFAULT_MIN_ENTRIES, 16));
		// the area: line aligned, headers then the queue
		CHECK((uintptr_t)rs->area_for_test() % 128 == 0);
		CHECK(rs->entry_at(0) ==
		      rs->area_for_test() + MAP_HEADER_BYTES +
			      PRODUCER_HEADER_BYTES);
		CHECK(rs->entry_at(rs->queue_entries()) == rs->entry_at(0));

		REQUIRE(create_stream(STREAM_FD + 1, 64, 40000) ==
			STREAM_FD + 1);
		CHECK(impl_of(STREAM_FD + 1)->entries() == 40000);

		scoped_env cap("BPFTIME_GPU_REC_MAX_MB", "1");
		REQUIRE(create_stream(STREAM_FD + 2, 16, 100) == STREAM_FD + 2);
		// 1 MiB / (5 x 24 B)
		CHECK(impl_of(STREAM_FD + 2)->entries() == (1u << 20) / 120);
		CHECK(word_of(lookup_status(STREAM_FD + 2, SW_GEOMETRY, 16)) ==
		      geometry_word((1u << 20) / 120, 16));
	}
}

TEST_CASE("Record stream maps are made without a CUDA call",
	  "[gpu-recstream-cpu]")
{
	int out[2];
	const pid_t pid = start_child("nocuda", out);
	const auto r = finish_child(pid, out[0], std::chrono::seconds(60));
	INFO(r.output);
	CHECK(r.status == 0);
}

TEST_CASE("Record stream status words through bpf() lookups",
	  "[gpu-recstream-cpu]")
{
	global_segment seg("status");
	REQUIRE(create_stream(STREAM_FD, 64, 100) == STREAM_FD);
	auto *rs = impl_of(STREAM_FD);
	for (uint32_t w = 0; w < NUM_STATUS_WORDS; w++)
		if (w != SW_STATE && w != SW_GEOMETRY)
			rs->status_store(w, 1000 + w);
	rs->publish_status();
	for (uint32_t w = 0; w < NUM_STATUS_WORDS; w++) {
		INFO("word " << w);
		const auto v = lookup_status(STREAM_FD, w, 64);
		if (w == SW_DELIVERIES)
			CHECK(word_of(v) == 1000 + w + 1);
		else if (w == SW_GEOMETRY)
			CHECK(word_of(v) == geometry_word(DEFAULT_MIN_ENTRIES, 64));
		else if (w == SW_STATE)
			CHECK(word_of(v) == ST_NONE);
		else
			CHECK(word_of(v) == 1000 + w);
		// the rest of the value is zeros
		CHECK(std::all_of(v.begin() + 8, v.end(),
				  [](uint8_t b) { return b == 0; }));
	}
	for (uint32_t key :
	     { 0u, 5u, STATUS_KEY_BASE - 1,
	       STATUS_KEY_BASE + (uint32_t)NUM_STATUS_WORDS, 0xffffffffu }) {
		INFO("key " << key);
		errno = 0;
		CHECK(bpftime_map_lookup_elem(STREAM_FD, &key) == nullptr);
		CHECK(errno == ENOENT);
	}
	const uint32_t key = STATUS_KEY_BASE + SW_ATTEMPTS;
	uint8_t value[64] = {};
	uint32_t next = 0;
	errno = 0;
	CHECK(bpftime_map_update_elem(STREAM_FD, &key, value, 0) == -1);
	CHECK(errno == EPERM);
	errno = 0;
	CHECK(bpftime_map_delete_elem(STREAM_FD, &key) == -1);
	CHECK(errno == EPERM);
	errno = 0;
	CHECK(bpftime_map_get_next_key(STREAM_FD, nullptr, &next) == -1);
	CHECK(errno == ENOTSUP);
	errno = 0;
	CHECK(bpftime_map_lookup_and_delete_elem(STREAM_FD, &key, value) ==
	      -1);
	CHECK(errno == 524); // ENOTSUPP, as the kernel for such types
}

TEST_CASE("Record stream producer claims and the state of a dead owner",
	  "[gpu-recstream-cpu]")
{
	global_segment seg("owner");
	REQUIRE(create_stream(STREAM_FD, 16, 100) == STREAM_FD);
	auto *rs = impl_of(STREAM_FD);
	auto state = [&] { return word_of(lookup_status(STREAM_FD, SW_STATE, 16)); };
	const uint64_t me = (uint64_t)getpid();
	CHECK(state() == ST_NONE);
	SECTION("a live owner, its clean exit, the next owner")
	{
		uint64_t seed = 0;
		REQUIRE(rs->claim_producer(me, &seed));
		CHECK(seed == 1);
		CHECK(state() == ST_LIVE);
		CHECK(word_of(lookup_status(STREAM_FD, SW_OWNER_PID, 16)) == me);
		// one owner at a time
		CHECK_FALSE(rs->claim_producer((uint64_t)getppid(), &seed));
		rs->status_add(SW_ATTEMPTS, 500);
		rs->status_store(SW_OPEN, 7);
		rs->status_store(SW_PENDING, 3);
		rs->status_store(SW_READER_STATE, RD_FAILED_QUERY);
		rs->status_store(SW_EXIT_DELIVERY, 1);
		// only the owner gives the claim back
		CHECK_FALSE(rs->release_producer((uint64_t)getppid(), 41));
		CHECK(state() == ST_LIVE);
		REQUIRE(rs->release_producer(me, 41));
		CHECK(state() == ST_EXITED);
		CHECK(word_of(lookup_status(STREAM_FD, SW_OWNER_PID, 16)) == 0);
		// the next owner: epoch after the last, cumulative words kept,
		// gauges and the reader's state new
		REQUIRE(rs->claim_producer(me, &seed));
		CHECK(seed == 42);
		CHECK(state() == ST_LIVE);
		CHECK(word_of(lookup_status(STREAM_FD, SW_ATTEMPTS, 16)) == 500);
		CHECK(word_of(lookup_status(STREAM_FD, SW_OPEN, 16)) == 0);
		CHECK(word_of(lookup_status(STREAM_FD, SW_PENDING, 16)) == 0);
		CHECK(word_of(lookup_status(STREAM_FD, SW_READER_STATE, 16)) ==
		      RD_RUNNING);
		CHECK(word_of(lookup_status(STREAM_FD, SW_EXIT_DELIVERY, 16)) ==
		      0);
	}
	SECTION("an owner that is gone")
	{
		const uint64_t gone = (uint64_t)dead_pid();
		REQUIRE(rs->claim_producer(gone, nullptr));
		// the lookup reports DIED and stores nothing
		CHECK(state() == ST_DIED);
		CHECK(rs->status_load(SW_STATE) == ST_LIVE);
		CHECK(word_of(lookup_status(STREAM_FD, SW_OWNER_PID, 16)) ==
		      gone);
		// no takeover of a dead owner in stage one
		CHECK_FALSE(rs->claim_producer(me, nullptr));
		CHECK(state() == ST_DIED);
	}
}

TEST_CASE("Record stream batch poll hands the queue over in batches",
	  "[gpu-recstream-cpu]")
{
	global_segment seg("batches");
	// E = 4, QE = 8: the queue wraps
	scoped_env floor("BPFTIME_GPU_REC_MIN_ENTRIES", "4");
	REQUIRE(create_stream(STREAM_FD, 32, 4) == STREAM_FD);
	auto *rs = impl_of(STREAM_FD);
	REQUIRE(rs->queue_entries() == 8);
	REQUIRE(rs->claim_producer((uint64_t)getpid(), nullptr));
	producer p(rs);
	collector c;
	c.slot = rs->slot_bytes();
	c.rs = rs;
	// nothing yet: 0 at once, and the claim taken
	CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0, 0) == 0);
	CHECK(rs->consumer_pid() == (uint64_t)getpid());
	SECTION("runs of one epoch, size and LATE flag")
	{
		for (uint64_t i = 0; i < 3; i++)
			REQUIRE(p.put(5, false, 2, i));
		for (uint64_t i = 3; i < 5; i++)
			REQUIRE(p.put(5, false, 3, i));
		REQUIRE(p.put(5, true, 3, 1));
		REQUIRE(p.put(6, true, 3, 0));
		p.publish();
		CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0,
					      0) == 7);
		REQUIRE(c.batches.size() == 4);
		const struct {
			uint64_t epoch;
			uint32_t first, count, bytes, flags;
		} want[] = { { 5, 0, 3, 16, 0 },
			     { 5, 3, 2, 24, 0 },
			     { 5, 1, 1, 24, BPFTIME_GPU_STREAM_LATE },
			     { 6, 0, 1, 24, BPFTIME_GPU_STREAM_LATE } };
		uint64_t pos = 0;
		for (size_t b = 0; b < 4; b++) {
			INFO("batch " << b);
			const auto &s = c.batches[b];
			CHECK(s.epoch == want[b].epoch);
			CHECK(s.first_idx == want[b].first);
			CHECK(s.count == want[b].count);
			CHECK(s.rec_bytes == want[b].bytes);
			CHECK(s.flags == want[b].flags);
			CHECK(s.data == rs->entry_at(pos));
			// the batches before it were released before its call
			CHECK(s.cons_at_call == pos);
			pos += s.count;
		}
		// the records and their header words
		CHECK(c.batches[1].headers[1] == make_entry_header(5, false, 3, 4));
		CHECK(c.batches[1].words[3] == rec_word(5, 4, 0));
		CHECK(c.batches[1].words[5] == rec_word(5, 4, 2));
		CHECK(rs->consumer_position() == 7);
		CHECK(word_of(lookup_status(STREAM_FD, SW_CONSUMED, 32)) == 7);
		// the queue is empty again
		CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0,
					      0) == 0);
	}
	SECTION("a batch never wraps the end; max_records; a callback that stops")
	{
		for (uint64_t i = 0; i < 6; i++)
			REQUIRE(p.put(1, false, 1, i));
		p.publish();
		CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0,
					      0) == 6);
		c.batches.clear();
		// positions 6..11: slots 6, 7, then 0..3
		for (uint64_t i = 0; i < 6; i++)
			REQUIRE(p.put(2, false, 1, i));
		p.publish();
		CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 3,
					      0) == 3);
		REQUIRE(c.batches.size() == 2);
		CHECK(c.batches[0].count == 2);
		CHECK(c.batches[0].data == rs->entry_at(6));
		CHECK(c.batches[1].count == 1);
		CHECK(c.batches[1].first_idx == 2);
		CHECK(c.batches[1].data == rs->entry_at(0));
		c.batches.clear();
		c.stop_after = 0;
		// 3 left in one batch: the callback's stop ends after it
		CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0,
					      0) == 3);
		CHECK(c.batches.size() == 1);
		CHECK(rs->consumer_position() == 12);
		CHECK(word_of(lookup_status(STREAM_FD, SW_CONSUMED, 32)) == 12);
	}
	SECTION("each entry's payload is zero beyond its record")
	{
		REQUIRE(p.put(3, false, 4, 0));
		p.publish();
		CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0,
					      0) == 1);
		// the same slot again 8 entries later, with a shorter record
		for (uint64_t i = 1; i < 8; i++)
			REQUIRE(p.put(3, false, 1, i));
		REQUIRE(p.put(4, false, 1, 0));
		p.publish();
		const uint64_t *e = (const uint64_t *)rs->entry_at(8);
		CHECK(e[1] == rec_word(4, 0, 0));
		CHECK(e[2] == 0);
		CHECK(e[3] == 0);
		CHECK(e[4] == 0);
	}
	SECTION("a timeout with nothing to read")
	{
		const auto t0 = clk::now();
		CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0,
					      50) == 0);
		CHECK(clk::now() - t0 >= std::chrono::milliseconds(45));
	}
	bpftime_close_gpu_stream(STREAM_FD);
}

TEST_CASE("Record stream consumer claims", "[gpu-recstream-cpu]")
{
	global_segment seg("consumer");
	REQUIRE(create_stream(STREAM_FD, 16, 100) == STREAM_FD);
	REQUIRE(create_stream(STREAM_FD + 1, 16, 100) == STREAM_FD + 1);
	auto *rs = impl_of(STREAM_FD);
	const uint64_t me = (uint64_t)getpid(), other = (uint64_t)getppid();
	collector c;
	c.slot = rs->slot_bytes();
	// one consumer at a time
	REQUIRE(rs->claim_consumer(other) == 0);
	errno = 0;
	CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0, 0) == -1);
	CHECK(errno == EBUSY);
	rs->release_consumer(me); // not the holder: no effect
	CHECK(rs->consumer_pid() == other);
	rs->release_consumer(other);
	// a holder that is gone is taken over
	REQUIRE(rs->claim_consumer((uint64_t)dead_pid()) == 0);
	CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0, 0) == 0);
	CHECK(rs->consumer_pid() == me);
	// another map's claim is its own
	CHECK(impl_of(STREAM_FD + 1)->consumer_pid() == 0);
	// closing gives it back
	CHECK(bpftime_close_gpu_stream(STREAM_FD) == 0);
	CHECK(rs->consumer_pid() == 0);
	// not a record stream
	REQUIRE(bpftime_maps_create(STREAM_FD + 2, "array",
				    { .type = (int)bpf_map_type::BPF_MAP_TYPE_ARRAY,
				      .key_size = 4,
				      .value_size = 8,
				      .max_ents = 4 }) == STREAM_FD + 2);
	errno = 0;
	CHECK(bpftime_poll_gpu_stream(STREAM_FD + 2, &c, collector::cb, 0, 0) ==
	      -1);
	CHECK(errno == EINVAL);
	errno = 0;
	CHECK(bpftime_close_gpu_stream(STREAM_FD + 2) == -1);
	CHECK(errno == EINVAL);
	errno = 0;
	CHECK(bpftime_poll_gpu_stream(999, &c, collector::cb, 0, 0) == -1);
	CHECK(errno == EINVAL);
}

TEST_CASE("Record stream old poll symbol hands records over one by one",
	  "[gpu-recstream-cpu]")
{
	global_segment seg("shim");
	REQUIRE(create_stream(STREAM_FD, 32, 100) == STREAM_FD);
	auto *rs = impl_of(STREAM_FD);
	REQUIRE(rs->claim_producer((uint64_t)getpid(), nullptr));
	producer p(rs);
	for (uint64_t i = 0; i < 5; i++)
		REQUIRE(p.put(9, i == 4, 1 + i % 3, i));
	p.publish();
	rs->status_add(SW_DROP_FULL, 12);
	rs->publish_status();
	struct rec {
		std::vector<uint64_t> words;
	};
	std::vector<rec> got;
	CHECK(bpftime_poll_gpu_ringbuf_map(
		      STREAM_FD, &got,
		      [](const void *r, uint64_t bytes, void *ctx) {
			      auto *g = (std::vector<rec> *)ctx;
			      rec x;
			      x.words.resize(bytes / 8);
			      std::memcpy(x.words.data(), r, bytes);
			      g->push_back(std::move(x));
		      }) == 5);
	REQUIRE(got.size() == 5);
	for (uint64_t i = 0; i < 5; i++) {
		INFO("record " << i);
		REQUIRE(got[i].words.size() == 1 + i % 3);
		for (uint64_t j = 0; j < got[i].words.size(); j++)
			CHECK(got[i].words[j] == rec_word(9, i, j));
	}
	CHECK(rs->consumer_pid() == (uint64_t)getpid());
	CHECK(word_of(lookup_status(STREAM_FD, SW_CONSUMED, 32)) == 5);
	CHECK(rs->drops_and_losses() == 12);
	CHECK(bpftime_poll_gpu_ringbuf_map(
		      STREAM_FD, nullptr,
		      [](const void *, uint64_t, void *) {}) == 0);
}

TEST_CASE("Record stream records reach a consuming child process",
	  "[gpu-recstream-cpu]")
{
	global_segment seg("child");
	// E = 64, QE = 128: the stream wraps the queue about 85 times
	scoped_env floor("BPFTIME_GPU_REC_MIN_ENTRIES", "64");
	REQUIRE(create_stream(STREAM_FD, 32, 16) == STREAM_FD);
	auto *rs = impl_of(STREAM_FD);
	REQUIRE(rs->queue_entries() == 128);
	REQUIRE(rs->claim_producer((uint64_t)getpid(), nullptr));
	int out[2];
	const auto t0 = clk::now();
	const pid_t child = start_child("consume", out);
	// the child takes the claim with its first poll
	const auto end = clk::now() + std::chrono::seconds(20);
	while (rs->consumer_pid() != (uint64_t)child && clk::now() < end)
		usleep(1000);
	REQUIRE(rs->consumer_pid() == (uint64_t)child);
	// a second consumer meanwhile
	collector c;
	c.slot = rs->slot_bytes();
	errno = 0;
	CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0, 0) == -1);
	CHECK(errno == EBUSY);
	producer p(rs);
	bool room = true;
	for (int pass = 0; pass < PASSES && room; pass++) {
		for (uint64_t i = 0; i < records_in(pass) && room; i++) {
			room = p.put((uint64_t)pass + 1, late_in(pass),
				     words_in(pass), i);
			// a full queue: publish what is there
			if (p.pos - rs->consumer_position() ==
			    rs->queue_entries())
				p.publish();
		}
		p.publish();
		usleep(2000);
	}
	CHECK(room);
	const auto r = finish_child(child, out[0], std::chrono::seconds(60));
	const double s =
		std::chrono::duration<double>(clk::now() - t0).count();
	INFO(r.output << "(" << s << " s)");
	CHECK(r.status == 0);
	// woken by the producer: each poll that found nothing waited up to
	// 1 s, 200 passes 2 ms apart take 0.4 s and more
	CHECK(s < 15.0);
	CHECK(word_of(lookup_status(STREAM_FD, SW_CONSUMED, 32)) ==
	      total_records());
	CHECK(rs->consumer_position() == total_records());
	// the child is gone: its claim is taken over, nothing is left
	CHECK(bpftime_poll_gpu_stream(STREAM_FD, &c, collector::cb, 0, 0) == 0);
	CHECK(rs->consumer_pid() == (uint64_t)getpid());
}
#endif

TEST_CASE("Record stream scans with at most the default size's grid", "[gpu-recstream-cpu]")
{
	using bpftime::recstream_agent::scan_blocks;
	CHECK(scan_blocks(1) == 1);
	CHECK(scan_blocks(256) == 1);
	CHECK(scan_blocks(257) == 2);
	CHECK(scan_blocks(32768) == 128); // the default size: unchanged
	CHECK(scan_blocks(32769) == 128); // larger streams: capped
	CHECK(scan_blocks(2162688) == 128);
	CHECK(scan_blocks(0) == 1);
}

TEST_CASE("Record stream consume copies slots in bulk as the per-record form",
	  "[gpu-recstream-cpu]")
{
	using namespace bpftime_recstream;
	using bpftime::recstream_agent::enqueue_slots;
	// the per-record form (R2's consume loop with write_entry), kept as the
	// reference: queue bytes and counts must match byte for byte
	auto reference = [](const uint8_t *slots, uint64_t n, uint64_t s,
			    uint64_t ep, bool late, uint8_t *queue, uint64_t qe,
			    uint64_t prod, uint64_t room) {
		const uint64_t sb = slot_bytes(s);
		bpftime::recstream_agent::enqueue_counts c;
		for (uint64_t i = 0; i < n; i++) {
			uint64_t tag;
			std::memcpy(&tag, slots + i * sb, 8);
			if (tag == 0)
				continue;
			c.took++;
			if (c.enq >= room) {
				c.no_room++;
				continue;
			}
			uint8_t *p = queue + ((prod + c.enq) % qe) * sb;
			const uint64_t w = commit_words(tag);
			const uint64_t h = make_entry_header(ep, late, w, i);
			const uint64_t bytes = w * 8 <= s ? w * 8 : s;
			std::memcpy(p, &h, 8);
			std::memcpy(p + 8, slots + i * sb + 8, bytes);
			std::memset(p + 8 + bytes, 0, s - bytes);
			c.enq++;
		}
		return c;
	};
	uint64_t seed = 0x9e3779b97f4a7c15ull;
	auto rnd = [&]() {
		seed ^= seed << 13;
		seed ^= seed >> 7;
		seed ^= seed << 17;
		return seed;
	};
	for (int round = 0; round < 400; round++) {
		const uint64_t s = 8 * (1 + rnd() % 4); // S 8..32
		const uint64_t sb = slot_bytes(s);
		const uint64_t n = 1 + rnd() % 300, qe = 2 + rnd() % 400;
		const uint64_t prod = rnd() % 10000;
		// room never exceeds QE in consume (QE - used - exit_keep)
		const uint64_t room =
			round % 5 == 0 ? rnd() % (std::min(n + 2, qe) + 1) : qe;
		const int gap = 1 + (int)(rnd() % 8); // 1 in gap slots empty
		std::vector<uint8_t> slots(n * sb);
		for (auto &x : slots)
			x = (uint8_t)rnd(); // stale bytes everywhere
		for (uint64_t i = 0; i < n; i++) {
			const uint64_t w = 1 + rnd() % (s / 8); // short or full
			const uint64_t tag =
				rnd() % gap == 0 ? 0 : make_commit(rnd() % 16, w, 1);
			std::memcpy(slots.data() + i * sb, &tag, 8);
		}
		std::vector<uint8_t> qa(qe * sb, 0xab), qb(qe * sb, 0xab);
		const bool late = rnd() & 1;
		const auto a = reference(slots.data(), n, s, 7, late, qa.data(),
					 qe, prod, room);
		// chunks cut small (B2) on every other round: the walk crosses
		// chunk ends inside runs and gaps
		const uint64_t cb = round % 2 ? 1024 : 1 + rnd() % 200;
		const auto b = enqueue_slots(slots.data(), n, s, 7, late,
					     qb.data(), qe, prod, room, cb);
		INFO("round " << round << " s " << s << " n " << n << " qe "
			      << qe << " room " << room);
		CHECK(a.took == b.took);
		CHECK(a.enq == b.enq);
		CHECK(a.no_room == b.no_room);
		// the entries handed over are byte-identical; outside the room
		// nothing is written (the bulk form may leave copies in free
		// entries past the ones it hands over, never past the room)
		const uint64_t lim = std::min<uint64_t>(room, qe);
		for (uint64_t k = 0; k < qe; k++) {
			const uint64_t pos = (prod + k) % qe;
			const bool handed = k < a.enq, in_room = k < lim;
			if (!handed && in_room)
				continue;
			INFO("entry " << k);
			CHECK(std::memcmp(qa.data() + pos * sb,
					  qb.data() + pos * sb, sb) == 0);
		}
	}
}

TEST_CASE("Record stream room rule", "[gpu-recstream-cpu]")
{
	using bpftime::recstream_agent::grants;
	// QE = 8, CAP = 4: a seal needs a whole buffer of room beside the
	// entries queued and the records the device still holds
	CHECK(grants(8, 0, 0, 4));
	CHECK(grants(8, 4, 0, 4));
	CHECK_FALSE(grants(8, 5, 0, 4));
	CHECK(grants(8, 2, 2, 4));
	CHECK_FALSE(grants(8, 2, 3, 4));
	CHECK_FALSE(grants(8, 0, 5, 4));
	CHECK_FALSE(grants(8, 9, 0, 4)); // never with more used than QE
	CHECK_FALSE(grants(8, 4, 5, 4));
}

TEST_CASE("Record stream consumer threads of one process take turns",
	  "[gpu-recstream-cpu]")
{
	global_segment seg("threads");
	scoped_env floor("BPFTIME_GPU_REC_MIN_ENTRIES", "64");
	REQUIRE(create_stream(STREAM_FD, 16, 16) == STREAM_FD);
	auto *rs = impl_of(STREAM_FD);
	REQUIRE(rs->claim_producer((uint64_t)getpid(), nullptr));
	constexpr uint64_t N = 200000;
	std::vector<std::atomic<uint32_t>> times(N);
	std::atomic<bool> done{ false };
	struct ctx_t {
		std::vector<std::atomic<uint32_t>> *times;
		uint64_t slot;
	} cx{ &times, rs->slot_bytes() };
	auto cb = [](void *p, const bpftime_gpu_stream_batch *b) -> int {
		auto *c = (ctx_t *)p;
		for (uint32_t i = 0; i < b->count; i++) {
			const uint64_t *e = (const uint64_t *)((const uint8_t *)
								       b->data +
							       i * c->slot);
			const uint64_t idx = e[1];
			if (idx < c->times->size())
				(*c->times)[idx]++;
		}
		return 0;
	};
	auto consumer = [&] {
		while (!done.load() || rs->has_entries())
			bpftime_poll_gpu_stream(STREAM_FD, &cx, cb, 7, 1);
	};
	std::thread c1(consumer), c2(consumer);
	producer p(rs);
	for (uint64_t i = 0; i < N; i++) {
		// the record's first word is its number
		const auto end = clk::now() + std::chrono::seconds(20);
		while (p.pos - rs->consumer_position() >= rs->queue_entries() &&
		       clk::now() < end)
			std::this_thread::yield();
		rs->write_entry(p.pos, make_entry_header(1, false, 1, i % 64),
				&i, 1);
		p.pos++;
		if (i % 16 == 15)
			p.publish();
	}
	p.publish();
	done.store(true);
	c1.join();
	c2.join();
	uint64_t missing = 0, twice = 0;
	for (auto &t : times) {
		missing += t.load() == 0;
		twice += t.load() > 1;
	}
	CHECK(missing == 0);
	CHECK(twice == 0);
	CHECK(rs->consumer_position() == N);
	CHECK(word_of(lookup_status(STREAM_FD, SW_CONSUMED, 16)) == N);
}
