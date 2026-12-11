// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 SPL: from the boot ROM to U-Boot proper or Linux, SPI NAND boot
 *
 * The steps and their order are the vendor U-Boot 2013.07 SDK's SPL as
 * the HiBy R1 builds it (arch/mips/cpu/xburst/x1600/soc.c: board_init_f,
 * common/spl/spl.c: board_init_r, common/spl/spl_sfc_nand_v2.c,
 * arch/mips/lib/spl.c: jump_to_image_linux): pins, watchdog off, UART,
 * timer, clocks, DDR, OTG reset released, SPI NAND; then the board's
 * policy (x1600_spl_board_boot(), board/hiby/x1600/spl.c) picks either
 * the raw u-boot.bin at SPI NAND 0x6800 (the "uboot" partition minus the
 * SPL area), loaded to CONFIG_TEXT_BASE, or a Linux uImage, loaded to
 * its address and started with a command line; caches flushed, jump.
 *
 * There is no driver model, device tree, malloc or console here: the
 * UART is written directly, and only when CONFIG_X1600_SPL_UART is set.
 * Nothing waits on it.
 */

#include <cpu_func.h>
#include <hang.h>
#include <init.h>
#include <time.h>
#include <timestamp.h>
#include <version.h>
#include <asm/addrspace.h>
#include <asm/cacheops.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <asm/mipsregs.h>
#include <asm/sections.h>
#include <linux/bitops.h>
#include <linux/kernel.h>
#include <linux/sizes.h>
#include <asm/byteorder.h>
#include <linux/string.h>
#include <mach/x1600.h>
#include <mach/x1600_spl.h>

DECLARE_GLOBAL_DATA_PTR;

static gd_t gdata;

/*
 * U-Boot proper in SPI NAND: right after the SPL area, to the end of the
 * "uboot" partition (CONFIG_UBOOT_OFFSET, spl_sfc_nand_load_uboot()).
 */
#define UBOOT_PART		"uboot"
#define UBOOT_OFFS		0x6800
#define UBOOT_DEFAULT_LEN	(0x80000 - UBOOT_OFFS)	/* 512 KiB partition */
#define UBOOT_MAX_LEN		0x400000

/* --- pins: gpio_init() ------------------------------------------------- */

#define GPIO_PORT_B		1
#define GPIO_PORT_C		2
#define PX_INTS			0x14
#define PX_INTC			0x18
#define PX_MSKS			0x24
#define PX_MSKC			0x28
#define PX_PAT1S		0x34
#define PX_PAT1C		0x38
#define PX_PAT0S		0x44
#define PX_PAT0C		0x48
#define PX_PES			0x84
#define PX_PEC			0x88
#define GPIO_PULL		0x10

/* gpio_set_func(), the writes it makes on the X1600 */
static void gpio_set_func(unsigned int port, unsigned int func, u32 pins)
{
	void __iomem *base = (void __iomem *)GPIO_BASE + port * 0x100;

	writel(func & 0x8 ? pins : 0, base + PX_INTS);
	writel(func & 0x4 ? pins : 0, base + PX_MSKS);
	writel(func & 0x2 ? pins : 0, base + PX_PAT1S);
	writel(func & 0x1 ? pins : 0, base + PX_PAT0S);

	writel(func & 0x8 ? 0 : pins, base + PX_INTC);
	writel(func & 0x4 ? 0 : pins, base + PX_MSKC);
	writel(func & 0x2 ? 0 : pins, base + PX_PAT1C);
	writel(func & 0x1 ? 0 : pins, base + PX_PAT0C);

	/* pull, then "hiz" (func bit 6, never set here) */
	writel(func & GPIO_PULL ? pins : 0, base + PX_PES);
	writel(func & GPIO_PULL ? 0 : pins, base + PX_PEC);
	writel(0, base + PX_PEC);
	writel(pins, base + PX_PES);
}

static void x1600_spl_gpio_init(void)
{
	/* drivers/gpio/jz_gpio/x1600_gpio.c: SFC, PC17-PC22 function 0 */
	gpio_set_func(GPIO_PORT_C, 0, 0x3f << 17);
	/* uart_gpio_func[2]: UART2, PB0-PB1 function 1, pull */
	gpio_set_func(GPIO_PORT_B, 1 | GPIO_PULL, 0x3 << 0);
}

/* --- UART2: jz_serial_init(), 3 Mbaud ------------------------------------ */

#define UART_RBR_THR_DLLR	0x00
#define UART_DLHR_IER		0x04
#define UART_IIR_FCR		0x08
#define UART_LCR		0x0c
#define UART_LSR		0x14
#define UART_SPR		0x1c
#define UART_ISR		0x20

#define UART_FCR_FE		BIT(0)
#define UART_FCR_RFLS		BIT(1)
#define UART_FCR_TFLS		BIT(2)
#define UART_FCR_UUE		BIT(4)
#define UART_LCR_WLEN_8		(3 << 0)
#define UART_LCR_DLAB		BIT(7)
#define UART_LSR_TDRQ		BIT(5)
#define UART_LSR_TEMT		BIT(6)
#define SIRCR_TSIRE		BIT(0)
#define SIRCR_RSIRE		BIT(1)

static void __iomem *uart(void)
{
	return (void __iomem *)UART2_BASE;
}

static void x1600_spl_uart_init(void)
{
	u8 lcr;

	if (!IS_ENABLED(CONFIG_X1600_SPL_UART))
		return;

	writeb(0, uart() + UART_DLHR_IER);
	writeb((u8)~UART_FCR_UUE, uart() + UART_IIR_FCR);
	writeb((u8)~(SIRCR_RSIRE | SIRCR_TSIRE), uart() + UART_ISR);
	writeb(UART_LCR_WLEN_8, uart() + UART_LCR);

	/* jz_serial_setbrg(): 24 MHz / (UMR 8 * divisor 1) */
	lcr = readb(uart() + UART_LCR) | UART_LCR_DLAB;
	writeb(lcr, uart() + UART_LCR);
	writeb(0, uart() + UART_DLHR_IER);
	writeb(1, uart() + UART_RBR_THR_DLLR);
	lcr &= ~UART_LCR_DLAB;
	writeb(lcr, uart() + UART_LCR);
	writeb(8, uart() + UART_UMR);
	writew(0, uart() + UART_UACR);

	writeb(UART_FCR_UUE | UART_FCR_FE | UART_FCR_TFLS | UART_FCR_RFLS,
	       uart() + UART_IIR_FCR);
	/* the SDK's tag for the kernel's UART detection */
	writeb(0xa9, uart() + UART_SPR);
}

static void uart_putc(char c)
{
	if (c == '\n')
		uart_putc('\r');

	writeb(c, uart() + UART_RBR_THR_DLLR);
	while ((readb(uart() + UART_LSR) & (UART_LSR_TDRQ | UART_LSR_TEMT)) !=
	       (UART_LSR_TDRQ | UART_LSR_TEMT))
		;
}

void x1600_spl_puts(const char *s)
{
	if (!IS_ENABLED(CONFIG_X1600_SPL_UART))
		return;

	while (*s)
		uart_putc(*s++);
}

void x1600_spl_puthex(u32 val)
{
	int i;

	if (!IS_ENABLED(CONFIG_X1600_SPL_UART))
		return;

	uart_putc('0');
	uart_putc('x');
	for (i = 28; i >= 0; i -= 4)
		uart_putc("0123456789abcdef"[(val >> i) & 0xf]);
}

void __noreturn x1600_spl_hang(u32 code)
{
	x1600_spl_puts("SPL: stopped, error ");
	x1600_spl_puthex(code);
	x1600_spl_puts("\n");
	hang();
}

/* --- caches and the jump: jump_to_image_no_args() --------------------- */

/*
 * flush_cache_all() of the SDK's SPL: L1 I-cache invalidated and D-cache
 * written back by index, then a sync and an uncached load so the writes
 * are out, then the branch target buffer invalidated.
 */
static void x1600_spl_flush_cache_all(void)
{
	ulong addr;

	for (addr = CKSEG0; addr < CKSEG0 + CONFIG_SYS_ICACHE_SIZE;
	     addr += CONFIG_SYS_ICACHE_LINE_SIZE) {
		mips_cache(INDEX_INVALIDATE_I, (void *)addr);
		mips_cache(INDEX_WRITEBACK_INV_D, (void *)addr);
	}

	__asm__ __volatile__(
		".set	push\n\t"
		".set	noreorder\n\t"
		"sync\n\t"
		"lw	$0, 0(%0)\n\t"
		"nop\n\t"
		".set	pop"
		: : "r" (CKSEG1) : "memory");

	write_c0_config7(read_c0_config7() | BIT(1));	/* BTB invalidate */
}

void __noreturn x1600_spl_start_uboot(const struct x1600_spl_part *uboot)
{
	typedef void __noreturn (*image_entry_t)(void);
	void *dst = (void *)CONFIG_TEXT_BASE;
	u32 len = UBOOT_DEFAULT_LEN;

	if (uboot && uboot->size > UBOOT_OFFS)
		len = min(uboot->size - UBOOT_OFFS, (u32)UBOOT_MAX_LEN);

	x1600_spl_puts("SPL: starting U-Boot\n");
	x1600_spl_sfc_nand_read(UBOOT_OFFS, len, dst);

	/* by address over what was loaded (L1 and L2), then all of L1 */
	flush_cache((ulong)dst, len);
	x1600_spl_flush_cache_all();

	((image_entry_t)CONFIG_TEXT_BASE)();
}

/* --- Linux: spl_load_kernel(), jump_to_image_linux() ------------------ */

/* include/image.h, legacy image header (big endian) */
struct uimage_header {
	__be32 ih_magic;
	__be32 ih_hcrc;
	__be32 ih_time;
	__be32 ih_size;
	__be32 ih_load;
	__be32 ih_ep;
	__be32 ih_dcrc;
	u8 ih_os;
	u8 ih_arch;
	u8 ih_type;
	u8 ih_comp;
	u8 ih_name[32];
};

#define IH_MAGIC		0x27051956
#define IH_OS_LINUX		5

/* Below it: the SPL, its stack and the kernel parameters */
#define KERNEL_RAM_START	0x80008000
#define PARAM_BASE		0x80000800	/* CONFIG_PARAM_BASE */

static u32 crc32_le(const u8 *p, u32 len)
{
	u32 crc = ~0;
	int i;

	while (len--) {
		crc ^= *p++;
		for (i = 0; i < 8; i++)
			crc = (crc >> 1) ^ (0xedb88320 & -(crc & 1));
	}
	return ~crc;
}

ulong x1600_spl_load_uimage(const struct x1600_spl_part *part)
{
	struct uimage_header hdr;
	u32 hcrc, size, load, ep, ram_end;

	ram_end = CKSEG0 + min(x1600_spl_ddr_size_mb(), 256u) * SZ_1M;

	if (x1600_spl_sfc_nand_read(part->offset, sizeof(hdr), &hdr))
		return 0;

	hcrc = be32_to_cpu(hdr.ih_hcrc);
	hdr.ih_hcrc = 0;
	size = be32_to_cpu(hdr.ih_size) + sizeof(hdr);
	load = be32_to_cpu(hdr.ih_load) - sizeof(hdr);
	ep = be32_to_cpu(hdr.ih_ep);

	if (be32_to_cpu(hdr.ih_magic) != IH_MAGIC ||
	    crc32_le((u8 *)&hdr, sizeof(hdr)) != hcrc ||
	    hdr.ih_os != IH_OS_LINUX || size > part->size ||
	    load < KERNEL_RAM_START || load >= ram_end ||
	    size > ram_end - load || ep < load || ep >= load + size) {
		x1600_spl_puts("SPL: no valid kernel uImage\n");
		return 0;
	}

	/* the header too, so the data lands at ih_load */
	x1600_spl_sfc_nand_read(part->offset, size, (void *)load);
	flush_cache(load, size);

	return ep;
}

void __noreturn x1600_spl_start_linux(ulong entry, const char *cmdline)
{
	typedef void __noreturn (*kernel_entry_t)(int, char **, void *);
	u32 *param = (u32 *)PARAM_BASE;

	x1600_spl_puts("SPL: starting Linux: ");
	x1600_spl_puts(cmdline);
	x1600_spl_puts("\n");

	param[0] = 0;
	param[1] = (u32)cmdline;
	flush_cache((ulong)param, 2 * sizeof(*param));
	flush_cache((ulong)cmdline, strlen(cmdline) + 1);
	x1600_spl_flush_cache_all();

	((kernel_entry_t)entry)(2, (char **)param, NULL);
}

/* --- CPM scratchpad (cpm_get_scrpad(), cpm_set_scrpad()) --------------- */

u32 x1600_spl_scratchpad_get(void)
{
	return readl((void __iomem *)CPM_BASE + CPM_CPSPR);
}

void x1600_spl_scratchpad_set(u32 val)
{
	void __iomem *cpm = (void __iomem *)CPM_BASE;
	volatile int i = 0x3fff;

	writel(0x00005a5a, cpm + CPM_CPSPPR);	/* unlock */
	while (i--)
		;
	writel(val, cpm + CPM_CPSPR);
	writel(0x0000a5a5, cpm + CPM_CPSPPR);	/* lock */
}

/* --- the boot policy -------------------------------------------------- */

/* Without a board one: U-Boot proper, its length from the table */
__weak void __noreturn x1600_spl_board_boot(void)
{
	void *table = (void *)CONFIG_TEXT_BASE;
	struct x1600_spl_part uboot;

	if (!x1600_spl_part_table_read(table) &&
	    !x1600_spl_part_get(table, "uboot", &uboot))
		x1600_spl_start_uboot(&uboot);
	x1600_spl_start_uboot(NULL);
}

/* --- entry from start.S ---------------------------------------------- */

#define TCU_TSSR		0x2c	/* timer stop set */
#define TCU_TSSR_WDT		BIT(16)
#define WDT_TCER		0x04	/* watchdog counter enable */

void board_init_f(ulong dummy)
{
#ifdef CONFIG_TARGET_HIBY_R1
	/*
	 * Red LED (PC01) on first, as a sign of life: only the stack is
	 * needed. Function 0x5 = GPIO output, high. U-Boot proper keeps it
	 * on (default-state in hiby-r1.dts).
	 */
	gpio_set_func(GPIO_PORT_C, 0x5, BIT(1));
#endif

	/*
	 * The BSS is in the area the boot ROM loaded the SPL to, usable
	 * from the start: clear it first (the SDK's SPL keeps its globals
	 * in .data instead).
	 */
	memset(__bss_start, 0, (size_t)__bss_end - (size_t)__bss_start);
	gd = &gdata;

	x1600_spl_gpio_init();

	/* watchdog off */
	setbits_le32((void __iomem *)TCU_BASE + TCU_TSSR, TCU_TSSR_WDT);
	clrbits_le32((void __iomem *)WDT_BASE + WDT_TCER, BIT(0));

	x1600_spl_uart_clk_enable();
	x1600_spl_uart_init();
	x1600_spl_puts("\nU-Boot SPL " PLAIN_VERSION " (" U_BOOT_DATE " - "
		       U_BOOT_TIME ")\n");

	timer_init();

	x1600_spl_clk_prepare();
	x1600_spl_pll_init();
	x1600_spl_clk_init();

	x1600_spl_sdram_init();

	x1600_spl_otg_release_reset();

	if (x1600_spl_sfc_nand_init())
		x1600_spl_hang(X1600_SPL_HANG_NAND_ID);

	x1600_spl_board_boot();
}
