/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * X1600 boot ROM header for an SPL on SPI NAND
 *
 * The first 2048 bytes of the SPL image, as the vendor SDK lays them out
 * (U-Boot 2013.07 arch/mips/cpu/xburst/x1600/start.S,
 * SETUP_SPL_SFC_NAND_HEADER, and tools/ingenic-tools/spl_params_fixer_x1600.c).
 * The boot ROM loads the image to CONFIG_SPL_TEXT_BASE and starts it at
 * offset 2048, right after this header.
 *
 *   0x000  0x03040506 0x55aa5502   magic
 *   0x008  (pages per block / 32) << 16 | (bytes per page / 1024) << 24
 *   0x009  crc7 of the image from 2048 to its end           (*)
 *   0x00c  16-bit image length                              (*)
 *   0x00e  crc7 of the parameter block at 0x100..0x1ff      (*)
 *   0x00f  crc7 of bytes 0x00..0x0e                         (*)
 *   0x080  DDR ID, twice (low and high half): what the burner writes;
 *          CONFIG_X1600_SPL_DDR_ID, 0 (none) as the SDK builds it
 *   0x100  parameter block "INGE": clocks for the ROM to switch to and
 *          the image length rounded up to 512 (*)
 *
 * The fields marked (*) are filled in after linking by
 * tools/ingenic_spl_crc, as the SDK's spl_params_fixer and spi_checksum.
 */

/* SPI NAND geometry the ROM is told (vendor x1600_base_common.h) */
#define X1600_SPL_NAND_BPP	(2048 + 64)	/* bytes per page */
#define X1600_SPL_NAND_PPB	64		/* pages per block */

/*
 * Parameter block (spl_params_fixer_x1600.c): the boot ROM programs these
 * CPM registers before it reads the rest of the SPL. APLL 624 MHz from
 * the 24 MHz EXTAL (M 52, N 1, OD1 2, OD0 1); CPU 1/1, L2 1/2, AHB0 and
 * AHB2 1/4, APB 1/8 of it; DDR, SFC dividers on SCLK_A.
 */
#define X1600_SPL_ROM_PLLFREQ	624000000
#define X1600_SPL_ROM_CPCCR	0x95073310	/* SEL 2/1/1/1, div 8/4/4/2/1 */
#define X1600_SPL_APLL_VAL	0x034051c1	/* M 52, N 1, OD1 2, OD0 1, EN */
#define X1600_SPL_APLL_POLL	0x0000000c	/* ON | LOCK */
#define X1600_SPL_CPCCR_FRQ	0x55773310	/* dividers first, CE set */
#define X1600_SPL_CPCCR_FRQ_POLL 0x00000007	/* CPCSR: dividers busy */
#define X1600_SPL_CPCCR_SEL	0x95073310	/* then the selects */
#define X1600_SPL_CPCCR_SEL_POLL 0xf0000000	/* CPCSR: selects done */
#define X1600_SPL_DDR_VAL	0x60000007	/* DDRCDR: SCLK_A, CE, /8 */
#define X1600_SPL_SFC_VAL	0x2000000f	/* SFCCDR: SCLK_A, CE, /16 */
#define X1600_SPL_CDR_BUSY	0x10000000

/* CPM register offsets the descriptors name */
#define X1600_SPL_CPM_CPCCR	0x00
#define X1600_SPL_CPM_CPAPCR	0x10
#define X1600_SPL_CPM_DDRCDR	0x2c
#define X1600_SPL_CPM_SFCCDR	0x74
#define X1600_SPL_CPM_CPCSR	0xd4

/* One CPM descriptor: set register, poll register, value, poll masks */
.macro X1600_SPL_DESC set, poll, val, poll_h, poll_l
	.hword	\set, \poll
	.word	\val, \poll_h, \poll_l
.endm

.macro X1600_SPL_HEADER
	/* 0x000: magic, NAND geometry; crc7 and length filled in later */
	.word	0x03040506
	.word	0x55aa5502
	.word	((X1600_SPL_NAND_PPB / 32) << 16) | \
		((X1600_SPL_NAND_BPP / 1024) << 24)
	.word	0
	.space	0x80 - 16, 0

	/* 0x080: DDR ID, read when the eFuse SoC ID is not a known one */
	.hword	CONFIG_X1600_SPL_DDR_ID, CONFIG_X1600_SPL_DDR_ID
	.space	0x100 - 0x84, 0

	/* 0x100: parameter block */
	.ascii	"INGE"
	.word	0				/* length, filled in later */
	.word	X1600_SPL_ROM_PLLFREQ
	.word	X1600_SPL_ROM_CPCCR
	/*
	 * NAND timing bytes: set_rw 3, wait_rw 14, hold_rw 6, set_cs 20,
	 * wait_cs 6, trr 12, tedo 15, trhw 30, the rest 0
	 */
	.byte	3, 14, 6, 20, 6, 12, 15, 0
	.byte	0, 0, 0, 0, 0, 30, 0, 0
	X1600_SPL_DESC X1600_SPL_CPM_CPAPCR, X1600_SPL_CPM_CPAPCR, \
		X1600_SPL_APLL_VAL, X1600_SPL_APLL_POLL, 0
	X1600_SPL_DESC X1600_SPL_CPM_CPCCR, X1600_SPL_CPM_CPCSR, \
		X1600_SPL_CPCCR_FRQ, 0, X1600_SPL_CPCCR_FRQ_POLL
	X1600_SPL_DESC X1600_SPL_CPM_CPCCR, X1600_SPL_CPM_CPCSR, \
		X1600_SPL_CPCCR_SEL, X1600_SPL_CPCCR_SEL_POLL, 0
	X1600_SPL_DESC X1600_SPL_CPM_DDRCDR, X1600_SPL_CPM_DDRCDR, \
		X1600_SPL_DDR_VAL, 0, X1600_SPL_CDR_BUSY
	X1600_SPL_DESC X1600_SPL_CPM_SFCCDR, X1600_SPL_CPM_SFCCDR, \
		X1600_SPL_SFC_VAL, 0, X1600_SPL_CDR_BUSY
	X1600_SPL_DESC 0xffff, 0xffff, 0, 0, 0	/* end */
	.space	0x200 - 0x180, 0

	/* 0x200..0x7ff: zero, as the SDK's "reserved for secure boot" */
	.space	0x800 - 0x200, 0
.endm
