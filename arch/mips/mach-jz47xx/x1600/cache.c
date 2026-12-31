// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 cache maintenance for DMA
 *
 * The X1600 has a 128 KiB L2 behind the 16 KiB L1 D-cache, and the
 * generic MIPS code leaves the L2 alone (it only maintains one with
 * CONFIG_MIPS_L2_CACHE, and could not find this one's line size from the
 * Config registers anyway). Data written for a DMA and only flushed from
 * L1 then sits dirty in L2: the device reads stale memory (USB sent old
 * descriptor bytes, whether it did depending on what L2 had evicted). A
 * DMA'd buffer, likewise, is read back stale from L2.
 *
 * So both directions go through L1 and then L2, with write-back and
 * invalidate as Ingenic's own code always does it for DMA. For an
 * invalidation that is safe where U-Boot uses it: a DMA buffer is clean
 * (flushed before the DMA starts, not written during it) by then.
 */

#include <cpu_func.h>
#include <asm/cacheops.h>
#include <asm/io.h>
#include <asm/mipsregs.h>
#include <asm/system.h>
#include <linux/bitops.h>
#include <linux/kernel.h>

#define LINE	32	/* L1 and L2 */

/*
 * Drain the write buffer: "sync" alone does not wait for the written-back
 * lines to reach memory on this core, an uncached load does (Ingenic's
 * __fast_iob(): sync, then lw $0 from KSEG1). Without it a DMA started
 * right after a flush could still read the old bytes: USB sent stale
 * descriptors unless something (a debug read of the buffer through
 * KSEG1) happened to drain it first.
 */
static inline void x1600_wbflush(void)
{
	sync();
	__raw_readl((void __iomem *)CKSEG1);
}

static void x1600_dcache_wbinv(ulong start, ulong stop)
{
	ulong addr;

	if (start >= stop)
		return;

	for (addr = start & ~(LINE - 1); addr < stop; addr += LINE)
		mips_cache(HIT_WRITEBACK_INV_D, (void *)addr);
	for (addr = start & ~(LINE - 1); addr < stop; addr += LINE)
		mips_cache(HIT_WRITEBACK_INV_SD, (void *)addr);
	x1600_wbflush();
}

void invalidate_dcache_range(ulong start, ulong stop)
{
	x1600_dcache_wbinv(start, stop);
}

void flush_dcache_range(ulong start, ulong stop)
{
	x1600_dcache_wbinv(start, stop);
}

/* Data out to memory, then the I-cache: code just written (loaded) */
void flush_cache(ulong start, ulong size)
{
	ulong addr, stop = start + size;

	if (!size)
		return;

	x1600_dcache_wbinv(start, stop);
	for (addr = start & ~(LINE - 1); addr < stop; addr += LINE)
		mips_cache(HIT_INVALIDATE_I, (void *)addr);
	sync();
	instruction_hazard_barrier();
}

/*
 * All of L1 by index, then the branch target buffer: for starting an OS,
 * whose code may come to lie where U-Boot's was. The same as the SPL's
 * x1600_spl_flush_cache_all() (spl.c; this file is not in the SPL).
 */
void x1600_flush_l1_all(void)
{
	ulong addr;

	for (addr = CKSEG0; addr < CKSEG0 + CONFIG_SYS_ICACHE_SIZE;
	     addr += CONFIG_SYS_ICACHE_LINE_SIZE) {
		mips_cache(INDEX_INVALIDATE_I, (void *)addr);
		mips_cache(INDEX_WRITEBACK_INV_D, (void *)addr);
	}
	x1600_wbflush();
	write_c0_config7(read_c0_config7() | BIT(1));
	instruction_hazard_barrier();
}
