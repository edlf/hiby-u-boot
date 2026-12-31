/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * Ingenic X1600 definitions
 *
 * Register layouts from the Ingenic X1600 U-Boot 2013.07 SDK
 * (arch/mips/include/asm/arch-x1600/).
 */

#ifndef __X1600_H__
#define __X1600_H__

#include <linux/bitops.h>
#include <linux/types.h>

/* Register bases (KSEG1, uncached) */
#define CPM_BASE	0xb0000000
#define TCU_BASE	0xb0002000
#define WDT_BASE	0xb0002000	/* inside the TCU */
#define GPIO_BASE	0xb0010000
#define UART0_BASE	0xb0030000
#define UART1_BASE	0xb0031000
#define UART2_BASE	0xb0032000
#define SADC_BASE	0xb0070000
#define OST_BASE	0xb2000000
#define LCDC_BASE	0xb3050000
#define SFC_BASE	0xb3440000
#define MSC0_BASE	0xb3450000
#define MSC1_BASE	0xb3460000
#define DDRC_BASE	0xb34f0000
#define OTG_BASE	0xb3500000
#define EFUSE_BASE	0xb3540000

/* CPM: clocks, resets, power */
#define CPM_CPCCR	0x00
#define CPM_LCR		0x04
#define CPM_RSR		0x08
#define CPM_CPAPCR	0x10
#define CPM_CPMPCR	0x14
#define CPM_CPEPCR	0x18
#define CPM_CLKGR0	0x20
#define CPM_OPCR	0x24
#define CPM_CLKGR1	0x28
#define CPM_CPSPR	0x34	/* scratchpad, kept over a warm reset */
#define CPM_CPSPPR	0x38	/* scratchpad write protect */
#define CPM_USBPCR	0x3c
#define CPM_LPCDR	0x64	/* LCD pixel clock */
#define CPM_PWMCDR	0x6c
#define CPM_MSC1CDR	0xa4
#define CPM_SRBC	0xc4
#define CPM_SLPC	0xcc	/* the boot ROM reads it after a reset */

#define CPM_CPSPPR_WRITABLE	0x00005a5a

/* CPCCR: clock source selects and dividers */
#define CPM_CPCCR_SEL_CPLL(v)	(((v) >> 28) & 0x3)	/* 1 APLL, 2 MPLL */
#define CPM_CPCCR_SEL_H2PLL(v)	(((v) >> 24) & 0x3)
#define CPM_CPCCR_PDIV(v)	(((v) >> 16) & 0xf)
#define CPM_CPCCR_H2DIV(v)	(((v) >> 12) & 0xf)
#define CPM_CPCCR_CDIV(v)	((v) & 0xf)

#define CPM_CLKGR_LCD		BIT(23)
#define CPM_CLKGR_OST		BIT(20)
#define CPM_CLKGR_UART2		BIT(16)
#define CPM_CLKGR_UART1		BIT(15)
#define CPM_CLKGR_UART0		BIT(14)
#define CPM_CLKGR_SADC		BIT(13)
#define CPM_CLKGR_MSC1		BIT(5)
#define CPM_CLKGR1_PWM		BIT(5)	/* in CLKGR1 */

/* UART extensions to the 16550 */
#define UART_UMR		0x24	/* M: baud clock / (M * divisor) */
#define UART_UACR		0x28	/* fractional adjust */

/* DDR controller: memory map, as the SPL programmed it */
#define DDRC_MMAP0		0x24
#define DDRC_MMAP1		0x28

#define X1600_EXTAL		24000000

enum x1600_pll {
	X1600_APLL,
	X1600_MPLL,
	X1600_EPLL,
};

ulong x1600_pll_get_rate(enum x1600_pll pll);
ulong x1600_cpu_get_rate(void);
ulong x1600_h2clk_get_rate(void);
ulong x1600_pclk_get_rate(void);
int x1600_cgu_set_rate(unsigned int cdr_reg, ulong rate);
int x1600_msc_set_rate(unsigned int cdr_reg, ulong rate);

/*
 * The CPM scratchpad, kept over a warm reset: what the vendor SPL reads
 * to boot fastboot (the whole word) or the recovery (the low half) once.
 */
#define X1600_SCRPAD_FASTBOOT	0x0666
#define X1600_SCRPAD_RECOVERY	0x1a1a
u32 x1600_scratchpad_get(void);
void x1600_scratchpad_set(u32 val);

/* eFuse: @len bytes from byte address @addr (CHIP_ID: 16 at 0x00) */
#define X1600_EFUSE_CHIP_ID	0x00
int x1600_efuse_read(unsigned int addr, u8 *buf, unsigned int len);

/*
 * The boot ROM's USB boot mode, once, after the next watchdog reset: "BWS"
 * in CPM_SLPC bits 31-8 and bit 1 (the vendor U-Boot's "oem bootrom").
 */
#define X1600_SLPC_BOOTROM_USB	0x42575302

/* Board hook, before the watchdog reset (devices are removed after it) */
void x1600_board_before_reset(void);

/* cache.c: all of L1 written back and invalidated, before starting an OS */
void x1600_flush_l1_all(void);

/* USB PHY in reset (D+ released) until the gadget starts */
void x1600_usb_phy_hold_reset(void);
void x1600_usb_phy_wait_disconnect(void);

/* Pin functions 0-3 for @pins of port @port (0 = PA) */
void x1600_pin_set_func(unsigned int port, u32 pins, unsigned int func);
/* ... or as GPIO outputs at @level */
void x1600_pin_set_output(unsigned int port, u32 pins, int level);

#endif /* __X1600_H__ */
