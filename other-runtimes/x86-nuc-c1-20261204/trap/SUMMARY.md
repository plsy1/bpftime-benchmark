# Kernel uprobe cost by probe site (2026-12-06, x86 NUC, Linux 6.12; reviewer A W1(c), Q2/Q3)
No written predictions: exploratory, testing reviewer A's hypothesis that the probed endbr64 is single-stepped out of line.
tb.c (gcc -O2 -fcf-protection=full): target = endbr64; lea; ret. target_push = endbr64; push %rbp; ...
trap-run.sh: empty bpftrace program at each site, measure lock, CPUs 2/4/6 at 3.5 GHz (tb on 2, bpftrace on 4),
5 rotated rounds, 2M calls each; trap-r5.csv.
| site | ns per call | cycles |
|---|---|---|
| none | 1.3 | - |
| entry (endbr64) | 1,392 (sd 5) | 4,870 |
| entry+4 (lea) | 1,392 (sd 6) | 4,870 |
| target_push entry (endbr64) | 1,399 | 4,895 |
| target_push+4 (push %rbp, emulated) | 479 (sd 1) | 1,675 |
| uretprobe on target (entry trap + return through the uretprobe system call) | 1,607 | 5,625 |
Reading: endbr64 and lea are single-stepped out of line (a second exception), push is emulated: an emulated first
instruction cuts a hit by 913 ns (65%). The paper's 1,110 ns at 4.4 GHz is the same ~4,880 cycles. SSL_read and
SSL_write begin with endbr64; sub $0x18,%rsp (not emulated either). sslsniff in nginx: 3 probed calls per request,
each an entry plus a return (~1.6 us), 2.4 us per event, as Figure 1's kernel hook stage (2.48 us/event).
Estimate (not measured): a kernel emulating endbr64 as a NOP would save ~0.9 us per call, ~1.4 us per event, and
leave checked Tern near 1.02x the batched kernel on x86 instead of 1.24x.
