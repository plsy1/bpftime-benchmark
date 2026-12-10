# endbr_emu: bare-metal switch for the x86 uprobe endbr64 single step (2026-12-10)

Goal: measure, on the NUC's running Debian kernel (6.12.113+deb13-amd64, no reboot), the in-application cost of the
uprobe single-step of a probed endbr64, by switching the kernel to emulate it as a NOP (same decision as
/home/y/src/vmkernel/endbr-emulate.patch). Plan and safety layers: paper-drafts/atc-2027/notes/plan-endbr64-vm-20261210-zh.md.

Why not livepatch: kpatch-build 0.9.10 (Debian) and upstream master refuse CONFIG_X86_KERNEL_IBT=y.
Instead kmod/endbr_emu.c: a kretprobe on arch_uprobe_analyze_insn; when enable=1 and the analysed insn is exactly
f3 0f 1e fa with ops == default_xol_ops, it rewrites the arch_uprobe to what branch_setup_xol_ops does for a 0x90 NOP
(branch_xol_ops, opc1 0x90, ilen 4, offs 0). Attach-time only; probe hits run stock kernel code. Addresses of the two
static ops tables come from /proc/kallsyms as parameters and are checked (symbol+0x0 and their function pointers);
no indirect calls in the module (IBT). Parameters: enable (0644), analyzed / converted / missed (0444).
Load: insmod kmod/endbr_emu.ko default_xol_ops=0x... branch_xol_ops=0x... [enable=1]. Unsigned: taints O|E (12288).

Files: dl/ (Debian 6.12.113-1 source package, sha256 matches the .dsc), src/ (extracted), patch/ (kpatch attempt),
kmod/ (module; endbr_emu.c.v1 = first version), test/lpt.c (correctness program), vm/ (stock-kernel VM: initramfs with
9p modules, vm-run-stock.sh = vmkernel/vm-run.sh with -kernel /boot/vmlinuz-6.12.113+deb13-amd64 and host root RO,
guest scripts lp-test{,2,3,4,5}.sh, out/t1..t5), review-20261210.json (two independent reviews).

VM validation (QEMU/KVM, same stock kernel binary, host network unchanged before/after every boot; KVM on a 6.12 host
does not expose CET, so IBT was NOT exercised in the guest: static check only, verify dmesg on the host):
- t1: single step 2.75-3.08 us/call vs emulated 0.36 (uprobe) / 0.53 (uretprobe); 0 bad; threads; attach/detach x30;
  load/unload x30; bad parameters refused. (fork test was empty: bpftrace -c filters by pid.)
- t2: fork+exec under a system-wide probe (hits = 10x20000, 0 bad), loaded and not; a probe attached before load
  stays single-stepped, a new attach after load is emulated.
- t3 (v2 module, resident with enable switch): enable=0 single step, enable=1 emulated; audit by kprobes:
  branch fields (ilen 4, opc1 0x90, offs 0) on every hit, IP advances exactly 4, arch_uprobe_pre_xol 0 when emulated
  and = hits when single-stepped; negative controls not converted (endbr32 entry: single step; push entry: kernel's
  own push emulation; target+4 pushfq: single step); 6 CPUs hitting at once; fork without exec (nginx worker style);
  rmmod while a converted probe keeps firing (0 bad, stays emulated: ops point at kernel rodata).
- t4/t5: in-table addresses (+8) refused with a log line; 30 attach/detach cycles while 6 threads hit target:
  analyzed +30, converted +30; enable toggled per attach: analyzed +20, converted +10; 23.0e9 verified calls, 0 bad;
  missed 0 throughout; no WARNING/BUG/Oops/control-protection in dmesg; tainted 12288 only.
