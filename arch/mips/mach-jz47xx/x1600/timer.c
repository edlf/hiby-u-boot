// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 timer: the OST's 64-bit counter 2
 *
 * EXTAL / 4 = 6 MHz, so set CONFIG_SYS_MIPS_TIMER_FREQ=6000000: the
 * generic get_tbclk() returns it and lib/time.c builds get_timer() and
 * udelay() on get_ticks() below.
 */

#include <init.h>
#include <time.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <mach/x1600.h>

#define OST_TCCR	0x00	/* clock control (prescale) */
#define OST_TCR		0x08	/* clear */
#define OST_T2CNTL	0x20	/* counter 2, low; a read latches the high word */
#define OST_T2CNTB	0x24	/* counter 2, high word latched by T2CNTL */
#define OST_TESR	0x34	/* counter enable set */
#define OST_TECR	0x38	/* counter enable clear */

#define OST_EN1		BIT(0)
#define OST_EN2		BIT(1)
#define OST_PRESCALE2_4	(1 << 2)

static void __iomem *ost(void)
{
	return (void __iomem *)OST_BASE;
}

int timer_init(void)
{
	clrbits_le32((void __iomem *)CPM_BASE + CPM_CLKGR0, CPM_CLKGR_OST);

	/* as the SDK: stop, EXTAL / 4, clear, run both counters */
	writel(OST_EN1, ost() + OST_TECR);
	writel(OST_PRESCALE2_4, ost() + OST_TCCR);
	writel(1, ost() + OST_TCR);
	writel(OST_EN1 | OST_EN2, ost() + OST_TESR);

	return 0;
}

uint64_t notrace get_ticks(void)
{
	u32 low = readl(ost() + OST_T2CNTL);
	u32 high = readl(ost() + OST_T2CNTB);

	return ((uint64_t)high << 32) | low;
}
