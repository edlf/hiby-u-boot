/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * X1600 SPL: what the SoC code offers the board's boot policy
 */

#ifndef __MACH_X1600_SPL_H__
#define __MACH_X1600_SPL_H__

#include <linux/types.h>

/* spl_clk.c */
void x1600_spl_clk_prepare(void);
void x1600_spl_pll_init(void);
void x1600_spl_clk_init(void);
void x1600_spl_ddr_clk_set(ulong rate);
void x1600_spl_sfc_clk_set(ulong rate);
void x1600_spl_ddr_reset_dll(void);
void x1600_spl_uart_clk_enable(void);
void x1600_spl_otg_release_reset(void);

/* spl_sdram.c */
void x1600_spl_sdram_init(void);
/* get_ddr_size(): chip select 0 of the DDR parameters in use, in MiB */
unsigned int x1600_spl_ddr_size_mb(void);

/* spl_sfc_nand.c */
struct x1600_spl_part {
	u32 offset;
	u32 size;
};

int x1600_spl_sfc_nand_init(void);
int x1600_spl_sfc_nand_read(u32 offs, u32 len, void *dst);
int x1600_spl_sfc_nand_read_page(u32 offs, void *dst, u32 len);
void x1600_spl_sfc_nand_erase_block(u32 offs);
#define X1600_SPL_PART_TABLE_SIZE	1024
int x1600_spl_part_table_read(void *buf);
int x1600_spl_part_get(const void *table, const char *name,
		       struct x1600_spl_part *part);

/* spl_adc.c: SADC channel @ch in mV (Vref 3300 mV), -1 on error */
int x1600_spl_adc_read_mv(unsigned int ch, unsigned int sample_ms);

/* spl.c */
void x1600_spl_puts(const char *s);
void x1600_spl_puthex(u32 val);
u32 x1600_spl_scratchpad_get(void);
void x1600_spl_scratchpad_set(u32 val);

/*
 * U-Boot proper, from NAND 0x6800 to the end of @uboot ("uboot", from
 * the partition table; NULL: 0x79800 bytes).
 */
void __noreturn x1600_spl_start_uboot(const struct x1600_spl_part *uboot);

/*
 * The legacy uImage (Linux, MIPS) at the start of @part: its header
 * checked (magic, header crc32, OS, where it loads), then the image read
 * to its load address minus the header size, as the SDK's SPL loads it.
 * Returns the entry point, 0 when the header is not good.
 */
ulong x1600_spl_load_uimage(const struct x1600_spl_part *part);
/* jump_to_image_linux(): a0 = 2, a1 = { 0, @cmdline } at 0x80000800 */
void __noreturn x1600_spl_start_linux(ulong entry, const char *cmdline);

/*
 * The boot policy, called once DDR and the SPI NAND are up. The weak
 * default starts U-Boot proper; board code overrides it.
 */
void __noreturn x1600_spl_board_boot(void);

/*
 * Stop for good, with @code (X1600_SPL_HANG_*) on the UART. Nothing else
 * shows it: without a UART, a hang in the SPL looks like any other
 * black screen.
 */
#define X1600_SPL_HANG_DDR_TYPE	1	/* unknown DDR type in the params */
#define X1600_SPL_HANG_NAND_ID	2	/* SPI NAND not in the table */
void __noreturn x1600_spl_hang(u32 code);

#endif /* __MACH_X1600_SPL_H__ */
