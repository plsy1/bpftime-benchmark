/* loaded by late.c with dlopen after start: one raw system call (same code as late.c's JIT page) */
long late_raw3(long nr, long a, long b, long c) {
    long r; register long r10 __asm__("r10") = 0;
    __asm__ volatile ("syscall" : "=a"(r) : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10) : "rcx", "r11", "memory");
    return r;
}
