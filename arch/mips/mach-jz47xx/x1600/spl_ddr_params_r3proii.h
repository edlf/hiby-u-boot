/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * X1600 DDR parameters for the HiBy R3 Pro II: one LPDDR2 chip
 *
 * Copied unchanged (apart from this comment, the include guard and
 * "static const") from the vendor U-Boot 2013.07 SDK's generated
 * include/generated/ddr_reg_values.h for hiby_r3proii (CONFIG_X1600E_DDR:
 * LPDDR2 M54D5121632A, 64 MiB, the X1600E's own; its values are those of
 * the R3 Pro II's stock SPL). With a single entry it is used whatever the
 * eFuse SoC ID or the burned DDR ID say, as stock.
 */

#ifndef __X1600_SPL_DDR_PARAMS_R3PROII_H__
#define __X1600_SPL_DDR_PARAMS_R3PROII_H__

static const struct ddr_reg_value supported_ddr_reg_values[] = {
{
	.h.name		       = "M54D5121632A",
	.h.id		       = 0x0000000a,
	.h.type		       = 0x00000002,
	.h.freq		       = 0x14dc9380,
	.DDRC_CFG_VALUE        = 0x0a6a8a40,
	.DDRC_CTRL_VALUE       = 0x00000002,
	.DDRC_DLMR_VALUE       = 0x00000000,
	.DDRC_DDLP_VALUE       = 0x00000000,
	.DDRC_MMAP0_VALUE      = 0x000020fc,
	.DDRC_MMAP1_VALUE      = 0x00002400,
	.DDRC_REFCNT_VALUE     = 0x00540001,
	.DDRC_TIMING1_VALUE    = 0x030b0603,
	.DDRC_TIMING2_VALUE    = 0x020f0706,
	.DDRC_TIMING3_VALUE    = 0x20080417,
	.DDRC_TIMING4_VALUE    = 0x0f640030,
	.DDRC_TIMING5_VALUE    = 0xff0b0403,
	.DDRC_TIMING6_VALUE    = 0x09120505,
	.DDRC_AUTOSR_EN_VALUE  = 0x00000001,
	.DDRP_MEMCFG_VALUE     = 0x00000013,
	.DDRP_CL_VALUE         = 0x00000006,
	.DDRP_CWL_VALUE        = 0x00000003,
	.DDR_MR0_VALUE         = 0x00000000,
	.DDR_MR1_VALUE         = 0x00000183,
	.DDR_MR2_VALUE         = 0x00000204,
	.DDR_MR3_VALUE         = 0x00000302,
	.DDR_MR10_VALUE        = 0x00000aff,
	.DDR_MR11_VALUE        = 0x00000000,
	.DDR_MR63_VALUE        = 0x00003f00,
	.DDR_CHIP_0_SIZE       = 0x04000000,
	.DDR_CHIP_1_SIZE       = 0x00000000,
	.REMMAP_ARRAY[0] = 0x03020d0c,
	.REMMAP_ARRAY[1] = 0x07060504,
	.REMMAP_ARRAY[2] = 0x0b0a0908,
	.REMMAP_ARRAY[3] = 0x0f0e0100,
	.REMMAP_ARRAY[4] = 0x13121110,
},
};


#endif
