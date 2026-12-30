/* SPDX-License-Identifier: GPL-2.0+ */

	.section .payload, "a", @progbits

	/* CRC32 and size of u-boot.bin */
	.balign	4
	.globl	zboot_crc
zboot_crc:
	.incbin	"payload.crc"

	.globl	zboot_payload
zboot_payload:
	.incbin	"u-boot.bin.lzma"
	.globl	zboot_payload_end
zboot_payload_end:
