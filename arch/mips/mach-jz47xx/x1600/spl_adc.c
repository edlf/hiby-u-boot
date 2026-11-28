// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 SPL: one SADC conversion on an AUX channel
 *
 * As the HiBy SPL samples its key ladder (vendor U-Boot
 * board/ingenic/hiby_x1600/adc_key.c, hiby_r1_adc_read_mv()): controller
 * powered up, the channel enabled, left @sample_ms to convert, read, and
 * everything powered down and masked again. The same register writes,
 * delays and timeouts.
 */

#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>
#include <mach/x1600_spl.h>

#define ADENA		0x00
#define ADCTRL		0x08
#define ADSTATE		0x0c
#define ADADAT0		0x10
#define ADADAT1		0x14
#define ADCLK		0x20
#define ADSTB		0x24

#define ADENA_AUXEN(ch)	BIT(ch)
#define ADENA_POWER	BIT(15)		/* 1 = controller powered down */
#define ADC_ALL_IRQ	0xf
#define ADC_DATA_MASK	0xfff
#define ADC_TIMEOUT	100000
#define ADC_VREF_MV	3300

static u32 adc_readl(unsigned int reg)
{
	return readl((void __iomem *)SADC_BASE + reg);
}

static void adc_writel(u32 val, unsigned int reg)
{
	writel(val, (void __iomem *)SADC_BASE + reg);
}

static void adc_setbits(unsigned int reg, u32 bits)
{
	adc_writel(adc_readl(reg) | bits, reg);
}

static void adc_clrbits(unsigned int reg, u32 bits)
{
	adc_writel(adc_readl(reg) & ~bits, reg);
}

static void adc_disable_controller(void)
{
	int count = ADC_TIMEOUT;

	do {
		adc_setbits(ADENA, ADENA_POWER);
	} while (!(adc_readl(ADENA) & ADENA_POWER) && --count);
}

static void adc_enable_controller(void)
{
	int count = ADC_TIMEOUT;

	do {
		adc_clrbits(ADENA, ADENA_POWER);
		mdelay(2);
	} while ((adc_readl(ADENA) & ADENA_POWER) && --count);
	mdelay(2);
}

static int adc_enable_channel(unsigned int ch)
{
	int count = ADC_TIMEOUT;

	do {
		adc_setbits(ADENA, ADENA_AUXEN(ch));
	} while (!(adc_readl(ADENA) & ADENA_AUXEN(ch)) && --count);

	return count ? 0 : -1;
}

static void adc_disable_channel(unsigned int ch)
{
	do {
		adc_clrbits(ADENA, ADENA_AUXEN(ch));
	} while (adc_readl(ADENA) & ADENA_AUXEN(ch));
}

static int adc_read_channel(unsigned int ch)
{
	switch (ch) {
	case 0: return adc_readl(ADADAT0) & ADC_DATA_MASK;
	case 1: return (adc_readl(ADADAT0) >> 16) & ADC_DATA_MASK;
	case 2: return adc_readl(ADADAT1) & ADC_DATA_MASK;
	case 3: return (adc_readl(ADADAT1) >> 16) & ADC_DATA_MASK;
	default: return -1;
	}
}

static void adc_init(void)
{
	u32 val;

	clrbits_le32((void __iomem *)CPM_BASE + CPM_CLKGR0, CPM_CLKGR_SADC);

	adc_disable_controller();
	adc_setbits(ADCTRL, ADC_ALL_IRQ);	/* mask all interrupts */
	adc_setbits(ADSTATE, ADC_ALL_IRQ);	/* clear all ready flags */

	/* clkdiv 0x77, clkdiv_us 1, clkdiv_ms 0x63 (the stock values) */
	val = adc_readl(ADCLK);
	val = (val & ~0xff) | 0x77;
	val = (val & ~0xff00) | (1 << 8);
	val = (val & 0xffff) | (0x63 << 16);
	adc_writel(val, ADCLK);

	/* sampling stable time 1 */
	adc_writel((adc_readl(ADSTB) & ~0xffff) | 1, ADSTB);
}

int x1600_spl_adc_read_mv(unsigned int ch, unsigned int sample_ms)
{
	int raw;

	adc_init();
	adc_enable_controller();
	adc_setbits(ADSTATE, ADC_ALL_IRQ);
	adc_clrbits(ADCTRL, ADC_ALL_IRQ);

	if (adc_enable_channel(ch) < 0) {
		raw = -1;
	} else {
		mdelay(sample_ms);
		raw = adc_read_channel(ch);
	}

	adc_disable_channel(ch);
	adc_disable_controller();
	adc_setbits(ADCTRL, ADC_ALL_IRQ);
	adc_setbits(ADSTATE, ADC_ALL_IRQ);

	if (raw < 0)
		return -1;
	return raw * ADC_VREF_MV / 4096;
}
