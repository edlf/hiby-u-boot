// SPDX-License-Identifier: GPL-2.0+
/*
 * Ingenic X1600 GPIO
 *
 * Laid out as Linux's Ingenic pinctrl binding: an "ingenic,x1600-pinctrl"
 * node holds one "ingenic,x1600-gpio" child per port, its "reg" the port
 * index. The ports are 0x100 apart; PA-PD are described for every
 * board, PF where a board uses it (the R3 Pro II's SD power).
 *
 * A pin's mode is four bits, INT:MSK:PAT1:PAT0:
 *   0 1 1 x	GPIO input
 *   0 1 0 v	GPIO output, level v
 *   0 0 f f	device function f (0-3)
 * Each register has set (+4) and clear (+8) aliases.
 *
 * Pulls: the X1600 has only a pull enable (PxPEN). Whether a pin pulls up
 * or down is fixed in silicon, so GPIOD_PULL_UP and GPIOD_PULL_DOWN both
 * enable it. Without either, the pull is left as it is.
 *
 * Register layout from the Ingenic X1600 SDK (U-Boot 2013.07 and the
 * 4.4 kernel's pinctrl-ingenic.c).
 */

#include <dm.h>
#include <asm/gpio.h>
#include <asm/io.h>
#include <dm/device_compat.h>
#include <linux/bitops.h>

#define PX_PIN		0x00
#define PX_INT		0x10
#define PX_MSK		0x20
#define PX_PAT1		0x30
#define PX_PAT0		0x40
#define PX_PEN		0x80

#define PX_SET		0x04
#define PX_CLR		0x08

#define PORT_STRIDE	0x100
#define PINS_PER_PORT	32

struct ingenic_gpio_priv {
	void __iomem *base;
};

static void port_set(struct udevice *dev, unsigned int reg, unsigned int pin)
{
	struct ingenic_gpio_priv *priv = dev_get_priv(dev);

	writel(BIT(pin), priv->base + reg + PX_SET);
}

static void port_clr(struct udevice *dev, unsigned int reg, unsigned int pin)
{
	struct ingenic_gpio_priv *priv = dev_get_priv(dev);

	writel(BIT(pin), priv->base + reg + PX_CLR);
}

static bool port_test(struct udevice *dev, unsigned int reg, unsigned int pin)
{
	struct ingenic_gpio_priv *priv = dev_get_priv(dev);

	return readl(priv->base + reg) & BIT(pin);
}

static int ingenic_gpio_direction_input(struct udevice *dev, unsigned int pin)
{
	port_clr(dev, PX_INT, pin);
	port_set(dev, PX_MSK, pin);
	port_set(dev, PX_PAT1, pin);
	return 0;
}

static int ingenic_gpio_set_value(struct udevice *dev, unsigned int pin,
				  int value)
{
	if (value)
		port_set(dev, PX_PAT0, pin);
	else
		port_clr(dev, PX_PAT0, pin);
	return 0;
}

/* in the SDK's order: GPIO mode, the level, then output */
static int ingenic_gpio_direction_output(struct udevice *dev, unsigned int pin,
					 int value)
{
	port_clr(dev, PX_INT, pin);
	port_set(dev, PX_MSK, pin);
	ingenic_gpio_set_value(dev, pin, value);
	port_clr(dev, PX_PAT1, pin);
	return 0;
}

static int ingenic_gpio_get_value(struct udevice *dev, unsigned int pin)
{
	return port_test(dev, PX_PIN, pin);
}

static int ingenic_gpio_get_function(struct udevice *dev, unsigned int pin)
{
	if (port_test(dev, PX_INT, pin) || !port_test(dev, PX_MSK, pin))
		return GPIOF_FUNC;
	return port_test(dev, PX_PAT1, pin) ? GPIOF_INPUT : GPIOF_OUTPUT;
}

static int ingenic_gpio_set_flags(struct udevice *dev, unsigned int pin,
				  ulong flags)
{
	if (flags & (GPIOD_PULL_UP | GPIOD_PULL_DOWN))
		port_set(dev, PX_PEN, pin);

	if (flags & GPIOD_IS_OUT)
		return ingenic_gpio_direction_output(dev, pin,
					!!(flags & GPIOD_IS_OUT_ACTIVE));
	if (flags & GPIOD_IS_IN)
		return ingenic_gpio_direction_input(dev, pin);
	return 0;
}

static const struct dm_gpio_ops ingenic_gpio_ops = {
	.direction_input	= ingenic_gpio_direction_input,
	.direction_output	= ingenic_gpio_direction_output,
	.get_value		= ingenic_gpio_get_value,
	.set_value		= ingenic_gpio_set_value,
	.get_function		= ingenic_gpio_get_function,
	.set_flags		= ingenic_gpio_set_flags,
};

static int ingenic_gpio_probe(struct udevice *dev)
{
	struct gpio_dev_priv *uc_priv = dev_get_uclass_priv(dev);
	struct ingenic_gpio_priv *priv = dev_get_priv(dev);
	static const char * const names[] = { "PA", "PB", "PC", "PD", "PE", "PF" };
	void __iomem *base;
	u32 port;

	if (dev_read_u32(dev, "reg", &port) || port >= ARRAY_SIZE(names)) {
		dev_err(dev, "bad port index\n");
		return -EINVAL;
	}

	base = dev_remap_addr(dev_get_parent(dev));
	if (!base)
		return -EINVAL;

	priv->base = base + port * PORT_STRIDE;
	uc_priv->bank_name = names[port];
	uc_priv->gpio_count = PINS_PER_PORT;

	return 0;
}

static const struct udevice_id ingenic_gpio_ids[] = {
	{ .compatible = "ingenic,x1600-gpio" },
	{ }
};

U_BOOT_DRIVER(ingenic_gpio) = {
	.name		= "ingenic_gpio",
	.id		= UCLASS_GPIO,
	.of_match	= ingenic_gpio_ids,
	.ops		= &ingenic_gpio_ops,
	.probe		= ingenic_gpio_probe,
	.priv_auto	= sizeof(struct ingenic_gpio_priv),
};

/* The pin controller only holds the ports, for now */
static const struct udevice_id ingenic_pinctrl_ids[] = {
	{ .compatible = "ingenic,x1600-pinctrl" },
	{ }
};

U_BOOT_DRIVER(ingenic_pinctrl) = {
	.name		= "ingenic_pinctrl",
	.id		= UCLASS_NOP,
	.of_match	= ingenic_pinctrl_ids,
	.bind		= dm_scan_fdt_dev,
};
