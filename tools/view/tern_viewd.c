// SPDX-License-Identifier: MIT
//
// tern_viewd: privileged loader of the kernel thread view (view.bpf.c).
//
//   tern_viewd start  --pin-dir D [--nslots-log2 N] [--idfile F] [-v]
//   tern_viewd status --pin-dir D
//   tern_viewd stop   --pin-dir D [--idfile F]
//
// start loads the program, attaches the five hooks, writes the header through
// an RW mapping, pins every link and both maps under D (a directory on bpffs it
// creates; it refuses an existing one), writes the map id to F, prints
//   ready mode=fexit|fentry|kprobe nslots=N map_id=M pin_dir=D
// and exits. The hooks live on through the pinned links: there is no resident
// process whose death would silently leave a view that is no longer updated.
// A start that fails part way removes what it created; one that crashes
// leaves an incomplete D, which the next start refuses and the runner's
// leftover check reports.
//
// status prints one JSON object: header, per-CPU counter sums, slot occupancy,
// per-link program run counts and the number of threads in /proc. The runner
// takes it before and after a measurement window.
//
// stop (1) stores state = DEAD, after which every hook write marks its slot
// STALE, (2) takes every slot's lock with the same seq protocol and sets STALE,
// (3) detaches and unpins the links, (4) unpins the maps, removes D and F.
// Runtimes that still map the view keep the memory alive but every slot is
// STALE, so each read falls back to the exact syscall.
//
// Never run this under the bpftime syscall-server preload: its bpf() calls
// would be served in user space. It refuses an LD_PRELOAD naming bpftime.
#define _GNU_SOURCE
#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <linux/magic.h>
#include <sched.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#include "bpftime_view_abi.h"
#include "view.skel.h"

#ifndef BPF_FS_MAGIC
#define BPF_FS_MAGIC 0xcafe4a11
#endif

// Attach order. exit first: it only clears, so it is harmless while the
// commit_creds fallback chain retries. The two full-fill hooks (exec,
// newtask) last: once a slot claims a field valid, the hook that keeps that
// field current must already be live, otherwise a change in between (a
// setresuid before the creds hook is attached) would leave a valid-looking
// stale value. (The plan listed exec second; that order has this gap.)
enum { H_EXIT, H_CREDS, H_RENAME, H_EXEC, H_NEWTASK, H__COUNT };
static const int attach_order[H__COUNT] = { H_EXIT, H_CREDS, H_RENAME, H_EXEC, H_NEWTASK };
static const char *const hook_name[H__COUNT] = {
	[H_EXIT] = "exit",     [H_CREDS] = "creds",	[H_RENAME] = "rename",
	[H_EXEC] = "exec",     [H_NEWTASK] = "newtask",
};
static const char *const mode_name[] = {
	[TV_HOOK_NONE] = "none",
	[TV_HOOK_FEXIT] = "fexit",
	[TV_HOOK_FENTRY] = "fentry",
	[TV_HOOK_KPROBE] = "kprobe",
};
static const char *const stat_name[TV_ST__COUNT] = {
	[TV_ST_NEWTASK] = "newtask",	 [TV_ST_CREDS] = "creds",
	[TV_ST_RENAME] = "rename",	 [TV_ST_EXEC] = "exec",
	[TV_ST_EXIT] = "exit",		 [TV_ST_REKEY] = "rekey",
	[TV_ST_COLLISION] = "collision", [TV_ST_LOCK_FAIL] = "lock_fail",
	[TV_ST_DEAD_WRITE] = "dead_write", [TV_ST_EXEC_CLEAR] = "exec_clear",
};

#define MAX_NSLOTS_LOG2 20 // 64 MiB of vmalloc'd map memory

struct opts {
	const char *pin_dir;
	const char *idfile;
	int nslots_log2;
	bool verbose;
};

static void usage(void)
{
	fprintf(stderr,
		"usage: tern_viewd start  --pin-dir D [--nslots-log2 N] [--idfile F] [-v]\n"
		"       tern_viewd status --pin-dir D\n"
		"       tern_viewd stop   --pin-dir D [--idfile F]\n");
}

static int errf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("tern_viewd: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	return 1;
}

static int pin_path(char *buf, const char *dir, const char *name)
{
	int n = snprintf(buf, PATH_MAX, "%s/%s", dir, name);
	return n > 0 && n < PATH_MAX ? 0 : -1;
}

// Same size libbpf and the runtime use (array_map_kernel_user.cpp,
// kernel_view.cpp): the value area of an mmapable array starts at offset 0
// of the mapping, values rounded to 8 bytes, whole pages.
static size_t view_mmap_size(uint32_t value_size, uint32_t max_entries)
{
	long page = sysconf(_SC_PAGE_SIZE);
	size_t ps = page > 0 ? (size_t)page : 4096;
	size_t sz = (((size_t)value_size + 7) / 8 * 8) * (size_t)max_entries;
	return (sz + ps - 1) / ps * ps;
}

static int refuse_preload(void)
{
	const char *p = getenv("LD_PRELOAD");
	if (p && strstr(p, "bpftime"))
		return errf("LD_PRELOAD contains bpftime (%s): bpf() would not reach the kernel", p);
	return 0;
}

// The hooks record init-namespace tids, and the header records the loader's
// pid namespace for the runtime to compare with its own. A loader in a nested
// pid namespace would publish a namespace no runtime keyed by init-ns ids
// matches, so refuse it here instead of failing every reader later.
static int check_init_pidns(void)
{
	FILE *f = fopen("/proc/self/status", "r");
	if (!f)
		return errf("cannot open /proc/self/status: %s", strerror(errno));
	char line[256];
	int levels = -1;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "NSpid:", 6) != 0)
			continue;
		levels = 0;
		for (char *t = strtok(line + 6, " \t\n"); t; t = strtok(NULL, " \t\n"))
			levels++;
		break;
	}
	fclose(f);
	if (levels != 1)
		return errf("not in the initial pid namespace (NSpid has %d ids)", levels);
	return 0;
}

static int check_parent_bpffs(const char *dir)
{
	char copy[PATH_MAX];
	snprintf(copy, sizeof(copy), "%s", dir);
	const char *parent = dirname(copy);
	struct statfs sf;
	if (statfs(parent, &sf) != 0)
		return errf("statfs %s: %s", parent, strerror(errno));
	if ((unsigned long)sf.f_type != (unsigned long)BPF_FS_MAGIC)
		return errf("%s is not on bpffs (f_type 0x%lx)", parent, (unsigned long)sf.f_type);
	return 0;
}

// Unlinks every entry of dir (pins are files on bpffs; unlinking a link pin
// that no fd references detaches the link), then the directory itself.
// Returns the number of entries that could not be removed.
static int remove_pin_dir(const char *dir, bool detach_links, int *links_removed)
{
	DIR *d = opendir(dir);
	if (!d)
		return errno == ENOENT ? 0 : 1;
	int failed = 0;
	struct dirent *e;
	char p[PATH_MAX];
	// Links first, then maps: a hook must not be left running on a map
	// whose pin is gone (it would keep writing a view nobody can stop).
	for (int pass = 0; pass < 2; pass++) {
		rewinddir(d);
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			bool is_link = !strncmp(e->d_name, "link_", 5);
			if (is_link != (pass == 0))
				continue;
			if (pin_path(p, dir, e->d_name)) {
				failed++;
				continue;
			}
			if (is_link && detach_links) {
				// Detach explicitly in case someone else (bpftool)
				// holds an fd of the link. Tracing links may not
				// implement LINK_DETACH; unlinking the pin then
				// drops the last reference.
				int lfd = bpf_obj_get(p);
				if (lfd >= 0) {
					bpf_link_detach(lfd);
					close(lfd);
				}
			}
			if (unlink(p) != 0) {
				errf("unlink %s: %s", p, strerror(errno));
				failed++;
			} else if (is_link && links_removed) {
				(*links_removed)++;
			}
		}
	}
	closedir(d);
	if (rmdir(dir) != 0) {
		errf("rmdir %s: %s", dir, strerror(errno));
		failed++;
	}
	return failed;
}

static int write_idfile(const char *path, uint32_t id)
{
	char tmp[PATH_MAX];
	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid()) >= (int)sizeof(tmp))
		return errf("idfile path too long");
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return errf("open %s: %s", tmp, strerror(errno));
	if (dprintf(fd, "%u\n", id) < 0 || fsync(fd) != 0) {
		close(fd);
		unlink(tmp);
		return errf("write %s: %s", tmp, strerror(errno));
	}
	close(fd);
	// rename: a reader of the idfile sees either no file or a whole id.
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return errf("rename %s -> %s: %s", tmp, path, strerror(errno));
	}
	return 0;
}

static bool verbose_print;
static int libbpf_print(enum libbpf_print_level level, const char *fmt, va_list ap)
{
	if (level == LIBBPF_DEBUG && !verbose_print)
		return 0;
	return vfprintf(stderr, fmt, ap);
}

static struct bpf_link *attach_hook(struct view_bpf *skel, int h, int mode)
{
	switch (h) {
	case H_EXIT:
		return bpf_program__attach(skel->progs.on_exit);
	case H_RENAME:
		return bpf_program__attach(skel->progs.on_rename);
	case H_EXEC:
		return bpf_program__attach(skel->progs.on_exec);
	case H_NEWTASK:
		return bpf_program__attach(skel->progs.on_newtask);
	case H_CREDS:
		if (mode == TV_HOOK_FEXIT)
			return bpf_program__attach(skel->progs.on_creds_fexit);
		if (mode == TV_HOOK_FENTRY)
			return bpf_program__attach(skel->progs.on_creds_fentry);
		{
			// A real BPF link (perf link), not a bare perf event: only
			// a link can be pinned.
			LIBBPF_OPTS(bpf_kprobe_opts, ko, .attach_mode = PROBE_ATTACH_MODE_LINK);
			return bpf_program__attach_kprobe_opts(skel->progs.on_creds_kprobe,
							       "commit_creds", &ko);
		}
	}
	errno = EINVAL;
	return NULL;
}

static void drop_links(struct bpf_link **links, bool keep_attached)
{
	for (int h = 0; h < H__COUNT; h++) {
		if (!links[h])
			continue;
		// keep_attached: the pins hold the links; do not let libbpf's
		// detach run (for a kprobe it would also close the perf event
		// and, for a legacy tracefs probe, delete the probe itself).
		if (keep_attached)
			bpf_link__disconnect(links[h]);
		bpf_link__destroy(links[h]);
		links[h] = NULL;
	}
}

static int cmd_start(const struct opts *o)
{
	if (check_init_pidns() || check_parent_bpffs(o->pin_dir))
		return 1;
	struct stat st;
	if (lstat(o->pin_dir, &st) == 0)
		return errf("%s exists (left over from an earlier run?); run "
			    "`tern_viewd stop --pin-dir %s` first",
			    o->pin_dir, o->pin_dir);
	if (errno != ENOENT)
		return errf("lstat %s: %s", o->pin_dir, strerror(errno));
	struct stat ns;
	if (stat("/proc/self/ns/pid", &ns) != 0)
		return errf("stat /proc/self/ns/pid: %s", strerror(errno));

	const uint32_t nslots = 1u << o->nslots_log2;
	struct view_bpf *skel = NULL;
	struct bpf_link *links[H__COUNT] = { 0 };
	int mode, err;
	bool attached = false;
	// commit_creds: fexit, else fentry, else kprobe. A failure to load or
	// to attach the creds program starts over with the next one from a
	// fresh open (a loaded object cannot change which programs it loads).
	for (mode = TV_HOOK_FEXIT; mode <= TV_HOOK_KPROBE; mode++) {
		skel = view_bpf__open();
		if (!skel)
			return errf("open skeleton: %s", strerror(errno));
		skel->rodata->nslots_mask = nslots - 1;
		err = bpf_map__set_max_entries(skel->maps.tv_slots, 1 + nslots);
		if (err) {
			view_bpf__destroy(skel);
			return errf("set max_entries: %s", strerror(-err));
		}
		bpf_program__set_autoload(skel->progs.on_creds_fexit, mode == TV_HOOK_FEXIT);
		bpf_program__set_autoload(skel->progs.on_creds_fentry, mode == TV_HOOK_FENTRY);
		bpf_program__set_autoload(skel->progs.on_creds_kprobe, mode == TV_HOOK_KPROBE);
		err = view_bpf__load(skel);
		if (err) {
			errf("load with commit_creds via %s failed: %s", mode_name[mode],
			     strerror(-err));
			view_bpf__destroy(skel);
			skel = NULL;
			continue;
		}
		bool creds_failed = false, fatal = false;
		for (int i = 0; i < H__COUNT; i++) {
			int h = attach_order[i];
			links[h] = attach_hook(skel, h, mode);
			if (!links[h]) {
				err = -errno;
				errf("attach %s (%s): %s", hook_name[h],
				     h == H_CREDS ? mode_name[mode] : "tp_btf", strerror(errno));
				if (h == H_CREDS)
					creds_failed = true;
				else
					fatal = true;
				break;
			}
		}
		if (!creds_failed && !fatal) {
			attached = true;
			break;
		}
		drop_links(links, false);
		view_bpf__destroy(skel);
		skel = NULL;
		if (fatal)
			return 1;
	}
	if (!attached)
		return errf("commit_creds could not be hooked by fexit, fentry or kprobe");

	int ret = 1;
	void *base = MAP_FAILED;
	const int mfd = bpf_map__fd(skel->maps.tv_slots);
	const size_t map_sz = view_mmap_size(sizeof(struct tern_view_slot), 1 + nslots);
	bool dir_made = false;
	char p[PATH_MAX];

	// Header through an RW mapping (the program never writes index 0).
	base = mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
	if (base == MAP_FAILED) {
		errf("mmap view RW (%zu bytes): %s", map_sz, strerror(errno));
		goto out;
	}
	struct tern_view_hdr *hdr = base;
	hdr->magic = TERN_VIEW_MAGIC;
	hdr->abi = TERN_VIEW_ABI;
	hdr->nslots = nslots;
	hdr->hook_mode = (uint32_t)mode;
	hdr->pidns_ino = (uint64_t)ns.st_ino;
	hdr->pidns_dev = (uint64_t)ns.st_dev;
	hdr->loader_pid = (uint32_t)getpid();
	// Last, with release: a reader that sees LIVE sees the rest.
	__atomic_store_n(&hdr->state, (uint32_t)TV_STATE_LIVE, __ATOMIC_RELEASE);

	if (mkdir(o->pin_dir, 0700) != 0) {
		errf("mkdir %s: %s", o->pin_dir, strerror(errno));
		goto out;
	}
	dir_made = true;
	for (int h = 0; h < H__COUNT; h++) {
		char name[32];
		snprintf(name, sizeof(name), "link_%s", hook_name[h]);
		if (pin_path(p, o->pin_dir, name) || (err = bpf_link__pin(links[h], p))) {
			errf("pin %s: %s", p, strerror(errno));
			goto out;
		}
	}
	// 0600: the slots expose uid/gid/comm of every thread on the machine.
	// Runtimes open the pin as root (or use the map id with CAP_SYS_ADMIN).
	if (pin_path(p, o->pin_dir, "view") || bpf_map__pin(skel->maps.tv_slots, p) ||
	    chmod(p, 0600) != 0) {
		errf("pin %s: %s", p, strerror(errno));
		goto out;
	}
	if (pin_path(p, o->pin_dir, "stats") || bpf_map__pin(skel->maps.tv_stats, p) ||
	    chmod(p, 0600) != 0) {
		errf("pin %s: %s", p, strerror(errno));
		goto out;
	}

	struct bpf_map_info info;
	uint32_t info_len = sizeof(info);
	memset(&info, 0, sizeof(info));
	if (bpf_obj_get_info_by_fd(mfd, &info, &info_len) != 0) {
		errf("map info: %s", strerror(errno));
		goto out;
	}
	if (info.max_entries != 1 + nslots) {
		// The runtime derives nslots from max_entries - 1; an
		// unprivileged-style round-up would break that.
		errf("kernel sized the map to %u entries, wanted %u", info.max_entries,
		     1 + nslots);
		goto out;
	}
	if (o->idfile && write_idfile(o->idfile, info.id))
		goto out;

	printf("ready mode=%s nslots=%u map_id=%u pin_dir=%s\n", mode_name[mode], nslots, info.id,
	       o->pin_dir);
	fflush(stdout);
	ret = 0;
out:
	if (base != MAP_FAILED)
		munmap(base, map_sz);
	if (ret != 0 && dir_made)
		remove_pin_dir(o->pin_dir, false, NULL);
	drop_links(links, ret == 0);
	view_bpf__destroy(skel);
	return ret;
}

static void json_str(FILE *f, const char *s)
{
	fputc('"', f);
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\')
			fprintf(f, "\\%c", c);
		else if (c < 0x20)
			fprintf(f, "\\u%04x", c);
		else
			fputc(c, f);
	}
	fputc('"', f);
}

static long count_proc_threads(void)
{
	DIR *d = opendir("/proc");
	if (!d)
		return -1;
	long n = 0;
	struct dirent *e;
	char p[64];
	while ((e = readdir(d))) {
		if (e->d_name[0] < '0' || e->d_name[0] > '9')
			continue;
		snprintf(p, sizeof(p), "/proc/%.20s/task", e->d_name);
		DIR *t = opendir(p);
		if (!t)
			continue; // exited meanwhile
		struct dirent *te;
		while ((te = readdir(t)))
			if (te->d_name[0] >= '1' && te->d_name[0] <= '9')
				n++;
		closedir(t);
	}
	closedir(d);
	return n;
}

static int cmd_status(const struct opts *o)
{
	char p[PATH_MAX];
	const char *error = NULL;
	struct stat st;
	if (lstat(o->pin_dir, &st) != 0) {
		printf("{\"ok\":false,\"pin_dir\":");
		json_str(stdout, o->pin_dir);
		printf(",\"error\":\"no pin dir\"}\n");
		return 1;
	}

	// Map, read only.
	// RW fd, PROT_READ mapping (a read-only fd cannot be mapped shared).
	LIBBPF_OPTS(bpf_obj_get_opts, ro, .file_flags = 0);
	int fd = pin_path(p, o->pin_dir, "view") ? -1 : bpf_obj_get_opts(p, &ro);
	struct bpf_map_info info;
	uint32_t info_len = sizeof(info);
	memset(&info, 0, sizeof(info));
	const void *base = MAP_FAILED;
	size_t map_sz = 0;
	if (fd < 0) {
		error = "view pin missing";
	} else if (bpf_obj_get_info_by_fd(fd, &info, &info_len) != 0 ||
		   info.value_size != sizeof(struct tern_view_slot) || info.max_entries < 2) {
		error = "view pin is not a view map";
	} else {
		map_sz = view_mmap_size(info.value_size, info.max_entries);
		base = mmap(NULL, map_sz, PROT_READ, MAP_SHARED, fd, 0);
		if (base == MAP_FAILED)
			error = "mmap view failed";
	}
	if (fd >= 0)
		close(fd);

	struct tern_view_hdr hdr;
	memset(&hdr, 0, sizeof(hdr));
	uint64_t used = 0, full = 0, stale = 0, odd = 0;
	if (base != MAP_FAILED) {
		memcpy(&hdr, base, sizeof(hdr));
		if (hdr.magic != TERN_VIEW_MAGIC)
			error = "bad header magic";
		const struct tern_view_slot *s = (const struct tern_view_slot *)base + 1;
		uint32_t n = info.max_entries - 1;
		// A racy snapshot, good enough for occupancy statistics.
		for (uint32_t i = 0; i < n; i++) {
			uint32_t tid = __atomic_load_n(&s[i].tid, __ATOMIC_RELAXED);
			uint32_t fl = __atomic_load_n(&s[i].flags, __ATOMIC_RELAXED);
			uint32_t sq = __atomic_load_n(&s[i].seq, __ATOMIC_RELAXED);
			odd += sq & 1;
			if (fl & TV_F_STALE)
				stale++;
			if (!tid)
				continue;
			used++;
			if ((fl & TV_F_ALL) == TV_F_ALL && !(fl & TV_F_STALE))
				full++;
		}
	}

	// Counters: per-CPU sums.
	uint64_t sums[TV_ST__COUNT] = { 0 };
	bool have_stats = false;
	int ncpu = libbpf_num_possible_cpus();
	int sfd = pin_path(p, o->pin_dir, "stats") ? -1 : bpf_obj_get_opts(p, &ro);
	if (sfd >= 0 && ncpu > 0) {
		uint64_t *vals = calloc((size_t)ncpu, sizeof(uint64_t));
		have_stats = vals != NULL;
		for (uint32_t k = 0; vals && k < TV_ST__COUNT; k++) {
			if (bpf_map_lookup_elem(sfd, &k, vals) != 0) {
				have_stats = false;
				break;
			}
			for (int c = 0; c < ncpu; c++)
				sums[k] += vals[c];
		}
		free(vals);
	}
	if (sfd >= 0)
		close(sfd);
	if (!have_stats && !error)
		error = "stats pin missing or unreadable";

	printf("{\"pin_dir\":");
	json_str(stdout, o->pin_dir);
	const char *state = hdr.state == TV_STATE_LIVE ? "live"
			    : hdr.state == TV_STATE_DEAD ? "dead"
							 : "init";
	printf(",\"state\":\"%s\",\"hook_mode\":\"%s\",\"nslots\":%u,\"map_id\":%u,"
	       "\"loader_pid\":%u,\"pidns_ino\":%llu,\"pidns_dev\":%llu",
	       state, hdr.hook_mode <= TV_HOOK_KPROBE ? mode_name[hdr.hook_mode] : "?",
	       hdr.nslots, info.id, hdr.loader_pid, (unsigned long long)hdr.pidns_ino,
	       (unsigned long long)hdr.pidns_dev);

	printf(",\"stats\":{");
	for (int k = 0; k < TV_ST__COUNT; k++)
		printf("%s\"%s\":%llu", k ? "," : "", stat_name[k], (unsigned long long)sums[k]);
	printf("}");

	printf(",\"slots_used\":%llu,\"slots_full\":%llu,\"slots_stale\":%llu,"
	       "\"slots_locked\":%llu",
	       (unsigned long long)used, (unsigned long long)full, (unsigned long long)stale,
	       (unsigned long long)odd);

	// Links: present, attached program, and its run counters (nonzero only
	// with kernel.bpf_stats_enabled=1).
	int links_ok = 0;
	printf(",\"links\":{");
	for (int h = 0; h < H__COUNT; h++) {
		char name[32];
		snprintf(name, sizeof(name), "link_%s", hook_name[h]);
		printf("%s\"%s\":", h ? "," : "", hook_name[h]);
		int lfd = pin_path(p, o->pin_dir, name) ? -1 : bpf_obj_get(p);
		if (lfd < 0) {
			printf("null");
			continue;
		}
		struct bpf_link_info li;
		uint32_t li_len = sizeof(li);
		memset(&li, 0, sizeof(li));
		struct bpf_prog_info pi;
		uint32_t pi_len = sizeof(pi);
		memset(&pi, 0, sizeof(pi));
		if (bpf_obj_get_info_by_fd(lfd, &li, &li_len) == 0) {
			int pfd = bpf_prog_get_fd_by_id(li.prog_id);
			if (pfd >= 0) {
				bpf_obj_get_info_by_fd(pfd, &pi, &pi_len);
				close(pfd);
			}
			links_ok++;
		}
		close(lfd);
		printf("{\"link_id\":%u,\"link_type\":%u,\"prog_id\":%u,\"prog\":", li.id, li.type,
		       li.prog_id);
		json_str(stdout, pi.name);
		printf(",\"run_cnt\":%llu,\"run_time_ns\":%llu}", (unsigned long long)pi.run_cnt,
		       (unsigned long long)pi.run_time_ns);
	}
	printf("}");
	if (links_ok != H__COUNT && !error)
		error = "link pin missing";
	if (hdr.state != TV_STATE_LIVE && !error)
		error = "state not live";

	printf(",\"proc_threads\":%ld", count_proc_threads());
	printf(",\"ok\":%s", error ? "false" : "true");
	if (error) {
		printf(",\"error\":");
		json_str(stdout, error);
	}
	printf("}\n");
	if (base != MAP_FAILED)
		munmap((void *)base, map_sz);
	return error ? 1 : 0;
}

static inline void cpu_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
	__builtin_ia32_pause();
#elif defined(__aarch64__)
	__asm__ __volatile__("yield");
#endif
}

// The writers' protocol from user space: CAS even -> odd. A holder is a BPF
// program mid-section, so this never waits long; the bound only keeps a
// broken map from hanging stop.
static bool user_lock(uint32_t *seq)
{
	for (long i = 0; i < 100000000L; i++) {
		uint32_t v = __atomic_load_n(seq, __ATOMIC_RELAXED);
		if (!(v & 1) && __atomic_compare_exchange_n(seq, &v, v + 1, false, __ATOMIC_SEQ_CST,
							    __ATOMIC_RELAXED))
			return true;
		if ((i & 1023) == 1023)
			sched_yield();
		else
			cpu_relax();
	}
	return false;
}

static int cmd_stop(const struct opts *o)
{
	struct stat st;
	if (lstat(o->pin_dir, &st) != 0) {
		int e = errno;
		if (e != ENOENT)
			return errf("lstat %s: %s", o->pin_dir, strerror(e));
		// Idempotent: the runner may call stop after a start that never
		// got as far as the pin dir.
		if (o->idfile)
			unlink(o->idfile);
		printf("stopped absent pin_dir=%s\n", o->pin_dir);
		return 0;
	}
	char p[PATH_MAX];
	uint64_t swept = 0, sweep_fail = 0;
	int failed = 0;
	bool have_view = false;
	int fd = pin_path(p, o->pin_dir, "view") ? -1 : bpf_obj_get(p);
	if (fd >= 0) {
		struct bpf_map_info info;
		uint32_t info_len = sizeof(info);
		memset(&info, 0, sizeof(info));
		void *base = MAP_FAILED;
		size_t map_sz = 0;
		if (bpf_obj_get_info_by_fd(fd, &info, &info_len) == 0 &&
		    info.value_size == sizeof(struct tern_view_slot) && info.max_entries >= 2) {
			map_sz = view_mmap_size(info.value_size, info.max_entries);
			base = mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		}
		close(fd);
		struct tern_view_hdr *hdr = base;
		if (base != MAP_FAILED && hdr->magic == TERN_VIEW_MAGIC) {
			have_view = true;
			// (1) From here on every hook write marks its slot STALE.
			__atomic_store_n(&hdr->state, (uint32_t)TV_STATE_DEAD, __ATOMIC_SEQ_CST);
			// (2) Mark every slot STALE under its lock, so a reader
			// mid-read retries and then falls back.
			struct tern_view_slot *s = (struct tern_view_slot *)base + 1;
			for (uint32_t i = 0; i < info.max_entries - 1; i++) {
				bool locked = user_lock(&s[i].seq);
				__atomic_fetch_or(&s[i].flags, TV_F_STALE, __ATOMIC_SEQ_CST);
				if (locked) {
					__atomic_fetch_add(&s[i].seq, 1, __ATOMIC_SEQ_CST);
					swept++;
				} else {
					sweep_fail++;
				}
			}
		} else {
			errf("%s: no usable view map; removing pins only", p);
			failed++;
		}
		if (base != MAP_FAILED)
			munmap(base, map_sz);
	}
	// (3) links, (4) maps and the directory.
	int links = 0;
	failed += remove_pin_dir(o->pin_dir, true, &links);
	if (o->idfile && unlink(o->idfile) != 0 && errno != ENOENT) {
		errf("unlink %s: %s", o->idfile, strerror(errno));
		failed++;
	}
	printf("stopped links=%d view=%d swept=%llu sweep_lock_fail=%llu pin_dir=%s\n", links,
	       have_view, (unsigned long long)swept, (unsigned long long)sweep_fail, o->pin_dir);
	return failed || sweep_fail ? 1 : 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		usage();
		return 2;
	}
	const char *cmd = argv[1];
	struct opts o = { .nslots_log2 = TV_DEFAULT_NSLOTS_LOG2 };
	static const struct option lo[] = {
		{ "pin-dir", required_argument, NULL, 'p' },
		{ "nslots-log2", required_argument, NULL, 'n' },
		{ "idfile", required_argument, NULL, 'i' },
		{ "verbose", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	optind = 2;
	int c;
	while ((c = getopt_long(argc, argv, "p:n:i:vh", lo, NULL)) != -1) {
		switch (c) {
		case 'p':
			o.pin_dir = optarg;
			break;
		case 'n': {
			char *end;
			long v = strtol(optarg, &end, 10);
			if (*end || v < 1 || v > MAX_NSLOTS_LOG2) {
				errf("--nslots-log2 must be 1..%d", MAX_NSLOTS_LOG2);
				return 2;
			}
			o.nslots_log2 = (int)v;
			break;
		}
		case 'i':
			o.idfile = optarg;
			break;
		case 'v':
			o.verbose = true;
			break;
		default:
			usage();
			return 2;
		}
	}
	if (!o.pin_dir || optind != argc) {
		usage();
		return 2;
	}
	// Strip trailing slashes: the pin dir's parent must be the bpffs mount.
	static char dir[PATH_MAX];
	snprintf(dir, sizeof(dir), "%s", o.pin_dir);
	for (size_t n = strlen(dir); n > 1 && dir[n - 1] == '/'; n--)
		dir[n - 1] = 0;
	o.pin_dir = dir;

	if (refuse_preload())
		return 1;
	verbose_print = o.verbose;
	libbpf_set_print(libbpf_print);
	if (!strcmp(cmd, "start"))
		return cmd_start(&o);
	if (!strcmp(cmd, "status"))
		return cmd_status(&o);
	if (!strcmp(cmd, "stop"))
		return cmd_stop(&o);
	usage();
	return 2;
}
