# Text Segment Transformer

This component modifies the executable code (text segment) of a process to intercept system calls for bpftime.

## Overview

The Text Segment Transformer rewrites all `syscall` instructions in the program's memory to redirect them to a custom handler. This allows for transparent interception of all system calls without requiring kernel modifications.

## Core Components

- **Text Segment Transformer**: Rewrites executable memory to intercept syscalls
- **Agent Transformer**: Dynamic agent that can be injected into a process to enable syscall interception

## How It Works

1. **Memory Mapping**: The transformer maps a special page at address 0x0 with execute permission
2. **Code Redirection**: It scans all executable memory regions in the process and rewrites `syscall` instructions to jump to the handler
3. **Syscall Dispatch**: When a syscall is executed, it's redirected to the handler function which can:
   - Process the syscall arguments
   - Call registered callbacks (e.g., eBPF programs)
   - Optionally execute the original syscall
   - Return the result to the calling code

## Architecture Details

### Memory Layout

The transformer sets up a special memory layout:
- Maps the first page (0x0) as executable
- Fills the first part with NOPs to preserve the behavior of null pointer dereferences
- Places a jump sequence at a known offset that redirects to the syscall handler

### Syscall Hooking

When a syscall instruction is found in an executable page, it's replaced with:
```asm
call rax  ; Call instruction that jumps to the handler via a register
```

The handler then:
1. Saves the original syscall arguments
2. Converts them from syscall ABI to C function call ABI
3. Calls the dispatch function
4. Converts the result back to syscall ABI format
5. Returns to the original code

## Usage

There are two ways to use the transformer:

### 1. Preload Method

```bash
# Set environment variables
export AGENT_SO=/path/to/bpftime-agent.so
LD_PRELOAD=/path/to/bpftime-agent-transformer.so your_program
```

### 2. Frida Injection

The transformer can also be injected into a running process using Frida.

## Integration with Syscall Trace Attach Implementation

The Text Segment Transformer works together with the Syscall Trace Attach Implementation:

1. The transformer intercepts syscalls at the instruction level
2. It redirects them to the syscall handler
3. The handler calls into the syscall trace implementation
4. The implementation dispatches to registered eBPF programs
5. Results are passed back through the chain 

## Implementation notes (moved from CLAUDE.md)

These sections were moved verbatim from the repository's `CLAUDE.md`, which keeps
the rules they explain.

### aarch64 System Call Rewriting

`attach/text_segment_transformer` intercepts system calls by rewriting code
(the `bpftime start -s` / transformer path). x86 uses zpoline (`syscall` ->
`call *%rax` into a page at address 0); aarch64 cannot (instructions must be
4-byte aligned and `bl` overwrites x30), so each `svc #imm` becomes `b gate`
to its own 32-byte gate in a trampoline region mapped within the +-128 MiB
reach of `b` (`MAP_FIXED_NOREPLACE`, closest free gap), after svc-hook
(Middleware 2025) and ASC-Hook. The gate saves only x16/x17 on the stack and
passes its own address (`adr`); `syscall_hooker_asm` saves x0-x30, NZCV, FPSR,
FPCR and q0-q31 (a 784-byte frame, on the thread's hook stack: below), calls
`syscall_hooker_cxx`, restores everything (x0 = result; FPCR written back
only if the hook changed it, as the kernel preserves it and a write can
serialize) and branches to the gate's return stub, which restores x16/x17 and
branches to the site + 4. The kernel preserves every register but x0 across `svc`, so nothing
may be clobbered: svc-hook's x6/x14/x15 scratch registers and unsaved SIMD
registers would corrupt callers. `rt_sigreturn`, `clone` and `clone3` take the
gate's direct stub: all registers and sp restored, `svc` issued in the gate,
plain `b` back, so a child on a fresh stack never returns into C frames (they
are not traced, as on x86). glibc returns from signal handlers through the
vDSO's `__kernel_rt_sigreturn` (never rewritten); musl and Go use their own restorer, covered by a test.

The hook runs on a stack of its own per thread (`bpftime_hook_stack`, initial-
exec TLS read by the asm: 128 KiB above a 64 KiB guard, mapped with the hook's
own system calls at the thread's first traced call, which still runs on the
caller's stack). A thread exiting through the hook (`SYS_exit`, in the
special-call bitmap) is on its stack until the kernel takes it down, so it only
offers it (a lock-free table of 256): a later thread's allocation takes it once
the exited thread is gone (`tgkill(pid, tid, 0)`: ESRCH; a reused tid only
delays it). Before, every thread ever created left two mappings and at least a
page behind (16,384 threads: 84 -> 32,854 mappings; at the stock
`vm.max_map_count` of 65530 the process's own mmap and pthread_create fail at
about 32k; review 2026-11-05). Not offered: a stack marked `shared`, and one
the exiting thread did not map (`owner_tid`): a vfork-style child exits on its
parent's TLS, and a clone with `CLONE_VM` and no `CLONE_SETTLS` maps the
parent's stack first, so it is the parent's. Threads exiting through code
that is not rewritten, or with the table full, leave theirs mapped. Tests:
"hook stacks of exited threads are used again" (2,000 threads, 110 mappings
before and after; 4,110 without the reuse), "a vfork child's exit leaves its
parent's hook stack alone" (SIGSEGV without the owner check). Below
the application's sp it writes 32 bytes (the gate's x16/x17, then x0/x1 while
it switches). It wrote 880 bytes with no agent callback, 1,376 with the agent,
18,144 with a program attached (the LLVM JIT allocas 32 local-call levels of
512 bytes plus a call stack on every run), while Go makes its system calls on
goroutine stacks (2 KiB to start, about 900 bytes guaranteed below sp, no
guard page): every dynamically linked Go program crashed once the agent was
loaded, programs or not (neighbouring goroutines' frames overwritten:
"unknown caller pc", "unexpected fault address", SIGSEGV). The frame stays on
the current stack when the thread has no hook stack yet, when sp is already on
it (the hook's own calls, a handler without an alternate stack interrupting a
hooked blocking call: below the live frames) and when the top frame is live
and sp is elsewhere (a handler on the application's sigaltstack, as Go's
always are: the top holds that frame). The top frame is live while bit 0 of
its slot (the stack's last word, `hi - 8`) is set: the slot is written after sp
moves onto the hook stack and cleared after the frame's last read, while sp is
still on it, so a handler arriving in between runs below on the hook stack or
finds the frame live, and one arriving before or after destroys nothing in use.
A TLS flag (`busy`) cleared before the epilogue read the frame back let a
sigaltstack handler's hooked call, in those 22 instructions, build its frame
over the one being read: the thread hung, or went on on the signal stack
(review 2026-11-05; a hang within 30 s in the test below with the clear moved
back). The tests before the switch use no flags (NZCV is saved later). The
frame's slot at 776 holds the application's sp (bit 0: switched, bit 3:
direct path), from which the unwind information computes the CFA; the saved
registers are described relative to sp, and the CFA from x0 for the
instruction before the slot is written and from x17 after it is cleared.
A frame can be left marked without its epilogue: a vfork-style child
(`posix_spawn`, `system`, Go's `os/exec`: `CLONE_VM` without `CLONE_SETTLS`)
shares its parent's TLS and hook stack and execs or exits inside a hooked
call, and a handler can `siglongjmp` out of one. Afterwards every call of that
thread stayed on the caller's stack (32 -> 1272 bytes below sp; for Go with
programs, the 18 KB crash again). Now a marked top with sp off the hook stack
costs a `sigaltstack(NULL, &old)` (through `orig_syscall_direct`, the one
`svc` the scanner skips; 96 bytes below sp): on the signal stack
(`SS_ONSTACK`) the frame is live and the call stays; otherwise the frame was
abandoned and the call switches over it. It stays on an error, and on
`SS_DISABLE` in a thread that set an `SS_AUTODISARM` signal stack: inside such a
handler the kernel reports the stack disabled and drops the `SS_AUTODISARM` bit
too (`sas_ss_reset`), exactly as with no signal stack, so the hook records the
flag itself (`autodisarm` in the TLS block: from the thread's hooked
`sigaltstack` calls, now in the special-call bitmap, and a query at its first
hooked call); with that flag missing the case crashed (SIGSEGV). An
`SS_AUTODISARM` stack set by code that is not rewritten, after the thread's
first hooked call, stays unknown. It also stays, for good, once the thread made
a clone whose child runs at the same time on its TLS (`CLONE_VM` without
`CLONE_VFORK` or `CLONE_SETTLS`, or clone3 flags not readable: `shared`). The cost of telling: a handler without an
alternate stack that moves to a stack of its own (`swapcontext`) while a frame
is live and makes a hooked call there is taken for an abandoned frame and
overwrites it (with `busy` it stayed); no runtime checked here does that (Go
returns from its handler before switching). Cost: 39 instructions, 14-15 cycles per hooked call (write: 397 -> 406
ns rewritten, agent dispatch 426 -> 436 ns; results
`syscall/realapps-20261102/hook-perf`). Tests: "a hooked call uses only a few bytes of the caller's stack", "a
handler on an alternate stack leaves the hook's live frame alone", "a handler
on the hook stack builds its frame below the live one", "handlers on an
alternate stack interrupting the hook leave its frame intact" (about 340k
signals, nearly all landing in the hook, each unwound from the handler back to
the interrupted loop; it cannot single out the few instructions with their own
CFA rows, which were checked with `llvm-dwarfdump --eh-frame`), "the hook stack
is used again after a frame on it is abandoned" (`posix_spawn`, `system`,
`vfork`, `siglongjmp` from either stack), "a handler on an auto-disarmed signal
stack leaves the hook's live frame alone"; end to end with Go,
results `syscall/realapps-20261102`. A raw `CLONE_VM` thread without
`CLONE_SETTLS` shares its creator's TLS and hook stack (not covered).
Frida uprobes on Go functions still run programs (18 KB) on the goroutine
stack.
Sites are found per executable mapping by its ELF file's `SHF_EXECINSTR`
sections (no constants of a shared segment taken for code). Mappings without
section headers (anonymous code, unreadable files) are skipped and counted in
the log unless `BPFTIME_SYSCALL_REWRITE_ANON=1`: scanned word by word, a
literal-pool constant equal to `svc #0` was rewritten into a branch.
The section table comes from the mapped file itself: a file renamed over or
unlinked under a running process (a package upgrade, then `bpftime attach`)
shows as "path (deleted)" and is opened through `/proc/self/map_files`
(needs `CAP_CHECKPOINT_RESTORE`, so root; otherwise skipped with a warning
naming the mapping); any other path must still have the mapped device and
inode (the device too: an inode number alone may exist on another filesystem
mounted over the path; test "a mapped file is the same file only with its
device and inode"). On btrfs the inode alone (`same_mapped_file`): maps
shows the superblock's device and stat the subvolume's anonymous one, so
every library there was skipped (test "a mapped file on btrfs is recognized
by its inode"). Not handled: overlayfs on kernels before `file_user_inode`
(6.8), whose maps show the underlying file's device and inode. Before, "(deleted)" mappings were always skipped
(untraced). `MAP_SHARED` executable
mappings are skipped: rewriting a writable file's mapping stored branches to
this process's gates into the file. Tests: "a deleted library is rewritten
from the mapped file when allowed" (rewritten as root, skipped otherwise),
"shared executable file mappings are not rewritten".
The vDSO's fallback `svc` sites (clock_gettime, clock_getres, gettimeofday:
CPU-time clocks always take them) are rewritten from its in-memory ELF image
(the write makes the process's own copy of the page), except
`__kernel_rt_sigreturn`, found by its dynamic symbol: unwinders recognize
signal frames by its code. `[stack]` and the transformer's own
`syscall_addr` are skipped.

`syscall_hooker_asm` and `call_orig_syscall` carry unwind information. The
hook frame's CFA is the application's sp at the svc; its return address
column is x17 (the gate's scratch register), a DWARF expression decoding the
gate's `b site + 4` at +16 from the gate address (x16, then its slot, then
x16 - x17 after the return offset is added), so the caller's frame is the
function that issued the svc with its own x30. Without it, unwinding stopped
at the hook: `pthread_cancel` of a thread blocked in a hooked read skipped
every destructor up to the thread start (glibc then longjmps there), and
backtraces from signal handlers stopped. The agent (dlmopen) has its own
libgcc_s: its frames' personality called that copy's `_Unwind_SetGR`, which
aborted on its never-filled register size table, so
`_bpftime__setup_syscall_trace_callback` unwinds once at setup, and
`syscall_callback` rethrows `abi::__forced_unwind` from its catch-all
(swallowing it aborts). Not covered: a cancel arriving while a program runs
stops at the JIT frames (no unwind information) and longjmps as before; the
gate stub itself has none either. Tests: "a thread cancelled in a hooked
blocking call runs its cleanups", "a cancel unwinds through a hook in another
namespace" (stand-in agent `test/fake_agent_unwind.cpp`; without the setup
unwind it aborts), "backtraces from a signal handler pass the hook", "the
hook's floating-point control changes do not reach the caller"; end to end
with the real agent: results `reviews-20261031/fixes/cancel-e2e`.
Each site is one aligned word store plus an I-cache flush; `svc` -> `b` is a
permitted concurrent modification. Failures (including restoring a page's
protection) skip the site or mapping and log; they never end the host. The asm lives in file-scope blocks
and `syscall_hooker_cxx` is `used`: LTO dropped them from executables.
Code that becomes executable later is rewritten when it is mapped:
after a hooked `mmap` of a file succeeds with `PROT_EXEC`,
`after_hooked_syscall` rescans just that range (inside the re-entrancy
guard, under `rescan_mutex`, which an atfork handler keeps from being
inherited locked), so a library loaded with dlopen is rewritten before it
runs (ld.so maps code executable from its file). Anonymous `mmap` and every
`mprotect`/`pkey_mprotect` to `PROT_EXEC` are rescanned only with
`BPFTIME_SYSCALL_REWRITE_ANON=1` (JIT code; a file mapped first without
`PROT_EXEC`, such as a text relocation, is not covered otherwise). The
decision is taken from the call's arguments: reading `/proc/self/maps` for
every JIT `mprotect` cost 190 us per call. The rescan runs inside ld.so's dlopen with
the loader lock held: never call `dl_iterate_phdr`, `dlsym` or `dlopen`
there. Trampoline regions are recorded and never scanned. The agent's
namespace is loaded inside an `unhooked_scope`, so its own libc stays
unrewritten; a library the agent itself dlopens later in its namespace
would be rewritten (it does not today). Gates of an unloaded library are
left mapped. Tests:
`bpftime_text_segment_transformer_tests` (aarch64; each case rewrites a
forked child): register preservation, arguments/results/override, threads,
fork/clone/posix_spawn, signals, own restorer.

### aarch64 Lazy System Call Rewriting (seccomp, research)

`BPFTIME_SYSCALL_LAZY=1` adds a fallback for `svc` the rewriting never saw
(JIT code without anonymous scanning, sites without trampoline space): after
the agent is loaded, `enable_lazy_rewriting` sets `no_new_privs` and installs
a seccomp filter on all threads (TSYNC) that allows `rt_sigreturn`, `clone`
and `clone3` by number (the gate's direct path), calls from
`call_orig_syscall`'s page and from the agent's namespace
(`namespace_code_ranges`, which must stay unrewritten), and turns every
other system call into SIGSYS. `on_sigsys` takes the site at `pc - 4` (the
kernel reports the address after `svc` and restores x0), gives it a gate
from a fixed pool of 64 KiB regions mapped near it with raw
`MAP_FIXED_NOREPLACE` probes, writes gate and branch through
`/proc/self/mem` (no protection change or `/proc/self/maps` read: with them
a first trap cost 90 us, now about 13 us), and sets `pc` back to the site,
which runs again through the gate and the normal dispatch; no BPF program
runs in the handler. With no gate it makes the call untraced and counts it.
Everything the handler does is raw system calls via `orig_syscall_direct`
(allowed by the filter) and fixed storage; code patching is serialized with
rescans by `patch_owner`, a spin lock that refuses its own thread (the call
is then made untraced). While active, the hook removes SIGSYS from
`rt_sigprocmask` sets and `rt_sigaction` masks and answers `rt_sigaction`
for SIGSYS itself, keeping the application's action without installing it (it runs for
SIGSYS that is not ours, below): a trap with SIGSYS blocked or ignored kills
the process. Costs: about
+60 ns per system call (the filter compares the instruction pointer, so
the kernel's per-number cache cannot skip it). Not for general use: the
filter cannot be removed and survives execve, where nothing handles SIGSYS,
so an exec-ed program would be killed at its first system call (a preloaded
`taskset` exec-ing its target died this way, rc 159). So while active the
hook refuses `execve` and `execveat` with EPERM and a warning naming the
path (read with `process_vm_readv`, a bad pointer logs "?"): `system`,
`posix_spawn` and shells fail visibly instead. Making exec work needs a
fixed-address allowed page plus a loader or a ptrace helper re-arming the
new image (as K23 does on x86, where SUD is cleared on exec); arm64 6.8 has
no SUD. Not done. Non-seccomp SIGSYS and the application's own SIGSYS handler
are not run; temporary masks of `ppoll`, `pselect6`, `epoll_pwait` and
`rt_sigsuspend` are not stripped of SIGSYS (a handler interrupting the wait
that reaches a never-rewritten `svc` is killed). Tests: `[lazy]` cases (first
trap rewrites once, threads trapping on one site, SIGSYS kept deliverable,
fork children, execve/fexecve/posix_spawn refused).

Fixed after an independent review (results `reviews-20261031`), each with a
`[lazy]` test that fails without it:
- `patch_owner` has atfork handlers (prepare takes it unless this thread
  holds it, the child clears it): a fork while another thread patched left
  the child's lock owned by a thread it lacks, and its first trap spun forever
  (8 of 20 children in the review).
- Enabling is refused (warning naming the thread) while any thread has SIGSYS
  in its `SigBlk` (`/proc/self/task/*/status`): the filter covers every
  thread, the unblock only the caller, and a thread that had blocked all
  signals died at its first trap.
- The handler has `SA_ONSTACK`: a trap's frame is about 5 KiB, and a thread
  with an alternate signal stack (every Go thread) takes it there.
- Allowed code ranges are compared as `[lo + 4, hi + 4)` (the kernel reports
  the address after the svc), and `call_orig_syscall`'s own svc is allowed
  exactly, not its page: an svc in an allowed range's last word trapped, and
  a relink putting `syscall_addr` in a page's last word (1 in 1024) would
  have trapped the hook's own calls into unbounded recursion.
- A process that may not write `/proc/self/mem` (not dumpable: setuid
  programs, daemons after `PR_SET_DUMPABLE 0`) rewrites with `mprotect`
  around the store instead, the page's protection read from
  `/proc/self/maps` with raw system calls; every trap was emulated untraced.
  The emulation path (no gate space) refuses execve too and sanitizes signal
  masks (`sanitize_signal_call`), counting refusals (reported by the next
  rescan; see below).
- `patch_lock` yields every 64 spins (a SCHED_FIFO spinner on the holder's
  CPU).

Fixed after the second review (results `reviews-20261031/rereview`):
- One set of transformer fork handlers (`install_transformer_fork_handlers`,
  registered once at setup) takes `rescan_mutex` and then the patch lock, the
  rescan's order. The patch lock's handlers were a second, later set, whose
  prepare glibc runs first: a fork racing a dlopen (rescan holding
  `rescan_mutex`, waiting for the patch lock in `install_region`) deadlocked
  within a second. Test: "lazy mode survives a dlopen racing a fork".
- Our filter's traps carry `SECCOMP_RET_DATA` `LAZY_TRAP_DATA` (0xb7e5,
  reported in `si_errno`; with several filters returning TRAP the kernel
  keeps the newest one's data). Any other SIGSYS goes to the application's
  action (`forward_sigsys`): its handler runs with the original siginfo and
  context (the x0 it sets is the call's result), `SA_RESETHAND` and its mask
  applied, SIGSYS left deliverable; with `SIG_DFL` (or `SIG_IGN` for a
  seccomp trap, which the kernel forces) SIGSYS is restored to its default
  and raised, ending the process as without bpftime. An action set before
  lazy mode starts is read then. `lazy_rewrite_site` refuses the hook's own
  svc and the allowed ranges. The handler took every seccomp trap as its
  own: the application's filter trapping the hook's own svc made it rewrite
  that svc into a branch to a gate, and the hook recursed until the stack
  overflowed (SIGSEGV instead of SIGSYS). Either install order works: the
  application's filter newer, its data wins at a new site (forwarded, the
  site stays unrewritten); ours newer, the site is rewritten and the hook's
  svc then traps with the application's data. An application filter using
  0xb7e5 as its data would be taken for ours. Tests: "lazy mode passes the
  application's seccomp traps to its handler" (both orders), "lazy mode
  leaves the application's untrapped seccomp SIGSYS fatal".
  The kernel decides from the installed action, ours, whether a call
  interrupted by a SIGSYS sent with kill restarts: whenever the
  application's action changes our handler is reinstalled (raw
  rt_sigaction, from its installed form) with the application's SA_RESTART
  (always for SIG_DFL and SIG_IGN); without it a read blocked under an
  SA_RESTART handler, or with SIGSYS ignored, returned EINTR (test "lazy
  mode restarts calls across a SIGSYS as the application's action"). Still
  different: with SIG_IGN natively nothing is interrupted, while calls that
  never restart (poll, epoll_wait, a relative nanosleep) return EINTR under
  our handler. The application's action is published whole (written into
  the next of eight copies, then made current): a plain array copied by one
  thread's rt_sigaction while another's handler read it could pair a new
  handler with old flags. `rescan_mutex` records its holder, and the fork
  prepare handler does not take it when the holder is the forking thread: a
  fork from the application's SIGSYS handler that interrupted a rescan (its
  filter trapping the rescan's open of /proc/self/maps) deadlocked (test
  "lazy mode lets the application's SIGSYS handler fork during a rescan").
- MAP_SHARED code is not patched (`site_in_shared_mapping`, counted in
  `shared_skipped` and made untraced each time): through `/proc/self/mem`
  (FOLL_FORCE) or `mprotect`, the branch to this process's gate landed in
  the file and in every process mapping it (the default mode skipped shared
  mappings since 3d7ada3d). The handler keeps the mapping it looked up last
  (a maps read is about 75 us, so a JIT mapping's first trap pays it once);
  every call that changes mappings (`mmap`, `mprotect`, `pkey_mprotect`,
  `munmap`, `mremap`, `shmat`, `remap_file_pages`) forgets it after the
  change is made, through the hook's out-of-line path (a bitmap of special
  numbers), its in_hook pass-through and the emulation path. Only
  mmap/mprotect used to reach the hook's: a MAP_SHARED file mremap-ed over a
  patched private JIT page was taken for that page and the next trap wrote
  the branch into the file. Tests: "lazy mode leaves shared code mappings
  unpatched" (memfd, RWX, MAP_SHARED), "lazy mode notices a shared mapping
  moved over patched code".
- execve calls the handler refused are reported by the next `rescan` (after
  an mmap or mprotect, which are not async-signal-safe) and counted in
  `execs_refused`. The next hooked call reported them: possibly an
  `rt_sigaction` in a signal handler that interrupted malloc, while logging
  allocates and takes locks. Test: "lazy mode reports refused execve outside
  signal handlers" (the signal sent from untraced code, so the handler's
  sigaction is the first hooked call after the refusal). A process that
  never maps code again after a refusal logs nothing (the count stays in
  `execs_refused`).
- The `mprotect` fallback (not dumpable) writes a gate that crosses a page
  (every 128th: header 16 bytes, gates 32) by unprotecting both pages, each
  restored to its own protection; it refused such gates, and their sites
  were made untraced. Test: "lazy mode rewrites in processes that are not
  dumpable" (130 sites).
- When enabling fails after the SIGSYS handler was installed (a thread
  blocks SIGSYS, the filter cannot be installed), the previous SIGSYS action
  is put back. Test: "lazy mode is refused while a thread blocks SIGSYS".
  `no_new_privs`, set before the filter, cannot be undone and stays.

Known limits of the aarch64 rewriting (documented, not fixed):
- A thread's first traced call, and a hooked call from a signal handler on
  an alternate stack while a hooked call of the same thread is live, still
  run on the current stack (about 1.4 KiB with the agent, 18 KB with a
  program): a sigaltstack near MINSIGSTKSZ can overflow.
- The gate's `stp x16, x17, [sp, #-16]!` needs a 16-byte aligned sp: hand
  written code issuing `svc` with a misaligned sp gets SIGBUS once rewritten.
- `mremap` moving rewritten code breaks the PC-relative `b` of its sites.
- `in_hook` (below) stays set if a signal handler `siglongjmp`s out of a hook
  that is running programs, or a vfork child sharing the thread's TLS is
  killed inside the hook: that thread's calls are then untraced. Jumping out
  of running programs is unsupported anyway (map locks may be held); a
  stack-pointer check instead would let handlers on an alternate stack
  re-enter the hook.
- Section-based scanning still matches data inside `SHF_EXECINSTR` sections
  (literal pools, constant tables some libraries keep in .text): a word
  equal to an `svc` encoding there (1 in 65536 random words) is rewritten.
- `run_callbacks` (syscall_trace_attach_impl.cpp) is `noexcept` and catches
  `...`: a forced unwind reaching it aborts ("exception not rethrown"). The
  LLVM JIT's frames have no unwind information, so with the default backend
  the unwind stops before it and the cancel ends the thread by longjmp, as
  documented above; an interpreter backend with full CFI would abort.
- `lazy_rewrite_site` reads the trapping word without checking it is
  readable: on Armv8.7 EPAN hardware an execute-only mapping would fault in
  the handler (Orin has no EPAN).

### System Call Hook Re-entrancy

`syscall_hooker_cxx` (both architectures) runs the hook at most once per
thread at a time: a thread-local, initial-exec flag (`in_hook`) sends any
system call the hook's own work makes through rewritten code straight to
the kernel, untraced, like the agent's other work. The system call itself
is made through `call_unguarded_syscall` (the "original" the agent gets
from `get_call_hook`), which clears the flag around it, so a signal handler
interrupting a blocking call is traced as usual. Without it a new thread's
first traced call crashed with programs attached: the agent's dynamic TLS is
allocated by ld.so with the main namespace's malloc, whose new arena reads
`/sys/devices/system/cpu/online` through the rewritten libc, which entered
the hook again before the TLS existed, until the stack overflowed (python3
with four threads under syscount). Keep the flag initial-exec: a dynamic TLS
access in the hook would allocate. Test: `system calls the hook itself makes
are not hooked again`. The guard costs 31 instructions per system call
(+5 ns rewritten, +7 ns with the agent and no program; dispatch without
programs 28 -> 35 ns over the untraced call). Keep `syscall_hooker_cxx`'s
common path a few instructions long: `mmap`, `mprotect` and `pkey_mprotect`
(the rescan) go to the out-of-line `hook_mapping_call`, and the real call is
`orig_syscall_direct` (hidden, no PLT). With the rescan inlined every call
saved ten registers and checked a stack canary (+43 instructions, +10 ns).

### x86-64 System Call Hook Registers

The zpoline hook (`syscall_hooker_asm`, x86-64) must leave every register as
the kernel would: only rax (the result), rcx and r11 change across `syscall`.
It saves rdi, rsi, rdx, r10, r8, r9 and restores them after the C entry, and
saves the vector state with XSAVE/XRSTOR (x87, SSE, AVX, opmask and AVX-512
components, mask 0xe7; area size from CPUID at `setup_syscall_tracer`, which
does not rewrite without OS-enabled XSAVE). It used to push the argument
registers only to pass them to C and return with whatever the C code left:
nginx under syscount crashed in `__libc_sigaction`, which reads its oact
pointer from r8 after the inline system call (the dispatch fast path also left
rdx changed with no program). The frame starts below the caller's 128-byte red
zone; only the 8 bytes the rewritten `call *%rax` stores at its top are lost.
`bpftime_xsave_area_size` is defined in the asm block: only the asm reads it,
and GCC's LTO removed a C++ definition with no C++ read (the link failed).
`setup_syscall_tracer` registers capstone's x86 architecture itself (frida-gum
opens only registered ones); callers such as the tests need not.
Tests: `test_syscall_rewrite_x86.cpp` with `regs_check_x86_64.S` (patterns in
the argument, callee-saved and xmm registers and the red zone, with and
without a hook; skipped without root and `vm.mmap_min_addr=0`).

### Agent Namespace And pthread Keys

The transformer loads the agent with `dlmopen(LM_ID_NEWLM)` so that the
agent's own libc is not rewritten. That libc numbers pthread keys from its
own table, but values live in the thread's shared `specific` array: the
agent's keys (GLib/Frida) and the process's got the same numbers, and a key
the process created later read the agent's pointer instead of NULL (nginx
under syscount aborted in OpenSSL's `ERR_clear_error`, "free(): invalid
pointer"). `load_agent_in_new_namespace` (`agent_namespace.cpp`) first takes
every free key below 32 in the process's libc and keeps them, loads libc
alone into the new namespace, takes every key there and releases the reserved
ones, then loads the agent into that namespace: the agent can use only the
reserved keys, the process only 32 and above. Keep the agent's range below 32:
those slots are stored in the thread descriptor, while higher keys use
second-level arrays that the thread's own libc frees at exit (an array the
agent's libc allocated would be freed by the process's). If the agent needs
more keys than were free, its `pthread_key_create` fails rather than sharing
a slot. Tests: `test_agent_namespace.cpp` (stand-in agent, keys created
before loading, threads using both).

Fork handlers have the same split: `pthread_atfork` in the agent registers
with the agent namespace's libc (`__register_atfork`), and the application
forks through the main libc, so none ran. Children kept the parent's cached
pid/tid (`bpf_get_current_pid_tgid`), wrote into the parent's perf producer
shard (torn records), used the parent's pid for probe read/write checks, and
kept stale cgroup, array binding and map usage state. Runtime code registers
through `bpftime::register_fork_handlers` (`runtime/src/fork_handlers.cpp`):
pthread_atfork as before plus a table, run by the agent's exported
`bpftime_agent_fork_hook`, which `install_agent_fork_hook` registers with the
main libc after loading (never twice: the namespace libc's copies do not run
on the application's fork). Use it instead of `pthread_atfork` in any code
the agent links, and only from a static initializer (as every caller does):
a child forked while another thread was between reserving and publishing an
entry inherits `published < reserved`, and a registration in that child would
wait for an entry nobody completes. Registering while the runtime loads
means a child never registers; the wait is also bounded (2^20 tries, then
pthread_atfork only: `published` never passes that entry, so it and every
later registration are missing from the table, and a dlmopen-ed agent's
fork hook would not run them). The array binding and map usage handlers used to
register at first use. Tests: "Fork handlers are registered before the first
array binding", "Fork handler registration returns over an unpublished
entry". Not covered: the agent namespace libc's own fork handling (its
malloc and stdio locks); a thread inside the agent's malloc at the fork
leaves the child's agent allocator locked. glibc 2.39 exports none of the
functions that would run it (`__run_prefork_handlers`, the malloc fork
locks are hidden; only `__libc_fork`, fork itself, is GLIBC_PRIVATE). Test:
"Fork handlers of an agent in its own namespace run in fork children"
(stand-in agent `test/fake_agent_fork.cpp`).
