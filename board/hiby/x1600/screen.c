// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: the fastboot screen and its menus
 *
 * The look of the vendor U-Boot's fastboot screen (board/ingenic/
 * hiby_x1600/display.c there), drawn into the video framebuffer with the
 * 8x16 font scaled up: "FASTBOOT" and the player's name, a status line,
 * the battery, a menu of large entries with a bar on the one selected,
 * and help at the bottom. Vol+/Vol- move the bar, a short press of Power
 * picks; a long one is still the PMIC's forced power off.
 *
 * "hiby fastboot" shows it with fastboot running underneath (the keys
 * polled by a cyclic, so a pick ends fastboot), then runs what was
 * picked and starts again. hiby_screen_menu() shows the same kind of
 * screen without fastboot: "Advanced" (restore from microSD, install a
 * .upt from microSD, factory reset, the boot ROM) and their choices.
 *
 * While the screen is up the console is the UART only, so fastboot's
 * messages do not land on it; the console text elsewhere (progress, the
 * microSD test) uses the larger 12x22 font.
 */

#include <button.h>
#include <command.h>
#include <console.h>
#include <cpu_func.h>
#include <cyclic.h>
#include <dm.h>
#include <env.h>
#include <fastboot.h>
#include <g_dnl.h>
#include <malloc.h>
#include <time.h>
#include <video.h>
#include <video_console.h>
#include <video_font_data.h>
#include <video_font_8x16.h>
#include <version.h>
#include <linux/delay.h>
#include <linux/string.h>
#include "hiby.h"

#define FONT_W		8
#define FONT_H		16

#define RGB(r, g, b)	((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))
#define COL_BG		RGB(0, 0, 0)
#define COL_TITLE	RGB(200, 80, 255)	/* the LED's purple */
#define COL_TEXT	RGB(220, 220, 220)
#define COL_SEL		RGB(255, 255, 255)
#define COL_DIM		RGB(130, 130, 130)
#define COL_READY	RGB(80, 220, 80)
#define COL_BUSY	RGB(255, 180, 0)

#define POLL_US		20000
#define KEY_DEBOUNCE_MS	40
#define BATTERY_POLL_MS	5000
#define MENU_MAX	8

static struct udevice *vid;
static u16 *fb;
static int xres, yres, stride;	/* stride in pixels */
static struct udevice *key_up, *key_down;
static bool active;

/* what is on screen, to redraw parts of it */
static const char *const *m_items;
static int m_n, m_sel;
static int shown_pct = -2, shown_chg = -1;
static ulong battery_at;

/* --- drawing ----------------------------------------------------------- */

static bool screen_get(void)
{
	struct video_priv *priv;

	if (!vid && uclass_first_device_err(UCLASS_VIDEO, &vid))
		return false;
	priv = dev_get_uclass_priv(vid);
	if (priv->bpix != VIDEO_BPP16 || !priv->fb)
		return false;
	fb = priv->fb;
	xres = priv->xsize;
	yres = priv->ysize;
	stride = priv->line_length / 2;
	return true;
}

/* the rows just drawn, out to the memory the LCD controller reads */
static void flush_rows(int y, int h)
{
	if (y < 0)
		y = 0;
	if (y + h > yres)
		h = yres - y;
	if (h > 0)
		flush_dcache_range((ulong)(fb + y * stride),
				   (ulong)(fb + (y + h) * stride));
}

static void fill_rect(int x, int y, int w, int h, u16 col)
{
	int i, j;

	for (j = y; j < y + h && j < yres; j++)
		for (i = x; i < x + w && i < xres; i++)
			fb[j * stride + i] = col;
}

static void draw_char(int x, int y, unsigned char c, int s, u16 fg)
{
	const unsigned char *glyph = &video_fontdata_8x16[c * FONT_H];
	int row, col;

	for (row = 0; row < FONT_H; row++)
		for (col = 0; col < FONT_W; col++)
			if (glyph[row] & (0x80 >> col))
				fill_rect(x + col * s, y + row * s, s, s, fg);
}

/* @str centred on line @y, @s times the 8x16 font */
static void draw_text(int y, const char *str, int s, u16 fg)
{
	int w = strlen(str) * FONT_W * s;
	int x = w < xres ? (xres - w) / 2 : 0;

	for (; *str && x + FONT_W * s <= xres; str++) {
		draw_char(x, y, *str, s, fg);
		x += FONT_W * s;
	}
}

/* laid out around the middle, as the vendor screen */
#define MID		(yres / 2)
#define TITLE_Y		(MID - 240)
#define SUB_Y		(MID - 120)
#define STATUS_Y	(MID - 40)
#define STATUS_H	(FONT_H * 3)
#define BATTERY_Y	(MID + 30)
#define BATTERY_H	(FONT_H * 2)
#define HELP_Y		(yres - 84)
#define HELP2_Y		(yres - 40)
#define ITEM_H		(FONT_H * 2)

static void draw_status(const char *str, u16 col)
{
	fill_rect(0, STATUS_Y, xres, STATUS_H, COL_BG);
	if (str)
		draw_text(STATUS_Y, str, 3, col);
	flush_rows(STATUS_Y, STATUS_H);
}

/* "Battery 73%" (", charging"); nothing when it cannot be read */
static void draw_battery(bool force)
{
	int pct = hiby_battery_percent();
	int chg = pct >= 0 && hiby_battery_charging();
	char line[32];

	battery_at = get_timer(0);
	if (!force && pct == shown_pct && chg == shown_chg)
		return;
	shown_pct = pct;
	shown_chg = chg;

	fill_rect(0, BATTERY_Y, xres, BATTERY_H, COL_BG);
	if (pct >= 0) {
		snprintf(line, sizeof(line), "Battery %d%%%s", pct,
			 chg ? ", charging" : "");
		draw_text(BATTERY_Y, line, 2,
			  pct <= 15 && !chg ? COL_BUSY : COL_TEXT);
	}
	flush_rows(BATTERY_Y, BATTERY_H);
}

/* the entries' bars share the room between the battery and the help */
static int menu_step(void)
{
	int room = HELP_Y - (BATTERY_Y + BATTERY_H) - 8;
	int step = m_n ? room / m_n : room;

	return clamp(step, ITEM_H + 4, ITEM_H + 12);
}

static int menu_top(void)
{
	int room = HELP_Y - (BATTERY_Y + BATTERY_H);

	return BATTERY_Y + BATTERY_H + (room - m_n * menu_step()) / 2;
}

static void draw_item(int i)
{
	int step = menu_step();
	int y = menu_top() + i * step;
	bool sel = i == m_sel;

	fill_rect(16, y, xres - 32, step, sel ? COL_TITLE : COL_BG);
	draw_text(y + (step - ITEM_H) / 2, m_items[i], 2,
		  sel ? COL_SEL : COL_TEXT);
	flush_rows(y, step);
}

static void draw_screen(const char *title, const char *sub,
			const char *status, u16 status_col,
			const char *help2)
{
	int i;

	fill_rect(0, 0, xres, yres, COL_BG);
	draw_text(TITLE_Y, title, 6, COL_TITLE);
	if (sub)
		draw_text(SUB_Y, sub, 3, COL_TEXT);
	if (status)
		draw_text(STATUS_Y, status, 3, status_col);
	for (i = 0; i < m_n; i++)
		draw_item(i);
	if (m_n)
		draw_text(HELP_Y, "Vol+/Vol-: move  Power: select", 2,
			  COL_DIM);
	if (help2)
		draw_text(HELP2_Y, help2, 1, COL_DIM);
	flush_rows(0, yres);
	draw_battery(true);
}

/* --- keys -------------------------------------------------------------- */

enum { K_NONE, K_UP, K_DOWN, K_PICK };

static int vol_raw = -1, vol_state = -1;
static bool vol_armed;
static ulong vol_since;

static void keys_reset(void)
{
	vol_raw = -1;
	vol_state = -1;
	vol_armed = false;	/* a key held from before must be let go */
	hiby_power_arm();
}

static int vol_read(void)
{
	if (key_up && button_get_state(key_up) == BUTTON_ON)
		return K_UP;
	if (key_down && button_get_state(key_down) == BUTTON_ON)
		return K_DOWN;
	return K_NONE;
}

/* a key just pressed (debounced), or a short press of Power let go */
static int keys_poll(void)
{
	int k;

	if (hiby_power_pressed())
		return K_PICK;

	k = vol_read();
	if (k != vol_raw) {
		vol_raw = k;
		vol_since = get_timer(0);
		return K_NONE;
	}
	if (k == vol_state || get_timer(vol_since) < KEY_DEBOUNCE_MS)
		return K_NONE;
	vol_state = k;
	if (!vol_armed) {
		if (k == K_NONE)
			vol_armed = true;
		return K_NONE;
	}
	return k;
}

/* moves the bar; returns the entry picked, or -1 */
static int menu_key(int k)
{
	int old = m_sel;

	switch (k) {
	case K_UP:
		m_sel = (m_sel + m_n - 1) % m_n;
		break;
	case K_DOWN:
		m_sel = (m_sel + 1) % m_n;
		break;
	case K_PICK:
		return m_sel;
	default:
		return -1;
	}
	draw_item(old);
	draw_item(m_sel);
	return -1;
}

/* --- console ----------------------------------------------------------- */

static char *saved_out, *saved_err, *saved_in;
static int quiet_depth;

/* the screen to ourselves: console messages to the UART only (nests) */
static void console_to_uart(void)
{
	if (quiet_depth++)
		return;
	saved_out = strdup(env_get("stdout") ?: "serial");
	saved_err = strdup(env_get("stderr") ?: "serial");
	saved_in = strdup(env_get("stdin") ?: "serial");
	env_set("stdout", "serial");
	env_set("stderr", "serial");
	env_set("stdin", "serial");
	active = true;
}

static void console_back(void)
{
	if (--quiet_depth)
		return;
	active = false;
	env_set("stdin", saved_in);
	env_set("stdout", saved_out);
	env_set("stderr", saved_err);
	free(saved_in);
	free(saved_out);
	free(saved_err);
	run_command("hiby flushkeys", 0);
}

/* console text off the screen (on) and back (off), for a caller's step */
void hiby_screen_quiet(bool on)
{
	if (on)
		console_to_uart();
	else
		console_back();
}

/* the screen with no menu: a step under way, or its result */
void hiby_screen_message(const char *title, const char *subtitle,
			 const char *status)
{
	if (!screen_get())
		return;
	m_n = 0;
	draw_screen(title, subtitle, status, COL_BUSY, NULL);
}

bool hiby_screen_active(void)
{
	return active;
}

/* --- a menu on its own ------------------------------------------------- */

/*
 * The screen with @items to pick from, until one is picked; returns its
 * index (callers put their own "Back"/"No" among them), or -1 without a
 * screen
 */
int hiby_screen_menu(const char *title, const char *subtitle,
		     const char *status, const char *const *items, int n)
{
	int pick = -1, k;

	if (!screen_get() || n < 1)
		return -1;
	m_items = items;
	m_n = min(n, MENU_MAX);
	m_sel = 0;

	console_to_uart();
	draw_screen(title, subtitle, status, COL_TEXT, NULL);
	keys_reset();
	while (pick < 0) {
		k = keys_poll();
		pick = menu_key(k);
		if (get_timer(battery_at) >= BATTERY_POLL_MS)
			draw_battery(false);
		mdelay(10);
	}
	console_back();
	return pick;
}

#if IS_ENABLED(CONFIG_HIBY_NO_RECOVERY)
/* --- for update.c -------------------------------------------------------- */

/* Volume up or down is down now */
bool hiby_screen_key_held(void)
{
	return vol_read() != K_NONE;
}

/* another status on the screen hiby_screen_message() drew */
void hiby_screen_status(const char *status)
{
	if (screen_get())
		draw_status(status, COL_BUSY);
}

/*
 * As hiby_screen_menu(), with "@what in N s" as the status and the bar on
 * @sel: the entry picked, -ETIMEDOUT when @secs have gone by without one,
 * or -ENODEV without a screen
 */
int hiby_screen_countdown(const char *title, const char *subtitle,
			  const char *what, int secs,
			  const char *const *items, int n, int sel)
{
	int pick = -1, left = secs;
	ulong start;
	char line[32];

	if (!screen_get())
		return -ENODEV;
	m_items = items;
	m_n = min(n, MENU_MAX);
	m_sel = sel;

	console_to_uart();
	snprintf(line, sizeof(line), "%s in %d s", what, left);
	draw_screen(title, subtitle, line, COL_BUSY, NULL);
	keys_reset();
	start = get_timer(0);
	while (pick < 0) {
		int now = secs - (int)(get_timer(start) / 1000);

		if (now <= 0) {
			pick = -ETIMEDOUT;
			break;
		}
		if (now != left) {
			left = now;
			snprintf(line, sizeof(line), "%s in %d s", what, left);
			draw_status(line, COL_BUSY);
		}
		pick = menu_key(keys_poll());
		mdelay(10);
	}
	console_back();
	return pick;
}
#endif

/* --- the fastboot screen ----------------------------------------------- */

static const struct {
	const char *label;
	const char *doing;	/* the status once picked */
	const char *cmd;
} fb_menu[] = {
#if IS_ENABLED(CONFIG_HIBY_NO_RECOVERY)
	{ "Boot system",	  "Booting...",	     "hiby system" },
#else
	{ "Boot system",	  "Booting...",	     "reset" },
	{ "Boot recovery",	  "Booting...",	     "hiby recovery" },
#endif
	{ "Boot from microSD",	  "Stopping...",     "hiby sdboot" },
	{ "Advanced",		  "Stopping...",     "hiby advanced" },
	{ "Power off",		  "Powering off...", "hiby poweroff" },
#if IS_ENABLED(CONFIG_USB_GADGET_DWC2_OTG_TRACE)
	{ "Test: USB trace",	  "Stopping...",     "hiby usbtrace" },
#endif
};

static const char *fb_labels[ARRAY_SIZE(fb_menu)];

/* "Advanced": what is rarely needed, or erases or replaces a lot */
static const struct {
	const char *label;
	const char *doing;
	const char *cmd;	/* NULL: back to fastboot */
} adv_menu[] = {
	{ "Restore from microSD",	NULL,		"hiby blrecovery" },
	{ "Install .upt from microSD",	NULL,		"hiby blinstall" },
	{ "Factory reset",		NULL,		"hiby factoryreset" },
	{ "Reboot to boot ROM",		"Rebooting...",	"hiby bootrom" },
	{ "Back",			NULL,		NULL },
};

/* "hiby advanced": the Advanced menu; one pick, then back to the caller */
int do_hiby_advanced(struct cmd_tbl *cmdtp, int flag, int argc,
		     char *const argv[])
{
	const char *labels[ARRAY_SIZE(adv_menu)];
	int i, pick;

	for (i = 0; i < ARRAY_SIZE(adv_menu); i++)
		labels[i] = adv_menu[i].label;
	pick = hiby_screen_menu("ADVANCED", NULL, NULL, labels,
				ARRAY_SIZE(labels));
	if (pick < 0)
		return CMD_RET_FAILURE;
	if (!adv_menu[pick].cmd)
		return CMD_RET_SUCCESS;
	if (adv_menu[pick].doing)
		hiby_screen_message("ADVANCED", adv_menu[pick].label,
				    adv_menu[pick].doing);
	run_command(adv_menu[pick].cmd, 0);
	return CMD_RET_SUCCESS;
}
static struct cyclic_info fb_cyclic;
static int fb_pick;

/*
 * While a flash, erase or transfer runs: "Working...", the menu takes no
 * keys and the LED blinks, as the vendor U-Boot did. The cyclic below
 * keeps running during the operation (fb_mtd calls schedule() per block).
 */
#define LED_BLINK_MS	200

static bool fb_running, fb_busy, led_lit;
static ulong led_at;

void fastboot_board_activity(bool busy)
{
	if (!fb_running || fb_pick >= 0 || busy == fb_busy)
		return;
	fb_busy = busy;
	if (busy) {
		draw_status("Working...", COL_BUSY);
		led_lit = true;
		led_at = get_timer(0);
	} else {
		draw_status("Ready", COL_READY);
		/* keys pressed meanwhile do not count */
		keys_reset();
	}
	hiby_led_set(true);
}

/* with fastboot running: the keys, the battery; a pick ends fastboot */
static void fb_poll(struct cyclic_info *c)
{
	int pick;

	/* again until fastboot has ended: it clears the request on start */
	if (fb_pick >= 0) {
		g_dnl_trigger_detach();
		return;
	}
	if (fb_busy) {
		if (get_timer(led_at) >= LED_BLINK_MS) {
			led_lit = !led_lit;
			led_at = get_timer(0);
			hiby_led_set(led_lit);
		}
		return;
	}
	pick = menu_key(keys_poll());
	if (pick >= 0) {
		fb_pick = pick;
		draw_status(fb_menu[pick].doing, COL_BUSY);
		g_dnl_trigger_detach();
		return;
	}
	if (get_timer(battery_at) >= BATTERY_POLL_MS)
		draw_battery(false);
}

/* the U-Boot commit, short: what follows "-g" in the version, if any */
static const char *build_hash(void)
{
	const char *g = strstr(PLAIN_VERSION, "-g");

	return g ? g + 2 : PLAIN_VERSION;
}

int do_hiby_fastboot(struct cmd_tbl *cmdtp, int flag, int argc,
		     char *const argv[])
{
	char sub[32];
	int i, ret;

	if (IS_ENABLED(CONFIG_HIBY_NO_RECOVERY))
		hiby_update_start();	/* the player's update, once */

	for (i = 0; i < ARRAY_SIZE(fb_menu); i++)
		fb_labels[i] = fb_menu[i].label;
	snprintf(sub, sizeof(sub), "HiBy %s",
		 of_machine_is_compatible("hiby,r3proii") ? "R3 Pro II" : "R1");

	for (;;) {
		if (!screen_get())
			return CMD_RET_FAILURE;	/* the text menu instead */

		m_items = fb_labels;
		m_n = ARRAY_SIZE(fb_menu);
		m_sel = 0;
		fb_pick = -1;

		console_to_uart();
		draw_screen("FASTBOOT", sub, "Ready", COL_READY,
			    build_hash());
		keys_reset();
		hiby_led_set(true);
		fb_busy = false;
		fb_running = true;
		cyclic_register(&fb_cyclic, fb_poll, POLL_US, "hiby-screen");
		ret = run_command("fastboot usb 0", 0);
		cyclic_unregister(&fb_cyclic);
		fb_running = false;
		hiby_led_set(false);

		/* ended without a pick (USB failed): pick without fastboot */
		if (fb_pick < 0) {
			draw_status(ret ? "USB failed" : "Fastboot ended",
				    COL_BUSY);
			keys_reset();
			while (fb_pick < 0) {
				fb_pick = menu_key(keys_poll());
				mdelay(10);
			}
		}
		console_back();
		run_command(fb_menu[fb_pick].cmd, 0);
	}
	return CMD_RET_SUCCESS;
}

/* --- set-up ------------------------------------------------------------ */

void hiby_screen_init(void)
{
	struct udevice *con;

	if (button_get_by_label("volume-up", &key_up))
		key_up = NULL;
	if (button_get_by_label("volume-down", &key_down))
		key_down = NULL;

	/* the larger console font for text outside the screen's menus */
	if (IS_ENABLED(CONFIG_VIDEO_FONT_SUN12X22) &&
	    !uclass_first_device_err(UCLASS_VIDEO_CONSOLE, &con))
		vidconsole_select_font(con, "12x22", 0);
}
