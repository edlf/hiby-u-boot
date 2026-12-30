// SPDX-License-Identifier: GPL-2.0+
/*
 * u-boot-lzma.bin: U-Boot proper, LZMA packed, behind this stub
 *
 * It takes the place of u-boot.bin behind the SPL (at SPI NAND 0x6800),
 * which needs no change for it: the SPL loads the whole "uboot" partition
 * to CONFIG_TEXT_BASE and jumps there, to start.S. That moves the image out
 * of the way; here U-Boot proper is unpacked to CONFIG_TEXT_BASE, checked
 * and started, with everything else as the SPL left it.
 *
 * Linux never comes through here: the SPL starts it on its own.
 *
 * With a payload that does not unpack to what was built, it hangs, as a
 * damaged u-boot.bin would at best: holding Power turns the player off, and
 * without the fastboot key the SPL starts the system the next time.
 */

#include <linux/compiler.h>
#include <linux/kernel.h>
#include <linux/sizes.h>
#include <linux/types.h>

#include "LzmaDec.h"

#define LZMA_HEADER_SIZE	(LZMA_PROPS_SIZE + 8)	/* and the size, 64 bits */

/* start.S, payload.S, zboot.lds */
void zboot_sync_code(ulong start, ulong end);
extern const u32 zboot_crc[2];			/* CRC32, size */
extern const u8 zboot_payload[], zboot_payload_end[];
extern u8 zboot_dest[], _start[];

u8 zboot_stack[SZ_8K] __aligned(16);
asm(".globl zboot_stack_end\n"
    ".set zboot_stack_end, zboot_stack + 8192");

/* LzmaDec.c allocates once, the probabilities: 16 KiB with lzma's defaults */
static u8 probs[SZ_32K] __aligned(8);

static void *probs_alloc(ISzAllocPtr p, size_t size)
{
	return size <= sizeof(probs) ? probs : NULL;
}

static void probs_free(ISzAllocPtr p, void *address)
{
}

/* what LzmaDec.c and the compiler call */
void schedule(void)
{
}

void *memcpy(void *dest, const void *src, size_t n)
{
	const u8 *s = src;
	u8 *d = dest;

	while (n--)
		*d++ = *s++;
	return dest;
}

void *memset(void *dest, int c, size_t n)
{
	u8 *d = dest;

	while (n--)
		*d++ = c;
	return dest;
}

static u32 crc32_le(const u8 *p, u32 len)
{
	u32 crc = ~0;
	int i;

	while (len--) {
		crc ^= *p++;
		for (i = 0; i < 8; i++)
			crc = (crc >> 1) ^ (0xedb88320 & -(crc & 1));
	}
	return ~crc;
}

void __noreturn zboot_main(void)
{
	typedef void __noreturn (*image_entry_t)(void);
	const ISzAlloc alloc = { probs_alloc, probs_free };
	const u32 size = zboot_crc[1];
	SizeT in = zboot_payload_end - zboot_payload - LZMA_HEADER_SIZE;
	SizeT out = size;
	ELzmaStatus status;

	if (size > _start - zboot_dest ||
	    LzmaDecode(zboot_dest, &out, zboot_payload + LZMA_HEADER_SIZE, &in,
		       zboot_payload, LZMA_PROPS_SIZE, LZMA_FINISH_END,
		       &status, &alloc) != SZ_OK ||
	    out != size || crc32_le(zboot_dest, size) != zboot_crc[0])
		for (;;)
			;

	zboot_sync_code((ulong)zboot_dest, (ulong)zboot_dest + size);
	((image_entry_t)zboot_dest)();
}
