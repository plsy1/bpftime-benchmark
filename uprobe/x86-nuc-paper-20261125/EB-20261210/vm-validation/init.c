// Minimal initramfs init for booting Debian's stock 6.12.113 kernel in the C1 VM (2026-12-10):
// load netfs, 9pnet, 9pnet_virtio, 9p, mount the 9p root read-only, move it to / and exec the guest init.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
static void load(const char *p)
{
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0 || syscall(SYS_finit_module, fd, "", 0)) { perror(p); }
	if (fd >= 0) close(fd);
}
int main(void)
{
	mkdir("/dev", 0755); mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mkdir("/proc", 0755); mount("proc", "/proc", "proc", 0, NULL);
	load("/m/netfs.ko"); load("/m/9pnet.ko"); load("/m/9pnet_virtio.ko"); load("/m/9p.ko");
	mkdir("/newroot", 0755);
	if (mount("host9p", "/newroot", "9p", MS_RDONLY, "trans=virtio,version=9p2000.L,cache=loose")) { perror("mount root"); return 1; }
	umount("/proc"); umount("/dev");
	if (chdir("/newroot") || mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/")) { perror("switch"); return 1; }
	char init[256] = "/sbin/init";
	FILE *f = fopen("/proc/cmdline", "r");
	(void)f;
	execl("/home/y/src/vmkernel/guest/init.sh", "init", (char *)NULL);
	perror("exec"); return 1;
}
