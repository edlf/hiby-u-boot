// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: MTD partitions from the burner partition table
 *
 * The SPI NAND partitions are the ones in the table the Ingenic burner
 * (or a "uboot" image) leaves at 0x5800, as the vendor U-Boot and the SPL
 * read them: "nand", a count, then name[32] size offset mask_flags
 * manager_mode entries, little endian. board_mtdparts_default() turns it
 * into mtdids/mtdparts when MTD is probed (CONFIG_SYS_MTDPARTS_RUNTIME).
 *
 * A table that is missing or does not make sense (names, alignment,
 * overlaps, the chip's size) leaves both empty, and the device tree's
 * fixed-partitions are used instead.
 *
 * Firmware 2.0 wrote a table that names the recovery root fs "rootfs"
 * again: a repeated name gets a number ("rootfs2"), so both stay
 * reachable, as the bootloader and fastboot have always accepted.
 */

#include <dm.h>
#include <env.h>
#include <malloc.h>
#include <mtd.h>
#include <vsprintf.h>
#include <linux/ctype.h>
#include <linux/err.h>
#include <linux/mtd/mtd.h>
#include <linux/string.h>
#include "hiby.h"

#define PT_MASTER		"spi-nand0"
#define PT_OFF			0x5800	/* CONFIG_SPIFLASH_PART_OFFSET */
#define PT_SIZE			0x400
#define PT_HDR			8
#define PT_ENTRY		48
#define PT_NAME_LEN		32
#define PT_MAX			((PT_SIZE - PT_HDR) / PT_ENTRY)

static bool parts_read;		/* the table was looked at */
static char parts_ids[32];
static char parts_buf[PT_MAX * (PT_NAME_LEN + 24) + sizeof(PT_MASTER) + 2];

static u32 pt_le32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

/* a name mtdparts can carry: no '(' ',' ')' or spaces */
static bool pt_name_ok(const char *name)
{
	int i;

	if (!name[0] || !memchr(name, '\0', PT_NAME_LEN))
		return false;
	for (i = 0; name[i]; i++)
		if (!isalnum(name[i]) && !strchr("_-.", name[i]))
			return false;
	return true;
}

static bool pt_name_used(char names[][PT_NAME_LEN + 4], int n,
			 const char *name)
{
	int i;

	for (i = 0; i < n; i++)
		if (!strcmp(names[i], name))
			return true;
	return false;
}

/* mtdparts for the table in t, or -EINVAL when it is not usable */
static int pt_build(const u8 *t, struct mtd_info *mtd)
{
	char names[PT_MAX][PT_NAME_LEN + 4];
	int n = pt_le32(t + 4), i, len;
	u64 end = 0;

	if (memcmp(t, "nand", 4) || n < 1 || n > PT_MAX)
		return -EINVAL;

	len = snprintf(parts_buf, sizeof(parts_buf), "%s:", mtd->name);
	for (i = 0; i < n; i++) {
		const u8 *e = t + PT_HDR + i * PT_ENTRY;
		const char *name = (const char *)e;
		u32 size = pt_le32(e + 32), off = pt_le32(e + 36);
		int k;

		if (!pt_name_ok(name) || !size ||
		    off % mtd->erasesize || size % mtd->erasesize ||
		    off < end || (u64)off + size > mtd->size) {
			printf("NAND: partition table entry %d (%.32s) is not valid\n",
			       i, name);
			return -EINVAL;
		}
		end = (u64)off + size;

		strcpy(names[i], name);
		for (k = 2; pt_name_used(names, i, names[i]) && k < 10; k++)
			snprintf(names[i], sizeof(names[i]), "%s%d", name, k);
		if (pt_name_used(names, i, names[i]))
			return -EINVAL;

		len += snprintf(parts_buf + len, sizeof(parts_buf) - len,
				"%s0x%x@0x%x(%s)", i ? "," : "", size, off,
				names[i]);
		if (len >= sizeof(parts_buf))
			return -EINVAL;
	}
	snprintf(parts_ids, sizeof(parts_ids), "%s=%s", mtd->name, mtd->name);
	return 0;
}

static void pt_load(void)
{
	struct mtd_info *mtd;
	size_t retlen;
	u8 *t;
	int ret;

	struct udevice *dev;

	parts_ids[0] = '\0';
	parts_buf[0] = '\0';

	/*
	 * mtd_probe_devices() asks for mtdparts before it probes the MTD
	 * devices: probe the SPI NAND here, so its MTD device exists
	 */
	uclass_foreach_dev_probe(UCLASS_MTD, dev)
		;

	mtd = get_mtd_device_nm(PT_MASTER);
	if (IS_ERR_OR_NULL(mtd))
		return;		/* not there (yet): asked again next time */
	parts_read = true;

	t = malloc(PT_SIZE);
	if (t) {
		ret = mtd_read(mtd, PT_OFF, PT_SIZE, &retlen, t);
		if ((ret && ret != -EUCLEAN) || retlen != PT_SIZE ||
		    pt_build(t, mtd)) {
			parts_ids[0] = '\0';
			parts_buf[0] = '\0';
			printf("NAND: no usable partition table at 0x%x, using the device tree's\n",
			       PT_OFF);
		}
		free(t);
	}
	put_mtd_device(mtd);
}

void board_mtdparts_default(const char **mtdids, const char **mtdparts)
{
	if (!parts_read)
		pt_load();
	/* empty strings: mtd_probe_devices() falls back to the device tree */
	*mtdids = parts_ids;
	*mtdparts = parts_buf;
}

/*
 * A new table is going to be written ("uboot" flashed): read it again at
 * the next MTD probe, which also replaces the partitions.
 */
void hiby_partitions_reload(void)
{
	parts_read = false;
	env_set("mtdids", NULL);
	env_set("mtdparts", NULL);
}
