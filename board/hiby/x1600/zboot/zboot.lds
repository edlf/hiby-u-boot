/* SPDX-License-Identifier: GPL-2.0+ */
/* ZBOOT_BASE and zboot_dest come from the Makefile */

OUTPUT_ARCH(mips)
ENTRY(_start)

SECTIONS
{
	. = ZBOOT_BASE;

	.text : {
		*(.text.zboot_start)
		*(.text .text.*)
	}
	.data : ALIGN(16) {
		*(.rodata .rodata.*)
		*(.data .data.*)
		*(.sdata .sdata.*)
		. = ALIGN(4);
		KEEP(*(.payload))
		. = ALIGN(32);
	}
	__image_end = .;

	.bss (NOLOAD) : ALIGN(32) {
		__zbss_start = .;
		*(.bss .bss.*)
		*(.sbss .sbss.*)
		*(COMMON)
		. = ALIGN(32);
	}
	__zbss_end = .;

	/DISCARD/ : {
		*(.reginfo)
		*(.MIPS.*)
		*(.gnu.attributes)
		*(.comment)
		*(.note*)
		*(.pdr)
		*(.eh_frame*)
	}
}
