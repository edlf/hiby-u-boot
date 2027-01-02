// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players
 *
 * U-Boot proper, started by the vendor SPL from the "uboot" partition
 * (offset 0x6800) when fastboot was asked for. The SPL has already set
 * up the clocks, DDR and the console UART's pins and clock.
 */

#include <dm.h>
#include <env.h>
#include <fastboot.h>
#include <g_dnl.h>
#include <init.h>
#include <asm/io.h>
#include <mach/x1600.h>
#include "hiby.h"

/*
 * The console runs at 3 Mbaud from the 24 MHz EXTAL, which needs the
 * UART's 8x oversampling (UMR = 8, divisor 1). ns16550 knows nothing of
 * UMR, so pin it here; the device tree gives the UART an effective
 * 48 MHz clock to match (24 MHz * 16 / 8).
 */
int board_early_init_f(void)
{
	writel(8, (void __iomem *)UART2_BASE + UART_UMR);
	writel(0, (void __iomem *)UART2_BASE + UART_UACR);
	return 0;
}

/*
 * microSD on MSC1 (/module_driver/soc_msc.sh): PD00-PD05 (clock,
 * command, data 0-3, function 0) and a 50 MHz controller clock (as
 * Linux's msc1_max_frequency), which jz_mmc divides from. The slot's
 * power is a regulator (device tree).
 */
#define MSC1_PORT	3		/* PD */
#define MSC1_PINS	0x3f
#define MSC1_RATE	50000000	/* the DTS clock-frequency */

int board_early_init_r(void)
{
	clrbits_le32((void __iomem *)CPM_BASE + CPM_CLKGR0, CPM_CLKGR_MSC1);
	if (x1600_msc_set_rate(CPM_MSC1CDR, MSC1_RATE))
		printf("SD: cannot set the MSC1 clock\n");
	x1600_pin_set_func(MSC1_PORT, MSC1_PINS, 0);

	/* off the bus until fastboot starts (a reboot out of Linux's gadget) */
	x1600_usb_phy_hold_reset();
	return 0;
}

/*
 * After the devices: what fastboot reports ("getvar product" is the
 * "board" variable), the request that brought us here cleared, and the
 * Power key and battery polled.
 */
/*
 * The serial number printed on the box, as sonix-player works it out
 * (sysinfo_serial_number()): the model's prefix and the first four bytes
 * of the eFuse CHIP_ID in uppercase hex. The vendor U-Boot's fallback
 * when the eFuse cannot be read.
 */
static void set_serial(bool r3proii)
{
	char serial[16];
	u8 id[16];

	if (env_get("serial#"))
		return;
	if (x1600_efuse_read(X1600_EFUSE_CHIP_ID, id, sizeof(id))) {
		printf("eFuse: cannot read the chip ID\n");
		env_set("serial#", "0123456789");
		return;
	}
	snprintf(serial, sizeof(serial), "%s%02X%02X%02X%02X",
		 r3proii ? "R3PII" : "R1", id[0], id[1], id[2], id[3]);
	env_set("serial#", serial);
}

int board_late_init(void)
{
	bool r3proii = of_machine_is_compatible("hiby,r3proii");

	env_set("board", r3proii ? "hiby_r3proii" : "hiby_r1");
	set_serial(r3proii);
	/* the USB names the vendor U-Boot gave (manufacturer "HiBy") */
	g_dnl_set_product(r3proii ? "R3 Pro II" : "R1");
	fastboot_set_interface_name(r3proii ? "HiBy R3 Pro II" : "HiBy R1");
	if (IS_ENABLED(CONFIG_HIBY_NO_RECOVERY))
		hiby_update_init();	/* before the record is touched */
	hiby_clear_ota_request();
	hiby_player_init();
	hiby_screen_init();
	return 0;
}

int checkboard(void)
{
	printf("Board: %s\n", of_machine_is_compatible("hiby,r3proii") ?
	       "HiBy R3 Pro II" : "HiBy R1");
	return 0;
}
