// SPDX-License-Identifier: GPL-2.0+
/*
 * Ingenic X1600 PWM (waveform mode)
 *
 * Each channel's period is two 16-bit counts: high, then low, of the PWM
 * clock (100 MHz from MPLL, PWMCDR) divided by 2^CCFG. 0 % and 100 % are
 * not waveforms: the pin is then a GPIO at that level, as Linux's
 * soc_pwm does it. As the vendor U-Boot's HiBy backlight code
 * (board/ingenic/hiby_x1600/display.c) and soc_pwm.c.
 *
 * Only channel 0 (PC00, function 0, the HiBy players' backlight) has its
 * pin known here.
 */

#include <dm.h>
#include <div64.h>
#include <errno.h>
#include <pwm.h>
#include <asm/io.h>
#include <dm/device_compat.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>

#define PWM_ENS		0x00	/* write 1: channel on */
#define PWM_ENC		0x04	/* write 1: channel off */
#define PWM_UPT		0x10	/* write 1: load the waveform */
#define PWM_BUSY	0x14
#define PWM_MODE	0x20	/* 0: waveform word, 1: DMA */
#define PWM_INL		0x24	/* level at the start of a period */
#define PWM_IDL		0x28	/* level while idle */
#define PWM_CCFG(n)	(0x40 + 4 * (n))	/* clock / 2^value */
#define PWM_WCFG(n)	(0x80 + 4 * (n))	/* high 31:16, low 15:0 */

#define PWM_CLK_RATE	100000000
#define PWM_MAX_COUNT	0xffff
#define PWM_MAX_DIV	7

static const struct {
	u8 port, pin, func;
} pwm_pins[] = {
	{ 2, 0, 0 },	/* channel 0: PC00 */
};

struct ingenic_pwm_priv {
	void __iomem *base;
	ulong rate;
	int level[ARRAY_SIZE(pwm_pins)];	/* 0/1 constant, -1 waveform */
	bool enabled[ARRAY_SIZE(pwm_pins)];
};

static void pwm_bit(struct ingenic_pwm_priv *priv, u32 reg, uint ch, bool on)
{
	u32 v = readl(priv->base + reg) & ~BIT(ch);

	writel(v | (on ? BIT(ch) : 0), priv->base + reg);
}

static void pwm_pin_level(uint ch, int level)
{
	x1600_pin_set_output(pwm_pins[ch].port, BIT(pwm_pins[ch].pin), level);
}

static int ingenic_pwm_set_config(struct udevice *dev, uint ch,
				  uint period_ns, uint duty_ns)
{
	struct ingenic_pwm_priv *priv = dev_get_priv(dev);
	u64 period, duty;
	uint div = 0;
	int i;

	if (ch >= ARRAY_SIZE(pwm_pins) || !period_ns)
		return -EINVAL;

	for (;;) {
		period = (u64)(priv->rate >> div) * period_ns;
		do_div(period, 1000000000);
		if (period <= PWM_MAX_COUNT || div == PWM_MAX_DIV)
			break;
		div++;
	}
	if (period > PWM_MAX_COUNT)
		period = PWM_MAX_COUNT;
	duty = period * duty_ns;
	do_div(duty, period_ns);

	if (!duty || duty >= period) {
		priv->level[ch] = duty ? 1 : 0;
		writel(BIT(ch), priv->base + PWM_ENC);
		if (priv->enabled[ch])
			pwm_pin_level(ch, priv->level[ch]);
		return 0;
	}
	priv->level[ch] = -1;

	writel(BIT(ch), priv->base + PWM_ENC);
	writel(div, priv->base + PWM_CCFG(ch));
	pwm_bit(priv, PWM_IDL, ch, false);
	pwm_bit(priv, PWM_INL, ch, true);
	pwm_bit(priv, PWM_MODE, ch, false);
	writel((u32)duty << 16 | (u32)(period - duty), priv->base + PWM_WCFG(ch));
	writel(BIT(ch), priv->base + PWM_UPT);

	if (priv->enabled[ch]) {
		x1600_pin_set_func(pwm_pins[ch].port, BIT(pwm_pins[ch].pin),
				   pwm_pins[ch].func);
		writel(BIT(ch), priv->base + PWM_ENS);
		for (i = 0; i < 100 && (readl(priv->base + PWM_BUSY) & BIT(ch)); i++)
			udelay(10);
	}

	return 0;
}

static int ingenic_pwm_set_enable(struct udevice *dev, uint ch, bool enable)
{
	struct ingenic_pwm_priv *priv = dev_get_priv(dev);

	if (ch >= ARRAY_SIZE(pwm_pins))
		return -EINVAL;

	priv->enabled[ch] = enable;
	if (!enable) {
		pwm_pin_level(ch, 0);
		writel(BIT(ch), priv->base + PWM_ENC);
		return 0;
	}

	if (priv->level[ch] >= 0) {
		pwm_pin_level(ch, priv->level[ch]);
		return 0;
	}
	x1600_pin_set_func(pwm_pins[ch].port, BIT(pwm_pins[ch].pin),
			   pwm_pins[ch].func);
	writel(BIT(ch), priv->base + PWM_ENS);
	return 0;
}

static int ingenic_pwm_set_invert(struct udevice *dev, uint ch, bool polarity)
{
	return polarity ? -ENOSYS : 0;
}

static const struct pwm_ops ingenic_pwm_ops = {
	.set_config	= ingenic_pwm_set_config,
	.set_enable	= ingenic_pwm_set_enable,
	.set_invert	= ingenic_pwm_set_invert,
};

static int ingenic_pwm_probe(struct udevice *dev)
{
	struct ingenic_pwm_priv *priv = dev_get_priv(dev);
	int ret, i;

	priv->base = dev_remap_addr(dev);
	if (!priv->base)
		return -EINVAL;

	clrbits_le32((void __iomem *)CPM_BASE + CPM_CLKGR1, CPM_CLKGR1_PWM);
	ret = x1600_cgu_set_rate(CPM_PWMCDR, PWM_CLK_RATE);
	if (ret) {
		dev_err(dev, "cannot set the clock: %d\n", ret);
		return ret;
	}
	priv->rate = x1600_pll_get_rate(X1600_MPLL) /
		     ((readl((void __iomem *)CPM_BASE + CPM_PWMCDR) & 0xff) + 1);

	for (i = 0; i < ARRAY_SIZE(pwm_pins); i++)
		priv->level[i] = 0;

	return 0;
}

/* Off before Linux: the pins low, the channels stopped */
static int ingenic_pwm_remove(struct udevice *dev)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(pwm_pins); i++)
		ingenic_pwm_set_enable(dev, i, false);
	return 0;
}

static const struct udevice_id ingenic_pwm_ids[] = {
	{ .compatible = "ingenic,x1600-pwm" },
	{ }
};

U_BOOT_DRIVER(ingenic_pwm) = {
	.name		= "ingenic_pwm",
	.id		= UCLASS_PWM,
	.of_match	= ingenic_pwm_ids,
	.ops		= &ingenic_pwm_ops,
	.probe		= ingenic_pwm_probe,
	.remove		= ingenic_pwm_remove,
	.priv_auto	= sizeof(struct ingenic_pwm_priv),
	.flags		= DM_FLAG_OS_PREPARE,
};
