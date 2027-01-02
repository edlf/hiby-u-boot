// SPDX-License-Identifier: GPL-2.0+
/*
 * Host test of the HiBy SPL boot policy (board/hiby/x1600/spl.c)
 *
 * Builds spl.c on the host against mocks of the SoC SPL calls (partition
 * table, NAND pages of the "ota" block, the key ADC, the CPM scratchpad,
 * uImage loading) and checks what each combination boots, the command
 * lines, and the "ota" record checks against the vendor SPL's own copy
 * of them when given (-DOLD_OTA_SRC=...).
 *
 *   cd board/hiby/x1600/test
 *   sed -n '/ota-record-check begin/,/ota-record-check end/p' \
 *       <vendor U-Boot>/common/spl/spl_sfc_nand_v2.c > /tmp/old_ota.c
 *   cc -Wall -Iinclude -I../../../../arch/mips/mach-jz47xx/include \
 *       -DOLD_OTA_SRC='"/tmp/old_ota.c"' spl_boot_test.c -o spl_boot_test
 *   ./spl_boot_test
 */

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONFIG_TEXT_BASE			0x80100000
#define CONFIG_HIBY_SPL_KEY_RECOVERY_MIN_MV	1600
#define CONFIG_HIBY_SPL_KEY_RECOVERY_MAX_MV	1800
#define CONFIG_HIBY_SPL_KEY_FASTBOOT_MIN_MV	0
#define CONFIG_HIBY_SPL_KEY_FASTBOOT_MAX_MV	100
#define CONFIG_HIBY_SPL_KEY_NORMAL_MIN_MV	900
#define CONFIG_HIBY_SPL_KEY_NORMAL_MAX_MV	1100

#include <mach/x1600_spl.h>

/* the board file under test; its x1600_spl_board_boot() returns by longjmp */
#undef __noreturn
#define __noreturn
#include "../spl.c"

/* --- mocks --------------------------------------------------------------- */

#define OTA_OFF		0x04f80000
#define KERNEL_OFF	0x00080000
#define KERNEL2_OFF	0x00580000
#define EP		0x80f00000

enum { NONE, UBOOT, LINUX };

static struct {
	/* inputs */
	int no_table, no_ota, no_kernel2;
	char page0[OTA_REC_LEN], page1[OTA_REC_LEN];
	int page0_ret, page1_ret;	/* read_page result: 0, 1 bad, -1 ecc */
	int page0_ecc_times;		/* -1 that many times, then page0_ret */
	int mv;
	u32 scrpad;
	int bad_uimage;
	/* outputs */
	int booted;
	u32 kernel_off;
	const char *cmdline;
	int erased, adc_reads;
	const struct x1600_spl_part *uboot;
} m;

static jmp_buf out;

int x1600_spl_part_table_read(void *buf)
{
	return m.no_table ? -2 : 0;
}

int x1600_spl_part_get(const void *table, const char *name,
		       struct x1600_spl_part *part)
{
	static const struct { const char *n; u32 off, size; } t[] = {
		{ "uboot", 0, 0x80000 },
		{ "kernel", KERNEL_OFF, 0x500000 },
		{ "rootfs", 0x580000, 0x2d00000 },
		{ "kernel2", KERNEL2_OFF, 0x500000 },
		{ "rootfs2", 0x3280000, 0x1800000 },
		{ "ota", OTA_OFF, 0x80000 },
	};
	int i;

	for (i = 0; i < 6; i++) {
		if (strcmp(t[i].n, name))
			continue;
		if ((m.no_ota && !strcmp(name, "ota")) ||
		    (m.no_kernel2 && !strcmp(name, "kernel2")))
			return -2;
		part->offset = t[i].off;
		part->size = t[i].size;
		return 0;
	}
	return -2;
}

int x1600_spl_sfc_nand_read_page(u32 offs, void *dst, u32 len)
{
	if (offs == OTA_OFF) {
		memcpy(dst, m.page0, len);
		if (m.page0_ecc_times) {
			m.page0_ecc_times--;
			return -1;
		}
		return m.page0_ret;
	}
	if (offs == OTA_OFF + 2048) {
		memcpy(dst, m.page1, len);
		return m.page1_ret;
	}
	abort();
}

void x1600_spl_sfc_nand_erase_block(u32 offs)
{
	if (offs != OTA_OFF)
		abort();
	m.erased++;
}

int x1600_spl_adc_read_mv(unsigned int ch, unsigned int sample_ms)
{
	if (ch != 0 || sample_ms != 20)
		abort();
	m.adc_reads++;
	return m.mv;
}

u32 x1600_spl_scratchpad_get(void) { return m.scrpad; }
void x1600_spl_scratchpad_set(u32 val) { m.scrpad = val; }
unsigned int x1600_spl_ddr_size_mb(void) { return 64; }
void x1600_spl_puts(const char *s) { if (getenv("V")) fputs(s, stdout); }
void x1600_spl_puthex(u32 v) { if (getenv("V")) printf("0x%08x", v); }

ulong x1600_spl_load_uimage(const struct x1600_spl_part *part)
{
	m.kernel_off = part->offset;
	return m.bad_uimage ? 0 : EP;
}

void x1600_spl_start_uboot(const struct x1600_spl_part *uboot)
{
	m.booted = UBOOT;
	m.uboot = uboot;
	longjmp(out, 1);
}

void x1600_spl_start_linux(ulong entry, const char *c)
{
	if (entry != EP)
		abort();
	m.booted = LINUX;
	m.cmdline = c;
	longjmp(out, 1);
}

/* --- records ------------------------------------------------------------- */

static void rec(char *p, const char *s, int pad)
{
	memset(p, pad, OTA_REC_LEN);
	if (s)
		memcpy(p, s, strlen(s));
}

static const char cmd_kernel[] =
	"console=ttyS2,3000000n8 quiet mem=64M@0x0  init=/linuxrc "
	"flashtype=nand  root=/dev/mtdblock_bbt_ro2 rootfstype=squashfs ro";
static const char cmd_kernel2[] =
	"console=ttyS2,3000000n8 quiet mem=64M@0x0  init=/linuxrc "
	"flashtype=nand  root=/dev/mtdblock_bbt_ro4 rootfstype=squashfs ro";

/* the vendor SPL's strings (strings(1) of its u-boot-spl.bin) */
static const char vendor_args[] =
	"console=ttyS2,3000000n8 quiet [mem-start-------------------------"
	"-----------------------------------mem-end]  init=/linuxrc "
	"flashtype=nand  root=/dev/mtdblock_bbt_ro2 rootfstype=squashfs ro";
static const char vendor_args2[] =
	"console=ttyS2,3000000n8 quiet [mem-start-------------------------"
	"-----------------------------------mem-end]  init=/linuxrc "
	"flashtype=nand  root=/dev/mtdblock_bbt_ro4 rootfstype=squashfs ro";

static int fails;

#define CHECK(c, ...) do { if (!(c)) { fails++; \
	printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

static void reset(void)
{
	memset(&m, 0, sizeof(m));
	rec(m.page0, NULL, 0xff);
	rec(m.page1, NULL, 0xff);
	m.mv = 3300;		/* no key */
	key_mv = -2;
}

static int run(void)
{
	if (!setjmp(out))
		x1600_spl_board_boot();
	return m.booted;
}

static const char *what(void)
{
	static char buf[64];

	if (m.booted == UBOOT)
		return "U-Boot";
	snprintf(buf, sizeof(buf), "%s",
		 m.kernel_off == KERNEL_OFF ? "kernel" : "kernel2");
	return buf;
}

/* one row of the decision table */
static void row(const char *desc, const char *expect, int erased, u32 scr_after)
{
	run();
	CHECK(!strcmp(what(), expect), "%s: booted %s, expected %s",
	      desc, what(), expect);
	CHECK(m.erased == erased, "%s: erased %d, expected %d",
	      desc, m.erased, erased);
	CHECK(m.scrpad == scr_after, "%s: scratchpad 0x%x, expected 0x%x",
	      desc, m.scrpad, scr_after);
	CHECK(m.adc_reads <= 1, "%s: ADC sampled %d times", desc, m.adc_reads);
	if (m.booted == LINUX)
		CHECK(!strcmp(m.cmdline, m.kernel_off == KERNEL_OFF ?
			      cmd_kernel : cmd_kernel2),
		      "%s: cmdline \"%s\"", desc, m.cmdline);
	if (m.booted == UBOOT && !m.no_table)
		CHECK(m.uboot && m.uboot->size == 0x80000,
		      "%s: U-Boot without the uboot partition", desc);
	printf("  %-58s -> %s%s\n", desc, what(), m.erased ? " (ota erased)" : "");
}

static void decision_table(void)
{
	printf("decision table:\n");

	reset(); row("ota blank, no key", "kernel", 0, 0);
	reset(); rec(m.page0, "ota:kernel", 0); row("ota:kernel", "kernel", 0, 0);
	reset(); rec(m.page0, "ota:kernel2", ' ');
	row("ota:kernel2 (space padded)", "kernel2", 0, 0);
	reset(); rec(m.page0, "ota:kernel2", '\n');
	row("ota:kernel2 (newline padded)", "kernel2", 0, 0);
	reset(); rec(m.page0, "ota:kernel3", 0);
	row("ota:kernel3 (unknown)", "kernel", 1, 0);
	reset(); rec(m.page0, "garbage", 0); row("garbage in page 0", "kernel", 1, 0);
	reset(); rec(m.page0, "ota:kernel2", 0); m.page0_ret = -1; m.page0_ecc_times = 0;
	row("page 0 ECC error (persistent)", "kernel", 1, 0);
	reset(); rec(m.page0, "ota:kernel2", 0); m.page0_ecc_times = 5;
	row("page 0 ECC error 5x, then ota:kernel2", "kernel2", 0, 0);
	reset(); rec(m.page0, "ota:kernel2", 0); m.page0_ecc_times = 6;
	row("page 0 ECC error 6x", "kernel", 1, 0);
	reset(); rec(m.page0, "ota:kernel2", 0); m.page0_ret = 1;
	row("ota block marked bad", "kernel", 0, 0);
	reset(); rec(m.page1, "ota:fastboot", 0xff); row("page 1 ota:fastboot", "U-Boot", 0, 0);
	reset(); rec(m.page0, "ota:kernel2", 0); rec(m.page1, "ota:fastboot", 0);
	row("ota:kernel2 + ota:fastboot", "U-Boot", 0, 0);
	reset(); rec(m.page1, "junk", 0); row("page 1 junk", "kernel", 1, 0);
	reset(); rec(m.page1, "ota:fastboot", 0); m.page1_ret = -1;
	row("page 1 ECC error", "kernel", 1, 0);
	reset(); rec(m.page0, "junk", 0); rec(m.page1, "ota:fastboot", 0);
	row("page 0 junk + ota:fastboot", "kernel", 1, 0);
	reset(); m.no_ota = 1; row("no ota partition", "kernel", 0, 0);

	reset(); m.mv = 1650; row("Volume up (1650 mV)", "kernel2", 0, 0);
	reset(); m.mv = 1000; rec(m.page0, "ota:kernel2", 0);
	row("Volume down + ota:kernel2", "kernel", 0, 0);
	reset(); m.mv = 1000; rec(m.page1, "ota:fastboot", 0);
	row("Volume down + ota:fastboot", "kernel", 0, 0);
	reset(); m.mv = 0; row("Play/Pause (0 mV)", "U-Boot", 0, 0);
	reset(); m.mv = 101; row("101 mV (no window)", "kernel", 0, 0);
	reset(); m.mv = 1599; row("1599 mV (no window)", "kernel", 0, 0);
	reset(); m.mv = -1; row("ADC error", "kernel", 0, 0);

	reset(); m.scrpad = 0x0666; row("scratchpad 0x0666 (reboot bootloader)",
					 "U-Boot", 0, 0);
	reset(); m.scrpad = 0xabcd0666; row("scratchpad 0xabcd0666", "U-Boot", 0,
					     0xabcd0000);
	reset(); m.scrpad = 0x0666; m.mv = 1000;
	row("scratchpad 0x0666 + Volume down", "kernel", 0, 0);
	reset(); m.scrpad = 0x1a1a; row("scratchpad 0x1a1a (reboot recovery)",
					 "kernel2", 0, 0);
	reset(); m.scrpad = 0x12341a1a; row("scratchpad 0x12341a1a", "kernel2", 0,
					     0x12340000);
	reset(); m.scrpad = 0x1a1a; m.mv = 1000;
	row("scratchpad 0x1a1a + Volume down (cleared)", "kernel", 0, 0);
	reset(); m.scrpad = 0x1a1a; m.mv = 0;
	row("scratchpad 0x1a1a + Play/Pause (kept)", "U-Boot", 0, 0x1a1a);
	reset(); m.scrpad = 0x06660000; row("0x0666 in the high half only",
					     "kernel", 0, 0x06660000);

	reset(); m.no_table = 1; row("no partition table", "U-Boot", 0, 0);
	reset(); m.no_kernel2 = 1; m.mv = 1650; row("kernel2 missing, Volume up",
						    "U-Boot", 0, 0);
	reset(); m.no_kernel2 = 1; rec(m.page0, "ota:kernel2", ' ');
	row("kernel2 missing, ota:kernel2 (record kept)", "U-Boot", 0, 0);
	reset(); m.no_kernel2 = 1; m.scrpad = 0x1a1a;
	row("kernel2 missing, reboot recovery", "U-Boot", 0, 0);
	reset(); m.no_kernel2 = 1; row("kernel2 missing, no key", "kernel", 0, 0);
	reset(); m.bad_uimage = 1; row("kernel not a valid uImage", "U-Boot", 0, 0);
}

/* --- the record checks, against the vendor's copy ------------------------ */

#ifdef OLD_OTA_SRC
#define ota_pad old_ota_pad
#define ota_rec_blank old_ota_rec_blank
#define ota_rec_is old_ota_rec_is
#include OLD_OTA_SRC
#undef ota_pad
#undef ota_rec_blank
#undef ota_rec_is
#endif

static void record_checks(void)
{
	static const char *const tokens[] = {
		"ota:kernel", "ota:kernel2", "ota:fastboot", "",
	};
	static const char *const heads[] = {
		"", "ota:kernel", "ota:kernel2", "ota:kernel22", "ota:kerne",
		"ota:fastboot", "ota:fastboot1", "OTA:kernel", " ota:kernel",
		"ota:kernel\nx", "ota:kernel2 \n\n", "ota:kernel\t",
	};
	static const int pads[] = { 0x00, 0xff, ' ', '\n', 'x', '\t', 0x80 };
	char r[OTA_REC_LEN];
	unsigned int seed = 1;
	int n = 0, h, p, t, i;

	for (h = 0; h < 12; h++) {
		for (p = 0; p < 7; p++) {
			rec(r, heads[h], pads[p]);
			for (t = 0; t < 4; t++, n++) {
#ifdef OLD_OTA_SRC
				CHECK(ota_rec_is(r, tokens[t]) ==
				      old_ota_rec_is(r, tokens[t]),
				      "is(\"%s\" pad %#x, \"%s\")", heads[h],
				      pads[p], tokens[t]);
#endif
			}
			CHECK(ota_rec_blank(r) == (!*heads[h] && pads[p] == 0xff),
			      "blank(\"%s\" pad %#x)", heads[h], pads[p]);
#ifdef OLD_OTA_SRC
			CHECK(ota_rec_blank(r) == old_ota_rec_blank(r), "blank");
#endif
		}
	}

	/* random records with a token at the front and noise after it */
	for (i = 0; i < 20000; i++, n++) {
		const char *tok = tokens[i % 3];
		int j;

		rec(r, tok, pads[i % 4]);
		for (j = 0; j < (i % 5); j++) {
			seed = seed * 1103515245 + 12345;
			r[strlen(tok) + (seed >> 16) % (OTA_REC_LEN - strlen(tok))] =
				(seed >> 8) & 0xff;
		}
#ifdef OLD_OTA_SRC
		CHECK(ota_rec_is(r, tok) == old_ota_rec_is(r, tok), "random %d", i);
		CHECK(ota_rec_blank(r) == old_ota_rec_blank(r), "random blank %d", i);
#endif
	}

	CHECK(ota_rec_is((rec(r, "ota:kernel2", 0), r), "ota:kernel2"), "k2");
	CHECK(!ota_rec_is(r, "ota:kernel"), "k2 is not kernel");
	CHECK(ota_rec_is((rec(r, "ota:kernel", ' '), r), "ota:kernel"), "k");

	printf("record checks: %d cases%s\n", n,
#ifdef OLD_OTA_SRC
	       ", same results as the vendor SPL's"
#else
	       " (no vendor copy given)"
#endif
	       );
}

int main(void)
{
	CHECK(!strcmp(BOOTARGS, vendor_args), "BOOTARGS differs from the vendor's");
	CHECK(!strcmp(BOOTARGS2, vendor_args2), "BOOTARGS2 differs from the vendor's");

	decision_table();
	record_checks();

	printf("kernel:  %s\nkernel2: %s\n", cmd_kernel, cmd_kernel2);
	printf("%s\n", fails ? "FAILED" : "all passed");
	return !!fails;
}
