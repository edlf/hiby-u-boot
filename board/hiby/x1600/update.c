// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players without recovery partitions: U-Boot installs updates
 *
 * To have an update installed the player writes "ota:kernel2" into the
 * boot record (page 0 of "ota") and restarts. The SPL looks for "kernel2",
 * does not find it and starts U-Boot, which then does what the recovery
 * did: after a countdown that can be stopped it installs <model>.upt from
 * the top folder of the microSD card and restarts into the new system. A
 * volume key held at that moment skips it, for the menu and fastboot.
 *
 * A package never has to fit in RAM. It is read twice: once to check every
 * chunk's MD5 and the whole images', with nothing written, and once more to
 * write the root fs chunk by chunk, each checked again. The kernel is small
 * and is kept in RAM, where fastboot's checks for a kernel look at it
 * before anything is erased. What was written is then read back and its
 * MD5 compared.
 *
 * The record says "ota:kernel2" from before the first erase until all that
 * is done, whoever started the install. One cut short therefore comes back
 * here at the next start, not to half a system. Only the record's block is
 * touched: the boot logo and charging flags in the next one stay.
 */

#include <command.h>
#include <dm/ofnode.h>
#include <fastboot.h>
#include <fb_mtd.h>
#include <fs.h>
#include <malloc.h>
#include <mapmem.h>
#include <mtd.h>
#include <cyclic.h>
#include <vsprintf.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/mtd/mtd.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <u-boot/md5.h>
#include "hiby.h"
#include "ota_rec.h"
#include "upt.h"

#define OTA_PART		"ota"
#define OTA_PAGE		2048
#define REC_UPDATE		"ota:kernel2"	/* page 0 */
#define REC_FASTBOOT		"ota:fastboot"	/* page 1 */

#define COUNTDOWN_S		5
#define MIN_BATTERY_PCT		20	/* without a charger, as the recovery */

/* in the fastboot buffer: the kernel, and behind it a chunk */
#define KERNEL_ADDR		CONFIG_FASTBOOT_BUF_ADDR
#define KERNEL_MAX		SZ_8M
#define CHUNK_ADDR		(KERNEL_ADDR + KERNEL_MAX)

/*
 * Blocks that may turn out bad while an image is written. A worn block or
 * two is normal; more at once is something else failing, which must not
 * mark the whole flash bad.
 */
#define MAX_NEW_BAD		4

static bool update_wanted;

/* --- the boot record --------------------------------------------------- */

static struct mtd_info *ota_get(void)
{
	struct mtd_info *mtd;

	mtd_probe_devices();
	mtd = get_mtd_device_nm(OTA_PART);
	return IS_ERR_OR_NULL(mtd) ? NULL : mtd;
}

/* page @page of the record's block starts with @token, or is blank (NULL) */
static bool rec_is(struct mtd_info *mtd, int page, const char *token)
{
	char buf[OTA_REC_LEN];
	size_t retlen;
	int ret;

	ret = mtd_read(mtd, page * OTA_PAGE, sizeof(buf), &retlen,
		       (u8 *)buf);
	if (ret && ret != -EUCLEAN)
		return false;
	return token ? ota_rec_is(buf, token) : ota_rec_blank(buf);
}

/*
 * The record to "ota:kernel2" (@update) or blank, which starts the system.
 * A bad block there is no error: the SPL starts the system then too.
 */
static int rec_set(bool update)
{
	struct mtd_info *mtd = ota_get();
	struct erase_info ei = { 0 };
	size_t retlen;
	u8 *page = NULL;
	int ret = 0;

	if (!mtd)
		return -ENODEV;
	if (mtd_block_isbad(mtd, 0) > 0 ||
	    (rec_is(mtd, 0, update ? REC_UPDATE : NULL) &&
	     rec_is(mtd, 1, NULL)))
		goto out;

	ei.mtd = mtd;
	ei.len = mtd->erasesize;
	ret = mtd_erase(mtd, &ei);
	if (ret) {
		/* worn out: marked bad it at least does not stop the system */
		ret = mtd_block_markbad(mtd, 0);
		goto out;
	}
	if (update) {
		page = malloc(OTA_PAGE);
		if (!page) {
			ret = -ENOMEM;
			goto out;
		}
		memset(page, 0xff, OTA_PAGE);
		memcpy(page, REC_UPDATE, strlen(REC_UPDATE));
		ret = mtd_write(mtd, 0, OTA_PAGE, &retlen, page);
	}
	/* what the SPL will see, not what was meant */
	if (!ret && !rec_is(mtd, 0, update ? REC_UPDATE : NULL))
		ret = -EIO;
out:
	if (ret)
		printf("update: writing the boot record failed (%d)\n", ret);
	free(page);
	put_mtd_device(mtd);
	return ret;
}

/* at start, before hiby_clear_ota_request(): did the player ask for it? */
void hiby_update_init(void)
{
	struct mtd_info *mtd = ota_get();

	if (!mtd)
		return;
	update_wanted = mtd_block_isbad(mtd, 0) <= 0 &&
			rec_is(mtd, 0, REC_UPDATE) &&
			!rec_is(mtd, 1, REC_FASTBOOT);
	put_mtd_device(mtd);
}

/* "hiby system", "Boot system": an update not installed is given up */
int do_hiby_system(struct cmd_tbl *cmdtp, int flag, int argc,
		   char *const argv[])
{
	static const char *const back[] = { "Back" };

	if (rec_set(false)) {
		hiby_screen_menu("BOOT", "system", "Flash error", back, 1);
		return CMD_RET_FAILURE;
	}
	do_reset(NULL, 0, 0, NULL);
	return CMD_RET_FAILURE;
}

/* --- writing an image --------------------------------------------------- */

/* an image on its way from the card to the flash */
struct writer {
	struct mtd_info *mtd;
	loff_t pos;		/* the next block */
	int new_bad;
	u32 total;
	const char *doing;	/* "Writing system", for the screen */
	int err;		/* of the flash, not of the reading */
};

static void progress(const char *doing, u32 done, u32 total)
{
	char line[24];

	snprintf(line, sizeof(line), "%s %d%%", doing,
		 (int)((u64)done * 100 / total));
	hiby_screen_status(line);
}

/*
 * The next @len bytes, whole erase blocks but for the image's end, which is
 * padded in place to a page. Bad blocks are skipped, as the SPL, Linux and
 * fastboot_mtd_read_skip_bad() skip them; one that fails now is marked bad
 * and its data goes to the next.
 */
static int writer_add(struct writer *w, u8 *data, u32 len)
{
	struct mtd_info *mtd = w->mtd;
	struct erase_info ei = { .mtd = mtd, .len = mtd->erasesize };
	size_t retlen;
	u32 n, whole;
	int ret;

	while (len) {
		schedule();
		if (w->pos >= mtd->size) {
			printf("update: %s: not enough good blocks\n",
			       mtd->name);
			return -ENOSPC;
		}
		if (mtd_block_isbad(mtd, w->pos) > 0) {
			w->pos += mtd->erasesize;
			continue;
		}

		n = min_t(u32, len, mtd->erasesize);
		whole = roundup(n, mtd->writesize);
		memset(data + n, 0xff, whole - n);
		ret = mtd_write(mtd, w->pos, whole, &retlen, data);
		if (ret) {
			printf("update: %s: write failed at 0x%llx (%d)\n",
			       mtd->name, w->pos, ret);
			if (ret != -EIO || ++w->new_bad > MAX_NEW_BAD)
				return ret;
			/* nothing half written left in a block not marked */
			ei.addr = w->pos;
			mtd_erase(mtd, &ei);
			ret = mtd_block_markbad(mtd, w->pos);
			if (ret)
				return ret;
			w->pos += mtd->erasesize;
			continue;
		}
		w->pos += mtd->erasesize;
		data += n;
		len -= n;
	}
	return 0;
}

static int writer_sink(void *ctx, u32 off, u8 *data, u32 len)
{
	struct writer *w = ctx;

	w->err = writer_add(w, data, len);
	progress(w->doing, off + len, w->total);
	return w->err;
}

/* @img read back from @mtd, in @buf: 0 when its MD5 is right */
static int flash_check(struct mtd_info *mtd, const struct upt_image *img,
		       const char *doing, u8 *buf)
{
	MD5Context md5;
	u8 sum[16];
	char hex[33];
	u32 off, n;
	int i, ret;

	MD5Init(&md5);
	for (off = 0; off < img->size; off += n) {
		n = min_t(u32, img->size - off, UPT_CHUNK);
		ret = fastboot_mtd_read_skip_bad(mtd, off, n, buf);
		if (ret)
			return ret;
		MD5Update(&md5, buf, n);
		progress(doing, off + n, img->size);
	}
	MD5Final(sum, &md5);
	for (i = 0; i < 16; i++)
		sprintf(hex + 2 * i, "%02x", sum[i]);
	if (!strcmp(hex, img->md5))
		return 0;
	printf("update: %s: not what was written\n", mtd->name);
	return -EBADMSG;
}

/* --- a package ---------------------------------------------------------- */

static int kernel_sink(void *ctx, u32 off, u8 *data, u32 len)
{
	memcpy((u8 *)ctx + off, data, len);
	return 0;
}

/* the first reading of the root fs: only looked at */
static int rootfs_check_sink(void *ctx, u32 off, u8 *data, u32 len)
{
	const struct upt_image *img = ctx;

	if (!off && (len < 4 || memcmp(data, "hsqs", 4)))
		return -EINVAL;
	progress("Reading system", off + len, img->size);
	return 0;
}

static const char *read_problem(int ret)
{
	if (ret == -EBADMSG)
		return "Checksum error";
	return ret == -EINVAL || ret == -ENOENT ? "Bad .upt file" :
						  "Card read error";
}

/* all of @u read and checked, its kernel left in @kernel: NULL or a problem */
static const char *package_check(struct upt *u, struct mtd_info *kernel_mtd,
				 struct mtd_info *rootfs_mtd, u8 *kernel,
				 u8 *chunk)
{
	char response[FASTBOOT_RESPONSE_LEN] = "";
	u32 size = u->kernel.size;
	int ret;

	if (size > KERNEL_MAX - SZ_4K ||
	    size > fastboot_mtd_good_size(kernel_mtd) ||
	    u->rootfs.size > fastboot_mtd_good_size(rootfs_mtd))
		return "Image too large";

	hiby_screen_status("Reading kernel");
	ret = upt_stream(u, &u->kernel, chunk, kernel_sink, kernel);
	if (ret)
		return read_problem(ret);
	if (fastboot_mtd_check_image(kernel_mtd, kernel, &size, response)) {
		printf("update: kernel: %s\n", response + 4);
		return "Bad kernel";
	}
	ret = upt_stream(u, &u->rootfs, chunk, rootfs_check_sink, &u->rootfs);
	return ret ? read_problem(ret) : NULL;
}

static int erase(const char *part)
{
	char response[FASTBOOT_RESPONSE_LEN] = "";

	fastboot_mtd_erase(part, response);
	if (!strncmp(response, "OKAY", 4))
		return 0;
	printf("update: %s: %s\n", part, response[0] ? response + 4 :
	       "erase failed");
	return -EIO;
}

/* the root fs, then the kernel, each read back: NULL or a problem */
static const char *package_write(struct upt *u, struct mtd_info *kernel_mtd,
				 struct mtd_info *rootfs_mtd, u8 *kernel,
				 u8 *chunk)
{
	struct writer w = {
		.mtd = rootfs_mtd,
		.total = u->rootfs.size,
		.doing = "Writing system",
	};
	int ret;

	hiby_screen_status("Erasing system");
	if (erase("rootfs"))
		return "Erase failed";
	ret = upt_stream(u, &u->rootfs, chunk, writer_sink, &w);
	if (ret)
		return w.err ? "Write failed" : read_problem(ret);
	if (flash_check(rootfs_mtd, &u->rootfs, "Checking system", chunk))
		return "Check failed";

	hiby_screen_status("Writing kernel");
	if (erase("kernel"))
		return "Erase failed";
	w = (struct writer){ .mtd = kernel_mtd };
	if (writer_add(&w, kernel, u->kernel.size))
		return "Write failed";
	if (flash_check(kernel_mtd, &u->kernel, "Checking kernel", chunk))
		return "Check failed";
	return NULL;
}

/* True when it must not start: low, and no charger. Unknown is not low. */
static bool battery_low(void)
{
	int pct = hiby_battery_percent();

	return pct >= 0 && pct < MIN_BATTERY_PCT && !hiby_battery_charging();
}

/*
 * One try at @path. NULL when it is installed, "" when the user said no to
 * @ask, or what went wrong, for the screen (20 characters).
 */
static const char *update_try(const char *path, bool ask)
{
	static const char *const confirm[] = { "Yes, install", "No" };
	const char *name = strrchr(path, '/') + 1, *problem;
	struct mtd_info *kernel_mtd = NULL, *rootfs_mtd = NULL;
	char response[FASTBOOT_RESPONSE_LEN];
	u8 *kernel = map_sysmem(KERNEL_ADDR, KERNEL_MAX);
	u8 *chunk = map_sysmem(CHUNK_ADDR, UPT_CHUNK);
	struct upt u;

	if (battery_low())
		return "Charge it to 20%";

	hiby_screen_quiet(true);
	hiby_screen_message("INSTALL", name, "Reading .upt");
	problem = hiby_upt_open(&u, path);
	if (problem)
		goto out;
	if (fastboot_mtd_get_part_info("kernel", &kernel_mtd, response) ||
	    fastboot_mtd_get_part_info("rootfs", &rootfs_mtd, response)) {
		problem = "No partition";
		goto close;
	}
	problem = package_check(&u, kernel_mtd, rootfs_mtd, kernel, chunk);
	if (problem)
		goto close;

	if (ask) {
		if (hiby_screen_menu("INSTALL", name,
				     u.compat[0] ? "Install it?" :
				     "No model info!",
				     confirm, ARRAY_SIZE(confirm)) != 0) {
			problem = "";
			goto close;
		}
		hiby_screen_message("INSTALL", name, "Erasing system");
	}

	printf("update: installing %s\n", path);
	if (rec_set(true)) {
		problem = "Flash error";
		goto close;
	}
	problem = package_write(&u, kernel_mtd, rootfs_mtd, kernel, chunk);
	/* left as it is after a failure: the next start comes back here */
	if (!problem && rec_set(false))
		problem = "Flash error";
close:
	if (rootfs_mtd)
		put_mtd_device(rootfs_mtd);
	if (kernel_mtd)
		put_mtd_device(kernel_mtd);
	upt_close(&u);
out:
	hiby_upt_done();
	hiby_screen_quiet(false);
	printf("update: %s: %s\n", path, !problem ? "installed" :
	       problem[0] ? problem : "not installed");
	return problem;
}

/* @path, and again when that fails and the user wants to */
static void update_run(const char *path, bool ask)
{
	static const char *const failed[] = { "Try again", "Back" };
	static const char *const done[] = { "Restart now", "Stay here" };
	const char *name = strrchr(path, '/') + 1, *problem;
	int pick;

	for (;;) {
		problem = update_try(path, ask);
		if (!problem)
			break;
		if (!problem[0] ||
		    hiby_screen_menu("INSTALL", name, problem, failed,
				     ARRAY_SIZE(failed)) != 0)
			return;
		/* the card may have been put back in */
		hiby_screen_quiet(true);
		run_command("mmc rescan", 0);
		hiby_screen_quiet(false);
	}

	pick = hiby_screen_countdown("DONE", name, "Restarting", COUNTDOWN_S,
				     done, ARRAY_SIZE(done), 0);
	if (pick != 1)
		do_reset(NULL, 0, 0, NULL);
}

/* "Install .upt from microSD", once one was picked */
void hiby_update_install(const char *path)
{
	update_run(path, true);
}

/* --- the update the player asked for ------------------------------------ */

struct finder {
	const char *name;
	char path[FS_DIRENT_NAME_LEN + 2];
};

/* whatever the case: the player finds it so, and exFAT may keep "R1.UPT" */
static void find_entry(const struct fs_dirent *ent, void *ctx)
{
	struct finder *f = ctx;

	if (!f->path[0] && ent->type == FS_DT_REG &&
	    !strcasecmp(ent->name, f->name))
		snprintf(f->path, sizeof(f->path), "/%s", ent->name);
}

/* @f->path set, or the problem */
static const char *find_package(struct finder *f)
{
	f->path[0] = '\0';
	if (run_command("mmc rescan", 0) ||
	    fs_set_blk_dev("mmc", "0:auto", FS_TYPE_ANY))
		return "No microSD card";
	fs_list_keep("/", find_entry, f);
	fs_close();
	return f->path[0] ? NULL : "No update on card";
}

/* before the first menu; does nothing when no update was asked for */
void hiby_update_start(void)
{
	static const char *const wait[] = { "Install now", "Cancel" };
	static const char *const missing[] = { "Try again", "Cancel" };
	static struct finder f;
	const char *problem;
	int pick;

	if (!update_wanted)
		return;
	update_wanted = false;
	f.name = of_machine_is_compatible("hiby,r3proii") ? "r3proii.upt" :
							     "r1.upt";
	if (hiby_screen_key_held()) {
		printf("update: a key is held, %s not installed\n", f.name);
		return;
	}

	/* Power alone stops it: the bar is on "Cancel" */
	pick = hiby_screen_countdown("UPDATE", f.name, "Starting",
				     COUNTDOWN_S, wait, ARRAY_SIZE(wait), 1);
	if (pick == 1 || pick == -ENODEV)
		return;

	for (;;) {
		hiby_screen_quiet(true);
		hiby_screen_message("UPDATE", f.name, "Reading card...");
		problem = find_package(&f);
		hiby_screen_quiet(false);
		if (!problem)
			break;
		if (hiby_screen_menu("UPDATE", f.name, problem, missing,
				     ARRAY_SIZE(missing)) != 0)
			return;
	}
	update_run(f.path, false);
}
