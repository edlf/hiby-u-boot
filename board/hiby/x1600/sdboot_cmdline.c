// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players: the kernel's command line from cmdline.txt
 */

#include <vsprintf.h>
#include <linux/string.h>
#include <linux/types.h>
#include "sdboot.h"

static bool is_blank(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

int sdboot_cmdline(const char *text, unsigned int mem_mb, char *out)
{
	const char *p = text;
	bool line_start = true, has_mem = false;
	char *o = out;

	while (*p) {
		if (is_blank(*p)) {
			if (*p == '\n')
				line_start = true;
			p++;
			continue;
		}
		if (line_start && *p == '#') {
			while (*p && *p != '\n')
				p++;
			continue;
		}
		line_start = false;

		/* one argument; it may have blanks between double quotes */
		if (o != out)
			*o++ = ' ';
		if (!strncmp(p, "mem=", 4))
			has_mem = true;
		for (bool quoted = false; *p && (quoted || !is_blank(*p)); p++) {
			if (*p == '"')
				quoted = !quoted;
			/* a quote left open ends with its line */
			if (*p == '\n')
				break;
			*o++ = *p;
		}
	}
	*o = '\0';
	if (o == out)
		return -1;
	if (!has_mem)
		sprintf(o, " mem=%uM@0x0", mem_mb);
	return 0;
}
