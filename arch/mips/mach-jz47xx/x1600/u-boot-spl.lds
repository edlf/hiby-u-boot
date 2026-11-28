/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * X1600 SPL: everything in the area the boot ROM loads the SPL into
 *
 * As the vendor SPL's linker script: the boot ROM header page and code
 * (start.o first), then rodata, data and the BSS right after them, all
 * in the cached area at CONFIG_SPL_TEXT_BASE that the ROM leaves usable
 * before DDR is up. IMAGE_MAX_SIZE (CONFIG_SPL_MAX_SIZE) covers the BSS
 * too: the image must end before the partition table at 0x5800 and the
 * BSS is kept inside the same bound.
 */

MEMORY { .spl_mem : ORIGIN = IMAGE_TEXT_BASE, LENGTH = IMAGE_MAX_SIZE }

OUTPUT_ARCH(mips)
ENTRY(_start)
SECTIONS
{
	. = ALIGN(4);
	.text : {
		__text_start = .;
		KEEP(*/start.o (.text))
		*(.text*)
		__text_end = .;
	} > .spl_mem

	. = ALIGN(4);
	.rodata : {
		*(SORT_BY_ALIGNMENT(SORT_BY_NAME(.rodata*)))
	} > .spl_mem

	. = ALIGN(4);
	.data : {
		*(SORT_BY_ALIGNMENT(.data*))
		*(SORT_BY_ALIGNMENT(.sdata*))
		. = ALIGN(8);
	} > .spl_mem

	__image_copy_end = .;
	__image_copy_len = __image_copy_end - __text_start;

	_image_binary_end = .;

	.bss (NOLOAD) : {
		__bss_start = .;
		*(.bss*)
		*(.sbss*)
		*(COMMON)
		. = ALIGN(4);
		__bss_end = .;
	} > .spl_mem

	.mdebug.abi32 : {
		KEEP(*(.mdebug.abi32))
	}

	/DISCARD/ : {
		*(.MIPS.abiflags)
		*(.MIPS.options)
		*(.options)
		*(.pdr)
		*(.reginfo)
		*(.eh_frame)
		*(.gnu.attributes)
	}
}
