/* SPDX-License-Identifier: MIT
 *
 * Dview (P5a): read side of the kernel-maintained thread view. See
 * kernel_view.hpp for the model, tools/view/view.bpf.c for the writers and
 * tools/view/tern_viewd.c for the loader that creates and pins the map.
 */
#include "kernel_view.hpp"
#include "fork_handlers.hpp"
#include "spdlog/spdlog.h"
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if __linux__
#include <fcntl.h>
#include <linux/bpf.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

extern "C" {
// Read once at load, like bpftime_careful_mode (producer_identity.cpp):
// nginx clears its workers' environment, and they inherit these.
bool bpftime_view_mode = [] {
	const char *e = getenv("BPFTIME_VIEW");
	return e != nullptr && e[0] == '1';
}();
bool bpftime_view_count_reads = [] {
	const char *e = getenv("BPFTIME_VIEW_COUNT");
	return e != nullptr && e[0] == '1';
}();
const struct tern_view_slot *bpftime_view_slots = nullptr;
uint32_t bpftime_view_mask = 0;
uint64_t bpftime_view_reads = 0;
uint64_t bpftime_view_misses = 0;
}

namespace
{
// BPFTIME_VIEW_LOG_FORK=1: fork children of a process with a view write
// "View: mapped (inherited) pid <p>" to stderr. nginx workers inherit the
// master's mapping and never run the agent's setup, so this is how their
// logs show that they read the view; off by default because targets that
// churn processes (E5 W12) would flood their logs.
const bool view_log_fork = [] {
	const char *e = getenv("BPFTIME_VIEW_LOG_FORK");
	return e != nullptr && e[0] == '1';
}();

// "off" until bpftime_view_setup ran with the switch on. Written once, by
// the one setup call, before anything reads it.
char view_status[256] = "off";

// Async-signal-safe formatting for the fork child handler (the parent may
// be multithreaded: no stdio, no allocation there) and the exit report.
char *put_str(char *p, char *end, const char *s)
{
	while (*s && p < end)
		*p++ = *s++;
	return p;
}

char *put_u64(char *p, char *end, uint64_t v)
{
	char digits[24];
	int n = 0;
	do {
		digits[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v != 0);
	while (n > 0 && p < end)
		*p++ = digits[--n];
	return p;
}

void write_stderr(const char *buf, size_t len)
{
#if __linux__
	// Best effort: a closed or redirected stderr only loses the line.
	while (len > 0) {
		const ssize_t w = write(2, buf, len);
		if (w <= 0) {
			if (w < 0 && errno == EINTR)
				continue;
			return;
		}
		buf += w;
		len -= (size_t)w;
	}
#else
	(void)buf;
	(void)len;
#endif
}

void view_fork_child()
{
	// The child's statistics are its own (an nginx worker's miss rate must
	// not include the master's reads before the fork).
	__atomic_store_n(&bpftime_view_reads, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&bpftime_view_misses, 0, __ATOMIC_RELAXED);
	if (view_log_fork &&
	    __atomic_load_n(&bpftime_view_slots, __ATOMIC_RELAXED) != nullptr) {
		char line[96];
		char *end = line + sizeof(line), *p = line;
		p = put_str(p, end, "View: mapped (inherited) pid ");
#if __linux__
		p = put_u64(p, end, (uint64_t)syscall(SYS_getpid));
#endif
		p = put_str(p, end, "\n");
		write_stderr(line, (size_t)(p - line));
	}
}

const int view_atfork_status =
	bpftime::register_fork_handlers(nullptr, nullptr, view_fork_child);

// Exit report of every process that had a view, on stderr rather than
// through spdlog: the agent turns its logger off at exit
// (bpftime_quiet_logger_at_exit), before destructors of this library run.
__attribute__((destructor)) void view_exit_report()
{
	if (__atomic_load_n(&bpftime_view_slots, __ATOMIC_RELAXED) == nullptr)
		return;
	char line[128];
	char *end = line + sizeof(line), *p = line;
	p = put_str(p, end, "View: reads ");
	if (bpftime_view_count_reads)
		p = put_u64(p, end,
			    __atomic_load_n(&bpftime_view_reads,
					    __ATOMIC_RELAXED));
	else
		p = put_str(p, end, "off");
	p = put_str(p, end, " misses ");
	p = put_u64(p, end,
		    __atomic_load_n(&bpftime_view_misses, __ATOMIC_RELAXED));
#if __linux__
	p = put_str(p, end, " pid ");
	p = put_u64(p, end, (uint64_t)syscall(SYS_getpid));
#endif
	p = put_str(p, end, "\n");
	write_stderr(line, (size_t)(p - line));
}

bool is_power_of_two(uint64_t n)
{
	return n != 0 && (n & (n - 1)) == 0;
}

// Header checks shared by the real setup and the test hook. nullptr: the
// header describes a live view for this process; otherwise the reason,
// formatted into buf.
const char *check_header(const tern_view_hdr *h, uint32_t nslots, char *buf,
			 size_t buf_len)
{
	// The loader writes the header through its RW mapping and stores
	// state = LIVE last: read state first (acquire), then the rest.
	const uint32_t state = __atomic_load_n(&h->state, __ATOMIC_ACQUIRE);
	const uint64_t magic = __atomic_load_n(&h->magic, __ATOMIC_RELAXED);
	const uint32_t abi = __atomic_load_n(&h->abi, __ATOMIC_RELAXED);
	const uint32_t hdr_nslots = __atomic_load_n(&h->nslots, __ATOMIC_RELAXED);
	if (magic != TERN_VIEW_MAGIC) {
		snprintf(buf, buf_len, "bad magic 0x%llx",
			 (unsigned long long)magic);
		return buf;
	}
	if (abi != TERN_VIEW_ABI) {
		snprintf(buf, buf_len, "abi %u, runtime has %u", abi,
			 (unsigned)TERN_VIEW_ABI);
		return buf;
	}
	if (hdr_nslots != nslots || !is_power_of_two(nslots)) {
		snprintf(buf, buf_len, "header nslots %u, map has %u slots",
			 hdr_nslots, nslots);
		return buf;
	}
	// INIT: the loader has not finished (hooks may not all be attached);
	// DEAD: it is stopping, slots are being made STALE. Neither is a view
	// to start reading.
	if (state != TV_STATE_LIVE) {
		snprintf(buf, buf_len, "state %u, not LIVE", state);
		return buf;
	}
#if __linux__
	// The slots hold init-namespace tids written by a loader in its own
	// pid namespace; the runtime's keys are this process's ids. Unless the
	// namespaces are the same (inode and device of the nsfs file), a key
	// would select another task's slot.
	struct stat st;
	if (stat("/proc/self/ns/pid", &st) != 0) {
		snprintf(buf, buf_len, "cannot stat /proc/self/ns/pid: %s",
			 strerror(errno));
		return buf;
	}
	const uint64_t ino = __atomic_load_n(&h->pidns_ino, __ATOMIC_RELAXED);
	const uint64_t dev = __atomic_load_n(&h->pidns_dev, __ATOMIC_RELAXED);
	if (ino != (uint64_t)st.st_ino || dev != (uint64_t)st.st_dev) {
		snprintf(buf, buf_len,
			 "pid namespace %llu:%llu, loader's %llu:%llu",
			 (unsigned long long)st.st_dev,
			 (unsigned long long)st.st_ino,
			 (unsigned long long)dev, (unsigned long long)ino);
		return buf;
	}
#endif
	return nullptr;
}

// Mask first: a reader that sees the slots sees at worst an older mask (0),
// which stays inside the array (kernel_view.hpp).
void publish(const void *base, uint32_t nslots)
{
	__atomic_store_n(&bpftime_view_mask, nslots - 1, __ATOMIC_RELEASE);
	__atomic_store_n(&bpftime_view_slots,
			 (const tern_view_slot *)base + 1, __ATOMIC_RELEASE);
}

#if __linux__
// The calling thread's slot, for the log line only: a miss (a thread that
// existed before the loader started, a collision) is no reason to keep the
// view off, since misses fall back to the exact path.
bool self_hit()
{
	const uint32_t tid = (uint32_t)syscall(SYS_gettid);
	const uint32_t tgid = (uint32_t)syscall(SYS_getpid);
	uint32_t uid, gid;
	return bpftime_view_read(tid, tgid, TV_F_IDS | TV_F_CREDS, &uid, &gid,
				 nullptr);
}

// Raw bpf(2): the runtime is built without libbpf in some configurations
// (array_map_kernel_user.cpp is only in the BPFTIME_BUILD_WITH_LIBBPF
// build), and the view must not change the build of Dnextpc. The whole
// union is passed, zeroed: the kernel accepts a larger attr whose tail is
// zero.
long sys_bpf(int cmd, union bpf_attr *attr)
{
	return syscall(__NR_bpf, cmd, attr, sizeof(*attr));
}

int view_fd_from_pin(const char *path)
{
	union bpf_attr attr;
	memset(&attr, 0, sizeof(attr));
	attr.pathname = (uint64_t)(uintptr_t)path;
	// Not BPF_F_RDONLY: on 6.12 a MAP_SHARED mapping of a read-only fd has
	// VM_SHARED cleared by mmap(2), and bpf_map_mmap refuses it (EINVAL).
	// The fd is used only for a PROT_READ mapping and closed at once; the
	// kernel then clears VM_MAYWRITE, so the mapping cannot be made
	// writable (mprotect refused; checked by view_selftest M0).
	attr.file_flags = 0;
	return (int)sys_bpf(BPF_OBJ_GET, &attr);
}

// The map id the loader wrote (decimal). 0: no usable id.
uint32_t read_id_file(const char *path, char *err, size_t err_len)
{
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		snprintf(err, err_len, "open %s: %s", path, strerror(errno));
		return 0;
	}
	char buf[32];
	ssize_t n;
	do
		n = read(fd, buf, sizeof(buf) - 1);
	while (n < 0 && errno == EINTR);
	close(fd);
	if (n <= 0) {
		snprintf(err, err_len, "read %s: empty", path);
		return 0;
	}
	buf[n] = '\0';
	char *endp = nullptr;
	errno = 0;
	const unsigned long id = strtoul(buf, &endp, 10);
	if (errno != 0 || endp == buf || id == 0 || id > UINT32_MAX) {
		snprintf(err, err_len, "%s holds no map id", path);
		return 0;
	}
	return (uint32_t)id;
}

int view_fd_from_id(uint32_t id)
{
	union bpf_attr attr;
	memset(&attr, 0, sizeof(attr));
	attr.map_id = id;
	attr.open_flags = 0; // see view_fd_from_pin
	return (int)sys_bpf(BPF_MAP_GET_FD_BY_ID, &attr);
}

// Same size as libbpf's bpf_map_mmap_sz (array_map_kernel_user.cpp): the
// value area of an mmapable array starts at offset 0 of the mapping.
size_t view_mmap_size(uint32_t value_size, uint32_t max_entries)
{
	const long page = sysconf(_SC_PAGE_SIZE);
	const size_t page_sz = page > 0 ? (size_t)page : 4096;
	size_t sz = (((size_t)value_size + 7) / 8 * 8) * (size_t)max_entries;
	return (sz + page_sz - 1) / page_sz * page_sz;
}

// Validates the map behind fd and maps it read-only. nullptr on failure
// (reason in err); fd is always left to the caller.
const void *map_view(int fd, uint32_t &nslots, char *err, size_t err_len)
{
	struct bpf_map_info info;
	memset(&info, 0, sizeof(info));
	union bpf_attr attr;
	memset(&attr, 0, sizeof(attr));
	attr.info.bpf_fd = (uint32_t)fd;
	attr.info.info_len = sizeof(info);
	attr.info.info = (uint64_t)(uintptr_t)&info;
	if (sys_bpf(BPF_OBJ_GET_INFO_BY_FD, &attr) != 0) {
		snprintf(err, err_len, "BPF_OBJ_GET_INFO_BY_FD: %s",
			 strerror(errno));
		return nullptr;
	}
	// The index is 1 + (tid & (nslots - 1)): one header slot plus a
	// power-of-two number of slots, 64-byte values, u32 keys.
	if (info.type != BPF_MAP_TYPE_ARRAY ||
	    !(info.map_flags & BPF_F_MMAPABLE) ||
	    info.value_size != sizeof(tern_view_slot) || info.key_size != 4 ||
	    info.max_entries < 2 || !is_power_of_two(info.max_entries - 1)) {
		snprintf(err, err_len,
			 "not a view map (type %u flags 0x%x key %u value %u "
			 "entries %u)",
			 info.type, info.map_flags, info.key_size,
			 info.value_size, info.max_entries);
		return nullptr;
	}
	const size_t sz = view_mmap_size(info.value_size, info.max_entries);
	// PROT_READ only (array_map_kernel_user.cpp maps PROT_WRITE as well):
	// the runtime must never write the view, and its probes run inside
	// the traced program. MAP_SHARED: the kernel's writes are seen, and
	// fork children (nginx workers, which drop privileges after the fork)
	// keep reading the same pages.
	void *p = mmap(nullptr, sz, PROT_READ, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		snprintf(err, err_len, "mmap %zu bytes: %s", sz,
			 strerror(errno));
		return nullptr;
	}
	nslots = info.max_entries - 1;
	char reason[160];
	if (const char *bad = check_header((const tern_view_hdr *)p, nslots,
					   reason, sizeof(reason))) {
		snprintf(err, err_len, "%s", bad);
		munmap(p, sz);
		return nullptr;
	}
	return p;
}
#endif
} // namespace

extern "C" bool bpftime_view_setup(void)
{
	if (!bpftime_view_mode)
		return false;
	// One call per process image (the agent holds the result in a static).
	static std::atomic<bool> ran{ false };
	if (ran.exchange(true))
		return __atomic_load_n(&bpftime_view_slots, __ATOMIC_RELAXED) !=
		       nullptr;
#if __linux__
	const char *pin = getenv("BPFTIME_VIEW_PIN");
	if (pin == nullptr || pin[0] == '\0')
		pin = "/sys/fs/bpf/tern_view/view";
	const char *id_file = getenv("BPFTIME_VIEW_ID_FILE");
	char pin_err[160] = "", id_err[160] = "";
	const char *via = "pin";
	int fd = view_fd_from_pin(pin);
	if (fd < 0) {
		snprintf(pin_err, sizeof(pin_err), "BPF_OBJ_GET %s: %s", pin,
			 strerror(errno));
		// A container that does not see the host's bpffs can still
		// reach the map by id (needs CAP_SYS_ADMIN: E5 targets and the
		// nginx master run as root in a privileged container).
		if (id_file != nullptr && id_file[0] != '\0') {
			via = "id";
			const uint32_t id =
				read_id_file(id_file, id_err, sizeof(id_err));
			if (id != 0) {
				fd = view_fd_from_id(id);
				if (fd < 0)
					snprintf(id_err, sizeof(id_err),
						 "BPF_MAP_GET_FD_BY_ID %u: %s",
						 id, strerror(errno));
			}
		} else {
			snprintf(id_err, sizeof(id_err),
				 "no BPFTIME_VIEW_ID_FILE");
		}
	}
	if (fd < 0) {
		snprintf(view_status, sizeof(view_status),
			 "not mapped: %s; %s", pin_err, id_err);
		SPDLOG_WARN("View: {}", view_status);
		return false;
	}
	uint32_t nslots = 0;
	char map_err[200] = "";
	const void *base = map_view(fd, nslots, map_err, sizeof(map_err));
	// The mapping holds its own reference to the map.
	close(fd);
	if (base == nullptr) {
		snprintf(view_status, sizeof(view_status),
			 "not mapped (via %s): %s", via, map_err);
		SPDLOG_WARN("View: {}", view_status);
		return false;
	}
	publish(base, nslots);
	snprintf(view_status, sizeof(view_status),
		 "mapped %u slots via %s, self %s", nslots, via,
		 self_hit() ? "hit" : "miss");
	if (view_atfork_status != 0)
		SPDLOG_WARN("View: fork handler not registered ({}); fork "
			    "children report the parent's statistics",
			    view_atfork_status);
	return true;
#else
	snprintf(view_status, sizeof(view_status),
		 "not mapped: unsupported platform");
	SPDLOG_WARN("View: {}", view_status);
	return false;
#endif
}

extern "C" const char *bpftime_view_status(void)
{
	return view_status;
}

extern "C" bool bpftime_view_attach_for_test(void *base, uint32_t nslots)
{
	char reason[160];
	if (base == nullptr ||
	    check_header((const tern_view_hdr *)base, nslots, reason,
			 sizeof(reason)) != nullptr)
		return false;
	publish(base, nslots);
	return true;
}

extern "C" void bpftime_view_detach_for_test(void)
{
	__atomic_store_n(&bpftime_view_slots, (const tern_view_slot *)nullptr,
			 __ATOMIC_RELEASE);
	__atomic_store_n(&bpftime_view_mask, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&bpftime_view_reads, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&bpftime_view_misses, 0, __ATOMIC_RELAXED);
}
