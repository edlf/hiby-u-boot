// SPDX-License-Identifier: GPL-2.0+
/*
 * Fastboot on MTD partitions, by name: "fastboot flash <partition>" and
 * "fastboot erase <partition>" for any partition the MTD core knows
 * (from the device tree's fixed-partitions, say), SPI NAND included.
 *
 * NAND rules: the whole partition is erased first, then the image is
 * written over the good blocks only, bad ones skipped (as Linux's
 * bad-block-skipping block devices read it), the last page padded with
 * 0xff. A block that fails to erase is marked bad. Raw images only, no
 * sparse ones. Read-only partitions are refused.
 */

#include <fastboot.h>
#include <cyclic.h>
#include <fb_mtd.h>
#include <malloc.h>
#include <mtd.h>
#include <linux/err.h>
#include <linux/mtd/mtd.h>

__weak int fastboot_mtd_check_image(struct mtd_info *mtd, void *buf,
				    u32 *size, char *response)
{
	return 0;
}

__weak int fastboot_mtd_allow_table_update(char *response)
{
	fastboot_fail("no partition table to update on this board", response);
	return -ENOSYS;
}

__weak int fastboot_mtd_check_erase(struct mtd_info *mtd, char *response)
{
	return 0;
}

int fastboot_mtd_get_part_info(const char *part_name, struct mtd_info **mtdp,
			       char *response)
{
	struct mtd_info *mtd;

	if (!part_name || !*part_name) {
		fastboot_fail("no partition given", response);
		return -ENOENT;
	}

	mtd_probe_devices();
	mtd = get_mtd_device_nm(part_name);
	if (IS_ERR_OR_NULL(mtd)) {
		fastboot_fail("no such partition", response);
		return -ENOENT;
	}

	*mtdp = mtd;
	return 0;
}

static bool block_bad(struct mtd_info *mtd, loff_t off)
{
	return mtd_can_have_bb(mtd) && mtd_block_isbad(mtd, off) > 0;
}

/* Every good block of @mtd erased; returns the number of bad ones */
static int erase_all(struct mtd_info *mtd, char *response)
{
	struct erase_info ei = { .mtd = mtd, .len = mtd->erasesize };
	int bad = 0, ret;
	loff_t off;

	for (off = 0; off < mtd->size; off += mtd->erasesize) {
		schedule();	/* per block: watchdog, a board's busy LED */
		if (block_bad(mtd, off)) {
			bad++;
			continue;
		}
		ei.addr = off;
		ret = mtd_erase(mtd, &ei);
		if (ret) {
			printf("fastboot: %s: erase failed at 0x%llx (%d), marking it bad\n",
			       mtd->name, off, ret);
			if (!mtd_can_have_bb(mtd)) {
				fastboot_fail("erase failed", response);
				return ret;
			}
			mtd_block_markbad(mtd, off);
			bad++;
		}
	}
	return bad;
}

static int write_skip_bad(struct mtd_info *mtd, const u8 *buf, u32 size,
			  char *response)
{
	u8 *page = NULL;
	loff_t off = 0;
	size_t len, retlen;
	int ret = 0;

	while (size) {
		schedule();	/* per block: watchdog, a board's busy LED */
		if (off >= mtd->size) {
			fastboot_fail("not enough good blocks", response);
			ret = -ENOSPC;
			break;
		}
		if (block_bad(mtd, off)) {
			off += mtd->erasesize;
			continue;
		}

		len = min_t(size_t, size, mtd->erasesize);
		if (len % mtd->writesize) {
			/* the tail: whole pages, padded with 0xff */
			size_t whole = len - len % mtd->writesize;

			if (whole) {
				ret = mtd_write(mtd, off, whole, &retlen, buf);
				if (ret)
					break;
			}
			page = malloc(mtd->writesize);
			if (!page) {
				fastboot_fail("out of memory", response);
				return -ENOMEM;
			}
			memset(page, 0xff, mtd->writesize);
			memcpy(page, buf + whole, len - whole);
			ret = mtd_write(mtd, off + whole, mtd->writesize,
					&retlen, page);
		} else {
			ret = mtd_write(mtd, off, len, &retlen, buf);
		}
		if (ret)
			break;

		buf += len;
		size -= len;
		off += mtd->erasesize;
	}

	free(page);
	if (ret && ret != -ENOSPC) {
		printf("fastboot: %s: write failed at 0x%llx (%d)\n",
		       mtd->name, off, ret);
		fastboot_fail("write failed", response);
	}
	return ret;
}

void fastboot_mtd_flash_write(const char *cmd, void *download_buffer,
			      u32 download_bytes, char *response)
{
	struct mtd_info *mtd;
	int bad;

	if (fastboot_mtd_get_part_info(cmd, &mtd, response))
		return;

	if (!(mtd->flags & MTD_WRITEABLE)) {
		fastboot_fail("partition is read-only", response);
		goto out;
	}
	if (download_bytes > mtd->size) {
		fastboot_fail("image too large for the partition", response);
		goto out;
	}
	if (fastboot_mtd_check_image(mtd, download_buffer, &download_bytes,
				     response))
		goto out;
	if (download_bytes > mtd->size) {
		fastboot_fail("image too large for the partition", response);
		goto out;
	}

	printf("fastboot: erasing %s\n", mtd->name);
	bad = erase_all(mtd, response);
	if (bad < 0)
		goto out;
	if (bad)
		printf("fastboot: %s: %d bad block(s) skipped\n", mtd->name, bad);

	printf("fastboot: writing %u bytes to %s\n", download_bytes, mtd->name);
	if (write_skip_bad(mtd, download_buffer, download_bytes, response))
		goto out;

	fastboot_okay(NULL, response);
out:
	put_mtd_device(mtd);
}

void fastboot_mtd_erase(const char *cmd, char *response)
{
	struct mtd_info *mtd;

	if (fastboot_mtd_get_part_info(cmd, &mtd, response))
		return;

	if (!(mtd->flags & MTD_WRITEABLE)) {
		fastboot_fail("partition is read-only", response);
		goto out;
	}
	if (fastboot_mtd_check_erase(mtd, response))
		goto out;

	printf("fastboot: erasing %s\n", mtd->name);
	if (erase_all(mtd, response) >= 0)
		fastboot_okay(NULL, response);
out:
	put_mtd_device(mtd);
}

/* --- sizes and fetch ------------------------------------------------- */

__weak int fastboot_mtd_board_size(const char *name, u64 *size)
{
	return -ENOENT;
}

__weak int fastboot_mtd_board_read(const char *name, u64 off, u32 size,
				   void *buf, char *response)
{
	return -ENOENT;
}

u64 fastboot_mtd_good_size(struct mtd_info *mtd)
{
	u64 good = 0;
	loff_t off;

	for (off = 0; off < mtd->size; off += mtd->erasesize)
		if (!block_bad(mtd, off))
			good += mtd->erasesize;
	return good;
}

int fastboot_mtd_read_skip_bad(struct mtd_info *mtd, u64 off, u32 size,
			       void *buf)
{
	u8 *p = buf;
	loff_t block = 0, in_block;
	size_t n, retlen;
	int ret;

	/* the physical block that holds logical @off */
	for (;;) {
		if (block >= mtd->size)
			return -ENOSPC;
		if (!block_bad(mtd, block)) {
			if (off < mtd->erasesize)
				break;
			off -= mtd->erasesize;
		}
		block += mtd->erasesize;
	}
	in_block = off;

	while (size) {
		schedule();	/* per block: watchdog, a board's busy LED */
		if (block >= mtd->size)
			return -ENOSPC;
		if (block_bad(mtd, block)) {
			block += mtd->erasesize;
			continue;
		}
		n = min_t(u64, size, mtd->erasesize - in_block);
		ret = mtd_read(mtd, block + in_block, n, &retlen, p);
		if (ret == -EBADMSG)
			printf("fastboot: %s: uncorrectable ECC error at 0x%llx\n",
			       mtd->name, block + in_block);
		else if (ret && ret != -EUCLEAN)
			return ret;
		p += n;
		size -= n;
		in_block = 0;
		block += mtd->erasesize;
	}
	return 0;
}

int fastboot_mtd_part_size(const char *name, u64 *size, char *response)
{
	struct mtd_info *mtd;
	int ret;

	if (!fastboot_mtd_board_size(name, size))
		return 0;
	ret = fastboot_mtd_get_part_info(name, &mtd, response);
	if (ret)
		return ret;
	*size = mtd->size;
	put_mtd_device(mtd);
	return 0;
}

int fastboot_mtd_fetch(const char *name, u64 off, u32 size, void *buf,
		       char *response)
{
	struct mtd_info *mtd;
	u64 total;
	int ret;

	ret = fastboot_mtd_board_read(name, off, size, buf, response);
	if (ret != -ENOENT)
		return ret;

	ret = fastboot_mtd_get_part_info(name, &mtd, response);
	if (ret)
		return ret;
	total = mtd->size;
	if (off > total || size > total - off) {
		fastboot_fail("read past the end of the partition", response);
		ret = -EINVAL;
		goto out;
	}
	printf("fastboot: fetch %s 0x%llx+0x%x\n", name, off, size);
	ret = fastboot_mtd_read_skip_bad(mtd, off, size, buf);
	if (ret)
		fastboot_fail(ret == -ENOSPC ? "not enough good blocks" :
			      "read failed", response);
out:
	put_mtd_device(mtd);
	return ret;
}

/* --- "oem partitions" ------------------------------------------------ */

static int part_index;

void fastboot_mtd_partitions_start(void)
{
	mtd_probe_devices();
	part_index = 0;
}

/* one partition (an MTD device with a parent) per INFO line */
void fastboot_mtd_partitions_next(char *response)
{
	struct mtd_info *mtd;
	int i = 0;

	mtd_for_each_device(mtd) {
		if (!mtd->parent)
			continue;
		if (i++ < part_index)
			continue;
		part_index++;
		fastboot_response("INFO", response, "%-10s 0x%08llx 0x%08llx%s",
				  mtd->name, mtd->offset, mtd->size,
				  mtd->flags & MTD_WRITEABLE ? "" : " ro");
		return;
	}
	fastboot_okay(NULL, response);
}
