// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: restore the flash from a microSD card, and a
 * factory reset
 *
 * "hiby blrecovery", the menu's "Recovery from microSD": the card's
 * /blrecovery folder may hold
 *
 *   u-boot.bin                         -> "uboot"
 *   kernel.bin, rootfs.squashfs        -> "kernel", "rootfs"   (system)
 *   kernel2.bin, rootfs2.squashfs      -> "kernel2", "rootfs2" (recovery)
 *
 * A submenu offers what the folder has: U-Boot, the system, the recovery,
 * both of those, and with all five files everything. After a confirmation each
 * file is written through fastboot's own path (fastboot_mtd_flash_write():
 * the same image checks, bad blocks skipped, the 0x5800 partition table
 * kept) and read back to compare.
 *
 * u-boot.bin is either a whole boot image (SPL, table, U-Boot: what
 * "fastboot flash uboot" takes) or U-Boot proper alone, which then goes at
 * 0x6800 behind the SPL and table already in flash.
 *
 * Order: for a pair the root fs before its kernel; a full recovery does
 * the recovery, then the system, then U-Boot, so that a failure leaves
 * the most still bootable. Nothing is written until every file chosen
 * has been found and fits its partition.
 */

#include <command.h>
#include <console.h>
#include <env.h>
#include <fastboot.h>
#include <fb_mtd.h>
#include <fs.h>
#include <malloc.h>
#include <mapmem.h>
#include <mtd.h>
#include <vsprintf.h>
#include <linux/err.h>
#include <linux/mtd/mtd.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include "hiby.h"

#define BLR_DIR		"/blrecovery"
#define BLR_DEV		"mmc"
#define BLR_PART	"0:auto"

#define UBOOT_OFF	0x6800		/* U-Boot proper behind SPL and table */
#define SPL_MAGIC0	0x03040506
#define SPL_MAGIC1	0x55aa5502
#define SQUASHFS_MAGIC	0x73717368	/* "hsqs" */

#define VERIFY_CHUNK	SZ_128K

struct blr_file {
	const char *file;
	const char *part;
	loff_t size;
	bool found;
};

enum { F_UBOOT, F_ROOTFS, F_KERNEL, F_ROOTFS2, F_KERNEL2, F_COUNT };

static struct blr_file files[F_COUNT] = {
	[F_UBOOT]	= { "u-boot.bin",	"uboot" },
	[F_ROOTFS]	= { "rootfs.squashfs",	"rootfs" },
	[F_KERNEL]	= { "kernel.bin",	"kernel" },
	[F_ROOTFS2]	= { "rootfs2.squashfs",	"rootfs2" },
	[F_KERNEL2]	= { "kernel2.bin",	"kernel2" },
};

/* What each choice writes, in order */
struct blr_choice {
	const char *title;
	const char *what;
	int files[F_COUNT];
	int n;
};

static const struct blr_choice choices[] = {
	{ "U-Boot", "U-Boot",
	  { F_UBOOT }, 1 },
	{ "System", "the system",
	  { F_ROOTFS, F_KERNEL }, 2 },
	{ "Recovery", "the recovery", { F_ROOTFS2, F_KERNEL2 }, 2 },
	{ "System + recovery", "the system and the recovery",
	  { F_ROOTFS2, F_KERNEL2, F_ROOTFS, F_KERNEL }, 4 },
	{ "Everything", "U-Boot, the system and the recovery",
	  { F_ROOTFS2, F_KERNEL2, F_ROOTFS, F_KERNEL, F_UBOOT }, 5 },
};

/* --- the card ---------------------------------------------------------- */

static int blr_set_dev(void)
{
	return fs_set_blk_dev(BLR_DEV, BLR_PART, FS_TYPE_ANY);
}

/* NULL when the card has the folder, else what is wrong (for the screen) */
static const char *blr_scan(void)
{
	struct fs_dir_stream *dir;
	char path[64];
	int i;

	if (run_command("mmc rescan", 0) || blr_set_dev())
		return "No microSD card";
	dir = fs_opendir(BLR_DIR);
	if (!dir)
		return "No /blrecovery";
	fs_closedir(dir);

	for (i = 0; i < F_COUNT; i++) {
		snprintf(path, sizeof(path), BLR_DIR "/%s", files[i].file);
		files[i].found = !blr_set_dev() &&
				 !fs_size(path, &files[i].size) &&
				 files[i].size > 0;
	}
	return NULL;
}

/* a problem on the screen, until Power */
static void blr_problem(const char *what)
{
	static const char *const back[] = { "Back" };

	hiby_screen_menu("RESTORE", "from microSD", what, back, 1);
}

static bool blr_choice_ok(const struct blr_choice *c)
{
	int i;

	for (i = 0; i < c->n; i++)
		if (!files[c->files[i]].found)
			return false;
	return true;
}

/* --- writing ----------------------------------------------------------- */

static int blr_part_size(const char *part, u64 *size)
{
	char response[FASTBOOT_RESPONSE_LEN];

	return fastboot_mtd_part_size(part, size, response);
}

/* Every file there and small enough, before anything is written */
static int blr_precheck(const struct blr_choice *c)
{
	int i;

	for (i = 0; i < c->n; i++) {
		const struct blr_file *f = &files[c->files[i]];
		u64 part, max;

		if (blr_part_size(f->part, &part)) {
			printf("No \"%s\" partition.\n", f->part);
			return -ENOENT;
		}
		/* u-boot.bin alone must leave room for the SPL: on load */
		max = min_t(u64, part, CONFIG_FASTBOOT_BUF_SIZE);
		if (f->size > max) {
			printf("%s: %lld bytes, more than \"%s\" holds (%llu).\n",
			       f->file, f->size, f->part, max);
			return -EFBIG;
		}
	}
	return 0;
}

static int blr_load(const struct blr_file *f, u8 *buf, ulong max,
		    loff_t *len)
{
	char path[64];
	int ret;

	snprintf(path, sizeof(path), BLR_DIR "/%s", f->file);
	if (f->size > max)
		return -EFBIG;
	ret = blr_set_dev();
	if (!ret)
		ret = fs_read(path, map_to_sysmem(buf), 0, f->size, len);
	if (ret || *len != f->size) {
		printf("%s: read failed\n", f->file);
		return ret ? ret : -EIO;
	}
	return 0;
}

/*
 * u-boot.bin as fastboot wants it in the buffer: a whole boot image as it
 * is, U-Boot proper behind the SPL and table read from flash
 */
static int blr_load_uboot(const struct blr_file *f, u8 *buf, u32 *len)
{
	struct mtd_info *mtd;
	char response[FASTBOOT_RESPONSE_LEN];
	loff_t got;
	size_t retlen;
	u32 *w = (u32 *)buf;
	int ret;

	ret = blr_load(f, buf, CONFIG_FASTBOOT_BUF_SIZE, &got);
	if (ret)
		return ret;
	if (got >= 8 && w[0] == SPL_MAGIC0 && w[1] == SPL_MAGIC1) {
		printf("%s: a whole boot image (SPL, table, U-Boot)\n",
		       f->file);
		*len = got;
		return 0;
	}

	/* U-Boot proper: behind what the flash already has */
	if (fastboot_mtd_get_part_info(f->part, &mtd, response))
		return -ENOENT;
	ret = -EFBIG;
	if (UBOOT_OFF + got > mtd->size) {
		printf("%s: too large for U-Boot proper\n", f->file);
		goto out;
	}
	memmove(buf + UBOOT_OFF, buf, got);
	ret = mtd_read(mtd, 0, UBOOT_OFF, &retlen, buf);
	if ((ret && ret != -EUCLEAN) || retlen != UBOOT_OFF) {
		printf("uboot: reading the SPL and table failed\n");
		ret = -EIO;
		goto out;
	}
	printf("%s: U-Boot proper, kept the SPL and table in flash\n",
	       f->file);
	*len = UBOOT_OFF + got;
	ret = 0;
out:
	put_mtd_device(mtd);
	return ret;
}

/* Read the partition back (bad blocks skipped, as written) and compare */
static int blr_verify(const char *part, const u8 *buf, u32 len)
{
	char response[FASTBOOT_RESPONSE_LEN];
	struct mtd_info *mtd;
	u8 *chunk;
	u32 off, n;
	int ret = 0;

	if (fastboot_mtd_get_part_info(part, &mtd, response))
		return -ENOENT;
	chunk = malloc(VERIFY_CHUNK);
	if (!chunk) {
		put_mtd_device(mtd);
		return -ENOMEM;
	}
	for (off = 0; off < len && !ret; off += n) {
		n = min_t(u32, len - off, VERIFY_CHUNK);
		ret = fastboot_mtd_read_skip_bad(mtd, off, n, chunk);
		if (!ret && memcmp(chunk, buf + off, n)) {
			printf("%s: differs at 0x%x after writing\n", part, off);
			ret = -EIO;
		}
	}
	free(chunk);
	put_mtd_device(mtd);
	return ret;
}

/* the step on the screen: "Writing rootfs2" under "RESTORE / System" */
static const char *blr_title;

static void blr_step(const char *verb, const char *part)
{
	char line[24];

	snprintf(line, sizeof(line), "%s %s", verb, part);
	hiby_screen_message("RESTORE", blr_title, line);
}

static int blr_write(int idx)
{
	struct blr_file *f = &files[idx];
	u8 *buf = map_sysmem(CONFIG_FASTBOOT_BUF_ADDR, CONFIG_FASTBOOT_BUF_SIZE);
	char response[FASTBOOT_RESPONSE_LEN] = "";
	loff_t got;
	u32 len;
	int ret;

	printf("\n%s -> %s\n", f->file, f->part);
	blr_step("Reading", f->file[0] == 'u' ? "u-boot" : f->part);
	if (idx == F_UBOOT) {
		ret = blr_load_uboot(f, buf, &len);
	} else {
		ret = blr_load(f, buf, CONFIG_FASTBOOT_BUF_SIZE, &got);
		len = got;
		if (!ret && (idx == F_ROOTFS || idx == F_ROOTFS2) &&
		    (len < 4 || *(u32 *)buf != SQUASHFS_MAGIC)) {
			printf("%s: not a squashfs image\n", f->file);
			ret = -EINVAL;
		}
	}
	if (ret)
		return ret;

	/* fastboot's checks may complete the image in place (uboot) */
	blr_step("Writing", f->part);
	fastboot_mtd_flash_write(f->part, buf, len, response);
	if (strncmp(response, "OKAY", 4)) {
		printf("%s: %s\n", f->part,
		       response[0] ? response + 4 : "write failed");
		return -EIO;
	}
	printf("%s: written, checking\n", f->part);
	blr_step("Checking", f->part);
	ret = blr_verify(f->part, buf, len);
	if (!ret)
		printf("%s: ok\n", f->part);
	return ret;
}

static void blr_run(const struct blr_choice *c)
{
	static const char *const confirm[] = { "Yes, restore", "No" };
	static const char *const ok[] = { "OK" };
	int i, ret = 0;

	hiby_screen_quiet(true);
	ret = blr_precheck(c);
	hiby_screen_quiet(false);
	if (ret) {
		blr_problem(ret == -EFBIG ? "Image too large" : "No partition");
		return;
	}
	if (hiby_screen_menu("RESTORE", c->title, "Overwrite it?",
			     confirm, ARRAY_SIZE(confirm)) != 0)
		return;

	/* on the screen; the details (file, partition, errors) on the UART */
	blr_title = c->title;
	hiby_screen_quiet(true);
	printf("Restoring %s from the microSD card.\n", c->what);
	for (i = 0; i < c->n && !ret; i++)
		ret = blr_write(c->files[i]);
	if (ret)
		printf("\nFAILED: %s is not fully restored (error %d).\n",
		       c->what, ret);
	else
		printf("\nDone: %s restored.\n", c->what);
	hiby_screen_quiet(false);

	hiby_screen_menu("RESTORE", c->title, ret ? "FAILED" : "Done", ok, 1);
}

int do_hiby_blrecovery(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	const char *titles[ARRAY_SIZE(choices) + 1];
	int map[ARRAY_SIZE(choices)];
	const char *problem;
	int i, n = 0, pick;

	/* the card read under the screen, its messages to the UART only */
	hiby_screen_quiet(true);
	hiby_screen_message("RESTORE", "from microSD", "Reading card...");
	problem = blr_scan();
	hiby_screen_quiet(false);
	if (problem) {
		blr_problem(problem);
		return CMD_RET_SUCCESS;
	}

	for (i = 0; i < ARRAY_SIZE(choices); i++) {
		if (!blr_choice_ok(&choices[i]))
			continue;
		titles[n] = choices[i].title;
		map[n++] = i;
	}
	if (!n) {
		/* none of: u-boot.bin, kernel(2).bin with rootfs(2).squashfs */
		blr_problem("No images found");
		return CMD_RET_SUCCESS;
	}

	titles[n] = "Back";
	pick = hiby_screen_menu("RESTORE", "from microSD", NULL, titles,
				n + 1);
	if (pick >= 0 && pick < n)
		blr_run(&choices[map[pick]]);
	return CMD_RET_SUCCESS;
}

/*
 * "hiby factoryreset", the menu's "Factory reset": erase "ota" (the next
 * boot is then the system's, with no OTA or U-Boot request) and
 * "userdata". The firmware's mount_ubifs.sh copes with a blank userdata
 * at the next boot: ubiattach formats it, ubimkvol makes the "user_data"
 * volume again and UBIFS formats it when mounted. HiBy's own reset
 * (recovery_all.sh) only deletes files; this starts from empty flash.
 */
int do_hiby_factoryreset(struct cmd_tbl *cmdtp, int flag, int argc,
			 char *const argv[])
{
	static const char *const parts[] = { "ota", "userdata" };
	const char *confirm[] = {
		"Yes, erase all data",
		"No",
	};
	static const char *const ok[] = { "OK" };
	char response[FASTBOOT_RESPONSE_LEN];
	int i, failed = 0;

	if (hiby_screen_menu("RESET", "Factory reset", "Erase all data?",
			     confirm, ARRAY_SIZE(confirm)) != 0)
		return CMD_RET_SUCCESS;

	hiby_screen_quiet(true);
	hiby_screen_message("RESET", "Factory reset", "Erasing...");
	printf("Factory reset: erasing the ota and userdata partitions.\n");
	for (i = 0; i < ARRAY_SIZE(parts); i++) {
		response[0] = '\0';
		fastboot_mtd_erase(parts[i], response);
		if (strncmp(response, "OKAY", 4)) {
			printf("%s: %s\n", parts[i],
			       response[0] ? response + 4 : "erase failed");
			failed = 1;
		} else {
			printf("%s: erased\n", parts[i]);
		}
	}

	hiby_screen_quiet(false);
	/* a blank userdata is set up again at the next start, a bit slower */
	hiby_screen_menu("RESET", "Factory reset", failed ? "FAILED" : "Done",
			 ok, 1);
	return CMD_RET_SUCCESS;
}
