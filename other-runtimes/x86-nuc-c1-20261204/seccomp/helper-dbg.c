/* SPDX-License-Identifier: MIT */
// bpftime-notify-helper: the supervisor of kernel change notification
// (kernel_notify.c). Started by the agent with the socket on fd 3; receives
// the seccomp listener and the address of bpftime_kernel_notify, then for each
// notified call writes that block in the calling process and lets the call
// continue. Exits when no task uses the filter any more.
//
// Per call, in the caller's memory (process_vm_readv/writev; a process that
// changed its credentials needs a privileged helper or same-uid dumpable
// targets, otherwise the write fails and is counted):
//  - clone/clone3 with CLONE_VM and without CLONE_SETTLS: the child runs on
//    the caller's TLS. With CLONE_VFORK (and vfork) vfork_pending++ until a
//    later execve or exit of another task of that memory; otherwise
//    uncached = 1 for good. clone3's flags are read from clone_args; if they
//    cannot be read, the clone counts as such a clone.
//  - execve/execveat: from the vfork parent's child, vfork_pending--; from
//    anyone else uncached = 1 (if the exec fails, the old image runs
//    uncached), and that process gets no more writes (its new image has
//    other addresses).
//  - every call: epoch++ (after the above).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <linux/sched.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>

struct state {
	uint64_t epoch;
	uint32_t uncached;
	uint32_t vfork_pending;
};
struct hello {
	uint64_t state_addr;
	int32_t pid;
	int32_t version;
};

#define MAX_GONE 4096
static int gone[MAX_GONE]; // tgids that exec'd: never written again
static int n_gone;

static int tgid_of(int tid)
{
	char path[64], buf[512];
	snprintf(path, sizeof(path), "/proc/%d/status", tid);
	FILE *f = fopen(path, "re");
	if (!f)
		return -1;
	int tgid = -1;
	while (fgets(buf, sizeof(buf), f))
		if (sscanf(buf, "Tgid: %d", &tgid) == 1)
			break;
	fclose(f);
	return tgid;
}

static int is_gone(int tgid)
{
	for (int i = 0; i < n_gone; i++)
		if (gone[i] == tgid)
			return 1;
	return 0;
}

static int rd(int tid, uint64_t addr, void *out, size_t len)
{
	struct iovec l = { out, len }, r = { (void *)(uintptr_t)addr, len };
	return process_vm_readv(tid, &l, 1, &r, 1, 0) == (ssize_t)len ? 0 : -1;
}

static int wr(int tid, uint64_t addr, const void *in, size_t len)
{
	struct iovec l = { (void *)in, len }, r = { (void *)(uintptr_t)addr, len };
	return process_vm_writev(tid, &l, 1, &r, 1, 0) == (ssize_t)len ? 0 : -1;
}

int main(int argc, char **argv)
{
	// --detach: fork once more and let the spawner reap this process at once, so
	// the supervisor is not a child of the traced process (an application that
	// waits for all its children must not see it).
	if (argc > 1 && strcmp(argv[1], "--detach") == 0) {
		pid_t c = fork();
		if (c < 0)
			return 1;
		if (c > 0)
			_exit(0);
	}
	struct hello h;
	char cbuf[CMSG_SPACE(sizeof(int))];
	struct iovec io = { &h, sizeof(h) };
	struct msghdr m = { .msg_iov = &io,
			    .msg_iovlen = 1,
			    .msg_control = cbuf,
			    .msg_controllen = sizeof(cbuf) };
	if (recvmsg(3, &m, 0) != (ssize_t)sizeof(h) || h.version != 1)
		return 0;
	struct cmsghdr *cm = CMSG_FIRSTHDR(&m);
	if (!cm || cm->cmsg_type != SCM_RIGHTS)
		return 0;
	int nfd;
	memcpy(&nfd, CMSG_DATA(cm), sizeof(nfd));
	close(3);
	setsid();
	const uint64_t base = h.state_addr;
	const uint64_t a_epoch = base + offsetof(struct state, epoch);
	const uint64_t a_uncached = base + offsetof(struct state, uncached);
	const uint64_t a_vfork = base + offsetof(struct state, vfork_pending);
	struct seccomp_notif *req = calloc(1, 4096);
	struct seccomp_notif_resp *resp = calloc(1, 4096);
	if (!req || !resp)
		return 0; // the kernel then fails trapped calls with ENOSYS
	long notified = 0, write_failures = 0;
	int vfork_parent = 0, idle = 0;
	const int log = getenv("BPFTIME_NOTIFY_HELPER_LOG") != NULL;
	for (;;) {
		struct pollfd p = { nfd, POLLIN, 0 };
		if (poll(&p, 1, -1) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (log && (p.revents & ~POLLIN))
			dprintf(2, "notify-helper: revents 0x%x\n", p.revents);
		if (p.revents & (POLLERR | POLLNVAL))
			break;
		// POLLHUP alone ("no task uses the filter") was seen after a
		// fork child's exit while the parent still used the filter;
		// leave only once the installer is gone and nothing arrives.
		if ((p.revents & POLLHUP) && !(p.revents & POLLIN)) {
			if (kill(h.pid, 0) != 0 && errno == ESRCH && ++idle > 20)
				break;
			struct timespec ts = { 0, 50 * 1000 * 1000 };
			nanosleep(&ts, NULL);
			continue;
		}
		idle = 0;
		memset(req, 0, sizeof(*req));
		if (ioctl(nfd, SECCOMP_IOCTL_NOTIF_RECV, req) != 0) {
			if (log) dprintf(2, "notify-helper: recv errno %d\n", errno);
			if (errno == EINTR || errno == ENOENT)
				continue;
			break;
		}
		const int t = (int)req->pid;
		const int nr = req->data.nr;
		notified++;
		const int tg = tgid_of(t);
		if (tg > 0 && !is_gone(tg)) {
			struct state s;
			if (rd(t, base, &s, sizeof(s)) == 0) {
				uint64_t flags = 0;
				int vm_notls = 0, vfork_like = 0;
				if (nr == SYS_clone)
					flags = req->data.args[0];
				else if (nr == SYS_clone3 &&
					 rd(t, req->data.args[0], &flags,
					    sizeof(flags)) != 0)
					flags = CLONE_VM; // unreadable: assume shared TLS
				if (nr == SYS_vfork) {
					vm_notls = 1;
					vfork_like = 1;
				} else if ((nr == SYS_clone || nr == SYS_clone3) &&
					   (flags & CLONE_VM) &&
					   !(flags & CLONE_SETTLS)) {
					vm_notls = 1;
					vfork_like = !!(flags & CLONE_VFORK);
				}
				int ok = 0;
				if (vm_notls && vfork_like) {
					uint32_t v = s.vfork_pending + 1;
					ok |= wr(t, a_vfork, &v, sizeof(v));
					vfork_parent = tg;
				} else if (vm_notls) {
					uint32_t v = 1;
					ok |= wr(t, a_uncached, &v, sizeof(v));
				}
				const int ends = nr == SYS_execve ||
						 nr == SYS_execveat ||
						 nr == SYS_exit ||
						 nr == SYS_exit_group;
				const int execs = nr == SYS_execve ||
						  nr == SYS_execveat;
				if (ends && s.vfork_pending > 0 &&
				    tg != vfork_parent) {
					uint32_t v = s.vfork_pending - 1;
					ok |= wr(t, a_vfork, &v, sizeof(v));
				} else if (execs) {
					uint32_t v = 1;
					ok |= wr(t, a_uncached, &v, sizeof(v));
				}
				uint64_t e = s.epoch + 1;
				ok |= wr(t, a_epoch, &e, sizeof(e));
				if (execs && n_gone < MAX_GONE)
					gone[n_gone++] = tg;
				if (ok)
					write_failures++;
			} else {
				write_failures++;
			}
		}
		if (log)
			dprintf(2, "notify-helper: nr %d tid %d tgid %d\n", nr, t,
				tg);
		memset(resp, 0, sizeof(*resp));
		resp->id = req->id;
		resp->flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
		ioctl(nfd, SECCOMP_IOCTL_NOTIF_SEND, resp);
	}
	if (log)
		dprintf(2, "notify-helper: %ld calls, %ld write failures\n",
			notified, write_failures);
	return 0;
}
