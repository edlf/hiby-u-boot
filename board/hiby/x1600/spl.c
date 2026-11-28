// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: what the SPL boots
 *
 * The vendor SPL's decision (U-Boot 2013.07 SDK as HiBy builds it:
 * common/spl/spl_sfc_nand_v2.c spl_sfc_nand_os_ota_load(), spl_ota_check(),
 * board/ingenic/hiby_x1600/adc_key.c, include/configs/hiby_x1600_common.h
 * and hiby_r1.h), in the same order and with the same priorities:
 *
 *  1. the "ota" record: page 0 blank, "ota:kernel" or "ota:kernel2"
 *     (kernel2); page 1 blank or "ota:fastboot" (U-Boot). Anything else,
 *     an uncorrectable ECC error included, erases the block (a block
 *     marked bad is left alone and ignored);
 *  2. the key ladder, sampled once: Volume down forces the normal kernel
 *     over everything below;
 *  3. CPM scratchpad low half 0x0666 ("reboot bootloader"): cleared, then
 *     U-Boot;
 *  4. U-Boot when asked for by 1 or 3, or with Play/Pause held;
 *  5. scratchpad low half 0x1a1a ("reboot recovery"): cleared, then
 *     kernel2 once;
 *  6. Volume up: kernel2;
 *  7. the kernel's uImage loaded to its address and started with the
 *     SDK's command line ("mem=" from the DDR size).
 *
 * Where the vendor SPL hung or jumped into garbage (no partition table,
 * no "kernel" partition, no valid uImage), this one starts U-Boot proper
 * instead, so fastboot stays reachable.
 */

#include <asm/io.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <mach/x1600.h>
#include <mach/x1600_spl.h>
#include "ota_rec.h"

#define OS_NAME		"kernel"	/* CONFIG_SPL_OS_NAME */
#define OS_NAME2	"kernel2"	/* CONFIG_SPL_OS_NAME2 */
#define OTA_NAME	"ota"		/* CONFIG_SPL_OTA_NAME */
#define UBOOT_NAME	"uboot"		/* CONFIG_SPL_UBOOT_PART_NAME */
#define OTA_UBOOT_FLAG	"ota:fastboot"	/* CONFIG_SPL_OTA_UBOOT_FLAG */
#define OTA_UBOOT_FLAG_OFFSET 2048	/* page 1 */

/* hiby_x1600_common.h: CONFIG_HIBY_ADC_KEY_CHANNEL, _SAMPLE_MS */
#define KEY_CHANNEL	0
#define KEY_SAMPLE_MS	20

/*
 * CONFIG_SPL_BOOTARGS / CONFIG_SPL_BOOTARGS2 as the SDK's configuration
 * expands them (UART2 at 3 Mbaud, "quiet", squashfs root on the ubi-less
 * mtdblock_bbt_ro2/4); the [mem-start...mem-end] placeholder becomes
 * "mem=<DDR>M@0x0" (spl_auto_args_mem.c).
 */
#define ARGS_MEM_RESERVED \
	"[mem-start------------------------------------------------------------mem-end]"
#define BOOTARGS_COMMON \
	"console=ttyS2,3000000n8 quiet " ARGS_MEM_RESERVED "  "
#define BOOTARGS \
	BOOTARGS_COMMON "init=/linuxrc flashtype=nand  root=/dev/mtdblock_bbt_ro2 rootfstype=squashfs ro"
#define BOOTARGS2 \
	BOOTARGS_COMMON "init=/linuxrc flashtype=nand  root=/dev/mtdblock_bbt_ro4 rootfstype=squashfs ro"

/* CONFIG_NMEM_MB, CONFIG_RMEM_MB, CONFIG_RTOS_SIZE_MB */
#define NMEM_MB		0
#define RMEM_MB		0
#define RTOS_SIZE_MB	0

static char cmdline[sizeof(BOOTARGS2) + 16];

/* --- the key ladder: adc_key_mv() and the three hooks ------------------ */

static int key_mv = -2;		/* -2: not sampled yet */

static int adc_key_mv(void)
{
	if (key_mv == -2) {
		key_mv = x1600_spl_adc_read_mv(KEY_CHANNEL, KEY_SAMPLE_MS);
		x1600_spl_puts("SPL: key ");
		x1600_spl_puthex(key_mv);
		x1600_spl_puts(" mV\n");
	}
	return key_mv;
}

static int key_in(int min, int max)
{
	int mv = adc_key_mv();

	return mv >= min && mv <= max;
}

/* spl_board_boot_kernel2(): Volume up */
static int key_kernel2(void)
{
	return key_in(CONFIG_HIBY_SPL_KEY_RECOVERY_MIN_MV,
		      CONFIG_HIBY_SPL_KEY_RECOVERY_MAX_MV);
}

/* spl_board_boot_normal(): Volume down */
static int key_normal(void)
{
	return key_in(CONFIG_HIBY_SPL_KEY_NORMAL_MIN_MV,
		      CONFIG_HIBY_SPL_KEY_NORMAL_MAX_MV);
}

/* spl_board_boot_uboot(): Play/Pause */
static int key_uboot(void)
{
	return key_in(CONFIG_HIBY_SPL_KEY_FASTBOOT_MIN_MV,
		      CONFIG_HIBY_SPL_KEY_FASTBOOT_MAX_MV);
}

/* --- the "ota" block: ota_read_raw(), spl_ota_check() ------------------ */

static int ota_read_raw(u32 addr, char *buf)
{
	int ret, retry = 5;

	do {
		ret = x1600_spl_sfc_nand_read_page(addr, buf, OTA_REC_LEN);
	} while (ret < 0 && retry--);

	return ret;
}

static void spl_ota_check(u32 ota_addr, int *is_kernel2, int *want_uboot)
{
	u32 rec_words[OTA_REC_LEN / 4];
	char *rec = (char *)rec_words;
	int ret, valid, k2;

	*is_kernel2 = 0;
	*want_uboot = 0;

	ret = ota_read_raw(ota_addr, rec);
	if (ret > 0) {
		x1600_spl_puts("ota: bad block, ignored\n");
		return;
	}

	k2 = ota_rec_is(rec, "ota:" OS_NAME2);
	valid = !ret && (k2 || ota_rec_blank(rec) ||
			 ota_rec_is(rec, "ota:" OS_NAME));

	if (valid) {
		ret = ota_read_raw(ota_addr + OTA_UBOOT_FLAG_OFFSET, rec);
		if (!ret && ota_rec_is(rec, OTA_UBOOT_FLAG))
			*want_uboot = 1;
		else if (ret || !ota_rec_blank(rec))
			valid = 0;
	}

	if (valid) {
		*is_kernel2 = k2;
		return;
	}

	*want_uboot = 0;
	if (ota_addr & (OTA_BLOCK_SIZE - 1)) {
		x1600_spl_puts("ota: invalid, not block aligned, ignored\n");
		return;
	}
	x1600_spl_puts("ota: invalid record, erasing\n");
	x1600_spl_sfc_nand_erase_block(ota_addr);
}

/* --- mem= in the command line: spl_auto_args_mem.c --------------------- */

static unsigned int int_to_string(char *str, unsigned int value, int base)
{
	int j = 19;
	int data, len;
	char buf[20];

	if (base == 10) {
		do {
			buf[j--] = (value % 10) + '0';
			value = value / 10;
		} while (value);
	}

	if (base == 16) {
		do {
			data = value % 16;
			if (data > 9)
				buf[j--] = 'a' + data - 10;
			else
				buf[j--] = '0' + data;
			value = value >> 4;
		} while (value);
	}

	len = 19 - j;
	memcpy(str, buf + j + 1, len);

	return len;
}

static unsigned int string_copy(char *dest, const char *src, unsigned int size)
{
	memcpy(dest, src, size);

	return size;
}

static char *add_mem(char *str, const char *tag, unsigned int start,
		     unsigned int size)
{
	if (start != 0)
		str += string_copy(str, " ", 1);
	str += string_copy(str, tag, strlen(tag));
	str += int_to_string(str, size, 10);
	str += string_copy(str, "M@0x", 4);
	str += int_to_string(str, start * 1024 * 1024, 16);

	return str;
}

static char *process_mem_bootargs(char *cmdargs, int ram_size)
{
	char *args_mem, *args_mem_end;
	unsigned int real_size = ram_size;

	args_mem = strstr(cmdargs, "[mem-start");
	args_mem_end = strstr(cmdargs, "mem-end]") + strlen("mem-end]");

	if (ram_size >= 256)
		ram_size = 256;

	ram_size = ram_size - NMEM_MB - RMEM_MB - RTOS_SIZE_MB;

	args_mem = add_mem(args_mem, "mem=", 0, ram_size);
	if (RMEM_MB)
		args_mem = add_mem(args_mem, "rmem=", ram_size, RMEM_MB);
	if (NMEM_MB)
		args_mem = add_mem(args_mem, "nmem=", ram_size + RMEM_MB,
				   NMEM_MB);
	if (RTOS_SIZE_MB)
		args_mem = add_mem(args_mem, "rtos_size=",
				   ram_size + NMEM_MB + RMEM_MB, RTOS_SIZE_MB);
	if (real_size > 256)
		args_mem = add_mem(args_mem, "mem=", 768, real_size - 256);

	memmove(args_mem, args_mem_end, strlen(args_mem_end) + 1);

	return cmdargs;
}

/* --- spl_sfc_nand_os_ota_load() ---------------------------------------- */

void __noreturn x1600_spl_board_boot(void)
{
	void *table = (void *)CONFIG_TEXT_BASE;
	struct x1600_spl_part uboot, ota, kernel;
	const struct x1600_spl_part *uboot_p = NULL;
	const char *kernel_name = OS_NAME;
	int is_kernel2 = 0, want_uboot = 0, force_normal;
	u32 scrpad;
	ulong ep;

	if (x1600_spl_part_table_read(table)) {
		x1600_spl_puts("SPL: no partition table\n");
		x1600_spl_start_uboot(NULL);
	}
	if (!x1600_spl_part_get(table, UBOOT_NAME, &uboot))
		uboot_p = &uboot;

	if (!x1600_spl_part_get(table, OTA_NAME, &ota)) {
		int uboot_req;

		spl_ota_check(ota.offset, &is_kernel2, &uboot_req);
		if (is_kernel2)
			kernel_name = OS_NAME2;
		want_uboot = uboot_req;
	}

	/* one-shot signatures below are still cleared, just not acted on */
	force_normal = key_normal();
	if (force_normal)
		x1600_spl_puts("SPL: normal boot forced\n");

	/* "fastboot reboot bootloader": U-Boot, once */
	scrpad = x1600_spl_scratchpad_get();
	if ((scrpad & 0xffff) == X1600_SCRPAD_FASTBOOT) {
		x1600_spl_scratchpad_set(scrpad & ~0xffff);
		want_uboot = 1;
	}

	if (!force_normal && (want_uboot || key_uboot()))
		x1600_spl_start_uboot(uboot_p);

	/* "fastboot reboot recovery", "Boot the recovery": kernel2, once */
	scrpad = x1600_spl_scratchpad_get();
	if ((scrpad & 0xffff) == X1600_SCRPAD_RECOVERY) {
		x1600_spl_scratchpad_set(scrpad & ~0xffff);
		if (!force_normal) {
			x1600_spl_puts("SPL: recovery requested\n");
			is_kernel2 = 1;
			kernel_name = OS_NAME2;
		}
	}

	if (!force_normal && key_kernel2()) {
		is_kernel2 = 1;
		kernel_name = OS_NAME2;
	}

	if (force_normal) {		/* also over an "ota:kernel2" record */
		is_kernel2 = 0;
		kernel_name = OS_NAME;
	}

	/* the table is still at CONFIG_TEXT_BASE: nothing was loaded yet */
	if (x1600_spl_part_get(table, kernel_name, &kernel)) {
		x1600_spl_puts("kernel not found: ");
		x1600_spl_puts(kernel_name);
		x1600_spl_puts("\n");
		x1600_spl_start_uboot(uboot_p);
	}

	ep = x1600_spl_load_uimage(&kernel);
	if (!ep)
		x1600_spl_start_uboot(uboot_p);

	strcpy(cmdline, is_kernel2 ? BOOTARGS2 : BOOTARGS);
	process_mem_bootargs(cmdline, x1600_spl_ddr_size_mb());

	x1600_spl_start_linux(ep, cmdline);
}
