// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 eFuse, read only
 *
 * As the HiBy players' soc_efuse kernel module (sonix-tree
 * kernel/module_drivers/hiby/common/soc_efuse): the read timing from the
 * AHB2 clock, then up to 32 bytes a read, little-endian words. CHIP_ID
 * is the 16 bytes at address 0x00.
 */

#include <errno.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>

#define EFUSE_CTRL		0x00
#define EFUSE_CFG		0x04
#define EFUSE_STATE		0x08
#define EFUSE_DATA(n)		(0x0c + 4 * (n))

#define EFUSE_CTRL_ADDR_SHIFT	21	/* byte address */
#define EFUSE_CTRL_LEN_SHIFT	16	/* bytes - 1 */
#define EFUSE_CTRL_RD_EN	BIT(0)
#define EFUSE_STATE_RD_DONE	BIT(0)

#define EFUSE_CHUNK		32
#define CPM_CLKGR_EFUSE		BIT(1)
#define EFUSE_TIMEOUT_US	10000

/* soc_efuse's efuse_timing(), the read half: rd_adj and rd_strobe */
static int efuse_set_timing(void)
{
	ulong h2 = x1600_h2clk_get_rate();
	unsigned int ns, rd_adj;
	int rd_strobe;

	if (!h2)
		return -EINVAL;
	ns = 1000000000 / h2;
	if (!ns)
		ns = 1;
	rd_adj = 7 / ns;
	if ((rd_adj + 1) * ns < 8)
		return -EINVAL;
	rd_strobe = (int)(35 / ns) - 4 - rd_adj;
	if (rd_strobe < 0)
		rd_strobe = 0;
	if ((rd_adj + 5 + rd_strobe) * ns < 36)
		return -EINVAL;

	clrsetbits_le32((void __iomem *)EFUSE_BASE + EFUSE_CFG,
			GENMASK(23, 16), rd_adj << 20 | rd_strobe << 16);
	return 0;
}

int x1600_efuse_read(unsigned int addr, u8 *buf, unsigned int len)
{
	void __iomem *efuse = (void __iomem *)EFUSE_BASE;
	int ret, i, n, t;
	u32 ctrl, word;

	clrbits_le32((void __iomem *)CPM_BASE + CPM_CLKGR0, CPM_CLKGR_EFUSE);
	ret = efuse_set_timing();
	if (ret)
		return ret;

	while (len) {
		n = min_t(unsigned int, len, EFUSE_CHUNK);
		ctrl = (n - 1) << EFUSE_CTRL_LEN_SHIFT |
		       addr << EFUSE_CTRL_ADDR_SHIFT;
		writel(0, efuse + EFUSE_CTRL);
		writel(0, efuse + EFUSE_STATE);
		writel(ctrl, efuse + EFUSE_CTRL);
		writel(ctrl | EFUSE_CTRL_RD_EN, efuse + EFUSE_CTRL);
		for (t = 0; !(readl(efuse + EFUSE_STATE) & EFUSE_STATE_RD_DONE);
		     t++) {
			if (t >= EFUSE_TIMEOUT_US)
				return -ETIMEDOUT;
			udelay(1);
		}
		for (i = 0; i < n; i += 4) {
			word = readl(efuse + EFUSE_DATA(i / 4));
			memcpy(buf + i, &word, min(4, n - i));
		}
		writel(0, efuse + EFUSE_STATE);
		buf += n;
		addr += n;
		len -= n;
	}
	return 0;
}
