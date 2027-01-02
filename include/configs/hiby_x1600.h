/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * HiBy X1600 players
 */

#ifndef __CONFIG_HIBY_X1600_H__
#define __CONFIG_HIBY_X1600_H__

#define CFG_SYS_SDRAM_BASE	0x80000000	/* cached (KSEG0) */

/*
 * Initial stack at 4 MiB, above U-Boot as the SPL loads it (1 MiB,
 * at most 0x79800 bytes) or as u-boot-lzma.bin unpacks it (at most 2 MiB:
 * board/hiby/x1600/zboot), as the vendor U-Boot had it.
 */
#define CFG_SYS_INIT_SP_OFFSET	0x400000

/*
 * Console on the UART and the screen; input from the UART and the keys
 * (button-kbd: Volume up/down are the arrows, Power is Enter).
 *
 * U-Boot runs when fastboot was asked for, so bootcmd starts it at once
 * (the LED purple, as the vendor U-Boot had it). While it runs, input is
 * the UART only: the key ladder's ADC conversions would slow the loop
 * that services USB; the Power key is polled on its own. A short press of
 * Power ends it (board/hiby/x1600/player.c) and shows the menu: fastboot
 * again, the system, the recovery, a system on the microSD card,
 * restoring the flash from the card's /blrecovery folder, installing a
 * .upt from it, a factory reset, the boot ROM's USB mode and power off.
 * (This is the text menu, for when there is no screen; the screen's menu,
 * board/hiby/x1600/screen.c, keeps the rarer ones under "Advanced".) The
 * loop has no way out to the prompt (bootmenu's own "Exit" starts fastboot
 * again).
 */
#define CFG_EXTRA_ENV_SETTINGS \
	"stdin=serial,button-kbd\0" \
	"stdout=serial,vidconsole\0" \
	"stderr=serial,vidconsole\0" \
	"menu=1\0" \
	"fastboot_screen=cls; " \
		"echo \"  FASTBOOT  -  ${board}\"; hiby battery; " \
		"echo \"  Power: menu.  Hold Power to force off.\"\0" \
	"fastboot_run=hiby fastboot || run fastboot_text\0" \
	"fastboot_text=run fastboot_screen; hiby led on; hiby armpower; " \
		"setenv stdin serial; " \
		"fastboot usb 0 || setenv fb_failed 1; " \
		"setenv stdin serial,button-kbd; " \
		"hiby led off; " \
		"test -n \"${fb_failed}\" && run fastboot_failed; " \
		"setenv fb_failed; hiby flushkeys\0" \
	"fastboot_failed=hiby flushkeys; " \
		"pause \"Fastboot failed (above). Press a key for the menu.\"\0" \
	"bootmenu_0=Fastboot (USB)=echo\0" \
	HIBY_MENU

/* bootmenu stops at the first number missing */
#if IS_ENABLED(CONFIG_HIBY_NO_RECOVERY)
#define HIBY_MENU \
	"bootmenu_1=Boot the system=hiby system\0" \
	"bootmenu_2=Boot from microSD=hiby sdboot\0" \
	"bootmenu_3=Restore from microSD=hiby blrecovery\0" \
	"bootmenu_4=Install .upt from microSD=hiby blinstall\0" \
	"bootmenu_5=Factory reset=hiby factoryreset\0" \
	"bootmenu_6=Reboot to boot ROM=hiby bootrom\0" \
	"bootmenu_7=Power off=hiby poweroff\0"
#else
#define HIBY_MENU \
	"bootmenu_1=Boot the system=reset\0" \
	"bootmenu_2=Boot the recovery=hiby recovery\0" \
	"bootmenu_3=Boot from microSD=hiby sdboot\0" \
	"bootmenu_4=Restore from microSD=hiby blrecovery\0" \
	"bootmenu_5=Install .upt from microSD=hiby blinstall\0" \
	"bootmenu_6=Factory reset=hiby factoryreset\0" \
	"bootmenu_7=Reboot to boot ROM=hiby bootrom\0" \
	"bootmenu_8=Power off=hiby poweroff\0" \
	HIBY_MENU_USBTRACE
#endif

/* the last fastboot's USB events, in a debugging build */
#if IS_ENABLED(CONFIG_USB_GADGET_DWC2_OTG_TRACE)
#define HIBY_MENU_USBTRACE	"bootmenu_9=Test: USB trace=hiby usbtrace\0"
#else
#define HIBY_MENU_USBTRACE
#endif

#endif /* __CONFIG_HIBY_X1600_H__ */
