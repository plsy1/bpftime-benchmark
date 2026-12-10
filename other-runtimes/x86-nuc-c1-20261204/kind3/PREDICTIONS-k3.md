# Predictions: kind 3 by the kernel's fault report (2026-12-08, written before building or running; reviewer B W1/G1,
# reviewer A W4)
Change: Tern (ladder/dall-a8888d42 @ ffd8e69b) + uncommitted patch (runtime/src/bpf_helper.cpp, saved as
dsig.diff in the build dir): BPFTIME_PROBE_READ_SIGNAL=1 makes a checked probe read a plain memcpy inside a window
guarded by SIGSEGV/SIGBUS handlers installed at agent load (SA_SIGINFO|SA_NODEFER|SA_ONSTACK); a fault in the window
siglongjmps out and the helper returns -EFAULT with the destination zeroed; a fault outside goes to the previous
disposition (its handler, or default restored and the fault taken again). Build Dsigpc = checks on, same flags as
dallpc. Switch off = process_vm_readv as Dallpc.

## Safety (victim.c + sig_u.bpf.c through hrtool; agent preloaded)
S1 ptrs mode, signal backend: survives (exit 0); 600 records; per round the valid pointer reads its 8 bytes (ret 0)
   and NULL, unmapped, PROT_NONE and the kernel address return -EFAULT (-14) with word 0. Same with the switch off.
S2 ownfault mode, signal backend: the process dies of SIGSEGV (status 139 / signal 11), as without the agent.
S3 hostlate mode: with the signal backend the host's handler, installed after the agent, receives the probe's fault
   (exit 7, "host handler"): the known failure mode. With the switch off: exit 0, "no host handler".

## Cost in nginx (bare metal, harness session, 16 B, policy M, n = 20 in two rounds, legs B, Kb, Dall, Dallpc, Dsigpc,
Dsigpc+SIGNAL, Dsigpc+CAREFUL+SECCOMP_NOTIFY+SIGNAL)
C1 Dsigpc (switch off) / Dallpc: equivalent within +-1.5% (TOST).
C2 Dsigpc+SIGNAL vs Dall (unchecked): -0.05 to +0.03 us/event (ratio 0.99-1.01): the guard costs a few ns per read.
C3 Dsigpc+SIGNAL / Kb in [1.33, 1.38] (Dall/Kb 1.36 in U1), against Dallpc/Kb about 1.24.
C4 Dsigpc+CAREFUL+NOTIFY+SIGNAL / Kb in [1.30, 1.36] (U1: unchecked careful+notification 1.334).
Reading fixed in advance: if S1-S2 and C2 hold, kind 3 has a safe option at almost no cost per read that uses the
kernel's fault report (the kernel's help, not an export), with S3 as its condition (the host must chain or not install
a handler later). The paper's "the tax consumes most of the rest" on x86 then depends on choosing process_vm_readv.
