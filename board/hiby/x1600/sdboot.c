// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: boot a system from the microSD card
 *
 * "hiby sdboot", "Boot from microSD" in the menus. The card has, after the
 * music's partition, a small FAT one with a whole system in it (sonix-tree's
 * make_sd_system.sh sets it up):
 *
 *   /xImage		the kernel, a uImage as in the "kernel" partition
 *   /rootfs.squashfs	the root fs, the image as in the "rootfs" partition
 *   /cmdline.txt	the kernel's command line
 *
 * U-Boot reads the kernel and cmdline.txt, from any file system it knows,
 * and takes the highest numbered partition that has both. The root fs is
 * for the kernel to find: root= in cmdline.txt says the partition and
 * root_loop= the file (Linux's init/do_mounts.c, ours). In cmdline.txt a
 * line that starts with '#' is a comment and the others are joined with
 * spaces. "mem=" is added when it is not there, as the SPL does for a
 * kernel in flash.
 *
 * Linux is started as the SPL starts it (x1600_spl_start_linux()), not by
 * bootm, whose arguments go through KSEG1, past an L2 cache that may still
 * hold older data for the same addresses.
 */

#include <blk.h>
#include <bootm.h>
#include <command.h>
#include <cpu_func.h>
#include <fs.h>
#include <image.h>
#include <mapmem.h>
#include <part.h>
#include <vsprintf.h>
#include <asm/global_data.h>
#include <asm/u-boot-mips.h>
#include <linux/kernel.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <mach/x1600.h>
#include "hiby.h"
#include "sdboot.h"

DECLARE_GLOBAL_DATA_PTR;

#define SD_KERNEL	"/xImage"
#define SD_CMDLINE	"/cmdline.txt"
#define SD_PART_MAX	15		/* what Linux gives an mmcblk */

/*
 * Free once U-Boot has relocated to the top of RAM: the kernel unpacks to
 * 0x80010000, so what it is given stays below that (the SPL's PARAM_BASE).
 */
#define PARAM_ADDR	0x80000800
#define CMDLINE_ADDR	0x80001000
#define KERNEL_MIN	0x80010000
/* as far as the fastboot buffer goes, below U-Boot */
#define KERNEL_END	(CONFIG_FASTBOOT_BUF_ADDR + CONFIG_FASTBOOT_BUF_SIZE)

/* --- the card ---------------------------------------------------------- */

/* The partition with both files, left mounted; 0 when there is none */
static int sd_find(loff_t *kernel_size, loff_t *cmdline_size)
{
	struct disk_partition info;
	struct blk_desc *desc;
	char dev_part[8];
	int part;

	desc = blk_get_devnum_by_uclass_id(UCLASS_MMC, 0);
	if (!desc)
		return 0;

	for (part = SD_PART_MAX; part > 0; part--) {
		if (part_get_info(desc, part, &info))
			continue;
		snprintf(dev_part, sizeof(dev_part), "0:%x", part);
		if (fs_set_blk_dev("mmc", dev_part, FS_TYPE_ANY))
			continue;
		if (!fs_size_keep(SD_KERNEL, kernel_size) &&
		    !fs_size_keep(SD_CMDLINE, cmdline_size))
			return part;
		fs_close();
	}
	return 0;
}

/* @len bytes of @path to @addr; a failure has closed the file system */
static bool sd_read(const char *path, ulong addr, loff_t len)
{
	loff_t got;

	if (fs_read_keep(path, addr, 0, len, &got))
		return false;
	if (got == len)
		return true;
	fs_close();
	return false;
}

/*
 * The kernel to its load address, less the header's size, as the SPL
 * loads it. NULL with @kernel set, or what is wrong, for the screen;
 * the file system is closed only when a read failed (*@closed).
 */
static const char *sd_load_kernel(loff_t file_size,
				  const struct legacy_img_hdr **kernel,
				  bool *closed)
{
	struct legacy_img_hdr hdr;
	ulong load, size;

	*closed = false;
	if (file_size < sizeof(hdr))
		return "Bad kernel";
	if (!sd_read(SD_KERNEL, map_to_sysmem(&hdr), sizeof(hdr))) {
		*closed = true;
		return "Read error";
	}

	if (!image_check_magic(&hdr) || !image_check_hcrc(&hdr) ||
	    !image_check_os(&hdr, IH_OS_LINUX) ||
	    !image_check_arch(&hdr, IH_ARCH_MIPS) ||
	    !image_check_type(&hdr, IH_TYPE_KERNEL) ||
	    image_get_comp(&hdr) != IH_COMP_NONE)
		return "Bad kernel";

	load = image_get_load(&hdr);
	size = image_get_data_size(&hdr);
	if (size > file_size - sizeof(hdr) ||
	    load < KERNEL_MIN + sizeof(hdr) || load >= KERNEL_END ||
	    size > KERNEL_END - load ||
	    image_get_ep(&hdr) < load || image_get_ep(&hdr) >= load + size)
		return "Bad kernel";

	load -= sizeof(hdr);
	if (!sd_read(SD_KERNEL, load, size + sizeof(hdr))) {
		*closed = true;
		return "Read error";
	}
	*kernel = map_sysmem(load, 0);
	return image_check_dcrc(*kernel) ? NULL : "Kernel damaged";
}

/* Both files in memory: NULL, or what is wrong, for the screen */
static const char *sd_load(const struct legacy_img_hdr **kernel)
{
	static char text[SDBOOT_TEXT_MAX + 1];
	loff_t kernel_size, cmdline_size;
	const char *problem;
	bool closed;
	int part;

	if (run_command("mmc rescan", 0))
		return "No microSD card";
	part = sd_find(&kernel_size, &cmdline_size);
	if (!part)
		return "No system found";
	printf("SD boot: partition %d\n", part);

	if (cmdline_size > SDBOOT_TEXT_MAX) {
		fs_close();
		return "cmdline.txt too long";
	}
	if (cmdline_size &&
	    !sd_read(SD_CMDLINE, map_to_sysmem(text), cmdline_size))
		return "Read error";
	text[cmdline_size] = '\0';

	problem = sd_load_kernel(kernel_size, kernel, &closed);
	if (!closed)
		fs_close();
	if (problem)
		return problem;

	if (sdboot_cmdline(text, min_t(phys_size_t, gd->ram_size, SZ_256M) >> 20,
			   map_sysmem(CMDLINE_ADDR, SDBOOT_CMDLINE_SIZE)))
		return "cmdline.txt is empty";
	return NULL;
}

/* --- Linux ------------------------------------------------------------- */

static void __noreturn sd_start(const struct legacy_img_hdr *kernel)
{
	typedef void __noreturn (*kernel_entry_t)(int, char **, void *);
	kernel_entry_t entry = (kernel_entry_t)(ulong)image_get_ep(kernel);
	char *cmdline = (char *)CMDLINE_ADDR;
	char **param = (char **)PARAM_ADDR;

	printf("SD boot: %s\n", cmdline);
	param[0] = NULL;
	param[1] = cmdline;

	bootm_final(0);		/* the screen, ADC and PWM off */
	trap_restore();

	flush_cache((ulong)kernel, image_get_image_size(kernel));
	flush_cache((ulong)param, 2 * sizeof(*param));
	flush_cache((ulong)cmdline, strlen(cmdline) + 1);
	x1600_flush_l1_all();

	entry(2, param, NULL);
}

int do_hiby_sdboot(struct cmd_tbl *cmdtp, int flag, int argc,
		   char *const argv[])
{
	static const char *const back[] = { "Back" };
	const struct legacy_img_hdr *kernel;
	const char *problem;

	hiby_screen_quiet(true);
	hiby_screen_message("BOOT", "from microSD", "Reading card...");
	problem = sd_load(&kernel);
	if (!problem)
		sd_start(kernel);
	hiby_screen_quiet(false);

	printf("SD boot: %s\n", problem);
	hiby_screen_menu("BOOT", "from microSD", problem, back, 1);
	return CMD_RET_FAILURE;
}
