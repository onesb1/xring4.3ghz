/*
 * freq_unlock.c v14 - 激进版：运行时重写 freq_table 末档 + 双钩子抬高上限
 *                     （XRing O1 / dijun, Android 17 / GKI 6.18）
 *
 * v13 的经验：core 在调用 driver->verify 之前会把 max clamp 到旧值，
 * 且 verify 会按表内最大有效档向下取整。所以只有表里存在目标档，
 * 抬高 policy->max 才有意义。v14 直接在 verify 入口把表末档改掉。
 *
 * 表项布局（内核 6.x）： struct cpufreq_frequency_table { flags@0, driver_data@4, frequency@8 }
 *   frequency == ~0 (~0u)  -> CPUFREQ_ENTRY_INVALID (跳过)
 *   frequency == ~1 (~1u)  -> CPUFREQ_TABLE_END   (结束)
 *   flags & 1              -> CPUFREQ_BOOST_FREQ
 * 反汇编 xr_cpufreq_probe / verify 均为读 [item+8] 并比较 ~0 / ~1，与此一致。
 *
 * 目标（用户要求 · 激进版）：小核 2400000 / 能效 2500000 / 中核 3900000 / 超大核 4300000
 *
 * 偏移（实测 BTF）：
 *   cpufreq_policy_data : cpuinfo.max_freq @0, freq_table @0x10, cpu @24, max @32
 *   cpufreq_policy      : cpu @28, cpuinfo.max_freq @40, min @52, max @56
 */
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/kernel.h>
#include <linux/cpufreq.h>
#include <linux/delay.h>

#define PD_FT       0x10
#define PD_CI_MAX   0
#define PD_CPU      24
#define PD_MAX      32

#define POL_CPU      28
#define POL_CI_MAX   40
#define POL_MAX      56

#define FT_FREQ      8
#define E_INVALID    0xffffffffu
#define E_END        0xfffffffeu

struct tgt {
	unsigned int cpu;
	unsigned int prev;	/* 倒数第二档：充当高频段的过渡档 */
	unsigned int freq;	/* 末档：上限目标 */
};

/*
 * v15：在最高档前插一档过渡频率，避免 3792->4300 这种跨度过大的跳变。
 *   小核  1603.2 -> 2000   (末档 2400)
 *   能效  1718.4 -> 2200   (末档 2500)
 *   中核  3196.8 -> 3500   (末档 3900)
 *   超大  3792.0 -> 4050   (末档 4300)
 * 代价：原厂该过渡档位置上的旧频率（1603200/1718400/3196800/3792000）被顶掉。
 */
static const struct tgt tgts[] = {
	{ 8, 4050000, 4300000 },
	{ 4, 3500000, 3900000 },
	{ 2, 2200000, 2500000 },
	{ 0, 2000000, 2400000 },
};

static struct {
	u32 verify_hit;
	u32 setp_hit;
	u32 patched;
} st;

struct ri_data {
	unsigned long arg;
};

static const struct tgt *tgt_lookup(unsigned int cpu)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(tgts); i++)
		if (tgts[i].cpu == cpu)
			return &tgts[i];
	return NULL;
}

/* 在 verify 入口改写 freq_table 末两档：倒数第二档=过渡档，末档=上限目标 */
static void patch_tail(void *pd, const struct tgt *g)
{
	void *ft = *(void **)((char *)pd + PD_FT);
	u32 *p;
	int i, last = -1;

	if (!ft)
		return;

	p = (u32 *)ft;
	for (i = 0; i < 64; i++) {
		u32 f = p[i * 3 + 2];	/* +8 = frequency */

		if (f == E_END)
			break;
		if (f == E_INVALID)
			continue;
		last = i;
	}
	if (last < 1)
		return;

	if (p[(last - 1) * 3 + 2] != g->prev) {
		pr_info("freq_unlock: cpu%u table[%d] %u -> %u (transition)\n",
			g->cpu, last - 1, p[(last - 1) * 3 + 2], g->prev);
		p[(last - 1) * 3 + 2] = g->prev;
		st.patched++;
	}
	if (p[last * 3 + 2] != g->freq) {
		pr_info("freq_unlock: cpu%u table[%d] %u -> %u (top)\n",
			g->cpu, last, p[last * 3 + 2], g->freq);
		p[last * 3 + 2] = g->freq;
		st.patched++;
	}
}

/* ---- verify 入口：改表末档 + 抬高 policy_data ---- */

static int fu_verify_pre(struct kprobe *p, struct pt_regs *regs)
{
	void *pd = (void *)regs->regs[0];
	const struct tgt *g;
	u32 cpu, *ci, *mx;

	if (!pd)
		return 0;

	cpu = *(u32 *)((char *)pd + PD_CPU);
	g = tgt_lookup(cpu);
	if (!g)
		return 0;

	st.verify_hit++;
	patch_tail(pd, g);

	ci = (u32 *)((char *)pd + PD_CI_MAX);
	mx = (u32 *)((char *)pd + PD_MAX);

	if (*ci < g->freq)
		*ci = g->freq;
	if (*mx < g->freq)
		*mx = g->freq;
	return 0;
}

static struct kprobe fu_kp_verify = {
	.symbol_name = "xr_cpufreq_verify",
	.pre_handler = fu_verify_pre,
};

/* ---- set_policy 返回后：再压一次 policy 侧 ---- */

static int fu_sp_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	((struct ri_data *)ri->data)->arg = (unsigned long)regs->regs[0];
	return 0;
}

static int fu_sp_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	void *pol = (void *)((struct ri_data *)ri->data)->arg;
	const struct tgt *g;
	u32 cpu, *ci, *mx, before;

	if (!pol)
		return 0;

	cpu = *(u32 *)((char *)pol + POL_CPU);
	g = tgt_lookup(cpu);
	if (!g)
		return 0;

	st.setp_hit++;
	ci = (u32 *)((char *)pol + POL_CI_MAX);
	mx = (u32 *)((char *)pol + POL_MAX);
	before = *mx;

	if (*ci < g->freq)
		*ci = g->freq;
	if (*mx < g->freq)
		*mx = g->freq;

	if (*mx != before && st.setp_hit <= 16)
		pr_info("freq_unlock: set_policy cpu%u max %u -> %u (ci=%u)\n",
			cpu, before, *mx, *ci);
	return 0;
}

static struct kretprobe fu_krp_sp = {
	.kp.symbol_name = "cpufreq_set_policy",
	.entry_handler = fu_sp_entry,
	.handler = fu_sp_ret,
	.data_size = sizeof(struct ri_data),
	.maxactive = 64,
};

static int __init fu_init(void)
{
	int ret, i;

	ret = register_kprobe(&fu_kp_verify);
	if (ret) {
		pr_err("freq_unlock: verify kprobe failed %d\n", ret);
		return ret;
	}
	ret = register_kretprobe(&fu_krp_sp);
	if (ret) {
		pr_err("freq_unlock: set_policy kretprobe failed %d\n", ret);
		unregister_kprobe(&fu_kp_verify);
		return ret;
	}

	pr_info("freq_unlock: armed v15 (aggressive + transition)\n");

	for (i = 0; i < ARRAY_SIZE(tgts); i++) {
		pr_info("freq_unlock: trigger cpu%u -> %u/%u kHz\n",
			tgts[i].cpu, tgts[i].prev, tgts[i].freq);
		cpufreq_update_policy(tgts[i].cpu);
		msleep(1500);
	}
	return 0;
}

static void __exit fu_exit(void)
{
	unregister_kretprobe(&fu_krp_sp);
	unregister_kprobe(&fu_kp_verify);
	pr_info("freq_unlock: unloaded v14 (verify=%u setp=%u patched=%u)\n",
		st.verify_hit, st.setp_hit, st.patched);
}

module_init(fu_init);
module_exit(fu_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("XRing O1 cpufreq aggressive upper limit unlock v14");
