// Correctness test for uprobes on an endbr64 function entry (endbr_emu, 2026-12-10).
// target() starts with endbr64, returns a mix of all six argument registers and also hands back the
// caller's RFLAGS as seen inside the function, so a wrong emulation (bad RIP, clobbered regs or
// flags, bad stack) shows up as a mismatch or a crash.
//   lpt check N        N calls with varied args, verify every result; prints "ok <ns/call>"
//   lpt threads T N    T threads, N calls each
//   lpt fork K N       K children (fork + exec of "lpt check N"), all must pass
//   lpt timed T S      T threads loop for S seconds, verifying every call
//   lpt forkonly K N   K children that fork without exec (nginx worker style) and call N times
// Env LPT_FN selects the entry: target (endbr64, default), target32 (endbr32), targetp (push %rbp).
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

uint64_t target(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t *flags);
uint64_t target32(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t *flags);
uint64_t targetp(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t *flags);
__asm__(
	".text\n.globl target32\n.type target32,@function\n.p2align 4\n"
	"target32:\n"
	"	endbr32\n"
	"	jmp body\n"
	".size target32, .-target32\n"
	".globl targetp\n.type targetp,@function\n.p2align 4\n"
	"targetp:\n"
	"	pushq %rbp\n"
	"	popq %rbp\n"
	"	jmp body\n"
	".size targetp, .-targetp\n"
	".globl target\n.type target,@function\n.p2align 4\n"
	"target:\n"
	"	endbr64\n"
	"body:\n"
	"	pushfq\n"
	"	popq %r10\n"
	"	movq 8(%rsp), %r11\n"	/* stack arg: flags pointer */
	"	movq %r10, (%r11)\n"
	"	movq %rdi, %rax\n"
	"	imulq $3, %rsi, %r10\n"
	"	addq %r10, %rax\n"
	"	imulq $5, %rdx, %r10\n"
	"	addq %r10, %rax\n"
	"	imulq $7, %rcx, %r10\n"
	"	addq %r10, %rax\n"
	"	imulq $11, %r8, %r10\n"
	"	addq %r10, %rax\n"
	"	imulq $13, %r9, %r10\n"
	"	addq %r10, %rax\n"
	"	ret\n"
	".size target, .-target\n");

static void *fnp = (void *)target;

static uint64_t expect(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
	return a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f;
}

// Call target() with CF set or clear (and ZF/SF from a compare) right before the call.
static uint64_t call_with_flags(int carry, uint64_t a, uint64_t *got_flags, uint64_t *want_flags)
{
	uint64_t r, before;
	uint64_t b = a ^ 0x55, c = a * 3, d = ~a, e = a >> 3, f = a + 17;
	register uint64_t rdi __asm__("rdi") = a, rsi __asm__("rsi") = b, rdx __asm__("rdx") = c;
	register uint64_t rcx __asm__("rcx") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
	__asm__ volatile(
		"	subq $16, %%rsp\n"
		"	movq %[fp], (%%rsp)\n"
		"	testl %[cy], %[cy]\n"
		"	jz 1f\n"
		"	stc\n"
		"	jmp 2f\n"
		"1:	clc\n"
		"2:	pushfq\n"
		"	popq %[bf]\n"
		"	call *%[fn]\n"
		"	addq $16, %%rsp\n"
		: "=a"(r), [bf] "=&r"(before), "+r"(rdi), "+r"(rsi), "+r"(rdx), "+r"(rcx), "+r"(r8), "+r"(r9)
		: [fp] "r"(got_flags), [cy] "r"(carry), [fn] "r"(fnp)
		: "r10", "r11", "memory", "cc");
	*want_flags = before;
	(void)b; (void)c; (void)d; (void)e; (void)f;
	return r ^ expect(a, a ^ 0x55, a * 3, ~a, a >> 3, a + 17);
}

static long run_check(long n, double *ns)
{
	struct timespec t0, t1;
	long bad = 0;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (long i = 0; i < n; i++) {
		uint64_t got, want;
		uint64_t diff = call_with_flags(i & 1, (uint64_t)i * 0x9e3779b97f4a7c15ULL, &got, &want);
		/* Compare the arithmetic flags and DF (TF may legitimately differ under single step). */
		uint64_t mask = 0x8d5 | 0x400;
		if (diff || ((got ^ want) & mask))
			bad++;
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	*ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / (double)n;
	return bad;
}

struct targ { long n; long bad; double secs; long calls; };
static volatile sig_atomic_t stop_flag;
static void on_term(int sig) { (void)sig; stop_flag = 1; }
static void *thr_timed(void *p)
{
	struct targ *t = p;
	struct timespec t0, t1;
	double ns;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	do {
		t->bad += run_check(1000, &ns);
		t->calls += 1000;
		clock_gettime(CLOCK_MONOTONIC, &t1);
	} while (!stop_flag && (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9 < t->secs);
	return NULL;
}
static void *thr(void *p)
{
	struct targ *t = p;
	double ns;
	t->bad = run_check(t->n, &ns);
	return NULL;
}

int main(int argc, char **argv)
{
	const char *sel = getenv("LPT_FN");
	if (sel && !strcmp(sel, "target32")) fnp = (void *)target32;
	else if (sel && !strcmp(sel, "targetp")) fnp = (void *)targetp;
	if (argc >= 4 && !strcmp(argv[1], "timed")) {
		int t = atoi(argv[2]);
		long bad = 0, calls = 0;
		pthread_t th[64];
		struct targ a[64];
		if (t > 64) t = 64;
		signal(SIGTERM, on_term);
		for (int i = 0; i < t; i++) { memset(&a[i], 0, sizeof(a[i])); a[i].secs = atof(argv[3]); pthread_create(&th[i], NULL, thr_timed, &a[i]); }
		for (int i = 0; i < t; i++) { pthread_join(th[i], NULL); bad += a[i].bad; calls += a[i].calls; }
		printf("%s %ld bad over %ld calls in %d threads\n", bad ? "FAIL" : "ok", bad, calls, t);
		return bad ? 1 : 0;
	}
	if (argc >= 4 && !strcmp(argv[1], "forkonly")) {
		int k = atoi(argv[2]), failed = 0;
		long n = atol(argv[3]);
		for (int i = 0; i < k; i++) {
			pid_t p = fork();
			if (p == 0) { double ns; _exit(run_check(n, &ns) ? 1 : 0); }
			int st;
			waitpid(p, &st, 0);
			if (!WIFEXITED(st) || WEXITSTATUS(st))
				failed++;
		}
		printf("%s %d/%d fork-only children failed\n", failed ? "FAIL" : "ok", failed, k);
		return failed ? 1 : 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "check")) {
		double ns;
		long bad = run_check(atol(argv[2]), &ns);
		printf("%s %ld bad, %.1f ns/call\n", bad ? "FAIL" : "ok", bad, ns);
		return bad ? 1 : 0;
	}
	if (argc >= 4 && !strcmp(argv[1], "threads")) {
		int t = atoi(argv[2]);
		long n = atol(argv[3]), bad = 0;
		pthread_t th[64];
		struct targ a[64];
		if (t > 64) t = 64;
		for (int i = 0; i < t; i++) { a[i].n = n; pthread_create(&th[i], NULL, thr, &a[i]); }
		for (int i = 0; i < t; i++) { pthread_join(th[i], NULL); bad += a[i].bad; }
		printf("%s %ld bad over %d threads\n", bad ? "FAIL" : "ok", bad, t);
		return bad ? 1 : 0;
	}
	if (argc >= 4 && !strcmp(argv[1], "fork")) {
		int k = atoi(argv[2]), failed = 0;
		for (int i = 0; i < k; i++) {
			pid_t p = fork();
			if (p == 0) {
				execl("/proc/self/exe", argv[0], "check", argv[3], (char *)NULL);
				_exit(127);
			}
			int st;
			waitpid(p, &st, 0);
			if (!WIFEXITED(st) || WEXITSTATUS(st))
				failed++;
		}
		printf("%s %d/%d children failed\n", failed ? "FAIL" : "ok", failed, k);
		return failed ? 1 : 0;
	}
	fprintf(stderr, "usage: lpt check N | threads T N | fork K N\n");
	return 2;
}
