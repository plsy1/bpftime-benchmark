// SPDX-License-Identifier: GPL-2.0
/*
 * endbr_emu: make x86 uprobes emulate a probed endbr64 (f3 0f 1e fa) as a NOP instead of
 * single-stepping it out of line. Measurement instrument for the paper (2026-12-10).
 *
 * Same decision as the in-tree patch (arch/x86/kernel/uprobes.c, branch_setup_xol_ops: treat
 * endbr64 like the 0x90 NOP), applied after arch_uprobe_analyze_insn() returns, by a kretprobe.
 * It runs only when a uprobe is first analyzed (attach time); probe hits never enter this module.
 * The switch is the 0644 parameter 'enable' (default off), read when a uprobe is analyzed, like the
 * in-tree patch's emulate_endbr; the module stays loaded across measurement legs. A uprobe keeps the
 * decision made when it was analyzed until it is freed (all consumers and pending uretprobes gone).
 *
 * The kernel's static ops tables are not exported. Their addresses come from /proc/kallsyms as
 * module parameters; the module never calls through them. It refuses to load unless each table's
 * function pointers resolve to the expected symbol names. Without user-space IBT (not enabled on
 * Linux) endbr64 has no architectural effect.
 */
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/uprobes.h>
#include <linux/ptrace.h>
#include <linux/kallsyms.h>
#include <linux/atomic.h>
#include <linux/string.h>

/* Copy of the private definition in arch/x86/kernel/uprobes.c (Linux 6.12). */
struct uprobe_xol_ops {
	bool	(*emulate)(struct arch_uprobe *, struct pt_regs *);
	int	(*pre_xol)(struct arch_uprobe *, struct pt_regs *);
	int	(*post_xol)(struct arch_uprobe *, struct pt_regs *);
	void	(*abort)(struct arch_uprobe *, struct pt_regs *);
};

static unsigned long default_ops_addr;
static unsigned long branch_ops_addr;
module_param_named(default_xol_ops, default_ops_addr, ulong, 0400);
module_param_named(branch_xol_ops, branch_ops_addr, ulong, 0400);

static bool enable;
module_param(enable, bool, 0644);

static atomic_t converted = ATOMIC_INIT(0);
static atomic_t seen = ATOMIC_INIT(0);
module_param_named(converted, converted.counter, int, 0444);
module_param_named(analyzed, seen.counter, int, 0444);

static const u8 endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };

struct ri_data {
	struct arch_uprobe *auprobe;
};

static int entry_handler(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	((struct ri_data *)ri->data)->auprobe = (struct arch_uprobe *)regs->di;
	return 0;
}

static int ret_handler(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct arch_uprobe *a = ((struct ri_data *)ri->data)->auprobe;

	atomic_inc(&seen);
	if (!READ_ONCE(enable) || regs_return_value(regs) != 0 || !a)
		return 0;
	if ((unsigned long)a->ops != default_ops_addr || memcmp(a->insn, endbr64, sizeof(endbr64)))
		return 0;
	/* What branch_setup_xol_ops() does for a 0x90 NOP: a jump with offset 0 over the insn. */
	a->branch.opc1 = 0x90;
	a->branch.ilen = sizeof(endbr64);
	a->branch.offs = 0;
	WRITE_ONCE(a->ops, (const struct uprobe_xol_ops *)branch_ops_addr);
	atomic_inc(&converted);
	return 0;
}

static struct kretprobe krp = {
	.kp.symbol_name	= "arch_uprobe_analyze_insn",
	.entry_handler	= entry_handler,
	.handler	= ret_handler,
	.data_size	= sizeof(struct ri_data),
	.maxactive	= 64,
};
module_param_named(missed, krp.nmissed, int, 0444);

static bool check_fn(const char *table, void *fn, const char *want)
{
	char buf[KSYM_SYMBOL_LEN];

	if (!fn) {
		if (!want)
			return true;
		pr_err("endbr_emu: %s: NULL, expected %s\n", table, want);
		return false;
	}
	sprint_symbol_no_offset(buf, (unsigned long)fn);
	if (!want || strcmp(buf, want)) {
		pr_err("endbr_emu: %s: %s, expected %s\n", table, buf, want ? want : "NULL");
		return false;
	}
	return true;
}

static int __init endbr_emu_init(void)
{
	const struct uprobe_xol_ops *d = (const void *)default_ops_addr;
	const struct uprobe_xol_ops *b = (const void *)branch_ops_addr;
	char buf[KSYM_SYMBOL_LEN];
	int ret;

	if (!default_ops_addr || !branch_ops_addr)
		return -EINVAL;
	sprint_symbol(buf, default_ops_addr);
	if (strncmp(buf, "default_xol_ops+0x0/", 20)) {
		pr_err("endbr_emu: default_xol_ops address resolves to %s\n", buf);
		return -EINVAL;
	}
	sprint_symbol(buf, branch_ops_addr);
	if (strncmp(buf, "branch_xol_ops+0x0/", 19)) {
		pr_err("endbr_emu: branch_xol_ops address resolves to %s\n", buf);
		return -EINVAL;
	}
	if (!check_fn("default.emulate", d->emulate, NULL) ||
	    !check_fn("default.pre_xol", d->pre_xol, "default_pre_xol_op") ||
	    !check_fn("default.post_xol", d->post_xol, "default_post_xol_op") ||
	    !check_fn("default.abort", d->abort, "default_abort_op") ||
	    !check_fn("branch.emulate", b->emulate, "branch_emulate_op") ||
	    !check_fn("branch.post_xol", b->post_xol, "branch_post_xol_op"))
		return -EINVAL;

	ret = register_kretprobe(&krp);
	if (ret) {
		pr_err("endbr_emu: register_kretprobe: %d\n", ret);
		return ret;
	}
	pr_info("endbr_emu: loaded (enable=%d); with enable=1, endbr64 uprobes analyzed from then on are emulated as NOPs\n", enable);
	return 0;
}

static void __exit endbr_emu_exit(void)
{
	unregister_kretprobe(&krp);
	pr_info("endbr_emu: unloaded; analyzed %d, converted %d, missed %d\n",
		atomic_read(&seen), atomic_read(&converted), krp.nmissed);
}

module_init(endbr_emu_init);
module_exit(endbr_emu_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Emulate probed endbr64 in x86 uprobes (measurement instrument)");
