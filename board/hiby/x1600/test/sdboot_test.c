// SPDX-License-Identifier: GPL-2.0+
/*
 * Host test of cmdline.txt's parsing (board/hiby/x1600/sdboot_cmdline.c)
 *
 *   cd board/hiby/x1600/test
 *   cc -Wall -fsanitize=address,undefined -Iinclude sdboot_test.c -o sdboot_test
 *   ./sdboot_test
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../sdboot_cmdline.c"

static int failed;

static void check(const char *text, const char *want)
{
	char *out = malloc(SDBOOT_CMDLINE_SIZE);	/* for the sanitizer */
	int ret = sdboot_cmdline(text, 64, out);

	if (want ? ret || strcmp(out, want) : !ret) {
		printf("FAILED: \"%.60s\" gave %d \"%.80s\"\n", text, ret, out);
		failed = 1;
	}
	free(out);
}

int main(void)
{
	static char big[SDBOOT_TEXT_MAX + 1], want[SDBOOT_CMDLINE_SIZE];

	check("", NULL);
	check(" \r\n\t\n", NULL);
	check("# only a comment", NULL);
	check("quiet", "quiet mem=64M@0x0");
	check("quiet\n", "quiet mem=64M@0x0");
	check("a  b\tc\r\nd\n\n", "a b c d mem=64M@0x0");
	check("# one\r\na\n  # two\nb #c\n", "a b #c mem=64M@0x0");
	check("a mem=32M b", "a mem=32M b");
	check("a rmem=1M", "a rmem=1M mem=64M@0x0");
	check("x=\"a  b\" c", "x=\"a  b\" c mem=64M@0x0");
	check("x=\"a b\nc", "x=\"a b c mem=64M@0x0");

	/* the longest file */
	memset(big, 'a', SDBOOT_TEXT_MAX);
	snprintf(want, sizeof(want), "%s mem=64M@0x0", big);
	check(big, want);

	printf(failed ? "FAILED\n" : "all as expected\n");
	return failed;
}
