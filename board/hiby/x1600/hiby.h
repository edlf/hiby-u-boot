/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * HiBy X1600 players: what the board files share
 */

#ifndef __HIBY_X1600_H__
#define __HIBY_X1600_H__

#include <linux/types.h>

/* fastboot.c */
void hiby_set_recovery(void);
void hiby_clear_ota_request(void);

/* blrecovery.c: "hiby blrecovery" */
struct cmd_tbl;
int do_hiby_blrecovery(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[]);
/* blrecovery.c: "hiby blinstall" */
int do_hiby_blinstall(struct cmd_tbl *cmdtp, int flag, int argc,
		      char *const argv[]);
/* screen.c: "hiby advanced" */
int do_hiby_advanced(struct cmd_tbl *cmdtp, int flag, int argc,
		     char *const argv[]);
/* blrecovery.c: "hiby factoryreset" */
int do_hiby_factoryreset(struct cmd_tbl *cmdtp, int flag, int argc,
			 char *const argv[]);

/* sdboot.c: "hiby sdboot" */
int do_hiby_sdboot(struct cmd_tbl *cmdtp, int flag, int argc,
		   char *const argv[]);

/* parts.c */
void hiby_partitions_reload(void);

/* player.c */
void hiby_player_init(void);
bool hiby_power_pressed(void);
void hiby_power_arm(void);
void hiby_led_set(bool on);
int hiby_battery_percent(void);
bool hiby_battery_charging(void);

/* screen.c: the vendor U-Boot's fastboot screen and menus */
bool hiby_screen_active(void);
int hiby_screen_menu(const char *title, const char *subtitle,
		     const char *status, const char *const *items, int n);
void hiby_screen_init(void);
void hiby_screen_quiet(bool on);
void hiby_screen_message(const char *title, const char *subtitle,
			 const char *status);
int do_hiby_fastboot(struct cmd_tbl *cmdtp, int flag, int argc,
		     char *const argv[]);

#endif
