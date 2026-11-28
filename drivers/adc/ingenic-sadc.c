// SPDX-License-Identifier: GPL-2.0+
/*
 * Ingenic X1600 SADC: four 12-bit auxiliary channels
 *
 * A conversion: the channel's enable bit starts it, its ready flag in
 * ADSTATE ends it, then the channel is disabled again. Register sequence
 * and clock settings as the Ingenic adc_poll HAL and the HiBy R1's
 * stock SPL (vendor U-Boot board/ingenic/hiby_x1600/adc_key.c).
 */

#include <adc.h>
#include <dm.h>
#include <errno.h>
#include <asm/io.h>
#include <dm/device_compat.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>

#define ADENA		0x00
#define ADCTRL		0x08	/* interrupt masks */
#define ADSTATE		0x0c	/* ready flags, write 1 to clear */
#define ADADAT0		0x10	/* channels 0 (low) and 1 (high) */
#define ADADAT1		0x14	/* channels 2 and 3 */
#define ADCLK		0x20
#define ADSTB		0x24

#define ADENA_AUXEN(ch)	BIT(ch)
#define ADENA_POWER	BIT(15)		/* 1: powered down */
#define ADC_ALL		0xf

/* the stock clock settings: clkdiv 0x77, clkdiv_us 1, clkdiv_ms 0x63 */
#define ADCLK_VAL	((0x63 << 16) | (1 << 8) | 0x77)

#define SADC_CHANNELS	4
#define SADC_DATA_MASK	0xfff
#define SADC_SETTLE_MS	2
#define SADC_TIMEOUT_US	50000
#define SADC_RETRIES	100000

struct ingenic_sadc_priv {
	void __iomem *base;
	int active;		/* channel converting, or -1 */
};

static void sadc_set(struct ingenic_sadc_priv *priv, u32 reg, u32 bits)
{
	writel(readl(priv->base + reg) | bits, priv->base + reg);
}

static void sadc_clr(struct ingenic_sadc_priv *priv, u32 reg, u32 bits)
{
	writel(readl(priv->base + reg) & ~bits, priv->base + reg);
}

/* ADENA bits can need a few writes to stick, as the HAL found */
static int sadc_ena(struct ingenic_sadc_priv *priv, u32 bits, bool set)
{
	int n;

	for (n = 0; n < SADC_RETRIES; n++) {
		if (set)
			sadc_set(priv, ADENA, bits);
		else
			sadc_clr(priv, ADENA, bits);
		if (!!(readl(priv->base + ADENA) & bits) == set)
			return 0;
	}
	return -ETIMEDOUT;
}

static void sadc_channel_off(struct ingenic_sadc_priv *priv)
{
	if (priv->active < 0)
		return;
	sadc_ena(priv, ADENA_AUXEN(priv->active), false);
	writel(BIT(priv->active), priv->base + ADSTATE);
	priv->active = -1;
}

static int ingenic_sadc_start_channel(struct udevice *dev, int channel)
{
	struct ingenic_sadc_priv *priv = dev_get_priv(dev);
	int ret;

	sadc_channel_off(priv);
	writel(BIT(channel), priv->base + ADSTATE);
	ret = sadc_ena(priv, ADENA_AUXEN(channel), true);
	if (ret) {
		dev_err(dev, "channel %d does not start\n", channel);
		return ret;
	}
	priv->active = channel;
	return 0;
}

static int ingenic_sadc_channel_data(struct udevice *dev, int channel,
				     unsigned int *data)
{
	struct ingenic_sadc_priv *priv = dev_get_priv(dev);
	u32 val;

	if (priv->active != channel)
		return -EINVAL;
	if (!(readl(priv->base + ADSTATE) & BIT(channel)))
		return -EBUSY;

	val = readl(priv->base + (channel < 2 ? ADADAT0 : ADADAT1));
	if (channel & 1)
		val >>= 16;
	*data = val & SADC_DATA_MASK;

	sadc_channel_off(priv);
	return 0;
}

static int ingenic_sadc_stop(struct udevice *dev)
{
	sadc_channel_off(dev_get_priv(dev));
	return 0;
}

static const struct adc_ops ingenic_sadc_ops = {
	.start_channel	= ingenic_sadc_start_channel,
	.channel_data	= ingenic_sadc_channel_data,
	.stop		= ingenic_sadc_stop,
};

static int ingenic_sadc_probe(struct udevice *dev)
{
	struct ingenic_sadc_priv *priv = dev_get_priv(dev);
	u32 val;
	int ret;

	priv->base = dev_remap_addr(dev);
	if (!priv->base)
		return -EINVAL;
	priv->active = -1;

	clrbits_le32((void __iomem *)CPM_BASE + CPM_CLKGR0, CPM_CLKGR_SADC);

	/* powered down, all masked and cleared, clocks set */
	sadc_ena(priv, ADENA_POWER, true);
	sadc_set(priv, ADCTRL, ADC_ALL);
	sadc_set(priv, ADSTATE, ADC_ALL);
	writel(ADCLK_VAL, priv->base + ADCLK);
	val = readl(priv->base + ADSTB) & ~GENMASK(15, 0);
	writel(val | 1, priv->base + ADSTB);	/* sampling stable time */

	/* power up */
	ret = sadc_ena(priv, ADENA_POWER, false);
	if (ret) {
		dev_err(dev, "does not power up\n");
		return ret;
	}
	mdelay(SADC_SETTLE_MS);
	sadc_set(priv, ADSTATE, ADC_ALL);
	sadc_clr(priv, ADCTRL, ADC_ALL);

	return 0;
}

static int ingenic_sadc_remove(struct udevice *dev)
{
	struct ingenic_sadc_priv *priv = dev_get_priv(dev);

	sadc_channel_off(priv);
	sadc_ena(priv, ADENA_POWER, true);
	sadc_set(priv, ADCTRL, ADC_ALL);
	sadc_set(priv, ADSTATE, ADC_ALL);
	return 0;
}

static int ingenic_sadc_of_to_plat(struct udevice *dev)
{
	struct adc_uclass_plat *uc_pdata = dev_get_uclass_plat(dev);

	uc_pdata->data_mask = SADC_DATA_MASK;
	uc_pdata->data_format = ADC_DATA_FORMAT_BIN;
	uc_pdata->data_timeout_us = SADC_TIMEOUT_US;
	uc_pdata->channel_mask = GENMASK(SADC_CHANNELS - 1, 0);
	return 0;
}

static const struct udevice_id ingenic_sadc_ids[] = {
	{ .compatible = "ingenic,x1600-sadc" },
	{ }
};

U_BOOT_DRIVER(ingenic_sadc) = {
	.name		= "ingenic_sadc",
	.id		= UCLASS_ADC,
	.of_match	= ingenic_sadc_ids,
	.ops		= &ingenic_sadc_ops,
	.probe		= ingenic_sadc_probe,
	.remove		= ingenic_sadc_remove,
	.of_to_plat	= ingenic_sadc_of_to_plat,
	.priv_auto	= sizeof(struct ingenic_sadc_priv),
	.flags		= DM_FLAG_OS_PREPARE,
};
