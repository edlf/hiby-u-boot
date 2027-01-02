// SPDX-License-Identifier: GPL-2.0+
/*
 * Host test of the updates U-Boot installs (CONFIG_HIBY_NO_RECOVERY)
 *
 * Runs update.c, upt.c, drivers/fastboot/fb_mtd.c and lib/md5.c as they are
 * against a NAND of memory (erase before write, bad blocks, blocks that
 * fail, the power cut at any operation) and a .upt on the host's disk.
 * update_test.sh builds it, makes the packages and runs every case.
 *
 *   update_test PACKAGE KERNEL ROOTFS CASE
 *
 * KERNEL and ROOTFS are what is in the package, for comparison.
 */

#include <setjmp.h>
#include <stdarg.h>
#include <fastboot.h>
#include <fb_mtd.h>
#include "../hiby.h"
#include "../upt.h"

#define CHECK(c, ...) do { if (!(c)) { \
	printf("FAILED, line %d: ", __LINE__); printf(__VA_ARGS__); \
	printf("\n"); exit(1); } } while (0)

/* --- NAND ---------------------------------------------------------------- */

#define ES	0x20000
#define WS	2048

/* wear[]: what fails there; W_FLIP writes a wrong bit and says nothing */
enum { W_WRITE = 1, W_ERASE = 2, W_FLIP = 4 };

static struct mtd_info parts[3];
static long ops, cut_at = -1;		/* flash operations; power cut */
static jmp_buf power;
static int all_writes_fail;

static void part_init(struct mtd_info *m, const char *name, u32 blocks)
{
	m->name = name;
	m->size = (u64)blocks * ES;
	m->erasesize = ES;
	m->writesize = WS;
	m->flags = MTD_WRITEABLE;
	m->data = malloc(m->size);
	memset(m->data, 0xa5, m->size);		/* the old contents */
	m->bad = calloc(blocks, 1);
	m->wear = calloc(blocks, 1);
}

/* one flash operation; the one the power is cut in is done half */
static bool op(void)
{
	return ops++ == cut_at;
}

void mtd_probe_devices(void) { }
void put_mtd_device(struct mtd_info *m) { }

struct mtd_info *get_mtd_device_nm(const char *name)
{
	int i;

	for (i = 0; i < 3; i++)
		if (parts[i].name && !strcmp(parts[i].name, name))
			return &parts[i];
	return ERR_PTR(-ENODEV);
}

int mtd_read(struct mtd_info *m, loff_t from, size_t len, size_t *retlen,
	     u8 *buf)
{
	CHECK(from >= 0 && from + len <= m->size, "read outside %s", m->name);
	memcpy(buf, m->data + from, len);
	*retlen = len;
	return 0;
}

int mtd_write(struct mtd_info *m, loff_t to, size_t len, size_t *retlen,
	      const u8 *buf)
{
	u32 b = to / ES;
	size_t i;

	CHECK(to >= 0 && len && to + len <= m->size, "write outside");
	CHECK(to % WS == 0 && len % WS == 0, "write not in pages");
	CHECK(to / ES == (to + len - 1) / ES, "write over two blocks");
	CHECK(!m->bad[b], "write to a bad block");
	for (i = 0; i < len; i++)
		CHECK(m->data[to + i] == 0xff, "%s: write to 0x%llx, not erased",
		      m->name, to + i);
	if (op()) {
		memcpy(m->data + to, buf, len / 2);
		longjmp(power, 1);
	}
	if (all_writes_fail || m->wear[b] & W_WRITE) {
		memcpy(m->data + to, buf, len / 2);
		return -EIO;
	}
	memcpy(m->data + to, buf, len);
	if (m->wear[b] & W_FLIP)
		m->data[to + 7] ^= 1;
	*retlen = len;
	return 0;
}

int mtd_erase(struct mtd_info *m, struct erase_info *ei)
{
	u32 b = ei->addr / ES;

	CHECK(ei->len == ES && ei->addr % ES == 0 && ei->addr < m->size, "erase");
	CHECK(!m->bad[b], "erase of a bad block");
	if (op()) {
		memset(m->data + ei->addr, 0xff, ES / 2);
		longjmp(power, 1);
	}
	if (m->wear[b] & W_ERASE)
		return -EIO;
	memset(m->data + ei->addr, 0xff, ES);
	return 0;
}

int mtd_block_isbad(struct mtd_info *m, loff_t off) { return m->bad[off / ES]; }

int mtd_block_markbad(struct mtd_info *m, loff_t off)
{
	m->bad[off / ES] = 1;
	return 0;
}

/* --- the rest of U-Boot --------------------------------------------------- */

static FILE *upt;
static const char *entry = "R1.UPT";	/* the card's only file */
static int no_card, battery = 80, charging, key_held, read_fails_at = -1;
static int reads, resets, menus, countdowns;
static int countdown_pick, menu_pick;
static char shown[64], opened[300];	/* the last menu's status; the file */

void fastboot_fail(const char *reason, char *r) { sprintf(r, "FAIL%s", reason ?: ""); }
void fastboot_okay(const char *reason, char *r) { sprintf(r, "OKAY%s", reason ?: ""); }
void fastboot_response(const char *tag, char *r, const char *fmt, ...) { }

/* as fastboot.c's: a kernel must be a uImage */
int fastboot_mtd_check_image(struct mtd_info *m, void *buf, u32 *size, char *r)
{
	if (strcmp(m->name, "kernel") || !memcmp(buf, "\x27\x05\x19\x56", 4))
		return 0;
	fastboot_fail("not a uImage", r);
	return -EINVAL;
}

/* only what update.c says it uses, so that going past it is seen */
void *map_sysmem(ulong addr, ulong len)
{
	static u8 *kernel, *chunk;

	if (!kernel) {
		kernel = malloc(SZ_8M);
		chunk = malloc(UPT_CHUNK);
	}
	if (addr == CONFIG_FASTBOOT_BUF_ADDR && len == SZ_8M)
		return kernel;
	CHECK(addr == CONFIG_FASTBOOT_BUF_ADDR + SZ_8M && len == UPT_CHUNK,
	      "memory not asked for before");
	return chunk;
}

int run_command(const char *cmd, int flag)
{
	CHECK(!strcmp(cmd, "mmc rescan"), "command %s", cmd);
	return no_card;
}

int do_reset(struct cmd_tbl *t, int f, int c, char *const v[])
{
	resets++;
	return 0;
}

bool of_machine_is_compatible(const char *c) { return false; }
int fs_set_blk_dev(const char *i, const char *p, int t) { return no_card; }
void fs_close(void) { }

int fs_list_keep(const char *dir,
		 void (*fn)(const struct fs_dirent *, void *), void *ctx)
{
	struct fs_dirent e = { .type = FS_DT_REG };

	strcpy(e.name, "xr1.upt");
	fn(&e, ctx);
	strcpy(e.name, entry);
	fn(&e, ctx);
	return 0;
}

int hiby_battery_percent(void) { return battery; }
bool hiby_battery_charging(void) { return charging; }
bool hiby_screen_key_held(void) { return key_held; }
void hiby_screen_quiet(bool on) { }

static void fits(const char *s, int max)
{
	CHECK(strlen(s) <= max, "\"%s\" does not fit the screen", s);
}

void hiby_screen_message(const char *title, const char *sub, const char *st)
{
	fits(title, 10);
	fits(st, 20);
}

void hiby_screen_status(const char *st) { fits(st, 20); }

int hiby_screen_menu(const char *title, const char *sub, const char *st,
		     const char *const *items, int n)
{
	hiby_screen_message(title, sub, st);
	menus++;
	snprintf(shown, sizeof(shown), "%s", st);
	return menu_pick;
}

int hiby_screen_countdown(const char *title, const char *sub, const char *what,
			  int secs, const char *const *items, int n, int sel)
{
	char line[40];

	snprintf(line, sizeof(line), "%s in %d s", what, secs);
	hiby_screen_message(title, sub, line);
	countdowns++;
	return countdown_pick;
}

static int upt_read(void *ctx, u64 off, u32 len, void *buf)
{
	if (reads++ == read_fails_at)
		return -EIO;
	if (fseek(upt, off, SEEK_SET) || fread(buf, 1, len, upt) != len)
		return -EIO;
	return 0;
}

const char *hiby_upt_open(struct upt *u, const char *path)
{
	snprintf(opened, sizeof(opened), "%s", path);
	return upt_open(u, upt_read, NULL) ? "Bad .upt file" : NULL;
}

void hiby_upt_done(void) { }

/* --- what the player and the SPL do --------------------------------------- */

#define ROOTFS	(&parts[0])
#define KERNEL	(&parts[1])
#define OTA	(&parts[2])

static u8 *want_kernel, *want_rootfs;
static u32 kernel_size, rootfs_size;

static u8 *slurp(const char *path, u32 *size)
{
	FILE *f = fopen(path, "rb");
	u8 *p;

	CHECK(f, "%s", path);
	fseek(f, 0, SEEK_END);
	*size = ftell(f);
	rewind(f);
	p = malloc(*size);
	CHECK(fread(p, 1, *size, f) == *size, "%s", path);
	fclose(f);
	return p;
}

/* bootmode.sh Recovery, and the boot logo's marker in the next block */
static void player_asks(void)
{
	memset(OTA->data, 0xff, OTA->size);
	memset(OTA->data, ' ', 256);
	memcpy(OTA->data, "ota:kernel2", 11);
	strcpy((char *)OTA->data + ES, "theme:2,a1,c0,l1,s0");
}

static bool rec_update(void)
{
	return !OTA->bad[0] && !memcmp(OTA->data, "ota:kernel2", 11);
}

/* as the SPL and Linux read it: bad blocks skipped */
static bool holds(struct mtd_info *m, const u8 *want, u32 size)
{
	u32 b, n;

	for (b = 0; size; b++) {
		if (b >= m->size / ES)
			return false;
		if (m->bad[b])
			continue;
		n = min(size, ES);
		if (memcmp(m->data + b * ES, want, n))
			return false;
		want += n;
		size -= n;
	}
	return true;
}

static bool is_new(void)
{
	return holds(ROOTFS, want_rootfs, rootfs_size) &&
	       holds(KERNEL, want_kernel, kernel_size);
}

static bool is_old(void)
{
	u64 i;

	for (i = 0; i < ROOTFS->size; i++)
		if (ROOTFS->data[i] != 0xa5)
			return false;
	for (i = 0; i < KERNEL->size; i++)
		if (KERNEL->data[i] != 0xa5)
			return false;
	return true;
}

static void setup(u32 spare)
{
	int i;

	for (i = 0; i < 3; i++) {
		free(parts[i].data);
		free(parts[i].bad);
		free(parts[i].wear);
	}
	part_init(ROOTFS, "rootfs", (rootfs_size + ES - 1) / ES + spare);
	part_init(KERNEL, "kernel", (kernel_size + ES - 1) / ES + spare);
	part_init(OTA, "ota", 4);
	player_asks();
	countdown_pick = -ETIMEDOUT;
	menu_pick = 1;		/* "Back", "No", "Cancel" */
	resets = menus = countdowns = reads = 0;
	ops = 0;
	cut_at = -1;
	read_fails_at = -1;
	shown[0] = opened[0] = '\0';
}

static void start(void)
{
	hiby_update_init();
	hiby_update_start();
}

static void installed(const char *what)
{
	CHECK(is_new(), "%s: not installed (%s)", what, shown);
	CHECK(!rec_update(), "%s: the record still asks for it", what);
	CHECK(!strcmp((char *)OTA->data + ES, "theme:2,a1,c0,l1,s0"),
	      "%s: the boot logo's marker is gone", what);
	CHECK(resets == 1, "%s: %d restarts", what, resets);
}

/* refused, with @status on the screen and nothing written */
static void refused(const char *what, const char *status)
{
	CHECK(!strcmp(shown, status), "%s: \"%s\" shown", what, shown);
	CHECK(is_old(), "%s: something was written", what);
	CHECK(rec_update(), "%s: the record was cleared", what);
	CHECK(!resets, "%s: restarted", what);
}

/* --- the cases ------------------------------------------------------------- */

static void case_install(void)
{
	setup(4);
	start();
	installed("install");
	CHECK(!strcmp(opened, "/R1.UPT"), "opened %s", opened);
	start();
	CHECK(countdowns == 2, "installed again after it was done");
	printf("%u MiB root fs in %u KiB of buffers\n", rootfs_size >> 20,
	       (SZ_8M + UPT_CHUNK) >> 10);
}

static void case_choices(void)
{
	setup(4); countdown_pick = 1; start(); refused("cancelled", "");
	/* "Boot system" then gives it up */
	do_hiby_system(NULL, 0, 0, NULL);
	CHECK(!rec_update() && resets == 1 && is_old(), "Boot system");
	CHECK(!strncmp((char *)OTA->data + ES, "theme", 5), "marker");

	setup(4); countdown_pick = -ENODEV; start(); refused("no screen", "");
	setup(4); key_held = 1; start(); key_held = 0;
	refused("key held", ""); CHECK(!countdowns, "key held");

	setup(4); memset(OTA->data, 0xff, ES); start();
	CHECK(!countdowns && is_old(), "blank record");
	setup(4); memcpy(OTA->data + WS, "ota:fastboot", 12); start();
	CHECK(!countdowns && is_old(), "fastboot asked for");
	setup(4); OTA->bad[0] = 1; start();
	CHECK(!countdowns && is_old(), "bad ota block");

	setup(4); battery = 19; start(); refused("battery", "Charge it to 20%");
	setup(4); charging = 1; start(); installed("charging");
	setup(4); charging = 0; battery = -1; start(); installed("no gauge");
	battery = 80;

	setup(4); no_card = 1; start(); no_card = 0;
	refused("no card", "No microSD card");
	setup(4); entry = "r1-dev.upt"; start(); entry = "R1.UPT";
	refused("no package", "No update on card");

	/* from the menu, without the player's record */
	setup(4); memset(OTA->data, 0xff, ES); menu_pick = 0;
	hiby_update_install("/r1-dev.upt"); installed("by hand");
	setup(4); memset(OTA->data, 0xff, ES); menu_pick = 1;
	hiby_update_install("/r1-dev.upt");
	CHECK(is_old() && !rec_update() && !resets, "\"No\" by hand");

	/* stay here */
	setup(4); memset(OTA->data, 0xff, ES); menu_pick = 0; countdown_pick = 1;
	hiby_update_install("/r1.upt");
	CHECK(is_new() && !resets && !rec_update(), "stay here");
}

static void case_flash(void)
{
	int i;

	setup(6);
	ROOTFS->bad[0] = ROOTFS->bad[3] = KERNEL->bad[1] = 1;
	start(); installed("bad blocks");

	setup(6);
	ROOTFS->wear[2] = ROOTFS->wear[7] = W_WRITE;
	KERNEL->wear[0] = W_WRITE;
	start(); installed("blocks that fail to write");
	CHECK(ROOTFS->bad[2] && ROOTFS->bad[7] && KERNEL->bad[0], "not marked");

	setup(6);
	ROOTFS->wear[1] = W_ERASE;
	start(); installed("a block that fails to erase");
	CHECK(ROOTFS->bad[1], "not marked");

	setup(6);
	OTA->wear[0] = W_ERASE;
	start(); installed("a worn boot record");

	setup(2);
	ROOTFS->bad[0] = ROOTFS->bad[1] = ROOTFS->bad[2] = 1;
	start(); refused("too few good blocks", "Image too large");

	for (i = 0; i < 2; i++) {
		setup(6);
		parts[i].wear[1] = W_FLIP;
		start();
		CHECK(!strcmp(shown, "Check failed") && !resets && rec_update(),
		      "written wrong: %s", shown);
		parts[i].wear[1] = 0;
		start(); installed("written right");
	}

	/* the controller, not the blocks: they must not all be marked bad */
	setup(20);
	all_writes_fail = 1; start(); all_writes_fail = 0;
	CHECK(!strcmp(shown, "Write failed") && !resets, "%s", shown);
	CHECK(rec_update(), "the record was cleared after a failure");
	for (i = 0; ROOTFS->bad[i]; i++)
		;
	CHECK(i <= 4, "%d blocks marked bad", i);
	start(); installed("again, once it works");
}

/* the card failing at any read: never taken as installed */
static void case_card(void)
{
	int n, total;

	setup(4); start(); installed("first");
	total = reads;
	for (n = 0; n < total; n++) {
		setup(4);
		read_fails_at = n;
		start();
		CHECK(!resets && rec_update(), "read %d: taken as installed", n);
		start();
		installed("the card back in");
	}
	printf("%d reads failed in turn\n", total);
}

/* asked for by the player, or from the menu with no record there */
static void begin(bool by_hand)
{
	if (!by_hand) {
		start();
		return;
	}
	menu_pick = 0;
	hiby_update_install("/r1.upt");
}

static void setup_for(bool by_hand)
{
	setup(4);
	if (by_hand)
		memset(OTA->data, 0xff, ES);
}

/* the power cut in every 4th operation from @part on */
static void case_power(int part)
{
	volatile long n, total, done = 0;
	volatile int by_hand;

	for (by_hand = 0; by_hand < 2; by_hand++) {
		setup_for(by_hand); begin(by_hand); installed("first");
		total = ops;
		for (n = part; n < total; n += 4) {
			setup_for(by_hand);
			cut_at = n;
			if (!setjmp(power)) {
				begin(by_hand);
				CHECK(0, "operation %ld never came", n);
			}
			cut_at = -1;
			/* a start of the system must find a whole one */
			CHECK(rec_update() || is_new() || is_old(),
			      "cut at %ld%s: half a system would start", n,
			      by_hand ? " by hand" : "");
			resets = 0;
			if (rec_update()) {
				start();
				installed("after the cut");
			}
			done++;
		}
	}
	printf("power cut %ld times\n", done);
}

/* a package with something wrong in it: ROOTFS is the status it must give */
static void case_bad(const char *status)
{
	kernel_size = 0x80000;
	rootfs_size = 0x800000;
	setup(4); start(); refused("bad package", status);
}

int main(int argc, char **argv)
{
	const char *c = argv[4];

	CHECK(argc == 5, "usage");
	upt = fopen(argv[1], "rb");
	CHECK(upt, "%s", argv[1]);
	if (!strcmp(c, "bad")) {
		case_bad(argv[3]);
	} else {
		want_kernel = slurp(argv[2], &kernel_size);
		want_rootfs = slurp(argv[3], &rootfs_size);
		if (!strcmp(c, "install"))
			case_install();
		else if (!strcmp(c, "choices"))
			case_choices();
		else if (!strcmp(c, "flash"))
			case_flash();
		else if (!strcmp(c, "card"))
			case_card();
		else if (!strncmp(c, "power", 5))
			case_power(atoi(c + 5));
		else
			CHECK(0, "case %s", c);
	}
	return 0;
}
