// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: restore the flash from a microSD card, install a
 * .upt firmware package from it, and a factory reset
 *
 * "hiby blrecovery", Advanced > "Restore from microSD": the card's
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
 * kept, or the image's if it lays the partitions out the same) and read
 * back to compare.
 *
 * "hiby blinstall", Advanced > "Install .upt from microSD": a .upt
 * firmware package in the card's root (upt.c), picked from
 * a list: its kernel and root fs are read and checked into RAM, then
 * written like the others and "ota" erased.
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
#include <dm/ofnode.h>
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
#include "upt.h"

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
#if IS_ENABLED(CONFIG_HIBY_NO_RECOVERY)
	{ "Everything", "U-Boot and the system",
	  { F_ROOTFS, F_KERNEL, F_UBOOT }, 3 },
#else
	{ "Recovery", "the recovery", { F_ROOTFS2, F_KERNEL2 }, 2 },
	{ "System + recovery", "the system and the recovery",
	  { F_ROOTFS2, F_KERNEL2, F_ROOTFS, F_KERNEL }, 4 },
	{ "Everything", "U-Boot, the system and the recovery",
	  { F_ROOTFS2, F_KERNEL2, F_ROOTFS, F_KERNEL, F_UBOOT }, 5 },
#endif
};

#if !IS_ENABLED(CONFIG_HIBY_NO_RECOVERY)
/*
 * Room to assemble a .upt's images: both at once, so nothing is written
 * until both are checked. Below the fastboot buffer's end, above U-Boot's
 * load address (U-Boot has relocated to the top of RAM).
 */
#define UPT_ROOTFS_ADDR		0x80200000
#define UPT_ROOTFS_MAX		0x03100000
#define UPT_KERNEL_ADDR		(UPT_ROOTFS_ADDR + UPT_ROOTFS_MAX)
#define UPT_KERNEL_MAX		0x00500000
#endif

#define UPT_FILES		6
#define UPT_PATH		(FS_DIRENT_NAME_LEN + 2)

static char upts[UPT_FILES][UPT_PATH];
static int n_upts;

/* --- the card ---------------------------------------------------------- */

static int blr_set_dev(void)
{
	return fs_set_blk_dev(BLR_DEV, BLR_PART, FS_TYPE_ANY);
}

/*
 * a directory entry: a *.upt in folder @ctx ("" the root) goes to upts[];
 * with no @ctx (/blrecovery, listed only to see it is there) none does
 */
static void blr_add_upt(const struct fs_dirent *ent, void *ctx)
{
	int len = strlen(ent->name);

	/* not the "._name" files macOS leaves behind */
	if (!ctx || n_upts >= UPT_FILES || ent->type != FS_DT_REG || len < 5 ||
	    ent->name[0] == '.' || strcasecmp(ent->name + len - 4, ".upt"))
		return;
	snprintf(upts[n_upts++], UPT_PATH, "%s/%s", (char *)ctx, ent->name);
}

/*
 * NULL when the card was read (files[] and upts[] say what it has), else
 * what is wrong, for the screen
 */
static const char *blr_scan(void)
{
	char path[64];
	bool has_dir;
	int i;

	if (run_command("mmc rescan", 0) || blr_set_dev())
		return "No microSD card";

	/* all under this one mount: each remount costs on a slow card */
	n_upts = 0;
	has_dir = !fs_list_keep(BLR_DIR, blr_add_upt, NULL);
	for (i = 0; i < F_COUNT; i++) {
		snprintf(path, sizeof(path), BLR_DIR "/%s", files[i].file);
		files[i].found = has_dir &&
				 !fs_size_keep(path, &files[i].size) &&
				 files[i].size > 0;
	}
	fs_list_keep("/", blr_add_upt, "");
	fs_close();

	return NULL;
}

/* a problem on the screen, until Power */
static void blr_problem(const char *title, const char *what)
{
	static const char *const back[] = { "Back" };

	hiby_screen_menu(title, "from microSD", what, back, 1);
}

/* the card read under the screen, its messages to the UART only */
static bool blr_read_card(const char *title)
{
	const char *problem;

	hiby_screen_quiet(true);
	hiby_screen_message(title, "from microSD", "Reading card...");
	problem = blr_scan();
	hiby_screen_quiet(false);
	if (problem)
		blr_problem(title, problem);
	return !problem;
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
		blr_problem("RESTORE",
			    ret == -EFBIG ? "Image too large" : "No partition");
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

/* --- firmware packages ------------------------------------------------- */

/*
 * The card stays mounted over a package's many reads (a directory and some
 * 90 chunks): mounted at the first, closed by upt_fs_done()
 */
static bool upt_mounted;

static int upt_fs_read(void *ctx, u64 off, u32 len, void *buf)
{
	loff_t got = 0;
	int ret;

	if (!upt_mounted) {
		ret = blr_set_dev();
		if (ret)
			return -EIO;
		upt_mounted = true;
	}
	ret = fs_read_keep(ctx, map_to_sysmem(buf), off, len, &got);
	if (ret) {
		upt_mounted = false;	/* closed by the failed read */
		return ret;
	}
	return got == len ? 0 : -EIO;
}

static void upt_fs_done(void)
{
	if (upt_mounted)
		fs_close();
	upt_mounted = false;
}

/*
 * The package must say it is for this player. HiBy's own R3 Pro II
 * package says nothing, so one without ota_compatibility.in is taken only
 * there (the R1's packages have it).
 */
static bool upt_for_us(const struct upt *u)
{
	bool r3 = of_machine_is_compatible("hiby,r3proii");
	const char *want = r3 ? "hiby_r3proii_" : "hiby_r1_";

	if (!u->compat[0])
		return r3;
	return !strncmp(u->compat, want, strlen(want));
}

#if IS_ENABLED(CONFIG_HIBY_NO_RECOVERY)
/* for update.c, which writes a package as it reads it */

/* NULL with @u open (then upt_close()), or the problem; hiby_upt_done() after */
const char *hiby_upt_open(struct upt *u, const char *path)
{
	if (upt_open(u, upt_fs_read, (void *)path))
		return "Bad .upt file";
	if (upt_for_us(u))
		return NULL;
	printf("%s: for \"%s\", not this player\n", path, u->compat);
	upt_close(u);
	return "Wrong player";
}

/* the card let go of, after the last read */
void hiby_upt_done(void)
{
	upt_fs_done();
}

static void blr_install(const char *path)
{
	hiby_update_install(path);
}
#else
/* both images read and checked into RAM: NULL, or the problem */
static const char *upt_fetch(struct upt *u, const char *name)
{
	u64 root_part, kernel_part;
	int ret;

	if (!upt_for_us(u)) {
		printf("%s: for \"%s\", not this player\n", name, u->compat);
		return "Wrong player";
	}
	if (blr_part_size("rootfs", &root_part) ||
	    blr_part_size("kernel", &kernel_part))
		return "No partition";
	if (u->rootfs.size > min_t(u64, root_part, UPT_ROOTFS_MAX) ||
	    u->kernel.size > min_t(u64, kernel_part, UPT_KERNEL_MAX))
		return "Image too large";

	hiby_screen_message("INSTALL", name, "Reading kernel");
	ret = upt_load(u, &u->kernel, map_sysmem(UPT_KERNEL_ADDR, 0),
		       UPT_KERNEL_MAX);
	if (!ret) {
		hiby_screen_message("INSTALL", name, "Reading rootfs");
		ret = upt_load(u, &u->rootfs, map_sysmem(UPT_ROOTFS_ADDR, 0),
			       UPT_ROOTFS_MAX);
	}
	if (ret)
		return ret == -EBADMSG ? "Checksum error" : "Bad .upt file";
	if (u->rootfs.size < 4 ||
	    *(u32 *)map_sysmem(UPT_ROOTFS_ADDR, 4) != SQUASHFS_MAGIC)
		return "Bad .upt file";
	return NULL;
}

static int upt_flash(const char *part, ulong addr, u32 size, const char *name)
{
	char response[FASTBOOT_RESPONSE_LEN] = "";
	u8 *buf = map_sysmem(addr, size);
	char line[24];

	snprintf(line, sizeof(line), "Writing %s", part);
	hiby_screen_message("INSTALL", name, line);
	fastboot_mtd_flash_write(part, buf, size, response);
	if (strncmp(response, "OKAY", 4)) {
		printf("%s: %s\n", part,
		       response[0] ? response + 4 : "write failed");
		return -EIO;
	}
	snprintf(line, sizeof(line), "Checking %s", part);
	hiby_screen_message("INSTALL", name, line);
	return blr_verify(part, buf, size);
}

/*
 * Install @path's kernel and root fs: checked, confirmed, written (root fs
 * first), then "ota" erased so that the next boot is the new system's, as
 * flash_system.sh does. The recovery and the user data stay.
 */
static void blr_install(const char *path)
{
	static const char *const confirm[] = { "Yes, install", "No" };
	static const char *const ok[] = { "OK" };
	char response[FASTBOOT_RESPONSE_LEN] = "";
	const char *name = strrchr(path, '/') + 1, *problem;
	struct upt u;
	int ret;

	hiby_screen_quiet(true);
	hiby_screen_message("INSTALL", name, "Reading .upt");
	ret = upt_open(&u, upt_fs_read, (void *)path);
	problem = ret ? "Bad .upt file" : upt_fetch(&u, name);
	upt_fs_done();
	hiby_screen_quiet(false);
	if (!ret)
		upt_close(&u);
	if (problem) {
		hiby_screen_menu("INSTALL", name, problem, ok, 1);
		return;
	}

	if (hiby_screen_menu("INSTALL", name,
			     u.compat[0] ? "Install it?" : "No model info!",
			     confirm, ARRAY_SIZE(confirm)) != 0)
		return;

	hiby_screen_quiet(true);
	printf("Installing %s\n", path);
	ret = upt_flash("rootfs", UPT_ROOTFS_ADDR, u.rootfs.size, name);
	if (!ret)
		ret = upt_flash("kernel", UPT_KERNEL_ADDR, u.kernel.size,
				name);
	if (!ret) {
		fastboot_mtd_erase("ota", response);
		if (strncmp(response, "OKAY", 4))
			ret = -EIO;
	}
	printf("%s: %s (%d)\n", path, ret ? "FAILED" : "installed", ret);
	hiby_screen_quiet(false);
	hiby_screen_menu("INSTALL", name, ret ? "FAILED" : "Done", ok, 1);
}
#endif

/* the packages found, to pick one */
static void blr_pick_upt(void)
{
	const char *titles[UPT_FILES + 1];
	int i, pick;

	for (i = 0; i < n_upts; i++)
		titles[i] = strrchr(upts[i], '/') + 1;
	titles[n_upts] = "Back";
	pick = hiby_screen_menu("INSTALL", "firmware", NULL, titles,
				n_upts + 1);
	if (pick >= 0 && pick < n_upts)
		blr_install(upts[pick]);
}

/*
 * "hiby blrecovery", Advanced > "Restore from microSD": the images in the
 * card's /blrecovery folder
 */
int do_hiby_blrecovery(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	const char *titles[ARRAY_SIZE(choices) + 1];
	int map[ARRAY_SIZE(choices)];
	int i, n = 0, pick;

	if (!blr_read_card("RESTORE"))
		return CMD_RET_SUCCESS;

	for (i = 0; i < ARRAY_SIZE(choices); i++) {
		if (!blr_choice_ok(&choices[i]))
			continue;
		titles[n] = choices[i].title;
		map[n++] = i;
	}
	if (!n) {
		/*
		 * none of: u-boot.bin, kernel(2).bin with rootfs(2).squashfs
		 * in /blrecovery
		 */
		blr_problem("RESTORE", "No images found");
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
 * "hiby blinstall", Advanced > "Install .upt from microSD": a .upt in the
 * card's root (not /blrecovery)
 */
int do_hiby_blinstall(struct cmd_tbl *cmdtp, int flag, int argc,
		      char *const argv[])
{
	if (!blr_read_card("INSTALL"))
		return CMD_RET_SUCCESS;
	if (!n_upts) {
		blr_problem("INSTALL", "No .upt found");
		return CMD_RET_SUCCESS;
	}
	blr_pick_upt();
	return CMD_RET_SUCCESS;
}

/*
 * "hiby factoryreset", Advanced > "Factory reset": erase "ota" (the next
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
