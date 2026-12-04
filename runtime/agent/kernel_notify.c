/* SPDX-License-Identifier: MIT */
// Kernel change notification for the identity, comm and credential caches
// (BPFTIME_SECCOMP_NOTIFY=1, with careful mode; research switch, off by
// default). Careful mode keeps the caches correct across the libc calls that
// change what they hold; raw system calls bypass it. Here a seccomp filter
// sends exactly the calls that can change a thread's identity, credentials or
// name (clone, clone3, fork, vfork, execve, execveat, exit, exit_group, the
// set*id family, setgroups, prctl(PR_SET_NAME), unshare, setns) to a
// supervisor process (SECCOMP_RET_USER_NOTIF). The supervisor
// (kernel_notify_helper.c) writes bpftime_kernel_notify in the calling
// process with process_vm_writev and lets the call continue
// (SECCOMP_USER_NOTIF_FLAG_CONTINUE); every other system call passes the
// filter. See runtime/src/producer_identity.hpp for how the caches read it.
//
// Host contract: nothing here ends or changes the host if it fails: when the
// helper cannot be started or the filter cannot be installed, the mode stays
// off and careful mode works as before. Once installed, the filter cannot be
// removed and the process has no_new_privs (setuid programs it execs run with
// their caller's privileges); a filter chain admits one listener, so an
// application that installs its own later fails to (EBUSY). A process that
// execs keeps the filter; the supervisor stops writing into it and its new
// agent finds the listener taken and stays off. If the supervisor dies, the
// kernel fails every trapped call with ENOSYS: it runs until the last task of
// the filter is gone.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/bpf_common.h>
#include <linux/seccomp.h>
#include <spawn.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <dlfcn.h>

// The build's include path has a libbpf <linux/filter.h> without the classic
// BPF filter types, so the two uapi structs are spelled out here.
struct kn_sock_filter {
	uint16_t code;
	uint8_t jt;
	uint8_t jf;
	uint32_t k;
};
struct kn_sock_fprog {
	unsigned short len;
	struct kn_sock_filter *filter;
};
#define KN_STMT(c, kk) ((struct kn_sock_filter){ (uint16_t)(c), 0, 0, (uint32_t)(kk) })
#define KN_JUMP(c, kk, t, f)                                                   \
	((struct kn_sock_filter){ (uint16_t)(c), (uint8_t)(t), (uint8_t)(f),   \
				  (uint32_t)(kk) })

#ifndef SECCOMP_FILTER_FLAG_TSYNC_ESRCH
#define SECCOMP_FILTER_FLAG_TSYNC_ESRCH (1UL << 4)
#endif

struct bpftime_kernel_notify_state {
	uint64_t epoch;
	uint32_t uncached;
	uint32_t vfork_pending;
};
extern struct bpftime_kernel_notify_state bpftime_kernel_notify;
extern bool bpftime_kernel_notify_active;
extern bool bpftime_careful_mode;

// What the agent sends the helper with the listener: where the block is in
// every process sharing this image (fork children), and who installed it.
struct kernel_notify_hello {
	uint64_t state_addr;
	int32_t pid;
	int32_t version;
};

static const int trapped_calls[] = {
	SYS_clone,   SYS_clone3,   SYS_fork,	  SYS_vfork,	SYS_execve,
	SYS_execveat, SYS_exit,	   SYS_exit_group, SYS_setuid,	SYS_setgid,
	SYS_setreuid, SYS_setregid, SYS_setresuid, SYS_setresgid, SYS_setfsuid,
	SYS_setfsgid, SYS_setgroups, SYS_unshare,  SYS_setns,
};

static int install_filter(void)
{
	enum { NT = sizeof(trapped_calls) / sizeof(trapped_calls[0]) };
	struct kn_sock_filter f[NT + 12];
	int n = 0;
	f[n++] = KN_STMT(
		BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
	f[n++] = KN_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
					      AUDIT_ARCH_X86_64, 1, 0);
	f[n++] = KN_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
	f[n++] = KN_STMT(
		BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
	const int first = n;
	for (int i = 0; i < NT; i++)
		f[n++] = KN_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
						      trapped_calls[i], 0, 0);
	f[n++] = KN_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
					      SYS_prctl, 1, 0);
	f[n++] = KN_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
	f[n++] = KN_STMT(
		BPF_LD | BPF_W | BPF_ABS,
		offsetof(struct seccomp_data, args[0]));
	f[n++] = KN_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
					      PR_SET_NAME, 0, 1);
	const int notif = n;
	f[n++] = KN_STMT(BPF_RET | BPF_K,
					      SECCOMP_RET_USER_NOTIF);
	f[n++] = KN_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
	for (int i = 0; i < NT; i++)
		f[first + i].jt = (unsigned char)(notif - (first + i) - 1);
	struct kn_sock_fprog prog = { .len = (unsigned short)n, .filter = f };
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
		return -1;
	return (int)syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER,
			    SECCOMP_FILTER_FLAG_NEW_LISTENER |
				    SECCOMP_FILTER_FLAG_TSYNC |
				    SECCOMP_FILTER_FLAG_TSYNC_ESRCH,
			    &prog);
}

static int send_listener(int sock, int fd, const struct kernel_notify_hello *h)
{
	struct iovec io = { (void *)h, sizeof(*h) };
	char buf[CMSG_SPACE(sizeof(int))];
	memset(buf, 0, sizeof(buf));
	struct msghdr m = { .msg_iov = &io,
			    .msg_iovlen = 1,
			    .msg_control = buf,
			    .msg_controllen = sizeof(buf) };
	struct cmsghdr *cm = CMSG_FIRSTHDR(&m);
	cm->cmsg_level = SOL_SOCKET;
	cm->cmsg_type = SCM_RIGHTS;
	cm->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(cm), &fd, sizeof(fd));
	return sendmsg(sock, &m, MSG_NOSIGNAL) == (ssize_t)sizeof(*h) ? 0 : -1;
}

// The helper sits next to the agent library unless BPFTIME_NOTIFY_HELPER
// names it.
static int helper_path(char *out, size_t len)
{
	const char *env = getenv("BPFTIME_NOTIFY_HELPER");
	if (env && env[0]) {
		snprintf(out, len, "%s", env);
		return 0;
	}
	Dl_info info;
	if (!dladdr((void *)&helper_path, &info) || !info.dli_fname)
		return -1;
	snprintf(out, len, "%s", info.dli_fname);
	char *slash = strrchr(out, '/');
	if (!slash)
		return -1;
	snprintf(slash + 1, len - (size_t)(slash + 1 - out),
		 "bpftime-notify-helper");
	return access(out, X_OK);
}

// Returns 1 if the mode is on, 0 if not asked for, negative (and the mode
// off) on failure: -1 no careful mode, -2 no helper, -3 helper not started,
// -4 filter refused (errno kept), -5 hand-over failed.
__attribute__((visibility("default"))) int bpftime_agent_setup_kernel_notify(void)
{
	const char *e = getenv("BPFTIME_SECCOMP_NOTIFY");
	if (!e || e[0] != '1')
		return 0;
	if (!bpftime_careful_mode)
		return -1;
	char path[4096];
	if (helper_path(path, sizeof(path)) != 0)
		return -2;
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0)
		return -3;
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, sv[1], 3);
	char *argv[] = { "bpftime-notify-helper", "--detach", NULL };
	char *envp[] = { NULL }; // no LD_PRELOAD: the helper runs no agent
	pid_t helper = -1;
	int rc = posix_spawn(&helper, path, &fa, NULL, argv, envp);
	posix_spawn_file_actions_destroy(&fa);
	close(sv[1]);
	if (rc != 0) {
		close(sv[0]);
		return -3;
	}
	waitpid(helper, NULL, 0); // the detached supervisor is not our child
	int listener = install_filter();
	if (listener < 0) {
		int saved = errno;
		close(sv[0]); // the helper exits on EOF
		errno = saved;
		return -4;
	}
	struct kernel_notify_hello h = {
		.state_addr = (uint64_t)(uintptr_t)&bpftime_kernel_notify,
		.pid = (int32_t)getpid(),
		.version = 1,
	};
	rc = send_listener(sv[0], listener, &h);
	close(listener);
	close(sv[0]);
	if (rc != 0)
		return -5; // the filter stays: trapped calls fail with ENOSYS
	__atomic_store_n(&bpftime_kernel_notify_active, true, __ATOMIC_RELEASE);
	return 1;
}
