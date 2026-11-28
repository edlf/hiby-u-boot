// SPDX-License-Identifier: GPL-2.0+
/*
 * Ingenic X1600 SFC (SPI flash controller), as a spi-mem controller
 *
 * The SFC can run canned command sequences ("CDT" mode, which the vendor
 * U-Boot uses), but here it runs one spi-mem operation at a time on
 * transfer phase 0: opcode, 0-4 address bytes, dummy cycles and data,
 * the data moved through the 32-bit FIFO by the CPU. That is what the
 * vendor SPL does too.
 *
 * The vendor SPL has already set the SFC clock (CPM SFCCDR, 200 MHz into
 * the SFC, 50 MHz on the bus), its timing (DEV_CONF) and the pins,
 * including IO2/IO3 for the quad reads it does itself. Those are kept;
 * set_speed() does not change the clock.
 *
 * Register layout from the Ingenic X1600 SDK (U-Boot 2013.07,
 * arch/mips/include/asm/arch-x1600/sfc.h and common/spl/spl_sfc_nand_v2.c).
 */

#include <dm.h>
#include <errno.h>
#include <spi.h>
#include <spi-mem.h>
#include <time.h>
#include <asm/io.h>
#include <asm/unaligned.h>
#include <dm/device_compat.h>
#include <linux/bitfield.h>
#include <linux/bitops.h>

#define SFC_GLB			0x0000
#define SFC_DEV_CONF		0x0004
#define SFC_TRAN_CONF0(n)	(0x0014 + (n) * 4)
#define SFC_TRAN_LEN		0x002c
#define SFC_DEV_ADDR(n)		(0x0030 + (n) * 4)
#define SFC_DEV_ADDR_PLUS(n)	(0x0048 + (n) * 4)
#define SFC_MEM_ADDR		0x0060
#define SFC_TRIG		0x0064
#define SFC_SR			0x0068
#define SFC_SCR			0x006c
#define SFC_INTC		0x0070
#define SFC_TRAN_CONF1(n)	(0x009c + (n) * 4)
#define SFC_RM_DR		0x1000

#define GLB_CDT_EN		BIT(14)
#define GLB_TRAN_DIR_WRITE	BIT(13)
#define GLB_THRESHOLD		GENMASK(12, 7)
#define GLB_OP_MODE_DMA		BIT(6)
#define GLB_PHASE_NUM		GENMASK(5, 3)

#define TRAN_CONF0_ADDR_WIDTH	GENMASK(28, 26)
#define TRAN_CONF0_CMD_EN	BIT(24)
#define TRAN_CONF0_DMY_BITS	GENMASK(22, 17)
#define TRAN_CONF0_DATA_EN	BIT(16)
#define TRAN_CONF0_CMD		GENMASK(15, 0)

#define TRAN_CONF1_TRAN_MODE	GENMASK(7, 4)
#define TRAN_MODE_STD		0x0	/* 1-1-1 */
#define TRAN_MODE_DUAL		0x1	/* 1-1-2 */
#define TRAN_MODE_QUAD		0x5	/* 1-1-4 */

#define TRIG_FLUSH		BIT(2)
#define TRIG_STOP		BIT(1)
#define TRIG_START		BIT(0)

#define SR_FIFO_NUM		GENMASK(22, 16)
#define SR_END			BIT(4)
#define SR_TREQ			BIT(3)
#define SR_RREQ			BIT(2)
#define SR_OVER			BIT(1)
#define SR_UNDER		BIT(0)
#define SR_ALL			GENMASK(4, 0)

#define SFC_THRESHOLD		32	/* FIFO words, as the SPL sets it */
#define SFC_TIMEOUT_MS		1000

struct ingenic_sfc_priv {
	void __iomem *base;
};

static u32 sfc_readl(struct ingenic_sfc_priv *priv, unsigned int reg)
{
	return readl(priv->base + reg);
}

static void sfc_writel(struct ingenic_sfc_priv *priv, unsigned int reg, u32 val)
{
	writel(val, priv->base + reg);
}

static int sfc_tran_mode(const struct spi_mem_op *op)
{
	switch (op->data.nbytes ? op->data.buswidth : 1) {
	case 1:
		return TRAN_MODE_STD;
	case 2:
		return TRAN_MODE_DUAL;
	case 4:
		return TRAN_MODE_QUAD;
	default:
		return -EINVAL;
	}
}

/*
 * Command, address and dummy are single-bit in every mode used here;
 * only the data can be wide (1-1-1, 1-1-2, 1-1-4).
 */
static bool ingenic_sfc_supports_op(struct spi_slave *slave,
				    const struct spi_mem_op *op)
{
	if (!spi_mem_default_supports_op(slave, op))
		return false;

	if (op->cmd.nbytes != 1 || op->cmd.buswidth != 1)
		return false;
	if (op->addr.nbytes > 4 ||
	    (op->addr.nbytes && op->addr.buswidth != 1))
		return false;
	if (op->dummy.nbytes &&
	    (op->dummy.buswidth != 1 || op->dummy.nbytes > 7))
		return false;

	return sfc_tran_mode(op) >= 0;
}

static int sfc_wait(struct ingenic_sfc_priv *priv, u32 bits, u32 *sr)
{
	ulong start = get_timer(0);

	for (;;) {
		*sr = sfc_readl(priv, SFC_SR);
		if (*sr & (SR_OVER | SR_UNDER))
			return -EIO;
		if (*sr & bits)
			return 0;
		if (get_timer(start) > SFC_TIMEOUT_MS)
			return -ETIMEDOUT;
	}
}

static int sfc_read_fifo(struct ingenic_sfc_priv *priv, u8 *buf, size_t len)
{
	size_t words = DIV_ROUND_UP(len, 4);
	u32 sr, val;
	int ret, n;

	while (words) {
		ret = sfc_wait(priv, SR_RREQ | SR_END, &sr);
		if (ret)
			return ret;
		sfc_writel(priv, SFC_SCR, SR_RREQ);

		/* whatever is in the FIFO, the tail included */
		n = FIELD_GET(SR_FIFO_NUM, sr);
		if (!n && (sr & SR_END))
			return -EIO;	/* ended short */
		for (; n && words; n--, words--) {
			val = sfc_readl(priv, SFC_RM_DR);
			if (len >= 4) {
				put_unaligned_le32(val, buf);
				buf += 4;
				len -= 4;
			} else {
				memcpy(buf, &val, len);	/* little endian */
				len = 0;
			}
		}
	}

	return 0;
}

static int sfc_write_fifo(struct ingenic_sfc_priv *priv, const u8 *buf,
			  size_t len)
{
	size_t words = DIV_ROUND_UP(len, 4);
	u32 sr, val;
	int ret, n;

	while (words) {
		ret = sfc_wait(priv, SR_TREQ, &sr);
		if (ret)
			return ret;
		sfc_writel(priv, SFC_SCR, SR_TREQ);

		for (n = SFC_THRESHOLD; n && words; n--, words--) {
			if (len >= 4) {
				val = get_unaligned_le32(buf);
				buf += 4;
				len -= 4;
			} else {
				val = 0;
				memcpy(&val, buf, len);
				len = 0;
			}
			sfc_writel(priv, SFC_RM_DR, val);
		}
	}

	return 0;
}

static int ingenic_sfc_exec_op(struct spi_slave *slave,
			       const struct spi_mem_op *op)
{
	struct udevice *bus = dev_get_parent(slave->dev);
	struct ingenic_sfc_priv *priv = dev_get_priv(bus);
	bool out = op->data.dir == SPI_MEM_DATA_OUT;
	u32 glb, conf0, conf1, sr;
	int mode, ret;

	mode = sfc_tran_mode(op);
	if (mode < 0)
		return mode;

	sfc_writel(priv, SFC_TRIG, TRIG_STOP);

	/* one phase, CPU through the FIFO, the SPL's FIFO threshold */
	glb = sfc_readl(priv, SFC_GLB);
	glb &= ~(GLB_CDT_EN | GLB_OP_MODE_DMA | GLB_PHASE_NUM |
		 GLB_TRAN_DIR_WRITE | GLB_THRESHOLD);
	glb |= FIELD_PREP(GLB_PHASE_NUM, 1) |
	       FIELD_PREP(GLB_THRESHOLD, SFC_THRESHOLD);
	if (out)
		glb |= GLB_TRAN_DIR_WRITE;
	sfc_writel(priv, SFC_GLB, glb);

	conf0 = TRAN_CONF0_CMD_EN |
		FIELD_PREP(TRAN_CONF0_CMD, op->cmd.opcode) |
		FIELD_PREP(TRAN_CONF0_ADDR_WIDTH, op->addr.nbytes) |
		FIELD_PREP(TRAN_CONF0_DMY_BITS, op->dummy.nbytes * 8);
	if (op->data.nbytes)
		conf0 |= TRAN_CONF0_DATA_EN;
	sfc_writel(priv, SFC_TRAN_CONF0(0), conf0);

	conf1 = sfc_readl(priv, SFC_TRAN_CONF1(0));
	conf1 &= ~TRAN_CONF1_TRAN_MODE;
	conf1 |= FIELD_PREP(TRAN_CONF1_TRAN_MODE, mode);
	sfc_writel(priv, SFC_TRAN_CONF1(0), conf1);

	sfc_writel(priv, SFC_TRAN_LEN, op->data.nbytes);
	sfc_writel(priv, SFC_DEV_ADDR(0), op->addr.val);
	sfc_writel(priv, SFC_DEV_ADDR_PLUS(0), 0);
	sfc_writel(priv, SFC_MEM_ADDR, 0);

	sfc_writel(priv, SFC_INTC, SR_ALL);	/* polled */
	sfc_writel(priv, SFC_SCR, SR_ALL);
	sfc_writel(priv, SFC_TRIG, TRIG_FLUSH);
	sfc_writel(priv, SFC_TRIG, TRIG_START);

	ret = 0;
	if (op->data.nbytes) {
		if (out)
			ret = sfc_write_fifo(priv, op->data.buf.out,
					     op->data.nbytes);
		else
			ret = sfc_read_fifo(priv, op->data.buf.in,
					    op->data.nbytes);
	}
	if (!ret)
		ret = sfc_wait(priv, SR_END, &sr);

	sfc_writel(priv, SFC_SCR, SR_ALL);
	if (ret) {
		dev_err(bus, "op 0x%02x failed: %d (SR 0x%08x)\n",
			op->cmd.opcode, ret, sfc_readl(priv, SFC_SR));
		sfc_writel(priv, SFC_TRIG, TRIG_STOP);
		sfc_writel(priv, SFC_TRIG, TRIG_FLUSH);
	}

	return ret;
}

static const struct spi_controller_mem_ops ingenic_sfc_mem_ops = {
	.supports_op	= ingenic_sfc_supports_op,
	.exec_op	= ingenic_sfc_exec_op,
};

/* The clock stays as the SPL set it */
static int ingenic_sfc_set_speed(struct udevice *bus, uint hz)
{
	return 0;
}

static int ingenic_sfc_set_mode(struct udevice *bus, uint mode)
{
	return 0;
}

static const struct dm_spi_ops ingenic_sfc_ops = {
	.mem_ops	= &ingenic_sfc_mem_ops,
	.set_speed	= ingenic_sfc_set_speed,
	.set_mode	= ingenic_sfc_set_mode,
};

static int ingenic_sfc_probe(struct udevice *bus)
{
	struct ingenic_sfc_priv *priv = dev_get_priv(bus);

	priv->base = dev_remap_addr(bus);
	if (!priv->base)
		return -EINVAL;

	return 0;
}

static const struct udevice_id ingenic_sfc_ids[] = {
	{ .compatible = "ingenic,x1600-sfc" },
	{ }
};

U_BOOT_DRIVER(ingenic_sfc) = {
	.name		= "ingenic_sfc",
	.id		= UCLASS_SPI,
	.of_match	= ingenic_sfc_ids,
	.ops		= &ingenic_sfc_ops,
	.probe		= ingenic_sfc_probe,
	.priv_auto	= sizeof(struct ingenic_sfc_priv),
};
