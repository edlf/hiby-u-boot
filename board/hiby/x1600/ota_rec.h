/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * HiBy X1600 players: the "ota" record checks of the SPL
 *
 * Pure functions, shared with the host test (board/hiby/x1600/test/):
 * the section between the markers is the vendor SPL's
 * (common/spl/spl_sfc_nand_v2.c, "ota-record-check"), unchanged.
 * Needs strlen() and strncmp().
 */

#ifndef __HIBY_OTA_REC_H__
#define __HIBY_OTA_REC_H__

#define OTA_REC_LEN	128
#define OTA_BLOCK_SIZE	0x20000		/* sfc_erase_data() erases 128 KiB */

/* ota-record-check begin (pure, host-testable) */
static int ota_pad(unsigned char c)
{
	return c == ' ' || c == '\0' || c == '\n' || c == 0xff;
}

/* An erased record: all 0xff. */
static int ota_rec_blank(const char *buf)
{
	int i;

	for (i = 0; i < OTA_REC_LEN; i++)
		if ((unsigned char)buf[i] != 0xff)
			return 0;
	return 1;
}

/* Exactly @token, followed only by padding. */
static int ota_rec_is(const char *buf, const char *token)
{
	int i, n = strlen(token);

	if (strncmp(buf, token, n))
		return 0;
	for (i = n; i < OTA_REC_LEN; i++)
		if (!ota_pad(buf[i]))
			return 0;
	return 1;
}
/* ota-record-check end */

#endif /* __HIBY_OTA_REC_H__ */
