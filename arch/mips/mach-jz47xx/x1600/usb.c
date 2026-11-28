// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 USB: off the bus from early on
 *
 * A reboot out of a running USB gadget (Linux, or a previous U-Boot) can
 * leave the PHY running and D+ pulled up: the host keeps talking to a
 * device that no longer answers, then resets the port and enumerates
 * again, so the device seems to vanish and come back. The board holds
 * the PHY in reset as early as it can (which releases D+); the PHY
 * driver waits until the host has had time to see the disconnect. As
 * the vendor U-Boot's CONFIG_JZ_UDC_CLEAN_START.
 */

#include <time.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <mach/x1600.h>

#define USBPCR_POR		BIT(22)
#define CPM_CLKGR_OTG		BIT(3)
#define DISCONNECT_MS		250	/* well past a hub's disconnect detection */

static ulong disconnected_at;
static bool held;

void x1600_usb_phy_hold_reset(void)
{
	void __iomem *cpm = (void __iomem *)CPM_BASE;

	clrbits_le32(cpm + CPM_CLKGR0, CPM_CLKGR_OTG);
	setbits_le32(cpm + CPM_USBPCR, USBPCR_POR);
	disconnected_at = get_timer(0);
	held = true;
}

void x1600_usb_phy_wait_disconnect(void)
{
	if (!held)
		return;
	while (get_timer(disconnected_at) < DISCONNECT_MS)
		;
	held = false;
}
