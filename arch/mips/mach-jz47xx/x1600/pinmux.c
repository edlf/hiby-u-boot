// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 pin functions
 *
 * A pin's mode is INT:MSK:PAT1:PAT0; device function f is 0 0 f[1] f[0].
 * Each register has set (+4) and clear (+8) aliases. As the SDK's
 * gpio_set_func().
 */

#include <asm/io.h>
#include <mach/x1600.h>

#define PX_INT		0x10
#define PX_MSK		0x20
#define PX_PAT1		0x30
#define PX_PAT0		0x40
#define PX_SET		0x04
#define PX_CLR		0x08
#define PORT_STRIDE	0x100

void x1600_pin_set_func(unsigned int port, u32 pins, unsigned int func)
{
	void __iomem *base = (void __iomem *)GPIO_BASE + port * PORT_STRIDE;

	writel(pins, base + PX_INT + PX_CLR);
	writel(pins, base + PX_MSK + PX_CLR);
	writel(pins, base + PX_PAT1 + (func & 2 ? PX_SET : PX_CLR));
	writel(pins, base + PX_PAT0 + (func & 1 ? PX_SET : PX_CLR));
}

/* @pins of port @port as GPIO outputs at @level */
void x1600_pin_set_output(unsigned int port, u32 pins, int level)
{
	void __iomem *base = (void __iomem *)GPIO_BASE + port * PORT_STRIDE;

	writel(pins, base + PX_INT + PX_CLR);
	writel(pins, base + PX_MSK + PX_SET);
	writel(pins, base + PX_PAT0 + (level ? PX_SET : PX_CLR));
	writel(pins, base + PX_PAT1 + PX_CLR);
}
