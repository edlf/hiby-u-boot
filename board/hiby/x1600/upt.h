/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * HiBy firmware packages (.upt), upt.c
 */

#ifndef __HIBY_UPT_H__
#define __HIBY_UPT_H__

#include <linux/types.h>

#define UPT_NAME_MAX	80

/* read @len bytes at @off of the package into @buf: 0, or -ve */
typedef int (*upt_read_t)(void *ctx, u64 off, u32 len, void *buf);

struct upt_image {
	const char *name;	/* "xImage", "rootfs.squashfs" */
	u32 size;
	char md5[33];
};

struct upt {
	upt_read_t read;
	void *ctx;
	u8 *dir;		/* the ota_v<n>/ directory */
	u32 dir_len;
	char compat[64];	/* compatibility=..., empty when there is none */
	struct upt_image kernel, rootfs;
};

/* 0 with the images' sizes and MD5s, or -ve; upt_close() after success */
int upt_open(struct upt *u, upt_read_t read, void *ctx);
void upt_close(struct upt *u);

/* @img assembled at @dest (at most @max bytes) and checked */
int upt_load(struct upt *u, const struct upt_image *img, u8 *dest, u32 max);

/*
 * @img in order, one checked chunk (UPT_CHUNK bytes, less at the end) at a
 * time in @buf, each handed to @sink (0, or -ve to stop). The image as a
 * whole is known to be good only once this returns 0. (Instead of
 * upt_load() with CONFIG_HIBY_NO_RECOVERY.)
 */
#define UPT_CHUNK	0x80000

typedef int (*upt_sink_t)(void *ctx, u32 off, u8 *data, u32 len);

int upt_stream(struct upt *u, const struct upt_image *img, u8 *buf,
	       upt_sink_t sink, void *ctx);

#endif
