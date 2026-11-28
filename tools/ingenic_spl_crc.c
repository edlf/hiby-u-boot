// SPDX-License-Identifier: GPL-2.0+
/*
 * Fill in the Ingenic X1600 boot ROM header of an SPI NAND SPL image
 *
 * The header page itself (magic, NAND geometry, the "INGE" parameter
 * block at 0x100) is assembled into the SPL (arch/mips/mach-jz47xx/
 * x1600/spl_header.S). This sets what depends on the linked image, in the
 * order the vendor SDK's tools do it (tools/ingenic-tools/
 * spl_params_fixer_x1600.c, then spi_checksum.c with CONFIG_X1600):
 *
 *   0x104  image length rounded up to 512 (32-bit)
 *   0x009  crc7 of the image from 2048 to its end
 *   0x00c  image length (16-bit)
 *   0x00e  crc7 of 0x100..0x1ff
 *   0x00f  crc7 of 0x00..0x0e
 *
 * Usage: ingenic_spl_crc <u-boot-spl.bin>   (modified in place)
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* lib/crc7.c, built for the host (which has no u8) */
typedef uint8_t u8;
#include "../lib/crc7.c"

#define SKIP_SIZE	2048	/* header page: not in the image crc */
#define PARAMS_OFF	0x100
#define PARAMS_LEN	256
#define CRC_POS		9
#define LEN_POS		12
#define PARAMS_CRC_POS	14
#define HDR_CRC_POS	15
#define PARAMS_LEN_POS	(PARAMS_OFF + 4)

static const uint8_t magic[8] = {
	0x06, 0x05, 0x04, 0x03, 0x02, 0x55, 0xaa, 0x55
};

int main(int argc, char **argv)
{
	uint8_t *buf;
	FILE *f;
	long len;
	uint32_t rlen;

	if (argc != 2) {
		fprintf(stderr, "Usage: %s <u-boot-spl.bin>\n", argv[0]);
		return 1;
	}

	f = fopen(argv[1], "r+b");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	if (fseek(f, 0, SEEK_END) || (len = ftell(f)) < 0 ||
	    fseek(f, 0, SEEK_SET)) {
		perror(argv[1]);
		return 1;
	}
	if (len <= SKIP_SIZE || len > 0xffff) {
		fprintf(stderr, "%s: bad SPL size %ld (%d..65535)\n",
			argv[1], len, SKIP_SIZE + 1);
		return 1;
	}

	buf = malloc(len);
	if (!buf || fread(buf, 1, len, f) != (size_t)len) {
		fprintf(stderr, "%s: read failed\n", argv[1]);
		return 1;
	}
	if (memcmp(buf, magic, sizeof(magic)) ||
	    memcmp(buf + PARAMS_OFF, "INGE", 4)) {
		fprintf(stderr, "%s: no X1600 SPI NAND header\n", argv[1]);
		return 1;
	}

	/* spl_params_fixer: the length, rounded up to 512 */
	rlen = (len + 0x1ff) & ~0x1ffu;
	buf[PARAMS_LEN_POS + 0] = rlen;
	buf[PARAMS_LEN_POS + 1] = rlen >> 8;
	buf[PARAMS_LEN_POS + 2] = rlen >> 16;
	buf[PARAMS_LEN_POS + 3] = rlen >> 24;

	/* spi_checksum */
	buf[CRC_POS] = crc7(0, buf + SKIP_SIZE, len - SKIP_SIZE);
	buf[LEN_POS + 0] = len;
	buf[LEN_POS + 1] = len >> 8;
	buf[PARAMS_CRC_POS] = crc7(0, buf + PARAMS_OFF, PARAMS_LEN);
	buf[HDR_CRC_POS] = crc7(0, buf, HDR_CRC_POS);

	if (fseek(f, 0, SEEK_SET) || fwrite(buf, 1, len, f) != (size_t)len ||
	    fclose(f)) {
		fprintf(stderr, "%s: write failed\n", argv[1]);
		return 1;
	}

	printf("X1600 SPL: %ld bytes, crc7 0x%02x\n", len, buf[CRC_POS]);
	free(buf);
	return 0;
}
