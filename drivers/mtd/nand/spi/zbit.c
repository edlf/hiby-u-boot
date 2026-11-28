// SPDX-License-Identifier: GPL-2.0
/*
 * Zbit Semiconductor SPI NAND
 *
 * The ZB35Q01C (1 Gbit), fitted to some HiBy R1s. Parameters as the
 * Ingenic X1600 SDK has them, which the R1's stock kernel uses too: the
 * ZB35Q01A's geometry, 2048 + 64 byte pages, 64 pages a block, 1024
 * blocks; quad needs the QE bit; ECC status in bits 5-4.
 *
 * Its read ID is 9Fh and a dummy byte (as the ZB35Q01A); the opcode-only
 * form is listed too, in case this part answers without the dummy.
 */

#include <linux/bitfield.h>
#ifndef __UBOOT__
#include <linux/device.h>
#include <linux/kernel.h>
#endif
#include <linux/mtd/spinand.h>

#define SPINAND_MFR_ZBIT	0x5E

static SPINAND_OP_VARIANTS(read_cache_variants,
		SPINAND_PAGE_READ_FROM_CACHE_1S_1S_4S_OP(0, 1, NULL, 0, 0),
		SPINAND_PAGE_READ_FROM_CACHE_1S_1S_2S_OP(0, 1, NULL, 0, 0),
		SPINAND_PAGE_READ_FROM_CACHE_FAST_1S_1S_1S_OP(0, 1, NULL, 0, 0),
		SPINAND_PAGE_READ_FROM_CACHE_1S_1S_1S_OP(0, 1, NULL, 0, 0));

static SPINAND_OP_VARIANTS(write_cache_variants,
		SPINAND_PROG_LOAD_1S_1S_4S_OP(true, 0, NULL, 0),
		SPINAND_PROG_LOAD_1S_1S_1S_OP(true, 0, NULL, 0));

static SPINAND_OP_VARIANTS(update_cache_variants,
		SPINAND_PROG_LOAD_1S_1S_4S_OP(false, 0, NULL, 0),
		SPINAND_PROG_LOAD_1S_1S_1S_OP(false, 0, NULL, 0));

/* No ECC bytes the host can see; byte 0 is the bad block marker */
static int zb35q01_ooblayout_ecc(struct mtd_info *mtd, int section,
				 struct mtd_oob_region *region)
{
	return -ERANGE;
}

static int zb35q01_ooblayout_free(struct mtd_info *mtd, int section,
				  struct mtd_oob_region *region)
{
	if (section)
		return -ERANGE;

	region->offset = 2;
	region->length = mtd->oobsize - 2;
	return 0;
}

static const struct mtd_ooblayout_ops zb35q01_ooblayout = {
	.ecc = zb35q01_ooblayout_ecc,
	.rfree = zb35q01_ooblayout_free,
};

/* as the R1's stock kernel: 1 and 3 corrected (up to 4, up to 8) */
static int zb35q01c_ecc_get_status(struct spinand_device *spinand, u8 status)
{
	switch (FIELD_GET(STATUS_ECC_MASK, status)) {
	case 0:
		return 0;
	case 1:
		return 4;
	case 3:
		return 8;
	default:
		return -EBADMSG;
	}
}

#define ZB35Q01C(method)						\
	SPINAND_INFO("ZB35Q01C",					\
		     SPINAND_ID(method, 0xc1),				\
		     NAND_MEMORG(1, 2048, 64, 64, 1024, 20, 1, 1, 1),	\
		     NAND_ECCREQ(8, 512),				\
		     SPINAND_INFO_OP_VARIANTS(&read_cache_variants,	\
					      &write_cache_variants,	\
					      &update_cache_variants),	\
		     SPINAND_HAS_QE_BIT,				\
		     SPINAND_ECCINFO(&zb35q01_ooblayout,		\
				     zb35q01c_ecc_get_status))

static const struct spinand_info zbit_spinand_table[] = {
	ZB35Q01C(SPINAND_READID_METHOD_OPCODE_DUMMY),
	ZB35Q01C(SPINAND_READID_METHOD_OPCODE),
};

static const struct spinand_manufacturer_ops zbit_spinand_manuf_ops = {
};

const struct spinand_manufacturer zbit_spinand_manufacturer = {
	.id = SPINAND_MFR_ZBIT,
	.name = "Zbit",
	.chips = zbit_spinand_table,
	.nchips = ARRAY_SIZE(zbit_spinand_table),
	.ops = &zbit_spinand_manuf_ops,
};
