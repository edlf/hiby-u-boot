// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy firmware packages (.upt): read the kernel and root fs out of one
 *
 * A .upt is an ISO 9660 image with Joliet names. Its ota_v<n>/ folder holds
 *
 *   ota_update.in          per image: img_name, img_size, img_md5
 *   ota_compatibility.in   compatibility=hiby_<model>_... (some packages
 *                          have none)
 *   <img>.NNNN.<md5>       the image in 512 KiB chunks, stored in no
 *                          particular order; the name carries the previous
 *                          chunk's MD5 (chunk 0's: the whole image's)
 *   ota_md5_<img>.<md5>    the MD5 of every chunk, one per line
 *
 * The images are xImage (the kernel) and rootfs.squashfs. Each chunk is
 * read straight to its place and checked against the list, and the whole
 * image against ota_update.in. The file is read through a callback,
 * so the parser can be run on a host against real packages.
 */

#include <malloc.h>
#include <vsprintf.h>
#include <image.h>		/* CHUNKSZ_MD5 */
#include <u-boot/md5.h>
#include <linux/ctype.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include "upt.h"

#define SECTOR		2048
#define CHUNK		SZ_512K
#define DIR_MAX		SZ_64K		/* ota_v<n>/ is about 18 KiB */
#define TEXT_MAX	SZ_8K		/* ota_update.in, a chunk list */

#define ISO_FLAG_DIR	0x02

static u32 le32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

/* a Joliet name (UCS-2, big endian) as ASCII, its ";1" dropped */
static void joliet_name(const u8 *s, int len, char *out, int size)
{
	int i, n = 0;

	for (i = 0; i + 1 < len && n < size - 1; i += 2)
		out[n++] = s[i] ? '?' : s[i + 1];
	out[n] = '\0';
	if (n > 2 && !strcmp(out + n - 2, ";1"))
		out[n - 2] = '\0';
}

/*
 * The next record of a directory held in @dir: 0 with @name, @lba, @size
 * and @flags, or -1 at the end. Records do not cross sectors.
 */
static int dir_next(const u8 *dir, u32 len, u32 *pos, char *name, int nsize,
		    u32 *lba, u32 *size, u8 *flags)
{
	while (*pos < len) {
		const u8 *r = dir + *pos;
		int rec = r[0], nlen;

		if (!rec) {
			*pos = (*pos / SECTOR + 1) * SECTOR;
			continue;
		}
		if (rec < 34 || *pos + rec > len)
			return -1;
		*pos += rec;
		nlen = r[32];
		if (33 + nlen > rec || (nlen == 1 && r[33] <= 1))
			continue;	/* "." and ".." */
		joliet_name(r + 33, nlen, name, nsize);
		*lba = le32(r + 2);
		*size = le32(r + 10);
		*flags = r[25];
		return 0;
	}
	return -1;
}

/* the entry of @dir whose name starts with @prefix */
static int dir_find(const u8 *dir, u32 len, const char *prefix, char *name,
		    int nsize, u32 *lba, u32 *size, u8 *flags)
{
	u32 pos = 0;

	while (!dir_next(dir, len, &pos, name, nsize, lba, size, flags))
		if (!strncmp(name, prefix, strlen(prefix)))
			return 0;
	return -ENOENT;
}

static int read_extent(struct upt *u, u32 lba, u32 len, void *buf)
{
	return u->read(u->ctx, (u64)lba * SECTOR, len, buf);
}

/* a small text file of the ota folder, NUL terminated, into @buf */
static int read_text(struct upt *u, const char *file, char *buf, u32 max)
{
	char name[UPT_NAME_MAX];
	u32 lba, size;
	u8 flags;
	int ret;

	ret = dir_find(u->dir, u->dir_len, file, name, sizeof(name), &lba,
		       &size, &flags);
	if (ret || strcmp(name, file) || flags & ISO_FLAG_DIR)
		return -ENOENT;
	if (size >= max)
		return -EFBIG;
	ret = read_extent(u, lba, size, buf);
	buf[size] = '\0';
	return ret;
}

/* "key=value" on its own line in @text, from @from on; NULL when absent */
static const char *text_value(const char *text, const char *key, char *out,
			      int size)
{
	const char *p = text;
	int klen = strlen(key), n;

	while ((p = strstr(p, key))) {
		if ((p == text || p[-1] == '\n') && p[klen] == '=') {
			p += klen + 1;
			for (n = 0; *p && *p != '\r' && *p != '\n' &&
				    n < size - 1; p++)
				out[n++] = *p;
			out[n] = '\0';
			return p;
		}
		p += klen;
	}
	return NULL;
}

/* the img_size and img_md5 that follow img_name=@img->name */
static int parse_image(const char *text, struct upt_image *img)
{
	const char *p = text;
	char val[64];

	while ((p = text_value(p, "img_name", val, sizeof(val)))) {
		if (strcmp(val, img->name))
			continue;
		if (!text_value(p, "img_size", val, sizeof(val)))
			return -EINVAL;
		img->size = simple_strtoul(val, NULL, 10);
		if (!text_value(p, "img_md5", val, sizeof(val)) ||
		    strlen(val) != 32 || !img->size)
			return -EINVAL;
		strcpy(img->md5, val);
		return 0;
	}
	return -ENOENT;
}

int upt_open(struct upt *u, upt_read_t read, void *ctx)
{
	u8 vd[SECTOR], flags;
	char name[UPT_NAME_MAX], *text;
	u32 root_lba = 0, root_len = 0, lba, size, sector;
	u8 *root;
	int ret;

	memset(u, 0, sizeof(*u));
	u->read = read;
	u->ctx = ctx;

	/* the volume descriptors: the Joliet one has the long names */
	for (sector = 16; sector < 32; sector++) {
		ret = read_extent(u, sector, SECTOR, vd);
		if (ret)
			return ret;
		if (memcmp(vd + 1, "CD001", 5) || vd[0] == 255)
			break;
		if (vd[0] == 2 && vd[88] == '%' && vd[89] == '/') {
			root_lba = le32(vd + 156 + 2);
			root_len = le32(vd + 156 + 10);
			break;
		}
	}
	if (!root_len || root_len > DIR_MAX)
		return -EINVAL;

	root = malloc(root_len);
	if (!root)
		return -ENOMEM;
	ret = read_extent(u, root_lba, root_len, root);
	if (!ret)
		ret = dir_find(root, root_len, "ota_v", name, sizeof(name),
			       &lba, &size, &flags);
	free(root);
	if (ret)
		return ret;
	if (!(flags & ISO_FLAG_DIR) || !size || size > DIR_MAX)
		return -EINVAL;

	u->dir = malloc(size);
	text = malloc(TEXT_MAX);
	if (!u->dir || !text) {
		ret = -ENOMEM;
		goto out;
	}
	u->dir_len = size;
	ret = read_extent(u, lba, size, u->dir);
	if (ret)
		goto out;

	ret = read_text(u, "ota_update.in", text, TEXT_MAX);
	if (ret)
		goto out;
	u->kernel.name = "xImage";
	u->rootfs.name = "rootfs.squashfs";
	ret = parse_image(text, &u->kernel);
	if (!ret)
		ret = parse_image(text, &u->rootfs);
	if (ret)
		goto out;

	ret = read_text(u, "ota_compatibility.in", text, TEXT_MAX);
	if (!ret)
		text_value(text, "compatibility", u->compat,
			   sizeof(u->compat));
	else if (ret == -ENOENT)
		ret = 0;
out:
	free(text);
	if (ret)
		upt_close(u);
	return ret;
}

void upt_close(struct upt *u)
{
	free(u->dir);
	u->dir = NULL;
}

static void md5_hex(const void *data, u32 len, char *hex)
{
	u8 sum[16];
	int i;

	md5_wd(data, len, sum, CHUNKSZ_MD5);
	for (i = 0; i < 16; i++)
		sprintf(hex + 2 * i, "%02x", sum[i]);
}

#if IS_ENABLED(CONFIG_HIBY_NO_RECOVERY)
int upt_stream(struct upt *u, const struct upt_image *img, u8 *buf,
	       upt_sink_t sink, void *ctx)
{
	char prefix[UPT_NAME_MAX], name[UPT_NAME_MAX], hex[33], *list;
	const char *want;
	u32 off, n, lba, size;
	MD5Context whole;
	u8 flags, sum[16];
	int i, k, ret;

	/* the chunks' MD5s, a line each */
	list = malloc(TEXT_MAX);
	if (!list)
		return -ENOMEM;
	snprintf(prefix, sizeof(prefix), "ota_md5_%s.%s", img->name, img->md5);
	ret = read_text(u, prefix, list, TEXT_MAX);
	if (ret) {
		printf("upt: no %s\n", prefix);
		goto out;
	}

	MD5Init(&whole);
	want = list;
	for (k = 0, off = 0; off < img->size; k++, off += n) {
		n = min_t(u32, img->size - off, CHUNK);
		snprintf(prefix, sizeof(prefix), "%s.%04d.", img->name, k);
		ret = dir_find(u->dir, u->dir_len, prefix, name, sizeof(name),
			       &lba, &size, &flags);
		if (ret || size != n || strlen(want) < 32) {
			printf("upt: chunk %s missing or of the wrong size\n",
			       prefix);
			ret = -EINVAL;
			goto out;
		}
		ret = read_extent(u, lba, n, buf);
		if (ret)
			goto out;
		md5_hex(buf, n, hex);
		if (strncmp(hex, want, 32)) {
			printf("upt: %s: MD5 mismatch\n", name);
			ret = -EBADMSG;
			goto out;
		}
		MD5Update(&whole, buf, n);
		ret = sink(ctx, off, buf, n);
		if (ret)
			goto out;
		want = strchr(want, '\n');
		want = want ? want + 1 : "";
	}

	MD5Final(sum, &whole);
	for (i = 0; i < 16; i++)
		sprintf(hex + 2 * i, "%02x", sum[i]);
	if (strcmp(hex, img->md5)) {
		printf("upt: %s: MD5 of the whole image differs\n", img->name);
		ret = -EBADMSG;
	}
out:
	free(list);
	return ret;
}
#else
int upt_load(struct upt *u, const struct upt_image *img, u8 *dest, u32 max)
{
	char prefix[UPT_NAME_MAX], name[UPT_NAME_MAX], hex[33], *list;
	const char *want;
	u32 off, n, lba, size;
	u8 flags;
	int k, ret;

	if (img->size > max)
		return -EFBIG;

	/* the chunks' MD5s, a line each */
	list = malloc(TEXT_MAX);
	if (!list)
		return -ENOMEM;
	snprintf(prefix, sizeof(prefix), "ota_md5_%s.%s", img->name, img->md5);
	ret = read_text(u, prefix, list, TEXT_MAX);
	if (ret) {
		printf("upt: no %s\n", prefix);
		goto out;
	}

	want = list;
	for (k = 0, off = 0; off < img->size; k++, off += n) {
		n = min_t(u32, img->size - off, CHUNK);
		snprintf(prefix, sizeof(prefix), "%s.%04d.", img->name, k);
		ret = dir_find(u->dir, u->dir_len, prefix, name, sizeof(name),
			       &lba, &size, &flags);
		if (ret || size != n || strlen(want) < 32) {
			printf("upt: chunk %s missing or of the wrong size\n",
			       prefix);
			ret = -EINVAL;
			goto out;
		}
		ret = read_extent(u, lba, n, dest + off);
		if (ret)
			goto out;
		md5_hex(dest + off, n, hex);
		if (strncmp(hex, want, 32)) {
			printf("upt: %s: MD5 mismatch\n", name);
			ret = -EBADMSG;
			goto out;
		}
		want = strchr(want, '\n');
		want = want ? want + 1 : "";
	}

	md5_hex(dest, img->size, hex);
	if (strcmp(hex, img->md5)) {
		printf("upt: %s: MD5 of the whole image differs\n", img->name);
		ret = -EBADMSG;
	}
out:
	free(list);
	return ret;
}
#endif
