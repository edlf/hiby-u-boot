// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 reset, through the watchdog
 */

#include <dm/device-internal.h>
#include <dm/root.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>

#define TCU_TSCR		0x3c	/* timer stop clear */
#define TCU_TSCR_WDTSC		BIT(16)

#define WDT_TDR			0x00
#define WDT_TCER		0x04
#define WDT_TCNT		0x08
#define WDT_TCSR		0x0c

#define WDT_TCSR_RTC_EN		BIT(1)
#define WDT_TCSR_PRESCALE64	(3 << 3)
#define WDT_TCSR_CLRZ		BIT(10)
#define WDT_TCER_TCEN		BIT(0)

/* RTC clock (32768 Hz) / 64: about 4 ms */
#define WDT_TIMEOUT		2

#define CPSPPR_UNLOCK		0x5a5a
#define CPSPPR_LOCK		0xa5a5

u32 x1600_scratchpad_get(void)
{
	return readl((void __iomem *)CPM_BASE + CPM_CPSPR);
}

/* Unlocked, written and locked again, with the SDK's settling delay */
void x1600_scratchpad_set(u32 val)
{
	void __iomem *cpm = (void __iomem *)CPM_BASE;

	writel(CPSPPR_UNLOCK, cpm + CPM_CPSPPR);
	udelay(100);
	writel(val, cpm + CPM_CPSPR);
	writel(CPSPPR_LOCK, cpm + CPM_CPSPPR);
}

__weak void x1600_board_before_reset(void)
{
}

void _machine_restart(void)
{
	void __iomem *wdt = (void __iomem *)WDT_BASE;

	/* the board, then the devices that clean up (screen, ADC) */
	x1600_board_before_reset();
	dm_remove_devices_active();

	writel(TCU_TSCR_WDTSC, (void __iomem *)TCU_BASE + TCU_TSCR);

	writel(0, wdt + WDT_TCER);
	writel(0, wdt + WDT_TCNT);
	writel(WDT_TIMEOUT, wdt + WDT_TDR);
	writel(WDT_TCSR_PRESCALE64 | WDT_TCSR_RTC_EN | WDT_TCSR_CLRZ,
	       wdt + WDT_TCSR);
	writel(WDT_TCER_TCEN, wdt + WDT_TCER);

	for (;;)
		;
}
