// SPDX-License-Identifier: GPL-2.0+
/*
 * Ingenic X1600 USB PHY, device only
 *
 * The PHY's controls are in the CPM (USBPCR, USBPCR1, OPCR); its tuning
 * registers are in their own block. As the vendor U-Boot's
 * otg_phy_init() for DEVICE_ONLY_MODE, with the HiBy additions
 * (arch/mips/cpu/xburst/x1600/clk.c there):
 *
 *  - VBUS and B-session always valid, as Ingenic's Linux PHY driver does
 *    in device-only mode, so a host that keeps the bus suspended does
 *    not end the session;
 *  - the tuning Linux's iphy_init_x1600() applies (squelch, HS
 *    termination, pre-emphasis, session and VBUS references).
 *
 * The board holds the PHY in reset early (x1600_usb_phy_hold_reset(),
 * arch/mips/mach-jz47xx/x1600/usb.c); init waits until the host has had
 * time to see the disconnect.
 */

#include <dm.h>
#include <generic-phy.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>

#define CPM_USBPCR1		0x48

#define USBPCR_USB_MODE		BIT(31)
#define USBPCR_IDPULLUP_MASK	(3 << 28)
#define USBPCR_VBUSVLDEXT	BIT(24)
#define USBPCR_VBUSVLDEXTSEL	BIT(23)
#define USBPCR_POR		BIT(22)
#define USBPCR_OTG_DISABLE	BIT(20)

#define USBPCR1_BVLD_REG	BIT(31)
#define USBPCR1_DPPULLDOWN	BIT(29)
#define USBPCR1_DMPULLDOWN	BIT(28)
#define USBPCR1_PORT_RST	BIT(21)

#define OPCR_USB_PHY_GATE	BIT(23)
#define OPCR_USB_SPENDN		BIT(7)

#define CPM_CLKGR_OTG		BIT(3)

#define PHY_HS_STRENGTH		0x40
#define PHY_RX_SQU_TRI		0x64
#define  PHY_RX_SQU_TRI_125MV	0x8

static void cpm_clrset(unsigned int reg, u32 clr, u32 set)
{
	clrsetbits_le32((void __iomem *)CPM_BASE + reg, clr, set);
}

struct x1600_usb_phy_priv {
	void __iomem *base;
};

static void phy_clrset8(struct x1600_usb_phy_priv *priv, unsigned int reg,
			u8 msk, u8 off, u8 val)
{
	u8 v = readb(priv->base + reg);

	v &= ~(msk << off);
	v |= val << off;
	writeb(v, priv->base + reg);
}

static int x1600_usb_phy_init(struct phy *phy)
{
	struct x1600_usb_phy_priv *priv = dev_get_priv(phy->dev);
	static const struct {
		u16 reg;
		u8 msk, off, val;
	} tune[] = {
		{ 0x11c, 0x1f, 0, 0x1c },	/* 45 ohm HS termination */
		{ 0x030, 0x07, 0, 0x07 },	/* pre-emphasis always on */
		{ 0x040, 0x07, 3, 0x07 },	/* HS pre-emphasis strength */
		{ 0x10c, 0x07, 0, 0x05 },	/* A session valid reference */
		{ 0x10c, 0x07, 3, 0x05 },	/* B session valid reference */
		{ 0x110, 0x07, 0, 0x05 },	/* VBUS valid reference */
		{ 0x110, 0x07, 3, 0x05 },	/* session end reference */
	};
	int i;

	x1600_usb_phy_wait_disconnect();

	cpm_clrset(CPM_CLKGR0, CPM_CLKGR_OTG, 0);
	cpm_clrset(CPM_OPCR, OPCR_USB_PHY_GATE, 0);
	cpm_clrset(CPM_USBPCR1, USBPCR1_DPPULLDOWN | USBPCR1_DMPULLDOWN, 0);

	/* device only, VBUS and B-session always valid */
	cpm_clrset(CPM_USBPCR, USBPCR_IDPULLUP_MASK | USBPCR_USB_MODE,
		   USBPCR_VBUSVLDEXT | USBPCR_VBUSVLDEXTSEL |
		   USBPCR_OTG_DISABLE);
	cpm_clrset(CPM_USBPCR1, 0, USBPCR1_BVLD_REG);

	/* reset */
	cpm_clrset(CPM_USBPCR, 0, USBPCR_POR);
	cpm_clrset(CPM_USBPCR1, 0, USBPCR1_PORT_RST);
	udelay(11);
	cpm_clrset(CPM_USBPCR, USBPCR_POR, 0);
	udelay(11);
	cpm_clrset(CPM_OPCR, 0, OPCR_USB_SPENDN);
	mdelay(1);
	udelay(1);
	cpm_clrset(CPM_USBPCR1, USBPCR1_PORT_RST, 0);

	/* tuning */
	phy_clrset8(priv, PHY_HS_STRENGTH, 0x7, 3, 0x7);
	cpm_clrset(CPM_USBPCR1, 0, USBPCR1_DPPULLDOWN | USBPCR1_DMPULLDOWN);
	phy_clrset8(priv, PHY_RX_SQU_TRI, 0xf, 3, PHY_RX_SQU_TRI_125MV);
	for (i = 0; i < ARRAY_SIZE(tune); i++)
		phy_clrset8(priv, tune[i].reg, tune[i].msk, tune[i].off,
			    tune[i].val);

	return 0;
}

/* Back in reset: D+ released, as at start */
static int x1600_usb_phy_exit(struct phy *phy)
{
	cpm_clrset(CPM_USBPCR, 0, USBPCR_POR);
	return 0;
}

static const struct phy_ops x1600_usb_phy_ops = {
	.init	= x1600_usb_phy_init,
	.exit	= x1600_usb_phy_exit,
};

static int x1600_usb_phy_probe(struct udevice *dev)
{
	struct x1600_usb_phy_priv *priv = dev_get_priv(dev);

	priv->base = dev_remap_addr(dev);
	return priv->base ? 0 : -EINVAL;
}

static const struct udevice_id x1600_usb_phy_ids[] = {
	{ .compatible = "ingenic,x1600-usb-phy" },
	{ }
};

U_BOOT_DRIVER(x1600_usb_phy) = {
	.name		= "x1600_usb_phy",
	.id		= UCLASS_PHY,
	.of_match	= x1600_usb_phy_ids,
	.ops		= &x1600_usb_phy_ops,
	.probe		= x1600_usb_phy_probe,
	.priv_auto	= sizeof(struct x1600_usb_phy_priv),
};
