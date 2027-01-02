/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * update_test.c: every U-Boot header that the code under test includes is
 * this one (update_test.sh makes the names)
 */
#ifndef __UPDATE_MOCK_H__
#define __UPDATE_MOCK_H__

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef uint8_t u8, __u8;
typedef uint16_t u16;
typedef uint32_t u32, __u32;
typedef uint64_t u64;
typedef long long t_loff;
#define loff_t t_loff
typedef unsigned long ulong;

#define CONFIG_HIBY_NO_RECOVERY	1
#define IS_ENABLED(x)		(x)
#define CONFIG_IS_ENABLED(x)	0
#define __weak			__attribute__((weak))
#define SZ_4K			0x1000
#define SZ_8K			0x2000
#define SZ_64K			0x10000
#define SZ_512K			0x80000
#define SZ_8M			0x800000
#define CHUNKSZ_MD5		0x10000
#define min(a, b)		((a) < (b) ? (a) : (b))
#define min_t(t, a, b)		((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define roundup(x, y)		((((x) + (y) - 1) / (y)) * (y))
#define ARRAY_SIZE(a)		(sizeof(a) / sizeof((a)[0]))
#define ERR_PTR(e)		((void *)(long)(e))
#define IS_ERR_OR_NULL(p)	(!(p) || (unsigned long)(p) >= -4095UL)
#define simple_strtoul		strtoul
#define schedule()		do { } while (0)

/* command.h, fs.h, fastboot.h, of */
struct cmd_tbl;
#define CMD_RET_SUCCESS		0
#define CMD_RET_FAILURE		1
int run_command(const char *cmd, int flag);
int do_reset(struct cmd_tbl *t, int flag, int argc, char *const argv[]);
bool of_machine_is_compatible(const char *c);
#define FS_TYPE_ANY		0
#define FS_DT_REG		8
#define FS_DIRENT_NAME_LEN	256
struct fs_dirent { unsigned int type; char name[FS_DIRENT_NAME_LEN]; };
int fs_set_blk_dev(const char *ifname, const char *part, int type);
int fs_list_keep(const char *dir,
		 void (*fn)(const struct fs_dirent *, void *), void *ctx);
void fs_close(void);
#define CONFIG_FASTBOOT_BUF_ADDR 0x80800000UL
#define FASTBOOT_RESPONSE_LEN	65
void fastboot_fail(const char *reason, char *response);
void fastboot_okay(const char *reason, char *response);
void fastboot_response(const char *tag, char *response, const char *fmt, ...);
void *map_sysmem(ulong addr, ulong len);

/* mtd */
#define MTD_WRITEABLE		0x400
struct mtd_info {
	const char *name;
	u64 size, offset;
	u32 erasesize, writesize, flags;
	struct mtd_info *parent;
	u8 *data, *bad, *wear;	/* the test's: see update_test.c */
};
struct erase_info { struct mtd_info *mtd; u64 addr, len; };
void mtd_probe_devices(void);
struct mtd_info *get_mtd_device_nm(const char *name);
void put_mtd_device(struct mtd_info *mtd);
int mtd_read(struct mtd_info *mtd, loff_t from, size_t len, size_t *retlen,
	     u8 *buf);
int mtd_write(struct mtd_info *mtd, loff_t to, size_t len, size_t *retlen,
	      const u8 *buf);
int mtd_erase(struct mtd_info *mtd, struct erase_info *ei);
int mtd_block_isbad(struct mtd_info *mtd, loff_t off);
int mtd_block_markbad(struct mtd_info *mtd, loff_t off);
#define mtd_can_have_bb(m)	1
#define mtd_for_each_device(m)	for ((m) = NULL; (m); )

#endif
