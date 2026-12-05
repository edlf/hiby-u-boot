/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * Fastboot on MTD partitions (SPI NAND and others), by partition name
 */

#ifndef _FB_MTD_H_
#define _FB_MTD_H_

#include <linux/types.h>

struct mtd_info;

/**
 * fastboot_mtd_get_part_info() - Look up an MTD partition by name
 *
 * @part_name: the partition's name
 * @mtdp: the partition, which the caller puts back (put_mtd_device())
 * @response: fastboot response, filled in on failure
 * Return: 0 if found, -ve on error
 */
int fastboot_mtd_get_part_info(const char *part_name, struct mtd_info **mtdp,
			       char *response);

void fastboot_mtd_flash_write(const char *cmd, void *download_buffer,
			      u32 download_bytes, char *response);
void fastboot_mtd_erase(const char *cmd, char *response);

/**
 * fastboot_mtd_check_image() - Board check of an image before it is written
 *
 * The default accepts everything. A board can refuse an image that would
 * not boot in that partition (and fill in @response), or complete it in
 * place: @size may grow, within the download buffer and the partition.
 *
 * Return: 0 to write it, -ve to refuse it
 */
int fastboot_mtd_check_image(struct mtd_info *mtd, void *buf, u32 *size,
			     char *response);

/**
 * fastboot_mtd_allow_table_update() - "oem allow-table-update"
 *
 * Lets the next image checked by fastboot_mtd_check_image() change the
 * board's partition table, which the board otherwise refuses. The default
 * has no table to guard and fails.
 *
 * Return: 0 when set, -ve otherwise (and @response filled in)
 */
int fastboot_mtd_allow_table_update(char *response);

/**
 * fastboot_mtd_check_erase() - Board check before a partition is erased
 *
 * Return: 0 to erase it, -ve to refuse it (with @response filled in)
 */
int fastboot_mtd_check_erase(struct mtd_info *mtd, char *response);

/**
 * fastboot_mtd_part_size() - The size of a partition or a board target
 *
 * Return: 0 with @size set, -ve with @response filled in
 */
int fastboot_mtd_part_size(const char *name, u64 *size, char *response);

/**
 * fastboot_mtd_fetch() - Read @size bytes at @off of a partition (bad
 * blocks skipped, as written) or of a board target into @buf
 *
 * Return: 0, or -ve with @response filled in
 */
int fastboot_mtd_fetch(const char *name, u64 off, u32 size, void *buf,
		       char *response);

/* "oem partitions": the first, then each line (INFO), then OKAY */
void fastboot_mtd_partitions_start(void);
void fastboot_mtd_partitions_next(char *response);

/**
 * fastboot_mtd_read_skip_bad() - Read @mtd as if its bad blocks were not
 * there: @off counts good blocks only (how flashing lays data out)
 *
 * Return: 0 or -ve (an uncorrectable ECC error is only reported)
 */
int fastboot_mtd_read_skip_bad(struct mtd_info *mtd, u64 off, u32 size,
			       void *buf);

/* the good blocks' bytes in @mtd */
u64 fastboot_mtd_good_size(struct mtd_info *mtd);

/*
 * Board fetch targets that are not partitions (whole chips, a ROM): the
 * defaults know none (-ENOENT).
 */
int fastboot_mtd_board_size(const char *name, u64 *size);
int fastboot_mtd_board_read(const char *name, u64 off, u32 size, void *buf,
			    char *response);

#endif
