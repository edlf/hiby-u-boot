/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * Entry of u-boot-lzma.bin, see main.c
 *
 * The SPL loads the image to CONFIG_TEXT_BASE, where U-Boot proper has to
 * go, and jumps to its first byte. So the code up to the jump to
 * relocated runs away from its link address (branches only); it copies the
 * whole image to that address, clear of U-Boot proper, and goes on there.
 */

#include <asm/asm.h>
#include <asm/cacheops.h>
#include <asm/mipsregs.h>
#include <asm/regdef.h>

#define LINE	CONFIG_SYS_DCACHE_LINE_SIZE

	.set	noreorder

	.section .text.zboot_start, "ax", @progbits

	.globl	_start
	.ent	_start
_start:
	/* where this runs */
	bal	1f
	 nop
1:	addiu	s0, ra, -(1b - _start)

	/* the image, to where it is linked */
	la	t0, _start
	la	t1, __image_end
	move	t2, s0
2:	lw	t3, 0(t2)
	addiu	t2, t2, 4
	addiu	t0, t0, 4
	bne	t0, t1, 2b
	 sw	t3, -4(t0)

	la	a0, _start
	la	a1, __image_end
	bal	zboot_sync_code
	 nop

	la	t9, relocated
	jr	t9
	 nop

relocated:
	la	t0, __zbss_start
	la	t1, __zbss_end
3:	sw	zero, 0(t0)
	addiu	t0, t0, 4
	bne	t0, t1, 3b
	 nop

	la	sp, zboot_stack_end - 32
	move	fp, zero
	la	t9, zboot_main
	jr	t9
	 move	ra, zero
	.end	_start

/*
 * void zboot_sync_code(ulong start, ulong end)
 *
 * Makes what was just written there ready to run, as the SPL does before
 * it starts an image (arch/mips/mach-jz47xx/x1600/spl.c): the L1 caches by
 * address, then all of them by index, the write buffer drained (sync and
 * an uncached load) and the branch target buffer invalidated. The L2
 * serves instructions and data alike.
 */
	.globl	zboot_sync_code
	.ent	zboot_sync_code
zboot_sync_code:
	.set	push
	.set	mips32r2
	li	t0, ~(LINE - 1)
	and	t0, a0, t0
1:	cache	HIT_WRITEBACK_INV_D, 0(t0)
	cache	HIT_INVALIDATE_I, 0(t0)
	addiu	t0, t0, LINE
	sltu	t1, t0, a1
	bnez	t1, 1b
	 nop
	sync

	li	t0, 0x80000000
	li	t1, 0x80000000 + CONFIG_SYS_DCACHE_SIZE
2:	cache	INDEX_INVALIDATE_I, 0(t0)
	cache	INDEX_WRITEBACK_INV_D, 0(t0)
	addiu	t0, t0, LINE
	bne	t0, t1, 2b
	 nop

	sync
	li	t0, 0xa0000000
	lw	zero, 0(t0)
	nop
	mfc0	t0, CP0_CONFIG, 7
	ori	t0, t0, 2
	mtc0	t0, CP0_CONFIG, 7
	ehb
	jr.hb	ra
	 nop
	.set	pop
	.end	zboot_sync_code
