// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 common routines
 *
 * Only U-Boot proper: the vendor SPL brings up the PLLs and DDR, loads
 * u-boot.bin from SPI NAND to CONFIG_TEXT_BASE, flushes the caches and
 * jumps to it.
 */

#include <init.h>
#include <phys2bus.h>
#include <asm/addrspace.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <linux/delay.h>
#include <linux/sizes.h>
#include <mach/x1600.h>

DECLARE_GLOBAL_DATA_PTR;

/*
 * DDRC_MMAPn: base address [15:8] and address mask [7:0] in 16 MiB
 * units. A chip select the SPL left unmapped has a zero mask.
 */
static phys_size_t mmap_size(u32 mmap)
{
	u32 mask = mmap & 0xff;

	if (!mask)
		return 0;
	return (phys_size_t)((~mask & 0xff) + 1) << 24;
}

int dram_init(void)
{
	void __iomem *ddrc = (void __iomem *)DDRC_BASE;

	gd->ram_size = mmap_size(readl(ddrc + DDRC_MMAP0)) +
		       mmap_size(readl(ddrc + DDRC_MMAP1));
	if (!gd->ram_size) {
		printf("DRAM: no size in DDRC_MMAP, assuming 32 MiB\n");
		gd->ram_size = SZ_32M;
	}

	return 0;
}

/* Stay within KSEG0 (the low 256 MiB) */
phys_addr_t board_get_usable_ram_top(phys_size_t total_size)
{
	return gd->ram_base + min_t(phys_size_t, gd->ram_size, SZ_256M);
}

int print_cpuinfo(void)
{
	printf("CPU:   Ingenic X1600 @ %lu MHz (AHB2 %lu MHz, APB %lu MHz)\n",
	       x1600_cpu_get_rate() / 1000000,
	       x1600_h2clk_get_rate() / 1000000,
	       x1600_pclk_get_rate() / 1000000);
	return 0;
}

/*
 * The ADC uclass's poll step (an ARM busy loop elsewhere): microseconds
 * here, so its data_timeout_us is about 5 us per count.
 */
void sdelay(unsigned long loops)
{
	udelay(loops);
}

/*
 * DMA masters (the DWC2 gadget) take physical addresses; U-Boot hands
 * them KSEG0/KSEG1 ones.
 */
unsigned long phys_to_bus(unsigned long phys)
{
	return CPHYSADDR(phys);
}

unsigned long bus_to_phys(unsigned long bus)
{
	return CKSEG0ADDR(bus);
}
