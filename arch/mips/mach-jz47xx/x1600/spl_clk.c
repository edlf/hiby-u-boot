// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 SPL: PLLs, CPU/AHB/APB dividers and peripheral clocks
 *
 * Ported from the vendor U-Boot 2013.07 SDK as the HiBy R1's SPL is built
 * (arch/mips/cpu/xburst/x1600/pllsetting.c, clk.c, ddr_set_dll.c), with
 * the register values its host tools generated for that configuration
 * (include/generated/pll_reg_values.h, clk_reg_values.h): APLL 1104 MHz
 * for the CPU (CONFIG_X1600_SPL_OVERCLOCK_MHZ with CONFIG_X1600_SPL_OVERCLOCK), MPLL 1400 MHz
 * for AHB/APB, DDR and the peripherals, EPLL 300 MHz for audio. The
 * register writes and their order are the SDK's.
 */

#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/kernel.h>
#include <mach/x1600.h>
#include <mach/x1600_spl.h>

#define CPM_CPCSR	0xd4
#define CPM_DRCG	0xd0

/* pll_reg_values.h (pll_params_creator) */
#ifdef CONFIG_X1600_SPL_OVERCLOCK
/* 24 MHz * M / N / 1 / 1: N = 1 if the rate is a multiple of 24 MHz, else 3 */
#define APLL_MHZ	CONFIG_X1600_SPL_OVERCLOCK_MHZ
#if APLL_MHZ % 24 == 0
#define APLL_M		(APLL_MHZ / 24)
#define APLL_N		0x01
#elif APLL_MHZ % 8 == 0
#define APLL_M		(APLL_MHZ / 8)
#define APLL_N		0x03
#else
#error "CONFIG_X1600_SPL_OVERCLOCK_MHZ must be a multiple of 8 MHz"
#endif
#else
#define APLL_M		0x2e	/* 24 MHz * 46 / 1 / 1 / 1 = 1104 MHz */
#define APLL_N		0x01
#endif
#define APLL_OD0	0x01
#define APLL_OD1	0x01
#define MPLL_M		0xaf	/* 24 MHz * 175 / 3 / 1 / 1 = 1400 MHz */
#define MPLL_N		0x03
#define MPLL_OD0	0x01
#define MPLL_OD1	0x01
#define EPLL_M		0x19	/* 24 MHz * 25 / 1 / 2 / 1 = 300 MHz */
#define EPLL_N		0x01
#define EPLL_OD0	0x01
#define EPLL_OD1	0x02
#define CDIV		0x0	/* CPU = APLL */
#define L2DIV		0x1	/* L2 = CPU / 2 */
#define H0DIV		0x4	/* AHB0 = MPLL / 5 = 280 MHz */
#define H2DIV		0x4	/* AHB2 = MPLL / 5 = 280 MHz */
#define PDIV		0x9	/* APB = MPLL / 10 = 140 MHz */
#define SEL_H2PLL	0x2
#define SEL_H0PLL	0x2
#define SEL_CPLL	0x1
#define SEL_SRC		0x2

#define PLL_ON		BIT(3)

/*
 * clk_reg_values.h (clk_params_creator): per divider register, the bits
 * clk_prepare() sets (change enable, stop, divider 0xf) and its change
 * enable/busy/stop bit numbers, its source PLL and the source select
 * cgu_clks_set() writes to [31:30] (DDRCDR: 2 = MPLL; others: 1 = MPLL).
 * Index order is the SDK's enum clk_id.
 */
enum { CGU_DDR, CGU_MACPHY, CGU_I2S0, CGU_I2S1, CGU_LCD, CGU_MSC0,
	CGU_MSC1, CGU_SFC, CGU_SSI, CGU_CIM, CGU_PWM, CGU_CNT };

struct cgu_setting {
	u16 reg;
	u8 ce, busy, stop;
	u8 epll;		/* source: EPLL, otherwise MPLL */
	u32 val;
	u32 sel_val;
};

static const struct cgu_setting cgu[CGU_CNT] = {
	[CGU_DDR]	= { 0x2c, 29, 28, 27, 0, 0x2800000f, 0x80000000 },
	[CGU_MACPHY]	= { 0x54, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
	[CGU_I2S0]	= { 0x60, 29,  0,  0, 1, 0x00000000, 0x40000000 },
	[CGU_I2S1]	= { 0x7c, 29,  0,  0, 1, 0x00000000, 0x40000000 },
	[CGU_LCD]	= { 0x64, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
	[CGU_MSC0]	= { 0x68, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
	[CGU_MSC1]	= { 0xa4, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
	[CGU_SFC]	= { 0x74, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
	[CGU_SSI]	= { 0x5c, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
	[CGU_CIM]	= { 0x78, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
	[CGU_PWM]	= { 0x6c, 29, 28, 27, 0, 0x2800000f, 0x40000000 },
};

#define CPM_CLKGR_DDR		BIT(31)
#define CPM_CLKGR_OTG		BIT(3)
#define CPM_CLKGR_SFC		BIT(2)
#define CPM_CLKGR_EFUSE		BIT(1)
#define CPM_CLKGR1_INTC		BIT(26)
#define CPM_SRBC_OTG_SR		BIT(12)
#define CPM_OPCR_CIM		BIT(5)

static u32 cpm_inl(unsigned int off)
{
	return readl((void __iomem *)CPM_BASE + off);
}

static void cpm_outl(u32 val, unsigned int off)
{
	writel(val, (void __iomem *)CPM_BASE + off);
}

/* pllsetting.c: pll_set() */
static void pll_set(unsigned int reg, u32 m, u32 n, u32 od1, u32 od0)
{
	unsigned int timeout = 0x10000;

	cpm_outl(cpm_inl(reg) & ~BIT(0), reg);
	cpm_outl(BIT(0) | m << 20 | n << 14 | od1 << 11 | od0 << 8 |
		 BIT(7) | BIT(6), reg);
	while (!(cpm_inl(reg) & PLL_ON) && --timeout)
		;
}

/* pllsetting.c: pll_init() = cpccr_default(), pll_sets(), cpccr_sets() */
void x1600_spl_pll_init(void)
{
	u32 div = CDIV << 0 | L2DIV << 4 | H0DIV << 8 | H2DIV << 12 |
		  PDIV << 16;

	/* everything on EXTAL first */
	cpm_outl(0x55700000, CPM_CPCCR);
	while ((cpm_inl(CPM_CPCSR) & 0xf0000007) != 0xf0000000)
		;

	pll_set(CPM_CPAPCR, APLL_M, APLL_N, APLL_OD1, APLL_OD0);
	pll_set(CPM_CPMPCR, MPLL_M, MPLL_N, MPLL_OD1, MPLL_OD0);
	pll_set(CPM_CPEPCR, EPLL_M, EPLL_N, EPLL_OD1, EPLL_OD0);

	/* dividers, then the sources */
	cpm_outl(0x55700000 | div, CPM_CPCCR);
	while (cpm_inl(CPM_CPCSR) & 7)
		;
	cpm_outl(SEL_SRC << 30 | SEL_CPLL << 28 | SEL_H0PLL << 26 |
		 SEL_H2PLL << 24 | div, CPM_CPCCR);
	while ((cpm_inl(CPM_CPCSR) & 0xf0000000) != 0xf0000000)
		;
}

/*
 * clk.c: clk_prepare(). Before the PLLs go up: every divider to its
 * maximum (the I2S ones just stopped) so no peripheral clock runs too
 * fast meanwhile. MSC0/MSC1 are left to the MSC driver.
 */
void x1600_spl_clk_prepare(void)
{
	unsigned int timeout;
	int i;

	for (i = 0; i < CGU_CNT; i++) {
		const struct cgu_setting *c = &cgu[i];
		u32 val;

		if (i == CGU_MSC0 || i == CGU_MSC1)
			continue;
		if (i == CGU_CIM)
			cpm_outl(cpm_inl(CPM_OPCR) & ~CPM_OPCR_CIM, CPM_OPCR);

		val = cpm_inl(c->reg);
		if (c->busy) {
			cpm_outl(val | c->val, c->reg);
			timeout = 0xfff;
			while ((cpm_inl(c->reg) & BIT(c->busy)) && --timeout)
				;
		} else {
			cpm_outl(val & ~BIT(c->ce), c->reg);
		}
	}
}

/* clk.c: clk_init(), the gates the SPL needs, then cgu_clks_set() */
void x1600_spl_clk_init(void)
{
	int i;

	cpm_outl(cpm_inl(CPM_CLKGR0) &
		 ~(CPM_CLKGR_DDR | CPM_CLKGR_SFC | CPM_CLKGR_EFUSE), CPM_CLKGR0);
	cpm_outl(cpm_inl(CPM_CLKGR1) & ~CPM_CLKGR1_INTC, CPM_CLKGR1);

	for (i = 0; i < CGU_CNT; i++) {
		u32 val = cpm_inl(cgu[i].reg);

		cpm_outl((val & ~(3 << 30)) | cgu[i].sel_val, cgu[i].reg);
	}
}

/* clk.c: pll_get_rate() */
static ulong pll_rate(unsigned int reg)
{
	u32 v = cpm_inl(reg);
	u32 m = (v >> 20) & 0xfff, n = (v >> 14) & 0x3f;
	u32 od1 = (v >> 11) & 0x7, od0 = (v >> 8) & 0x7;

	if (!n || !od1 || !od0)
		return 0;
	return (X1600_EXTAL / 1000000) * m / n / od1 / od0 * 1000000UL;
}

/* clk.c: clk_set_rate() for DDR and SFC (not MSC: other divider) */
static void cgu_set_rate(int id, ulong rate)
{
	const struct cgu_setting *c = &cgu[id];
	ulong src = pll_rate(c->epll ? CPM_CPEPCR : CPM_CPMPCR);
	u32 cdr, val;

	if (!src)
		return;

	cdr = ((src + rate - 1) / rate - 1) & 0xff;
	val = cpm_inl(c->reg);
	val &= ~(3 << c->stop | 0xff);
	val |= BIT(c->ce) | cdr;
	cpm_outl(val, c->reg);
	while (cpm_inl(c->reg) & BIT(c->busy))
		;
}

void x1600_spl_ddr_clk_set(ulong rate)
{
	cgu_set_rate(CGU_DDR, rate);
}

void x1600_spl_sfc_clk_set(ulong rate)
{
	cgu_set_rate(CGU_SFC, rate);
}

/* ddr_set_dll.c: reset_dll() (DRCG bit 6 must stay set) */
void x1600_spl_ddr_reset_dll(void)
{
	cpm_outl(0x73 | BIT(6), CPM_DRCG);
	mdelay(1);
	cpm_outl(0x71 | BIT(6), CPM_DRCG);
	mdelay(1);
}

/* clk.c: enable_uart_clk() for UART2 (CONFIG_SYS_UART_INDEX 2) */
void x1600_spl_uart_clk_enable(void)
{
	u32 clkgr0 = cpm_inl(CPM_CLKGR0), clkgr1 = cpm_inl(CPM_CLKGR1);

	cpm_outl(clkgr0 & ~CPM_CLKGR_UART2, CPM_CLKGR0);
	cpm_outl(clkgr1, CPM_CLKGR1);
}

/* soc.c: release_soft_reset(), the OTG controller out of soft reset */
void x1600_spl_otg_release_reset(void)
{
	cpm_outl(cpm_inl(CPM_CLKGR0) | CPM_CLKGR_OTG, CPM_CLKGR0);
	cpm_outl(cpm_inl(CPM_SRBC) & ~CPM_SRBC_OTG_SR, CPM_SRBC);
	cpm_outl(cpm_inl(CPM_CLKGR0) & ~CPM_CLKGR_OTG, CPM_CLKGR0);
}
