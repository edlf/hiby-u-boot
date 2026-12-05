// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: fastboot
 *
 * As the vendor U-Boot's HiBy fastboot (drivers/usb/gadget/f_fastboot.c
 * and board/ingenic/hiby_x1600/fastboot.c there):
 *
 *  - images are checked before they are written: "kernel"/"kernel2" must
 *    be the uImage the SPL boots, "uboot" an SPI NAND boot image with a
 *    valid SPL; "uboot" cannot be erased;
 *  - a "uboot" image keeps the burner partition table at 0x5800: its
 *    own when it has one, otherwise the one in flash; its own is refused
 *    unless it lays the partitions out as the one in flash does (only a
 *    "rootfs"/"rootfs2" name may differ), or flash has no valid table,
 *    or "oem allow-table-update" came first (for that one image only);
 *  - "reboot bootloader" and "reboot recovery" leave the SPL's scratchpad
 *    signatures;
 *  - an "ota:fastboot" request (page 1 of "ota") is cleared at start, so
 *    the next boot goes back to Linux; page 0, HiBy's record, is kept;
 *  - "fetch" reads back any partition, and three targets that are not
 *    partitions: "nand" (the whole chip, bad blocks skipped, as Linux's
 *    nandwrite lays data out), "nand_raw" (the whole chip at physical
 *    offsets, bad blocks too) and "bootrom" (the 32 KiB mask ROM);
 *  - "oem bootrom" resets into the mask ROM's USB boot mode.
 */

#include <config.h>
#include <fastboot.h>
#include <fb_mtd.h>
#include <image.h>
#include <malloc.h>
#include <mtd.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <linux/crc7.h>
#include <linux/err.h>
#include <linux/mtd/mtd.h>
#include <mach/x1600.h>
#include "hiby.h"

DECLARE_GLOBAL_DATA_PTR;

#define PART_TABLE_OFF		0x5800	/* CONFIG_SPIFLASH_PART_OFFSET */
#define PART_TABLE_SIZE		0x400
#define PT_HDR			8
#define PT_ENTRY		48
#define PT_MAX			((PART_TABLE_SIZE - PT_HDR) / PT_ENTRY)

#define SPL_SKIP		2048	/* the boot ROM header page */
#define SPL_PARAMS		0x100	/* 256-byte params block */
#define SPL_RAM_START		0x80008000	/* SPL code and stack below */

#define BOOTROM_BASE		0xbfc00000	/* the reset vector, uncached */
#define BOOTROM_SIZE		0x8000		/* 32 KiB, mirrored above */

#define OTA_PART		"ota"
#define OTA_REQUEST		"ota:fastboot"
#define OTA_REQUEST_OFF		2048	/* page 1; page 0 is HiBy's record */

static u32 le32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

/* --- uboot: SPL and partition table ---------------------------------- */

/*
 * The boot ROM's SPI NAND header: magic 06 05 04 03 02 55 aa 55; byte 9
 * crc7 of the SPL from 2048 to its length; 12-13 that length; 14 crc7 of
 * the params at 0x100; 15 crc7 of bytes 0-14.
 */
static int check_spl(const u8 *b, u32 len, char *response)
{
	static const u8 magic[8] = {
		0x06, 0x05, 0x04, 0x03, 0x02, 0x55, 0xaa, 0x55 };
	u32 spl_len;

	if (len < SPL_SKIP || memcmp(b, magic, sizeof(magic))) {
		fastboot_fail("not an SPI NAND boot image (bad magic)", response);
		return -EINVAL;
	}
	spl_len = b[12] | b[13] << 8;
	if (spl_len <= SPL_SKIP || spl_len > len || spl_len > PART_TABLE_OFF) {
		fastboot_fail("bad SPL length", response);
		return -EINVAL;
	}
	if (crc7(0, b, 15) != b[15] ||
	    crc7(0, b + SPL_PARAMS, 256) != b[14] ||
	    crc7(0, b + SPL_SKIP, spl_len - SPL_SKIP) != b[9]) {
		fastboot_fail("SPL checksum mismatch", response);
		return -EINVAL;
	}
	printf("fastboot: boot image ok (SPL %u bytes, image %u bytes)\n",
	       spl_len, len);
	return 0;
}

static bool table_blank(const u8 *t)
{
	int i;

	for (i = 0; i < PART_TABLE_SIZE; i++)
		if (t[i] != 0xff)
			return false;
	return true;
}

/* "nand", a count, then name[32] size offset flags manager entries */
static bool table_valid(const u8 *t, u32 boot_len)
{
	int n = le32(t + 4), i;
	bool boot = false, kernel = false;

	if (memcmp(t, "nand", 4) || n < 1 || n > PT_MAX)
		return false;

	for (i = 0; i < n; i++) {
		const u8 *e = t + PT_HDR + i * PT_ENTRY;
		const char *name = (const char *)e;
		u32 size = le32(e + 32), off = le32(e + 36);

		if (!name[0] || !memchr(name, '\0', 32) || !size)
			return false;
		if (!off && size >= boot_len)
			boot = true;
		if (!strcmp(name, "kernel"))
			kernel = true;
	}
	return boot && kernel;
}

/*
 * An image's table may replace the one in flash only when it lays the
 * partitions out the same: the same count, and per entry the same offset,
 * size, flags and manager. Names must match too, except "rootfs" where
 * the other has "rootfs2" (the R1's firmware 2.0 wrote its recovery root
 * fs as a second "rootfs").
 */
/* "oem allow-table-update": the next image's table may differ */
static bool allow_table_update;

static bool tables_match(const u8 *img, const u8 *flash)
{
	int n = le32(img + 4), i;

	if (le32(flash + 4) != n) {
		printf("fastboot: the image's table has %d partitions, the player's %u\n",
		       n, le32(flash + 4));
		return false;
	}
	for (i = 0; i < n; i++) {
		const u8 *a = img + PT_HDR + i * PT_ENTRY;
		const u8 *b = flash + PT_HDR + i * PT_ENTRY;
		const char *an = (const char *)a, *bn = (const char *)b;

		if (memcmp(a + 32, b + 32, PT_ENTRY - 32)) {
			printf("fastboot: partition %d (%.32s): image 0x%x+0x%x, player 0x%x+0x%x (or other flags)\n",
			       i, bn, le32(a + 36), le32(a + 32),
			       le32(b + 36), le32(b + 32));
			return false;
		}
		if (strncmp(an, bn, 32) &&
		    !((!strcmp(an, "rootfs2") && !strcmp(bn, "rootfs")) ||
		      (!strcmp(an, "rootfs") && !strcmp(bn, "rootfs2")))) {
			printf("fastboot: partition %d is \"%.32s\" in the image, \"%.32s\" on the player\n",
			       i, an, bn);
			return false;
		}
	}
	return true;
}

static int prepare_uboot(struct mtd_info *mtd, u8 *buf, u32 *len,
			 char *response)
{
	const u32 end = PART_TABLE_OFF + PART_TABLE_SIZE;
	u8 *img = buf + PART_TABLE_OFF;
	u8 flash[PART_TABLE_SIZE];
	/* the override covers the next uboot image only, whatever it holds */
	bool allow = allow_table_update;
	size_t retlen;
	int ret;

	allow_table_update = false;
	if (check_spl(buf, *len, response))
		return -EINVAL;

	/* an image that ends before the table: padded to its end */
	if (*len < end) {
		memset(buf + *len, 0xff, end - *len);
		*len = end;
	}

	if (!table_blank(img)) {
		if (!table_valid(img, *len)) {
			fastboot_fail("the image's partition table is not valid",
				      response);
			return -EINVAL;
		}
		/* it must lay the partitions out as the player's does */
		if (allow) {
			printf("fastboot: partition table update allowed\n");
		} else if ((ret = mtd_read(mtd, PART_TABLE_OFF, PART_TABLE_SIZE,
					   &retlen, flash)) && ret != -EUCLEAN) {
			printf("fastboot: cannot read the partition table in flash to compare with\n");
		} else if (!table_valid(flash, *len)) {
			printf("fastboot: no valid partition table in flash to compare with\n");
		} else if (!tables_match(img, flash)) {
			fastboot_fail("table differs from the player's (oem allow-table-update)",
				      response);
			return -EINVAL;
		}
		printf("fastboot: using the image's partition table\n");
		/* the partitions follow it from the next command on */
		hiby_partitions_reload();
		return 0;
	}

	ret = mtd_read(mtd, PART_TABLE_OFF, PART_TABLE_SIZE, &retlen, img);
	if ((ret && ret != -EUCLEAN) || !table_valid(img, *len)) {
		fastboot_fail("no valid partition table in the image or in flash",
			      response);
		return -EINVAL;
	}
	printf("fastboot: kept the partition table from flash\n");
	return 0;
}

/* --- kernel: the uImage the SPL boots -------------------------------- */

static int check_kernel(const u8 *buf, u32 len, char *response)
{
	const struct legacy_img_hdr *hdr = (const void *)buf;
	ulong start, end, ep, ram_end;
	u32 size;

	if (len < image_get_header_size() || !image_check_magic(hdr)) {
		fastboot_fail("not a uImage (bad magic)", response);
		return -EINVAL;
	}
	if (!image_check_hcrc(hdr)) {
		fastboot_fail("uImage header checksum mismatch", response);
		return -EINVAL;
	}
	size = image_get_data_size(hdr);
	if (size > len - image_get_header_size()) {
		fastboot_fail("uImage truncated", response);
		return -EINVAL;
	}
	if (!image_check_dcrc(hdr)) {
		fastboot_fail("uImage data checksum mismatch", response);
		return -EINVAL;
	}
	if (image_get_os(hdr) != IH_OS_LINUX ||
	    image_get_arch(hdr) != IH_ARCH_MIPS ||
	    image_get_type(hdr) != IH_TYPE_KERNEL ||
	    image_get_comp(hdr) != IH_COMP_NONE) {
		fastboot_fail("need an uncompressed MIPS Linux kernel uImage",
			      response);
		return -EINVAL;
	}

	/* where the SPL puts it: header and data from load - 64 */
	start = image_get_load(hdr) - image_get_header_size();
	end = image_get_load(hdr) + size;
	ep = image_get_ep(hdr);
	ram_end = CFG_SYS_SDRAM_BASE + gd->ram_size;
	if (start < SPL_RAM_START || end > ram_end || end < start) {
		fastboot_fail("uImage load address outside RAM", response);
		return -EINVAL;
	}
	if (ep < image_get_load(hdr) || ep >= end) {
		fastboot_fail("uImage entry outside the image", response);
		return -EINVAL;
	}

	printf("fastboot: kernel image ok (%s, %u bytes, load 0x%08x)\n",
	       image_get_name(hdr), size, image_get_load(hdr));
	return 0;
}

/* --- fb_mtd hooks ---------------------------------------------------- */

int fastboot_mtd_check_image(struct mtd_info *mtd, void *buf, u32 *size,
			     char *response)
{
	if (!strcmp(mtd->name, "uboot"))
		return prepare_uboot(mtd, buf, size, response);
	if (!strcmp(mtd->name, "kernel") || !strcmp(mtd->name, "kernel2"))
		return check_kernel(buf, *size, response);
	return 0;
}

int fastboot_mtd_allow_table_update(char *response)
{
	allow_table_update = true;
	printf("fastboot: the next uboot image may change the partition table\n");
	return 0;
}

int fastboot_mtd_check_erase(struct mtd_info *mtd, char *response)
{
	if (!strcmp(mtd->name, "uboot")) {
		fastboot_fail("erasing uboot would leave nothing to boot; flash it instead",
			      response);
		return -EPERM;
	}
	return 0;
}

/* --- reboot targets -------------------------------------------------- */

int fastboot_set_reboot_flag(enum fastboot_reboot_reason reason)
{
	switch (reason) {
	case FASTBOOT_REBOOT_REASON_BOOTLOADER:
		x1600_scratchpad_set(X1600_SCRPAD_FASTBOOT);
		return 0;
	case FASTBOOT_REBOOT_REASON_RECOVERY:
		hiby_set_recovery();
		return 0;
	case FASTBOOT_REBOOT_REASON_BOOTROM:
		/* the ROM boots USB once after the watchdog reset, and clears it */
		writel(X1600_SLPC_BOOTROM_USB,
		       (void __iomem *)CPM_BASE + CPM_SLPC);
		return 0;
	default:
		return -ENOSYS;
	}
}

void hiby_set_recovery(void)
{
	x1600_scratchpad_set((x1600_scratchpad_get() & ~0xffff) |
			     X1600_SCRPAD_RECOVERY);
}

/* --- fetch targets that are not partitions -------------------------- */

/* The chip the partitions are on */
static struct mtd_info *nand_chip(void)
{
	struct mtd_info *part, *chip;

	mtd_probe_devices();
	part = get_mtd_device_nm("uboot");
	if (IS_ERR_OR_NULL(part))
		return NULL;
	chip = part->parent;
	put_mtd_device(part);
	return chip;
}

int fastboot_mtd_board_size(const char *name, u64 *size)
{
	struct mtd_info *chip;

	if (!strcmp(name, "bootrom")) {
		*size = BOOTROM_SIZE;
		return 0;
	}
	if (strcmp(name, "nand") && strcmp(name, "nand_raw"))
		return -ENOENT;
	chip = nand_chip();
	if (!chip)
		return -ENODEV;
	*size = strcmp(name, "nand") ? chip->size : fastboot_mtd_good_size(chip);
	return 0;
}

static int read_raw(struct mtd_info *chip, u64 off, u32 size, u8 *buf)
{
	size_t n, retlen;
	int ret;

	while (size) {
		/* erase blocks are a power of two */
		n = min_t(u64, size,
			  chip->erasesize - (off & (chip->erasesize - 1)));
		ret = mtd_read(chip, off, n, &retlen, buf);
		if (ret == -EBADMSG)
			printf("fastboot: nand_raw: uncorrectable ECC error at 0x%llx\n",
			       off);
		else if (ret && ret != -EUCLEAN)
			return ret;
		off += n;
		buf += n;
		size -= n;
	}
	return 0;
}

int fastboot_mtd_board_read(const char *name, u64 off, u32 size, void *buf,
			    char *response)
{
	struct mtd_info *chip;
	u64 total;
	int ret;

	if (fastboot_mtd_board_size(name, &total))
		return -ENOENT;
	if (off > total || size > total - off) {
		fastboot_fail("read past the end", response);
		return -EINVAL;
	}

	if (!strcmp(name, "bootrom")) {
		void __iomem *rom = (void __iomem *)(BOOTROM_BASE + (ulong)off);
		u32 *dst = buf, i;

		/* word reads, as the vendor U-Boot did */
		for (i = 0; i < DIV_ROUND_UP(size, 4); i++)
			dst[i] = readl(rom + 4 * i);
		return 0;
	}

	chip = nand_chip();
	if (!chip) {
		fastboot_fail("no NAND", response);
		return -ENODEV;
	}
	printf("fastboot: fetch %s 0x%llx+0x%x\n", name, off, size);
	ret = strcmp(name, "nand") ? read_raw(chip, off, size, buf) :
	      fastboot_mtd_read_skip_bad(chip, off, size, buf);
	if (ret)
		fastboot_fail("read failed", response);
	return ret;
}

/* --- the "ota:fastboot" request -------------------------------------- */

void hiby_clear_ota_request(void)
{
	struct erase_info ei = { 0 };
	struct mtd_info *mtd;
	size_t retlen;
	u8 *buf;
	int ret;

	mtd_probe_devices();
	mtd = get_mtd_device_nm(OTA_PART);
	if (IS_ERR_OR_NULL(mtd))
		return;

	buf = malloc(2 * OTA_REQUEST_OFF);
	if (!buf)
		goto out;
	ret = mtd_read(mtd, 0, 2 * OTA_REQUEST_OFF, &retlen, buf);
	if ((ret && ret != -EUCLEAN) ||
	    strncmp((char *)buf + OTA_REQUEST_OFF, OTA_REQUEST,
		    strlen(OTA_REQUEST)))
		goto out;

	printf("fastboot: clearing the %s request (keeping \"%.12s\")\n",
	       OTA_REQUEST, buf);
	ei.mtd = mtd;
	ei.addr = 0;
	ei.len = mtd->erasesize;
	if (mtd_erase(mtd, &ei)) {
		printf("fastboot: cannot erase %s\n", OTA_PART);
		goto out;
	}
	/* page 0 back, unless it was blank */
	if (memchr_inv(buf, 0xff, OTA_REQUEST_OFF))
		mtd_write(mtd, 0, OTA_REQUEST_OFF, &retlen, buf);
out:
	free(buf);
	put_mtd_device(mtd);
}
