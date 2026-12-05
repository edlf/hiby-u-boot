// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: battery, power, the Power key and "hiby"
 *
 * As the vendor U-Boot's HiBy code (board/ingenic/hiby_x1600/battery.c
 * and display.c there):
 *
 *  - the battery level: the CW2015 fuel gauge (I2C 0x62, on the PMIC's
 *    bus), scaled as Linux's cw2015 module does; never written;
 *  - charging: the AXP2101's status on the R1, the MP2731 charger's
 *    (0x4b) on the R3 Pro II;
 *  - the R3 Pro II's charge limit: its driver's, not the chip's, so the
 *    battery is held at 80 % here as the mp2731 module holds it, and
 *    charging is given back before a reset or a power off;
 *  - power off: the AXP2101's (REG10h bit 0), as Linux's pm_power_off;
 *  - a short press of Power ends fastboot (back to the menu); a long one
 *    is left to the PMIC, which forces the player off.
 */

#include <button.h>
#include <command.h>
#include <console.h>
#include <cyclic.h>
#include <dm.h>
#include <i2c.h>
#include <led.h>
#include <time.h>
#include <g_dnl.h>
#include <dm/device-internal.h>
#include <dm/root.h>
#include <power/pmic.h>
#include <linux/delay.h>
#include <asm/io.h>
#include <mach/x1600.h>
#include "hiby.h"

#define CW2015_ADDR		0x62
#define CW_REG_SOC		0x04	/* percent, then 1/256 percent */
#define CW_REG_CONFIG		0x08
#define  CW_CONFIG_UPDATE_FLG	0x02	/* the battery profile is loaded */
#define CW_REG_HIGH_SOC		0x4f	/* bit 7: full is bits 6..0, not 100 */

#define AXP_STATUS2		0x01	/* 6..5 current direction, 2..0 state */
#define AXP_COMM_CFG		0x10
#define  AXP_PWR_OFF		BIT(0)

#define MP2731_ADDR		0x4b
#define MP2731_REG_CHG		0x04	/* 5..4 CHG_CONFIG: 1 charge, 0 not */
#define  MP2731_CHG_CONFIG	(0x03 << 4)
#define MP2731_REG_STATUS	0x0c	/* 7..5 VIN_STAT, 4..3 CHG_STAT */

#define CHARGE_LIMIT		80
#define CHARGE_LIMIT_HYST	3

#define POLL_US			20000
#define BATTERY_POLL_MS		5000
#define KEY_DEBOUNCE_MS		40
#define PWR_LONG_MS		1000	/* held this long: the PMIC's, not ours */

static struct udevice *pmic, *gauge, *charger;
static bool r3proii;

/* --- devices on the PMIC's I2C --------------------------------------- */

static struct udevice *chip(int addr)
{
	struct udevice *dev;

	if (!pmic || i2c_get_chip(dev_get_parent(pmic), addr, 1, &dev))
		return NULL;
	return dev;
}

static int find_devices(void)
{
	if (pmic)
		return 0;
	if (uclass_get_device_by_driver(UCLASS_PMIC, DM_DRIVER_GET(axp_pmic),
					&pmic)) {
		pmic = NULL;
		return -ENODEV;
	}
	gauge = chip(CW2015_ADDR);
	if (r3proii)
		charger = chip(MP2731_ADDR);
	return 0;
}

/* The level in percent as cw_get_capacity() works it out, or -1 */
static int battery_percent(void)
{
	u8 soc[2], high, cfg;
	int full, pct;

	if (!gauge || dm_i2c_read(gauge, CW_REG_CONFIG, &cfg, 1) ||
	    !(cfg & CW_CONFIG_UPDATE_FLG))
		return -1;	/* no gauge, or Linux has not set it up */
	if (dm_i2c_read(gauge, CW_REG_SOC, soc, 2) ||
	    dm_i2c_read(gauge, CW_REG_HIGH_SOC, &high, 1) || soc[0] > 100)
		return -1;
	full = (high & 0x80) ? (high & 0x7f) : 100;
	if (!full)
		full = 100;
	pct = ((soc[0] << 8) + soc[1]) * 100 / (full << 8);
	return pct > 100 ? 100 : pct;
}

/* MP2731: a cable in (VIN_STAT neither 0 nor 7), and charging or full */
static int mp2731_status(bool *online, bool *charging)
{
	int st = charger ? dm_i2c_reg_read(charger, MP2731_REG_STATUS) : -1;
	int vin;

	if (st < 0)
		return -EIO;
	vin = (st >> 5) & 0x07;
	*online = vin != 0 && vin != 7;
	*charging = *online && ((st >> 3) & 0x03) != 0;
	return 0;
}

static bool battery_charging(void)
{
	bool online, charging;
	int st;

	if (r3proii)
		return !mp2731_status(&online, &charging) && charging;

	/* as the axp2101 battery's POWER_SUPPLY_PROP_STATUS */
	st = pmic ? pmic_reg_read(pmic, AXP_STATUS2) : -1;
	if (st < 0)
		return false;
	return ((st & 7) >= 1 && (st & 7) <= 4) ||
	       ((st & 7) == 5 && ((st >> 5) & 3) == 1);
}

/* --- the R3 Pro II's charge limit ------------------------------------ */

static bool limit_held, limit_checked;
static int limit_at;

static int mp2731_set_charging(bool on)
{
	int v = dm_i2c_reg_read(charger, MP2731_REG_CHG);

	if (v < 0)
		return v;
	v = (v & ~MP2731_CHG_CONFIG) | (on ? 1 << 4 : 0);
	return dm_i2c_reg_write(charger, MP2731_REG_CHG, v);
}

static void charge_limit_release(void)
{
	if (limit_held && !mp2731_set_charging(true)) {
		limit_held = false;
		printf("battery: charging released\n");
	}
}

/*
 * As the mp2731 module keeps it: with a cable in, charging stops at the
 * limit and starts again a few percent below where it stopped; without
 * a cable it is never held. A hold Linux left is taken over.
 */
static void charge_limit_poll(void)
{
	bool online, charging;
	int pct, v;

	if (!r3proii || mp2731_status(&online, &charging))
		return;
	pct = battery_percent();

	if (!limit_checked) {
		limit_checked = true;
		v = dm_i2c_reg_read(charger, MP2731_REG_CHG);
		if (v >= 0 && !(v & MP2731_CHG_CONFIG)) {
			limit_held = true;
			limit_at = pct >= 0 ? pct : CHARGE_LIMIT;
		}
	}
	if (!online) {
		charge_limit_release();
		return;
	}
	if (pct < 0)
		return;
	if (!limit_held && pct >= CHARGE_LIMIT) {
		if (!mp2731_set_charging(false)) {
			limit_held = true;
			limit_at = pct;
			printf("battery: charging held at %d%%\n", pct);
		}
	} else if (limit_held &&
		   pct <= min(limit_at, CHARGE_LIMIT) - CHARGE_LIMIT_HYST) {
		charge_limit_release();
	}
}

void x1600_board_before_reset(void)
{
	charge_limit_release();
}

/* --- the Power key and the battery, polled --------------------------- */

static struct cyclic_info poll_cyclic;
static struct udevice *power_key;
static int pwr_raw = -1, pwr_state = -1;
static bool pwr_counts;
static ulong pwr_since, pwr_down_at, battery_at;

/* true once a short press of Power has been let go */
static bool poll_power_key(void)
{
	int v = button_get_state(power_key) == BUTTON_ON;
	int prev;

	if (v != pwr_raw) {
		pwr_raw = v;
		pwr_since = get_timer(0);
		return false;
	}
	if (v == pwr_state || get_timer(pwr_since) < KEY_DEBOUNCE_MS)
		return false;
	prev = pwr_state;
	pwr_state = v;
	if (v) {
		/* held since start: not a press of ours */
		pwr_counts = prev == 0;
		pwr_down_at = get_timer(0);
		return false;
	}
	return pwr_counts && get_timer(pwr_down_at) < PWR_LONG_MS;
}

/*
 * For the screen's menus (screen.c), which read Power themselves: true
 * once a short press has been let go
 */
bool hiby_power_pressed(void)
{
	return power_key && poll_power_key();
}

/* only a press of Power from now on counts */
void hiby_power_arm(void)
{
	pwr_raw = -1;
	pwr_state = -1;
	pwr_counts = false;
}

/* The fastboot LED, purple (red and blue); boards without LEDs: nothing */
void hiby_led_set(bool on)
{
	static const char * const labels[] = { "red", "blue" };
	struct udevice *led;
	int i;

	for (i = 0; i < ARRAY_SIZE(labels); i++)
		if (!led_get_by_label(labels[i], &led))
			led_set_state(led, on ? LEDST_ON : LEDST_OFF);
}

int hiby_battery_percent(void)
{
	return battery_percent();
}

bool hiby_battery_charging(void)
{
	return battery_charging();
}

static void player_poll(struct cyclic_info *c)
{
	/* a short press ends fastboot, unless the screen's menu reads it */
	if (power_key && !hiby_screen_active() && poll_power_key())
		g_dnl_trigger_detach();
	if (r3proii && get_timer(battery_at) >= BATTERY_POLL_MS) {
		battery_at = get_timer(0);
		charge_limit_poll();
	}
}

void hiby_player_init(void)
{
	r3proii = of_machine_is_compatible("hiby,r3proii");
	find_devices();
	if (button_get_by_label("power", &power_key))
		power_key = NULL;
	charge_limit_poll();
	battery_at = get_timer(0);
	cyclic_register(&poll_cyclic, player_poll, POLL_US, "hiby");
}

/* --- "hiby" ---------------------------------------------------------- */

static int do_hiby_battery(struct cmd_tbl *cmdtp, int flag, int argc,
			   char *const argv[])
{
	int pct = battery_percent();

	if (pct < 0) {
		printf("Battery: unknown\n");
		return CMD_RET_SUCCESS;
	}
	printf("Battery: %d%%%s%s\n", pct,
	       battery_charging() ? ", charging" : "",
	       limit_held ? " (held at the limit)" : "");
	return CMD_RET_SUCCESS;
}

static int do_hiby_poweroff(struct cmd_tbl *cmdtp, int flag, int argc,
			    char *const argv[])
{
	if (!pmic) {
		printf("no PMIC\n");
		return CMD_RET_FAILURE;
	}
	printf("Powering off...\n");
	charge_limit_release();
	dm_remove_devices_active();	/* the screen off as Linux leaves it */
	pmic_clrsetbits(pmic, AXP_COMM_CFG, 0, AXP_PWR_OFF);
	mdelay(1000);
	printf("still on\n");
	return CMD_RET_FAILURE;
}

static int do_hiby_recovery(struct cmd_tbl *cmdtp, int flag, int argc,
			    char *const argv[])
{
	hiby_set_recovery();
	do_reset(NULL, 0, 0, NULL);
	return CMD_RET_FAILURE;
}

/* Reset into the mask ROM's USB boot mode (as "fastboot oem bootrom") */
static int do_hiby_bootrom(struct cmd_tbl *cmdtp, int flag, int argc,
			   char *const argv[])
{
	writel(X1600_SLPC_BOOTROM_USB, (void __iomem *)CPM_BASE + CPM_SLPC);
	do_reset(NULL, 0, 0, NULL);
	return CMD_RET_FAILURE;
}

/*
 * Before fastboot: forget the Power key's state, so a press already under
 * way (the one that picked "Fastboot" in the menu) does not end it when
 * it is let go.
 */
static int do_hiby_armpower(struct cmd_tbl *cmdtp, int flag, int argc,
			    char *const argv[])
{
	hiby_power_arm();
	return CMD_RET_SUCCESS;
}

static int do_hiby_led(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	if (argc < 2)
		return CMD_RET_USAGE;
	hiby_led_set(!strcmp(argv[1], "on"));
	return CMD_RET_SUCCESS;
}

#if IS_ENABLED(CONFIG_USB_GADGET_DWC2_OTG_TRACE)
void dwc2_udc_trace_dump(int first, int count);
int dwc2_udc_trace_count(void);

/* The last fastboot's USB events, a screenful at a time */
static int do_hiby_usbtrace(struct cmd_tbl *cmdtp, int flag, int argc,
			    char *const argv[])
{
	const int page = 40;
	int i = 0;

	do {
		run_command("cls", 0);
		dwc2_udc_trace_dump(i, page);
		i += page;
		run_command("hiby flushkeys; pause", 0);
	} while (i < dwc2_udc_trace_count());
	return CMD_RET_SUCCESS;
}
#endif

/* Keys pressed during fastboot are not for the menu that follows */
static int do_hiby_flushkeys(struct cmd_tbl *cmdtp, int flag, int argc,
			     char *const argv[])
{
	ulong start = get_timer(0);

	while (get_timer(start) < 100)
		while (tstc())
			getchar();
	return CMD_RET_SUCCESS;
}

U_BOOT_CMD_WITH_SUBCMDS(hiby, "HiBy player",
	"battery - the battery level and charging\n"
	"hiby poweroff - power the player off\n"
	"hiby recovery - reboot into the recovery\n"
	"hiby bootrom - reboot into the boot ROM's USB boot mode\n"
	"hiby fastboot - fastboot under the screen's menu\n"
	"hiby advanced - the screen's Advanced menu\n"
	"hiby blrecovery - restore the flash from microSD /blrecovery\n"
	"hiby blinstall - install a .upt firmware package from microSD\n"
	"hiby factoryreset - erase the ota and userdata partitions\n"
	"hiby led on|off - the fastboot LED\n"
	"hiby armpower - only a new press of Power ends fastboot\n"

	"hiby flushkeys - drop pending key presses",
	U_BOOT_SUBCMD_MKENT(battery, 1, 1, do_hiby_battery),
	U_BOOT_SUBCMD_MKENT(poweroff, 1, 1, do_hiby_poweroff),
	U_BOOT_SUBCMD_MKENT(recovery, 1, 1, do_hiby_recovery),
	U_BOOT_SUBCMD_MKENT(bootrom, 1, 0, do_hiby_bootrom),
	U_BOOT_SUBCMD_MKENT(fastboot, 1, 0, do_hiby_fastboot),
	U_BOOT_SUBCMD_MKENT(advanced, 1, 0, do_hiby_advanced),
	U_BOOT_SUBCMD_MKENT(blrecovery, 1, 0, do_hiby_blrecovery),
	U_BOOT_SUBCMD_MKENT(blinstall, 1, 0, do_hiby_blinstall),
	U_BOOT_SUBCMD_MKENT(factoryreset, 1, 0, do_hiby_factoryreset),
	U_BOOT_SUBCMD_MKENT(led, 2, 1, do_hiby_led),
	U_BOOT_SUBCMD_MKENT(armpower, 1, 1, do_hiby_armpower),
#if IS_ENABLED(CONFIG_USB_GADGET_DWC2_OTG_TRACE)
	U_BOOT_SUBCMD_MKENT(usbtrace, 1, 0, do_hiby_usbtrace),
#endif
	U_BOOT_SUBCMD_MKENT(flushkeys, 1, 1, do_hiby_flushkeys));
