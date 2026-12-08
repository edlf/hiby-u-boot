// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 SPL: SPI NAND reads through the SFC, and the burner partition table
 *
 * Ported from the vendor U-Boot 2013.07 SDK's SPL loader
 * (common/spl/spl_sfc_nand_v2.c, as the HiBy R1 builds it): the SFC in
 * its simple "one command per transfer" mode, data through the FIFO by
 * the CPU (no DMA, so no cache maintenance for the reads), quad output
 * reads (0x6b) from the chip's page cache. The same command sequences,
 * bad block and ECC handling: a block whose first page's OOB byte 0 is
 * not 0xff is skipped, a page read with an uncorrectable ECC error is
 * retried 5 times and then its block is skipped too, as the burner and
 * Linux lay data out.
 *
 * Besides reads, only the block erase the SDK's OTA record check uses.
 */

#include <errno.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <mach/x1600.h>
#include <mach/x1600_spl.h>

/* asm/arch/sfc.h */
#define SFC_GLB			0x0000
#define SFC_DEV_CONF		0x0004
#define SFC_TRAN_CONF0(n)	(0x0014 + (n) * 4)
#define SFC_TRAN_LEN		0x002c
#define SFC_DEV_ADDR(n)		(0x0030 + (n) * 4)
#define SFC_TRIG		0x0064
#define SFC_SR			0x0068
#define SFC_SCR			0x006c
#define SFC_TRAN_CONF1(n)	(0x009c + (n) * 4)
#define SFC_RM_DR		0x1000

#define GLB_TRAN_DIR		BIT(13)
#define GLB_THRESHOLD_OFFSET	7
#define GLB_THRESHOLD_MSK	(0x3f << GLB_THRESHOLD_OFFSET)
#define THRESHOLD		32

#define TRAN_CONF1_TRAN_MODE_OFFSET	4
#define TRAN_CONF1_TRAN_MODE_MSK	(0xf << TRAN_CONF1_TRAN_MODE_OFFSET)
#define TM_STD_SPI		0
#define TM_QI_QO_SPI		5

/* TRAN_CONF0 as the SDK's sfc_tranconf_r bit fields */
#define TRAN_CONF0_CMD(c)	((c) & 0xffff)
#define TRAN_CONF0_DATA_EN	BIT(16)
#define TRAN_CONF0_DMY(d)	(((d) & 0x3f) << 17)
#define TRAN_CONF0_CMD_EN	BIT(24)
#define TRAN_CONF0_ADDR_W(w)	(((w) & 0x7) << 26)

#define TRIG_START		BIT(0)
#define TRIG_STOP		BIT(1)
#define TRIG_FLUSH		BIT(2)

#define SR_END			BIT(4)
#define SR_RECE_REQ		BIT(2)
#define SR_TRAN_REQ		BIT(3)
#define SCR_CLR_END		BIT(4)
#define SCR_CLR_TREQ		BIT(3)
#define SCR_CLR_RREQ		BIT(2)

/* generated/sfc_timing_val.h (sfc_timing_params) */
#define DEF_TIM_VAL		0x00010127

/* CONFIG_SFC_NAND_INIT_RATE */
#define SFC_RATE		200000000

/* asm/arch/spinand.h */
#define SPINAND_CMD_RDID	0x9f
#define SPINAND_CMD_PARD	0x13
#define SPINAND_CMD_GET_FEATURE	0x0f
#define SPINAND_CMD_SET_FEATURE	0x1f
#define SPINAND_CMD_RDCH_X4	0x6b
#define SPINAND_CMD_WREN	0x06
#define SPINAND_CMD_ERASE_128K	0xd8
#define SPINAND_ADDR_PROTECT	0xa0
#define SPINAND_ADDR_FEATURE	0xb0
#define SPINAND_ADDR_STATUS	0xc0
#define BITS_QUAD_EN		BIT(0)
#define BITS_BUF_EN		BIT(3)
#define BITS_ECC_EN		BIT(4)

#define SPI_NAND_PPB		64	/* CONFIG_SPI_NAND_PPB */

/* burner partition table (CONFIG_SPIFLASH_PART_OFFSET) */
#define PART_TABLE_OFF		0x5800
#define PART_TABLE_SIZE		1024	/* SPINAND_PARAM_SIZE */
#define PART_MAGIC		0x646e616e	/* "nand" */

struct spl_nand_param {
	unsigned int pagesize:16;
	unsigned int id_manufactory:8;
	unsigned int device_id:16;

	unsigned int addrlen:2;
	unsigned int ecc_bit:3;
	unsigned int bit_counts:3;

	unsigned char eccstat_count;
	unsigned char eccerrstatus[2];
} __aligned(4);

#include "spl_nand_params.h"

struct jz_sfcnand_partition {
	char name[32];
	u32 size;
	u32 offset;
	u32 mask_flags;
	u32 manager_mode;
};

struct jz_sfcnand_burner_param {
	u32 magic_num;
	s32 partition_num;
	struct jz_sfcnand_partition partition[];
};

static const struct spl_nand_param *curr_device;

static void sfc_writel(u32 val, unsigned int off)
{
	writel(val, (void __iomem *)SFC_BASE + off);
}

static u32 sfc_readl(unsigned int off)
{
	return readl((void __iomem *)SFC_BASE + off);
}

static void clear_end(void)
{
	while (!(sfc_readl(SFC_SR) & SR_END))
		;
	sfc_writel(SCR_CLR_END, SFC_SCR);
}

/*
 * SFC_SEND_COMMAND() and sfc_send_cmd(): one command (+ address, dummy
 * cycles, data) on channel 0. @dir 1 writes data to the chip.
 */
static void sfc_send_cmd(u8 cmd, u32 len, u32 addr, u8 addr_width,
			 u8 dummy, int data_en, int dir)
{
	u32 conf0, tmp;

	conf0 = TRAN_CONF0_CMD_EN | TRAN_CONF0_CMD(cmd) |
		TRAN_CONF0_ADDR_W(addr_width) | TRAN_CONF0_DMY(dummy) |
		(data_en ? TRAN_CONF0_DATA_EN : 0);

	sfc_writel(TRIG_STOP, SFC_TRIG);

	tmp = sfc_readl(SFC_TRAN_CONF1(0));
	tmp &= ~TRAN_CONF1_TRAN_MODE_MSK;
	tmp |= (cmd == SPINAND_CMD_RDCH_X4 ? TM_QI_QO_SPI : TM_STD_SPI) <<
	       TRAN_CONF1_TRAN_MODE_OFFSET;
	sfc_writel(tmp, SFC_TRAN_CONF1(0));
	sfc_writel(conf0, SFC_TRAN_CONF0(0));

	tmp = sfc_readl(SFC_GLB);
	if (dir)
		tmp |= GLB_TRAN_DIR;
	else
		tmp &= ~GLB_TRAN_DIR;
	sfc_writel(tmp, SFC_GLB);

	sfc_writel(len, SFC_TRAN_LEN);
	sfc_writel(addr, SFC_DEV_ADDR(0));

	sfc_writel(TRIG_FLUSH, SFC_TRIG);
	sfc_writel(TRIG_START, SFC_TRIG);
}

/* sfc_read_data(): whole words, so @data needs room for (len + 3) & ~3 */
static void sfc_read_data(u32 *data, unsigned int length)
{
	unsigned int len = (length + 3) / 4, done = 0, n, i;

	while (done < len) {
		if (!(sfc_readl(SFC_SR) & SR_RECE_REQ))
			continue;
		sfc_writel(SCR_CLR_RREQ, SFC_SCR);
		n = min(len - done, (unsigned int)THRESHOLD);
		for (i = 0; i < n; i++)
			*data++ = sfc_readl(SFC_RM_DR);
		done += n;
	}
	clear_end();
}

/* sfc_write_data(): one word */
static void sfc_write_word(u32 data)
{
	while (!(sfc_readl(SFC_SR) & SR_TRAN_REQ))
		;
	sfc_writel(SCR_CLR_TREQ, SFC_SCR);
	sfc_writel(data, SFC_RM_DR);
	clear_end();
}

static u32 spinand_get_status(void)
{
	u32 status = 0;

	sfc_send_cmd(SPINAND_CMD_GET_FEATURE, 1, SPINAND_ADDR_STATUS, 1, 0,
		     1, 0);
	sfc_read_data(&status, 1);
	return status;
}

/*
 * spinand_read_page(): @len bytes from @column of @page. Returns 0, 1
 * when @page starts a block marked bad, or -1 for an uncorrectable ECC
 * error.
 */
static int spinand_read_page(u32 page, u32 column, void *dst, u32 len)
{
	const struct spl_nand_param *d = curr_device;
	u32 oob = 0, status;
	int oob_pass = 0;
	int i;

again:
	if (oob_pass) {
		column = d->pagesize;
		len = 4;
		dst = &oob;
	}

	sfc_send_cmd(SPINAND_CMD_PARD, 0, page, 3, 0, 0, 0);
	clear_end();
	do {
		status = spinand_get_status();
	} while (status & 0x1);

	status &= 0xff;
	for (i = 0; i < d->eccstat_count; i++)
		if (((status >> d->ecc_bit) & ~(0xff << d->bit_counts)) ==
		    d->eccerrstatus[i])
			return -1;

	/* plane select (2 Gbit, two-plane chips) */
	if (d->device_id == 0x22 ||	/* MX35LF2GE4AB */
	    d->device_id == 0x72 ||	/* DS35Q2GAXXX, ZD35Q2GA */
	    d->device_id == 0xf1 ||	/* DS35X1GBXXX */
	    d->device_id == 0xf2 ||	/* DS35Q2GBXXX */
	    d->device_id == 0x24)	/* XT26G02E */
		column |= ((page >> 6) & 1) << 12;

	sfc_send_cmd(SPINAND_CMD_RDCH_X4, len, column, d->addrlen, 8, 1, 0);
	sfc_read_data(dst, len);

	if (!oob_pass && !(page % SPI_NAND_PPB)) {
		oob_pass = 1;
		goto again;
	}
	if (oob_pass && (oob & 0xff) != 0xff)
		return 1;

	return 0;
}

static int probe_id_list(const u8 *id)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(nand_param); i++) {
		const struct spl_nand_param *p = &nand_param[i];

		if (p->id_manufactory != id[0])
			continue;
		if ((p->device_id > 0 && p->device_id <= 0xff &&
		     p->device_id == id[1]) ||
		    (p->device_id > 0xff &&
		     p->device_id == (id[2] | id[1] << 8))) {
			curr_device = p;
			return 0;
		}
	}
	return -ENODEV;
}

/* sfc_controler_init() and spinand_init() */
int x1600_spl_sfc_nand_init(void)
{
	static const u8 addrlen[] = { 0, 1 };
	u32 id, tmp, cfg;
	int i;

	x1600_spl_sfc_clk_set(SFC_RATE);

	tmp = sfc_readl(SFC_GLB);
	tmp &= ~GLB_THRESHOLD_MSK;
	tmp |= THRESHOLD << GLB_THRESHOLD_OFFSET;
	sfc_writel(tmp, SFC_GLB);

	/* tSH 5 cycles, tSETUP and tHOLD 1/2 cycle */
	sfc_writel(DEF_TIM_VAL, SFC_DEV_CONF);

	/* read ID: right after the command, or after a dummy byte */
	for (i = 0; i < ARRAY_SIZE(addrlen); i++) {
		id = 0;
		sfc_send_cmd(SPINAND_CMD_RDID, 3, 0, addrlen[i], 0, 1, 0);
		sfc_read_data(&id, 3);
		if (!probe_id_list((const u8 *)&id))
			break;
	}
	if (i == ARRAY_SIZE(addrlen))
		return -ENODEV;

	/*
	 * No write protection; quad, on-chip ECC, buffer read mode. On the
	 * GigaDevice M7 (GD5F1GM7/GD5F2GM7) bit 3 is BPL instead, which would
	 * freeze the protection register until the next power cycle, so Linux
	 * could not protect the bootloader blocks: leave it clear there.
	 */
	cfg = BITS_QUAD_EN | BITS_ECC_EN;
	if (!(curr_device->id_manufactory == 0xc8 &&
	      (curr_device->device_id == 0x91 || curr_device->device_id == 0x92)))
		cfg |= BITS_BUF_EN;
	sfc_send_cmd(SPINAND_CMD_SET_FEATURE, 1, SPINAND_ADDR_PROTECT, 1, 0,
		     1, 1);
	sfc_write_word(0);
	sfc_send_cmd(SPINAND_CMD_SET_FEATURE, 1, SPINAND_ADDR_FEATURE, 1, 0,
		     1, 1);
	sfc_write_word(cfg);

	return 0;
}

/*
 * sfc_nand_load(): @len bytes from flash offset @offs to @dst, skipping
 * bad blocks. @dst must be word aligned, with room for @len rounded up
 * to a word.
 */
int x1600_spl_sfc_nand_read(u32 offs, u32 len, void *dst)
{
	u32 pagesize = curr_device->pagesize;
	u32 page, column, rlen;
	u8 *buf = dst;
	int ret, retry = 5;

	while (len) {
		page = offs / pagesize;
		column = offs % pagesize;
		rlen = min(pagesize - column, len);

		ret = spinand_read_page(page, column, buf, rlen);
		if (ret > 0) {
			/* bad block: the data is in the next one */
			offs += SPI_NAND_PPB * pagesize;
			continue;
		}
		if (ret < 0 && retry--)
			continue;
		if (retry < 0) {
			/* still ECC errors after 5 retries: as a bad block */
			retry = 5;
			offs += SPI_NAND_PPB * pagesize;
			continue;
		}

		buf += rlen;
		offs += rlen;
		len -= rlen;
		retry = 5;
	}

	return 0;
}

/*
 * A read straight from one page, without sfc_nand_load()'s bad block
 * skipping (ota_read_raw() without its retries). Returns 0, 1 when
 * @offs is in the first page of a block marked bad, or -1 for an
 * uncorrectable ECC error.
 */
int x1600_spl_sfc_nand_read_page(u32 offs, void *dst, u32 len)
{
	u32 pagesize = curr_device->pagesize;

	return spinand_read_page(offs / pagesize, offs % pagesize, dst, len);
}

/* sfc_do_erase_blk(): erase the 128 KiB block at @offs (block aligned) */
void x1600_spl_sfc_nand_erase_block(u32 offs)
{
	sfc_send_cmd(SPINAND_CMD_WREN, 0, 0, 0, 0, 0, 0);
	clear_end();
	sfc_send_cmd(SPINAND_CMD_ERASE_128K, 0, offs / 2048, 3, 0, 0, 0);
	clear_end();
	while (spinand_get_status() & 0x1)
		;
}

/*
 * get_partitions(): the burner partition table at 0x5800, read to @buf
 * (PART_TABLE_SIZE bytes, word aligned). -ENOENT when it is not one.
 */
int x1600_spl_part_table_read(void *buf)
{
	const struct jz_sfcnand_burner_param *t = buf;
	int max = (PART_TABLE_SIZE - sizeof(*t)) / sizeof(t->partition[0]);

	x1600_spl_sfc_nand_read(PART_TABLE_OFF, PART_TABLE_SIZE, buf);

	if (t->magic_num != PART_MAGIC || t->partition_num < 1 ||
	    t->partition_num > max)
		return -ENOENT;
	return 0;
}

/* get_part_by_name(), in a table x1600_spl_part_table_read() checked */
int x1600_spl_part_get(const void *table, const char *name,
		       struct x1600_spl_part *part)
{
	const struct jz_sfcnand_burner_param *t = table;
	int i;

	for (i = 0; i < t->partition_num; i++) {
		const struct jz_sfcnand_partition *p = &t->partition[i];

		if (!strncmp(p->name, name, sizeof(p->name))) {
			part->offset = p->offset;
			part->size = p->size;
			return 0;
		}
	}
	return -ENOENT;
}
