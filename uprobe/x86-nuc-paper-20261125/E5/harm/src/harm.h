// E5-harm record layout (shared by the BPF programs, hrtool and, by field order, compare_harm.py).
#ifndef HARM_H
#define HARM_H
struct rkey {
	__u64 t;
	__u64 pid_tgid;
};
// kind: 0 write (fd, buf, count), 1 execve (filename, argv, envp), 2 open (filename, flags, 0)
struct rrec {
	__u64 t, pid_tgid, uid_gid, kind, a0, a1, a2;
	char comm[16];
};
#define HARM_MAX (1 << 19)
#endif
