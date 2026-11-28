// SPDX-License-Identifier: GPL-2.0+
/*
 * X1600 SPL: DDR controller and Innosilicon DDR PHY
 *
 * Ported from the vendor U-Boot 2013.07 SDK as the HiBy R1's SPL is built
 * (arch/mips/cpu/xburst/ddr_innophy_x1600.c and x1600/check_socid.c with
 * hiby_x1600_common.h: CONFIG_X1600_SOCID_TABLE, DDR2 or LPDDR2 KGD,
 * no CONFIG_DDR_DLL_RESET_EN), keeping the SDK's register writes, values
 * and delays in their order. Left out: the SDK's debug output and the
 * code its configuration does not build (ZQ calibration, write leveling,
 * software training, the DDR test).
 *
 * The parameters per chip are the SDK's generated table
 * (spl_ddr_params.h); the chip is picked from the SoC ID in eFuse, or
 * from the DDR ID word the burner may write into the SPL header.
 */

#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/kernel.h>
#include <mach/x1600.h>
#include <mach/x1600_spl.h>

/* asm/ddr_innophy.h (CONFIG_X1600) */
struct ddr_reg_header {
	unsigned char name[32];
	unsigned int id;	/* DDR ID: type << 6 | vendor << 3 | capacity */
	unsigned int type;	/* enum ddr_type */
	unsigned int freq;
};

struct ddr_reg_value {
	struct ddr_reg_header h;
	unsigned int DDRC_CFG_VALUE;
	unsigned int DDRC_CTRL_VALUE;
	unsigned int DDRC_DLMR_VALUE;
	unsigned int DDRC_DDLP_VALUE;
	unsigned int DDRC_MMAP0_VALUE;
	unsigned int DDRC_MMAP1_VALUE;
	unsigned int DDRC_REFCNT_VALUE;
	unsigned int DDRC_TIMING1_VALUE;
	unsigned int DDRC_TIMING2_VALUE;
	unsigned int DDRC_TIMING3_VALUE;
	unsigned int DDRC_TIMING4_VALUE;
	unsigned int DDRC_TIMING5_VALUE;
	unsigned int DDRC_TIMING6_VALUE;
	unsigned int DDRC_AUTOSR_EN_VALUE;
	unsigned int DDRP_MEMCFG_VALUE;
	unsigned int DDRP_CL_VALUE;
	unsigned int DDRP_CWL_VALUE;
	unsigned int DDR_MR0_VALUE;
	unsigned int DDR_MR1_VALUE;
	unsigned int DDR_MR2_VALUE;
	unsigned int DDR_MR3_VALUE;
	unsigned int DDR_MR10_VALUE;
	unsigned int DDR_MR11_VALUE;
	unsigned int DDR_MR63_VALUE;
	unsigned int DDR_CHIP_0_SIZE;
	unsigned int DDR_CHIP_1_SIZE;
	unsigned int REMMAP_ARRAY[5];
};

/* the board's DDR chips: the R1's SoC-ID table, the R3 Pro II's one chip */
#if IS_ENABLED(CONFIG_TARGET_HIBY_R3PROII)
#include "spl_ddr_params_r3proii.h"
#else
#include "spl_ddr_params.h"
#endif

/* include/ddr/ddr_params.h */
enum ddr_type { DDR3, LPDDR, LPDDR2, LPDDR3, DDR2, VARIABLE, UNKOWN };

/* DDR controller (DDRC_BASE) */
#define DDRC_STATUS		0x0
#define DDRC_CFG		0x4
#define DDRC_CTRL		0x8
#define DDRC_LMR		0xc
#define DDRC_REFCNT		0x18
#define DDRC_DLP		0xbc
#define DDRC_TIMING(n)		(0x60 + 4 * ((n) - 1))
#define DDRC_REMAP(n)		(0x9c + 4 * ((n) - 1))
#define DDRC_AUTOSR_EN		0x304
#define DDRC_AUTOSR_CNT		0x308

#define DDRC_CTRL_CKE		BIT(1)
#define DDRC_LMR_START		BIT(0)
#define DDRC_LMR_CMD_LMR	(2 << 3)
#define DDRC_DDLP_LPEN		BIT(0)
#define DDRC_DDLP_FPD		BIT(1)
#define DDRC_DDLP_FSR		BIT(2)

/* CONFIG_DDR_AUTO_SELF_REFRESH_CNT (x1600_base_common.h) */
#define DDR_AUTOSR_CNT		257

/* Innosilicon PHY (DDRC_BASE + DDR_PHY_OFFSET = 0xb3011000) */
#define PHY_BASE		0xb3011000
#define PHY_RST			0x000
#define PHY_MEM_CFG		0x004
#define PHY_TRAINING_CTRL	0x008
#define PHY_CL			0x014
#define PHY_AL			0x018
#define PHY_CWL			0x01c
#define PHY_DQ_WIDTH		0x07c
#define PHY_PLL_FBDIV		0x080
#define PHY_PLL_CTRL		0x084
#define PHY_PLL_PDIV		0x088
#define PHY_PLL_LOCK		0x108
#define PHY_CALIB_DONE		0x10c
#define PHY_CALIB_AL		(0x74 << 2)
#define PHY_CALIB_AH		(0x75 << 2)

#define PHY_DQ_WIDTH_DQ_L	BIT(0)
#define PHY_DQ_WIDTH_DQ_H	BIT(1)
#define PHY_PLL_CTRL_PLLPDEN	BIT(1)
#define PHY_TRAINING_DSACE_START BIT(0)
#define PHY_TRAINING_DSCSE_BP	BIT(1)
#define PHY_CALIB_DONE_LDQCFA	BIT(0)
#define PHY_CALIB_DONE_HDQCFA	BIT(1)

/* DDR APB: PHY init start/done (APB_BASE 0xb3012000 + 0x8c) */
#define DDR_APB_PHY_INIT	0xb301208c

/* eFuse: SoC ID word (check_socid.c) */
#define EFUSE_CTRL		0x0
#define EFUSE_CFG		0x4
#define EFUSE_STATE		0x8
#define EFUSE_DATA		0xc
#define SOCINFO_ADDR		0x2b

#define DDR_CHIP_ID(vendor, type, capacity) \
	((type) << 6 | (vendor) << 3 | (capacity))

static const struct ddr_reg_value *ddr;
static int ddr_type;

static u32 ddrc_readl(unsigned int reg)
{
	return readl((void __iomem *)DDRC_BASE + reg);
}

static void ddrc_writel(u32 val, unsigned int reg)
{
	writel(val, (void __iomem *)DDRC_BASE + reg);
}

static u32 phy_readl(unsigned int reg)
{
	return readl((void __iomem *)PHY_BASE + reg);
}

static void phy_writel(u32 val, unsigned int reg)
{
	writel(val, (void __iomem *)PHY_BASE + reg);
}

/* check_socid.c: read_socid() */
static unsigned int read_socid(void)
{
	void __iomem *efuse = (void __iomem *)EFUSE_BASE;

	writel(0x2 << 20 | 0x5 << 16, efuse + EFUSE_CFG);
	writel(0, efuse + EFUSE_CTRL);
	writel(SOCINFO_ADDR << 21 | 2 << 16 | BIT(0), efuse + EFUSE_CTRL);
	while (!(readl(efuse + EFUSE_STATE) & BIT(0)))
		;

	return readl(efuse + EFUSE_DATA) & 0xffff;
}

/* check_socid.c: the known X1600-family SoC IDs (CONFIG_X1600_SOCID_TABLE) */
static const struct {
	u16 socid;
	const char *name;
} x1600_soc_table[] = {
	{ 0x1b00, "X1600"   },
	{ 0x0a00, "X1600E"  },
	{ 0x4b00, "X1600N"  },
	{ 0x4a00, "X1600EN" },
	{ 0x4900, "X1600HN" },
	{ 0x6500, "X1600MN" },
	{ 0x1b01, "X1660"   },
	{ 0x4600, "X1660L"  },
};

/* get_ddr_params_socid(): the eFuse DDR ID, for a known SoC only */
static int get_ddr_params_socid(void)
{
	unsigned int socid = read_socid(), ddrid;
	int i;

	if (!socid)
		return -1;

	ddrid = DDR_CHIP_ID(socid >> 11 & 0x7, socid >> 14 & 0x1,
			    socid >> 8 & 0x7);

	for (i = 0; i < ARRAY_SIZE(x1600_soc_table); i++)
		if (x1600_soc_table[i].socid == socid)
			break;
	if (i == ARRAY_SIZE(x1600_soc_table))
		return -1;

	x1600_spl_puts("SOC: ");
	x1600_spl_puts(x1600_soc_table[i].name);
	x1600_spl_puts("\n");

	for (i = 0; i < ARRAY_SIZE(supported_ddr_reg_values); i++) {
		if ((ddrid & ~(0x7 << 3)) ==
		    (supported_ddr_reg_values[i].h.id & ~(0x7 << 3))) {
			ddr = &supported_ddr_reg_values[i];
			return 0;
		}
	}

	return -1;
}

/*
 * get_ddr_params_normal(): the DDR ID word at offset 128 of the SPL as
 * loaded (low and high half equal), which the burner may write. With no
 * match this leaves the last entry, as the SDK's loop does.
 */
static void get_ddr_params_normal(void)
{
	u32 burned = readl((void __iomem *)(CONFIG_SPL_TEXT_BASE + 128));
	int i;

	burned &= 0xffff;
	for (i = 0; i < ARRAY_SIZE(supported_ddr_reg_values); i++) {
		ddr = &supported_ddr_reg_values[i];
		if ((burned & ~(0x7 << 3)) == (ddr->h.id & ~(0x7 << 3)))
			break;
	}
}

static void get_ddr_params(void)
{
	if (ARRAY_SIZE(supported_ddr_reg_values) == 1)
		ddr = &supported_ddr_reg_values[0];
	else if (get_ddr_params_socid() < 0)
		get_ddr_params_normal();
}

static void ddrp_pll_init(void)
{
	u32 val;

	val = phy_readl(PHY_PLL_FBDIV);
	val &= ~0xff;
	val |= 0x10;
	phy_writel(val, PHY_PLL_FBDIV);

	phy_writel(phy_readl(PHY_PLL_CTRL) | PHY_PLL_CTRL_PLLPDEN,
		   PHY_PLL_CTRL);

	val = phy_readl(PHY_PLL_PDIV);
	val &= ~0xff;
	val |= 0x24;
	phy_writel(val, PHY_PLL_PDIV);

	udelay(5);
	phy_writel(phy_readl(PHY_PLL_CTRL) & ~PHY_PLL_CTRL_PLLPDEN,
		   PHY_PLL_CTRL);
	udelay(5);

	while (!(phy_readl(PHY_PLL_LOCK) & BIT(3)))
		;
	udelay(5);
	while (!(readl((void __iomem *)DDR_APB_PHY_INIT) & BIT(2)))
		;
	udelay(5);
	udelay(5);
}

static void ddrp_cfg(void)
{
	u32 val;

	/* reset the digital and analog core */
	val = phy_readl(PHY_RST);
	phy_writel(0, PHY_RST);
	mdelay(1);
	phy_writel(val, PHY_RST);
	mdelay(1);

	phy_writel(PHY_DQ_WIDTH_DQ_H | PHY_DQ_WIDTH_DQ_L, PHY_DQ_WIDTH);
	phy_writel(ddr->DDRP_MEMCFG_VALUE, PHY_MEM_CFG);

	val = phy_readl(PHY_CL);
	val &= ~0xf;
	val |= ddr->DDRP_CL_VALUE;
	phy_writel(val, PHY_CL);

	val = phy_readl(PHY_CWL);
	val &= ~0xf;
	val |= ddr->DDRP_CWL_VALUE;
	phy_writel(val, PHY_CWL);

	val = phy_readl(PHY_AL);
	val &= ~0xf;
	phy_writel(val, PHY_AL);

	/* bypass the SDLL */
	val = phy_readl(0x15 << 2);
	val &= ~0xff;
	val |= 0x18;
	phy_writel(val, 0x15 << 2);

	val = phy_readl(0x14 << 2);
	val |= 0x10;
	phy_writel(val, 0x14 << 2);

	/* the SDK: "reserve, read only" */
	ddrc_writel(ddrc_readl(DDRC_CTRL) & ~BIT(20), DDRC_CTRL);
}

static void ddrp_auto_calibration(void)
{
	u32 reg = phy_readl(PHY_TRAINING_CTRL);
	unsigned int timeout = 0xffffff;
	u32 c0, c1, tmp;

	reg &= ~PHY_TRAINING_DSCSE_BP;
	reg |= PHY_TRAINING_DSACE_START;
	phy_writel(reg, PHY_TRAINING_CTRL);

	/* LDQCFA and HDQCFA, not the failure bit 4 */
	while (!((phy_readl(PHY_CALIB_DONE) & 0x13) ==
		 (PHY_CALIB_DONE_HDQCFA | PHY_CALIB_DONE_LDQCFA)) && --timeout)
		udelay(1);

	phy_writel(0, PHY_TRAINING_CTRL);
	mdelay(5);
	reg = phy_readl(PHY_TRAINING_CTRL);
	reg &= ~1;
	phy_writel(reg, PHY_TRAINING_CTRL);

	/* read DQS gate cycle select: one more than the later byte lane's */
	c0 = (phy_readl(PHY_CALIB_AL) >> 4) & 0x7;
	c1 = (phy_readl(PHY_CALIB_AH) >> 4) & 0x7;

	tmp = phy_readl(0xa << 2);
	tmp &= ~(7 << 1);
	tmp |= (max(c0, c1) + 1) << 1;
	phy_writel(tmp, 0xa << 2);

	tmp = phy_readl(0x1 << 2);
	tmp |= BIT(6);
	phy_writel(tmp, 0x1 << 2);
}

static void reset_controller(void)
{
	ddrc_writel(0xf << 20, DDRC_CTRL);
	mdelay(5);
	/* 1 in [23] keeps dfi_rst_n low */
	ddrc_writel(0x8 << 20, DDRC_CTRL);
	mdelay(5);
}

static void ddrc_prev_init(void)
{
	int i;

	ddrc_writel(ddr->DDRC_TIMING1_VALUE, DDRC_TIMING(1));
	ddrc_writel(ddr->DDRC_TIMING2_VALUE, DDRC_TIMING(2));
	ddrc_writel(ddr->DDRC_TIMING3_VALUE, DDRC_TIMING(3));
	ddrc_writel(ddr->DDRC_TIMING4_VALUE, DDRC_TIMING(4));
	ddrc_writel(ddr->DDRC_TIMING5_VALUE, DDRC_TIMING(5));
	ddrc_writel(ddr->DDRC_TIMING6_VALUE, DDRC_TIMING(6));

	ddrc_writel(ddr->DDRC_MMAP0_VALUE, DDRC_MMAP0);
	ddrc_writel(ddr->DDRC_MMAP1_VALUE, DDRC_MMAP1);

	/* no self-refresh or refresh while initialising */
	ddrc_writel(0, DDRC_AUTOSR_EN);
	ddrc_writel(0, DDRC_AUTOSR_CNT);
	ddrc_writel(0, DDRC_REFCNT);

	for (i = 0; i < ARRAY_SIZE(ddr->REMMAP_ARRAY); i++)
		ddrc_writel(ddr->REMMAP_ARRAY[i], DDRC_REMAP(i + 1));
}

#define DDR3_LMR_MR(mr) \
	(ddr->DDRC_DLMR_VALUE | 0x1 | (2 << 3) | (((mr) & 0xffff) << 12) | \
	 ((((mr) >> 16) & 0x7) << 8))
#define LPDDR2_LMR_MR(mr) \
	(ddr->DDRC_DLMR_VALUE | DDRC_LMR_START | DDRC_LMR_CMD_LMR | \
	 (((mr) & 0xff) << 24) | ((((mr) >> 8) & 0xff) << 16))
#define DDR2_LMR_MR(mr) \
	(ddr->DDRC_DLMR_VALUE | DDRC_LMR_START | DDRC_LMR_CMD_LMR | \
	 ((((mr) >> 13) & 0x3) << 8) | (((mr) & 0x1fff) << 12))

static void ddrc_dfi_init(void)
{
	void __iomem *phy_init = (void __iomem *)DDR_APB_PHY_INIT;

	writel(1, phy_init);	/* start high */
	writel(0, phy_init);	/* start low */
	while (!(readl(phy_init) & BIT(1)))	/* DFI init complete */
		;

	/* dfi_reset_n high */
	ddrc_writel(ddrc_readl(DDRC_CTRL) & ~BIT(23), DDRC_CTRL);

	udelay(500);	/* DDR3: 500 us before CKE; LPDDR2/3: 100 ns */

	ddrc_writel(ddr->DDRC_CFG_VALUE, DDRC_CFG);
	ddrc_writel(DDRC_CTRL_CKE, DDRC_CTRL);

	if (ddr_type == DDR3) {
		udelay(100);	/* tXPR from CKE high to the first MRS */
		ddrc_writel(DDR3_LMR_MR(ddr->DDR_MR0_VALUE), DDRC_LMR);
		udelay(100);
		ddrc_writel(DDR3_LMR_MR(ddr->DDR_MR1_VALUE), DDRC_LMR);
		udelay(100);
		ddrc_writel(DDR3_LMR_MR(ddr->DDR_MR2_VALUE), DDRC_LMR);
		udelay(100);
		ddrc_writel(DDR3_LMR_MR(ddr->DDR_MR3_VALUE), DDRC_LMR);
		udelay(100);
		ddrc_writel(ddr->DDRC_DLMR_VALUE | (0x4 << 3) | 0x1, DDRC_LMR);
		udelay(100);
	} else if (ddr_type == LPDDR2) {
		udelay(200);	/* CKE high to the first command */
		ddrc_writel(7 << 8 | 1 << 0, DDRC_LMR);	/* precharge all */
		mdelay(1);
		ddrc_writel(LPDDR2_LMR_MR(ddr->DDR_MR63_VALUE), DDRC_LMR);
		mdelay(1);
		ddrc_writel(LPDDR2_LMR_MR(ddr->DDR_MR10_VALUE), DDRC_LMR);
		mdelay(1);
		ddrc_writel(LPDDR2_LMR_MR(ddr->DDR_MR1_VALUE), DDRC_LMR);
		mdelay(1);
		ddrc_writel(LPDDR2_LMR_MR(ddr->DDR_MR2_VALUE), DDRC_LMR);
		mdelay(1);
		ddrc_writel(LPDDR2_LMR_MR(ddr->DDR_MR3_VALUE), DDRC_LMR);
		mdelay(1);
	} else {
		/* DDR2 (and LPDDR) */
		udelay(1);
		ddrc_writel(7 << 8 | 1 << 0, DDRC_LMR);	/* precharge all */

		if (ddr->h.id == 0x65) {
			/* LVDDR2_A3L28E40BGD */
			ddrc_writel(DDR2_LMR_MR(ddr->DDR_MR0_VALUE), DDRC_LMR);
			mdelay(1);
			ddrc_writel(DDR2_LMR_MR(ddr->DDR_MR1_VALUE) | 0x1000000,
				    DDRC_LMR);
			mdelay(1);
			ddrc_writel(0x80211, DDRC_LMR);
			mdelay(1);
			ddrc_writel(0x1fff211, DDRC_LMR);
			mdelay(1);
		} else {
			ddrc_writel(DDR2_LMR_MR(ddr->DDR_MR1_VALUE), DDRC_LMR);
			mdelay(1);
			ddrc_writel(DDR2_LMR_MR(ddr->DDR_MR0_VALUE), DDRC_LMR);
			mdelay(1);
		}
		ddrc_writel(7 << 8 | 1 << 0, DDRC_LMR);	/* precharge all */
		udelay(100);

		/* two auto refreshes */
		ddrc_writel(1 << 3 | 1 << 0, DDRC_LMR);
		udelay(100);
		ddrc_writel(1 << 3 | 1 << 0, DDRC_LMR);
		udelay(100);
	}
}

static void ddrc_post_init(void)
{
	/* auto refresh only after the PHY training */
	ddrc_writel(ddr->DDRC_REFCNT_VALUE, DDRC_REFCNT);
	ddrc_writel(ddrc_readl(DDRC_CTRL) |
		    (ddr->DDRC_CTRL_VALUE & (1 << 2 | 1 << 11 | 0xf << 12)),
		    DDRC_CTRL);
}

/* sdram_init() */
void x1600_spl_sdram_init(void)
{
	get_ddr_params();

	ddr_type = ddr->h.type;
	switch (ddr_type) {
	case DDR3:
	case LPDDR:
	case LPDDR2:
	case LPDDR3:
	case DDR2:
		break;
	default:
		x1600_spl_hang(X1600_SPL_HANG_DDR_TYPE);
	}

	x1600_spl_puts("DDR: ");
	x1600_spl_puts((const char *)ddr->h.name);
	x1600_spl_puts("\n");

	x1600_spl_ddr_clk_set(ddr->h.freq);
	x1600_spl_ddr_reset_dll();

	reset_controller();

	ddrc_writel(0, DDRC_AUTOSR_EN);

	ddrp_cfg();
	ddrp_pll_init();
	ddrc_prev_init();
	ddrc_dfi_init();

	/*
	 * The PHY's own training: the controller must stay quiet on the DFI
	 * (no auto refresh or self-refresh) until it is done.
	 */
	ddrp_auto_calibration();
	ddrc_post_init();

	ddrc_writel(DDR_AUTOSR_CNT, DDRC_AUTOSR_CNT);
	ddrc_writel(1, DDRC_AUTOSR_EN);

	ddrc_writel(ddrc_readl(DDRC_DLP) | DDRC_DDLP_FSR | DDRC_DDLP_FPD |
		    DDRC_DDLP_LPEN, DDRC_DLP);
}

/* get_ddr_size() */
unsigned int x1600_spl_ddr_size_mb(void)
{
	return ddr->DDR_CHIP_0_SIZE >> 20;
}
