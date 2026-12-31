/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * HiBy X1600 players: cmdline.txt of a system on the microSD card
 * (apart from sdboot.c so that test/sdboot_test.c can build it on a host)
 */

#ifndef __HIBY_SDBOOT_H__
#define __HIBY_SDBOOT_H__

#define SDBOOT_TEXT_MAX		2048	/* the file; Linux takes 4095 */
#define SDBOOT_CMDLINE_SIZE	(SDBOOT_TEXT_MAX + 32)	/* and " mem=" */

/*
 * The command line in @out (SDBOOT_CMDLINE_SIZE bytes) from the file's
 * @text (at most SDBOOT_TEXT_MAX): lines starting with '#' left out, all
 * white space, line ends included, made single spaces, and "mem=<@mem_mb>M@0x0"
 * added when there is no mem=. 0, or -1 when the text has no arguments.
 */
int sdboot_cmdline(const char *text, unsigned int mem_mb, char *out);

#endif
