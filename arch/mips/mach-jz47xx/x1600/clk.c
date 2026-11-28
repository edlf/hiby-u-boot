// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 clock rates, read back from the CPM
 *
 * U-Boot proper runs after the vendor SPL, which sets up the PLLs and
 * the CPU/AHB/APB dividers. Nothing here changes them.
 */

#include <errno.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>

static u32 cpm_readl(unsigned int reg)
{
	return readl((void __iomem *)CPM_BASE + reg);
}

ulong x1600_pll_get_rate(enum x1600_pll pll)
{
	static const unsigned int regs[] = {
		[X1600_APLL] = CPM_CPAPCR,
		[X1600_MPLL] = CPM_CPMPCR,
		[X1600_EPLL] = CPM_CPEPCR,
	};
	u32 m, n, od1, od0, val;

	if (pll >= ARRAY_SIZE(regs))
		return 0;

	val = cpm_readl(regs[pll]);
	m = (val >> 20) & 0xfff;
	n = (val >> 14) & 0x3f;
	od1 = (val >> 11) & 0x7;
	od0 = (val >> 8) & 0x7;
	if (!n || !od1 || !od0)
		return 0;

	/* in MHz first, as the SDK does, so the product fits in 32 bits */
	return (X1600_EXTAL / 1000000) * m / n / od1 / od0 * 1000000UL;
}

/* CPCCR source select: 1 = APLL, 2 = MPLL, anything else not a PLL */
static ulong cpccr_src_rate(unsigned int sel)
{
	switch (sel) {
	case 1:
		return x1600_pll_get_rate(X1600_APLL);
	case 2:
		return x1600_pll_get_rate(X1600_MPLL);
	default:
		return 0;
	}
}

ulong x1600_cpu_get_rate(void)
{
	u32 cpccr = cpm_readl(CPM_CPCCR);

	return cpccr_src_rate(CPM_CPCCR_SEL_CPLL(cpccr)) /
	       (CPM_CPCCR_CDIV(cpccr) + 1);
}

ulong x1600_h2clk_get_rate(void)
{
	u32 cpccr = cpm_readl(CPM_CPCCR);

	return cpccr_src_rate(CPM_CPCCR_SEL_H2PLL(cpccr)) /
	       (CPM_CPCCR_H2DIV(cpccr) + 1);
}

/* APB clock: from the same source as AHB2 */
ulong x1600_pclk_get_rate(void)
{
	u32 cpccr = cpm_readl(CPM_CPCCR);

	return cpccr_src_rate(CPM_CPCCR_SEL_H2PLL(cpccr)) /
	       (CPM_CPCCR_PDIV(cpccr) + 1);
}

/*
 * A peripheral clock divider (LPCDR, PWMCDR, ...), from MPLL as the SDK
 * sets them up: source [31:30] = 1, change enable 29, busy 28, stop 27,
 * divider - 1 in [7:0]. Rounds the rate down.
 */
#define CDR_SRC_MPLL	BIT(30)
#define CDR_SRC_MASK	(3 << 30)
#define CDR_CE		BIT(29)
#define CDR_BUSY	BIT(28)
#define CDR_STOP	BIT(27)
#define CDR_DIV_MASK	0xff

static int cgu_set_div(unsigned int cdr_reg, u32 div)
{
	void __iomem *reg = (void __iomem *)CPM_BASE + cdr_reg;
	u32 val;
	int i;

	if (div < 1 || div > CDR_DIV_MASK + 1)
		return -EINVAL;

	val = readl(reg);
	val &= ~(CDR_SRC_MASK | CDR_STOP | CDR_BUSY | CDR_DIV_MASK);
	val |= CDR_SRC_MPLL | CDR_CE | (div - 1);
	writel(val, reg);

	for (i = 0; i < 1000; i++) {
		if (!(readl(reg) & CDR_BUSY))
			return 0;
		udelay(1);
	}
	return -ETIMEDOUT;
}

int x1600_cgu_set_rate(unsigned int cdr_reg, ulong rate)
{
	ulong mpll = x1600_pll_get_rate(X1600_MPLL);

	if (!mpll || !rate)
		return -EINVAL;
	return cgu_set_div(cdr_reg, DIV_ROUND_UP(mpll, rate));
}

/* MSC0CDR, MSC1CDR: the same layout, but MPLL / (2 * (divider - 1 + 1)) */
int x1600_msc_set_rate(unsigned int cdr_reg, ulong rate)
{
	ulong mpll = x1600_pll_get_rate(X1600_MPLL);

	if (!mpll || !rate)
		return -EINVAL;
	return cgu_set_div(cdr_reg, DIV_ROUND_UP(mpll, 2 * rate));
}
