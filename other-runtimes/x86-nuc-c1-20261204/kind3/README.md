# Kind 3 by the kernel's fault report (x86 NUC, 2026-12-09; reviewer B W1/G1, reviewer A W4)
Predictions PREDICTIONS-k3.md (sha 0d0e43d4..., 23:31 12-08, before building or running; verified OK).
Build Dsigpc (bpftime-x86-runs/paper-20261124/builds/dsigpc): Tern ladder/dall-a8888d42 @ ffd8e69b + the uncommitted
patch dsig.diff (sha of the diff 158998f3...; the worktree was restored after the build). Same cmake options as dallpc.
BPFTIME_PROBE_READ_SIGNAL=1: a checked probe read is a memcpy inside a window guarded by SIGSEGV/SIGBUS handlers
installed at agent load; a fault in the window siglongjmps out (-EFAULT, destination zeroed), any other fault goes to
the previous disposition. Switch off: process_vm_readv, as Dallpc.
The victim's probed function was lengthened after the predictions (a 7-byte function is too short for Frida); nothing
else changed.

## Safety (run_safety.sh, summarize_safety.py; out/)
| leg | ptrs (100 rounds of valid, NULL, unmapped, PROT_NONE, kernel address, valid) | ownfault | hostlate |
|---|---|---|---|
| kernel uprobe | survives; valid 200 x ret 0 + right bytes; 400 x -EFAULT | rc 139 | rc 0 |
| Dsigpc, process_vm_readv | same | rc 139 | rc 0 ("no host handler") |
| Dsigpc, signal | same | rc 139 (own fault still fatal) | rc 7: the host's handler, installed after the agent, got the probe's fault |
strace: process_vm_readv 1,000 calls with the switch off, 0 with it on (4 rt_sigaction). S1-S3 held.

## Cost in nginx (harness session K3-20261209-try1, 16 B, policy M, n = 20; analysis.txt via harness/analyze_k3.py)
| leg | / batched kernel | extra us/event |
|---|---|---|
| Tern unchecked (Dall) | 1.358 [1.352, 1.364] | 1.019 |
| Tern, process_vm_readv checks (Dallpc) | 1.233 [1.228, 1.237] | 1.586 |
| Dsigpc, switch off | 1.233; vs Dallpc 0.9997, TOST 90% [0.992, 1.007]: equivalent | 1.589 |
| Dsigpc, signal checks | 1.352 [1.344, 1.359]; vs unchecked 0.9956 [0.990, 1.002], +0.025 us [-0.009, +0.059] | 1.044 |
| Dsigpc, careful + notification + signal checks | 1.336 [1.330, 1.342] | 1.111 |
| batched kernel | 1 | 3.023 |
Signal checks vs process_vm_readv, same binary: 1.097x, -0.545 us/event. C1-C4 held.
Audit: every leg delivered or reported (unreported 0 for Tern legs; kernel 2).

## Reading
A safe probe read through the kernel's own fault report costs nothing measurable (within 0.06 us/event of no checks),
where process_vm_readv costs 0.55-0.57 us/event (9% of throughput). Condition: the host must not install its own
SIGSEGV handler after the agent without chaining (JVMs, Go, sanitizers do), or the probe's fault reaches the host.
Semantics: like process_vm_readv it faults in mapped but non-resident pages, where bpf_probe_read_user returns -EFAULT.
With it, Tern's most exact configuration (careful + notification + safe reads) serves 1.336x the batched kernel on
x86 (stock 6.12, endbr64 single-stepped); against the endbr64-emulating kernel (VM) the unchecked ratio is 1.11x, so
about 1.09-1.10x was expected there; measured 12-09 in the VM: 1.101x (signal), 1.086x (careful + notification
+ signal); see /home/y/src/vmkernel/README.md.
