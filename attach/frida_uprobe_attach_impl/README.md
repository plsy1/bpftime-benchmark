# Frida uprobe attach implementation

## Implementation notes (moved from CLAUDE.md)

These sections were moved verbatim from the repository's `CLAUDE.md`, which keeps
the rules they explain.

### Uretprobe Stacks

`generate_stack` (behind `bpf_get_stackid` and `bpf_get_stack`) uses
`current_thread_gum_cpu_context` when `on_enter` set it and otherwise the CPU
context of `gum_interceptor_get_current_invocation()`, so stacks work in
uretprobes (memleak records its stacks there). `on_leave` does not set the
thread-local: in the agent each TLS access is a `__tls_get_addr` call, and
setting and resetting it cost every return about 5 ns (uretprobe +1.9%).

On aarch64 the non-fuzzy backtracer is a frame-pointer walk with the kernel's
`perf_callchain_user` result: the pc first (the probed function at entry, the
return address at return, as `regs->pc` in a kernel uprobe/uretprobe), then the
return address of each x29 frame record with its PAC stripped. At entry the
immediate caller is missing, as in the kernel. Records are read only within the
current thread's stack (`pthread_getattr_np`, cached per thread), must move
strictly upwards and 8-byte aligned, and a return address below the first page
or above the user VA limit ends the walk; never read through an unchecked x29.
Return addresses are stripped with `strip_code_pointer_auth` (XPACI when
`HWCAP_PACA`): `gum_strip_code_address` returns signed addresses unchanged on
Linux, and libc and the agent sign theirs. Do not write it as a naked asm
function: interprocedural optimization dropped the "unused" argument.
The gum accurate backtracer re-read ELF unwind data on every call (memleak
20k allocations/s) and stopped at PAC-signed return addresses. Other
architectures and the fuzzy option keep gum.

### Agent Work Is Invisible To Probes

The agent runs inside the traced process; its own calls must not reach the
probes (memleak reported ~250 agent allocations and two 8 MB thread stacks).
`agent_internal_section` (RAII `ignore_probes_on_this_thread`, frida attach
impl) covers `init_attach_ctx_from_handlers`, thread creation and `setenv`,
and every agent background thread (IPC, auto-refresh, detach) ignores probes
for its lifetime. Wrap any new agent-side work that allocates or calls hooked
functions on the host's threads. Allocations made before the agent takes over
(process start-up before `__libc_start_main`) stay invisible, unlike kernel
uprobes armed at exec. Gum's ignore skips listeners only: replacements
(override, ureplace) still run on an ignored thread.

A thread's Gum interceptor context (~100 KB, mostly the invocation stack) is
made on first use from Gum's dlmalloc heap, which grows with `mmap` while
holding its spin lock. Inside an invocation Gum sets its guard first, so a
probed `mmap` there goes straight through; `gum_interceptor_ignore_current_thread`,
`attach`, `detach` and `end_transaction` make the context without the guard.
With `mmap` probed (memleak), the probe then makes a context again and spins
on the lock its own thread holds: memleak hung every threaded run (agent
threads ignoring probes at start, 4d9b8a61). `ensure_gum_thread_context` makes
the context through one call of a function of our own that Gum hooks (attached
before the first probe, never detached); `ignore_probes_on_this_thread` and the
hook slot's Gum attach and replace call it first. It is Gum's hazard (any
thread's first unguarded context while `mmap` is probed); bpftime only avoids
it, Gum is not patched. Gum still frees a context at thread exit outside the
guard (if that free unmaps with `munmap` probed, it may recurse the same way;
not seen, not handled). Test:
"Fresh threads can ignore probes while mmap is probed" (32 threads, child
process with a 20 s bound; hangs without the anchor call).

### Detaching Uprobes While The Process Runs

The Frida attach impl never asks Gum to detach or revert while the process
runs. Each of the three steps of a Gum detach crashed a thread calling the
function at the time (`uprobe/detach-crash-20261104`; any SIGUSR1 detach or
tool exit under load, official too):

- Gum restores the first instructions over its 16-byte redirect
  (`ldr x16, [pc+8]; br x16; .quad on_enter`, a `gum_memcpy`) while other
  threads may execute them: a thread that fetched the old `ldr` loads the
  restored instructions as its jump target (SIGBUS). Unchanged in current Gum.
- Gum 16.1.2 frees a detached listener's entry while other threads iterate the
  entry array (`gum_function_context_remove_listener`; deferred since frida-gum
  17.24.0).
- bpftime freed the attach (its callback) and the agent the program while
  callbacks still ran them.

Instead each hooked function has a `frida_hook_slot` (`frida_hook_slot.hpp`)
for the life of the process: Gum's enter listener (and a leave listener once a
uretprobe came, the replacement once an override came) stays attached, and
bpftime swaps the slot's `dispatch`. Republishing waits for a grace period
(`frida_probe_grace.hpp`: per-thread counters odd inside a callback,
`membarrier(MEMBARRIER_CMD_PRIVATE_EXPEDITED)`, wait for odd counters to move),
so `detach_by_id` returns only when no callback can still run the attach; the
agent frees programs after it. With nothing attached the slot is parked: the
redirect's literal (one aligned 8-byte store, or the low word when the literal
is unaligned and both targets share the high word) or its single `b` is
pointed at Gum's on-invoke code (the displaced first instructions, then back
into the function), so calls bypass Gum; both targets are valid at any moment.
The unaligned case relies on the core: the thread's `ldr x16` of an unaligned
literal is an 8-byte load that the architecture makes single-copy atomic only
per byte before FEAT_LSE2 (Armv8.4; the Orin is Armv8.2), so a torn low word
is allowed, though not seen (4,200 park/unpark cycles under four callers;
review 2026-11-05). `parked` follows Gum's store, also when restoring the
page's protection fails afterwards (it did not then, and the next republish
skipped the patch), and the first slot holds an interceptor reference for the
life of the process (Gum disposing it would restore the functions under the
slots).
The on-invoke address comes from `gum_interceptor_replace`'s
`original_function`, for a replacement installed and reverted inside the
transaction that first hooks the function (Gum writes the redirect when that
transaction ends, so the replacement is unreachable). The code page is patched
with `gum_memory_patch_code` (RWX pages only).

Costs: a function once hooked keeps Gum's context; parked it costs the
redirect and the displaced instructions (the test function: 157M calls/s
parked against 231M native on one thread, 1,317M against 1,380M on six; the
Gum path with only an empty listener was 5.2M and 1.1M). Gum's 8-byte form
(`adrp; br`), deflectors and x86 are not parked: they keep Gum's path after a
detach. Unparked with a past uretprobe, every call traps its return even in a
uprobe-only session; a past override keeps the replacement, which calls the
original through `__bpftime_frida_attach_manager__override_handler`'s
forwarder: five integer arguments, no floating-point or struct arguments or
returns. Before, only an active override routed calls through it; now a later
uprobe or uretprobe session on a once-overridden function does too (parked, it
is bypassed). Not tested; a register-preserving forwarder or a checked revert
would remove it. Callbacks pay one TLS access and two stores for the grace period.
The counter's flip is decided on its parity with idempotent stores, so a
signal handler's callback between the depth change and the store runs inside
the grace period (deciding on the depth let it run outside; review
2026-11-05). Known limits of the grace period, not fixed: `synchronize()`
waits without bound on a counter that cannot move (a thread that left a
callback by `siglongjmp`; a raw `clone(CLONE_VM)` child without `CLONE_SETTLS`
killed inside a callback leaves its parent's counter odd), and a reader whose
signal handler forks while `synchronize()` holds `registry_mutex` waiting for
it deadlocks in the fork prepare handler; a callback blocked indefinitely
blocks the detach. `membarrier_registered` is fixed at load: if
`MEMBARRIER_CMD_PRIVATE_EXPEDITED` starts failing later (a seccomp filter
installed after the agent), the writer falls back to a fence while readers
keep only a compiler fence, and the grace period is unsound. And the agent
frees all programs after `destroy_all_attach_links` even when a link failed
to detach (it stops at the first failure; the Frida impl always returns 0,
the syscall impl only fails for unknown ids, so it is not reached today).
The replacement runs the dispatch's `override_attach`, never the owner's
`user_attaches`, which `detach_by_id` shrinks before republishing: a call in
between found no override and threw out of Gum's replacement, whose caller has
no unwind information (SIGABRT, 3/3; review 2026-11-05). What the program sets
(`bpftime_set_retval`) is that call's own state, captured by the thread's
override callback, which is restored afterwards: it was a field of the shared
entry, so a thread could return another's value (68,951 of 4.06M calls with four
threads when the program went on after setting it). Nothing escapes the
replacement: an exception logs and calls the original.
Slots are keyed by the address Gum instruments: `gum_interceptor_resolve`
follows a leading jump (a `b` thunk, a PLT-style stub) unless the address is
hooked already, so a probe on `foo: b bar` is a listener on `bar`'s context.
With a slot per address, detaching `bar`'s probe parked `bar`'s slot and
`foo`'s probe, still attached, never fired again (review 2026-11-05). The slot
lookup now follows the jumps the same way
(`gum_arm64_reader_try_get_relative_jump_target` and its x86 twin, in
libfrida-gum but not in the devkit header, at most 8 hops), so both are owners of one slot and its dispatch holds both
attaches; calling either runs both, as Gum did. Test: "A probe on a thunk
keeps firing after its target's probe is detached" (fails without the
lookup).
The attach-time window remains: a function's first hook can kill a thread
running it. Gum 16.1.2 writes the redirect in place and on Linux stops no
thread (with RWX pages it makes the page RWX and writes; its suspension, a
SIGSTOP of the whole process, is only for systems without RWX). Its arm64
writer stores `ldr x16, [pc+0]` (offset 0 until the literal is placed), then
`br x16` and the literal, then fixes the `ldr`'s offset: a thread entering
before the fix loads the two instruction words and branches to them, SIGSEGV
at 0x1f020058000010 (x16 0xd61f020058000010; ...050 when the fix landed
between the fetch and the load). frida-gum main (read 2026-11-09) is the
same: the writer's order is unchanged, and on Linux `gum_memory_patch_code_pages`
takes its RWX branch, which writes in place without stopping threads (only the
branch for systems without RWX writes a copy and suspends them), so upgrading
Gum does not close it. It is not a detach: the three detach tests started their callers
before the first attach and failed in 21 of 100 full test-binary runs (11-08:
also 3 of 16, 5 of 20), every crash with that x16, which only Gum's first
write of the redirect can leave (a park or unpark stores the literal whole),
and those whose cycle was recorded in the first one (a build with a handler
printing the registers; results `uprobe/frida-detach-crash-20261108`). They now hook their function once
before starting the callers (`hook_before_callers`; the slot keeps the
redirect): 0 of 150 runs. Rate: 5-10% of first hooks under four callers in
those tests, 17 of 700 in the hidden "First hook of a function while threads
call it" (`[attach-window]`; while the window exists it fails but in about 1
run of 130, when all 200 children survive; Gum set up in the parent first, as
in the full binary: with Gum set up in the child itself, 0 of 300 were
killed). Hooking first also took out of the detach test what its old order
covered as well: Gum adding the leave listener to a hooked function while
threads run it (`gum_function_context_add_listener`'s copy of the entries,
freed when a plain read of `trampoline_usage_counter` sees 0); an injected
agent adding a uretprobe to a function it probes already does this. Not
covered now, and no crash was traced to it. Exposed: any first hook of a function other threads are
running, which is `bpftime attach <pid>` (the agent injected into a running
process) and an agent loaded later than the application's threads started; an
agent preloaded at start hooks before them. Not done, the ways around it:
bpftime writes the redirect itself in an order whose every state is valid (one
aligned 4-byte `b` at the entry to a detour within 128 MB holding the relocated
first instructions, the rest of the redirect while no thread can reach it, the
`ldr` over the `b` last), knowing that no thread is between the first and the
fourth instruction (a signal to each thread reading its pc, again while one
is); or stopping every thread with a signal around Gum's write and moving a pc
inside the first instructions to Gum's on-invoke copy. Both need a signal of
bpftime's own and a fallback for threads that block it.
`frida_attach_impl` is not thread-safe: owners of one slot in two impls must
not change their attaches concurrently. Tests (the detach tests hook their
function before starting the callers; a child dies by its signal: the Catch
handler it inherited reported its crash as a fatal error of the parent's test
case): "Detaching probes while threads call the function keeps them running"
(SIGBUS 3/3 before; with a never-detached keeper listener but Gum detaches,
SIGSEGV 5/5; 11-09, Gum detaching and the slot dropped: SIGBUS 5/5,
`synchronize` returning at once: SIGSEGV 5/5), "Detaching an override while
threads call the function keeps them running" (SIGABRT with the live-vector
lookup, 5/5), "Concurrent override calls each return their own value" (fails
with the entry's fields), "No probe callback runs after its detach returned"
(SIGSEGV 3/3 with `synchronize` returning at once; 11-09 4 of 10, 3 of 10 in
the old order: parking a slot's last attach makes two `mprotect` calls before
the swap, which the callbacks mostly finish within), "Probes attached again
after a detach run" (fails without the unpark), and the hidden "Hook cost
attached and parked".
