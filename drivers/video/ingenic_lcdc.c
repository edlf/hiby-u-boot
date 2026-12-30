// SPDX-License-Identifier: GPL-2.0+
/*
 * Ingenic X1600 LCD controller: parallel RGB (TFT), RGB565 frame
 *
 * One frame descriptor that points at itself, as Linux's soc_fb does
 * for a TFT panel. The panel ("ingenic,panel") gives the timing
 * ("panel-timing"); probing it powers it up and sets it up, before the
 * controller starts; its backlight comes on once a frame has gone out.
 * Removal (before Linux) runs the same in reverse: backlight, controller,
 * then the panel, and the pixel clock pin low. With "ingenic,idle-pins-low"
 * (the HiBy R1, as its firmware 2.1) all the LCD pins are low from before
 * the panel powers up until it is set up, and again before it powers down.
 *
 * The frame and the descriptor are used through KSEG1 (uncached), so the
 * controller's DMA reads what the CPU wrote without cache maintenance;
 * the L2 cache is not otherwise handled on this SoC. Register sequence
 * from the vendor U-Boot's HiBy display code
 * (board/ingenic/hiby_x1600/display.c) and soc_fb.c.
 */

#include <backlight.h>
#include <dm.h>
#include <errno.h>
#include <panel.h>
#include <video.h>
#include <asm/addrspace.h>
#include <asm/io.h>
#include <dm/device-internal.h>
#include <dm/device_compat.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <mach/x1600.h>

#define LCDC_FRM_DESC		0x1000
#define LCDC_FRM_START		0x1004
#define LCDC_CTRL		0x2000
#define  LCDC_CTRL_GEN_STOP	BIT(4)
#define LCDC_CLR_ST		0x2008
#define LCDC_INT_EN		0x200c
#define LCDC_ST			0x2010
#define  LCDC_ST_STOPPED	BIT(7)
#define  LCDC_ST_UNDERRUN	BIT(8)
#define  LCDC_ST_FRM_DONE	BIT(17)
#define LCDC_CFG2		0x2014
#define LCDC_COM_CFG		0x8000
#define LCDC_TFT_HSYNC		0x9000
#define LCDC_TFT_VSYNC		0x9004
#define LCDC_TFT_HDE		0x9008
#define LCDC_TFT_VDE		0x900c
#define LCDC_TFT_CFG		0x9010

#define LPCDR_BIT26		BIT(26)	/* soc_fb's lpcdr_bit26, left at 0 */

/* RGB666 on the 24-bit bus: D2-D7, D10-D15, D18-D23, PCLK, VSYNC, HSYNC, DE */
#define TFT_PORT		0	/* PA */
#define TFT_PINS		0x0ffcfcfc
#define TFT_FUNC		0
#define PCLK_PIN		BIT(24)	/* PA24 */

#define START_WAIT_MS		300	/* soc_fb */
#define STOP_WAIT_MS		100

struct lcdc_desc {
	u32 next;	/* physical: this descriptor again */
	u32 addr;	/* physical: the frame */
	u32 stride;	/* pixels */
	u32 cfg;
	u32 ctrl;
};

#define DESC_CFG_RGB565		(2 << 19)
#define DESC_CTRL_BIT17		BIT(17)
#define DESC_SIZE		64

struct ingenic_lcdc_priv {
	void __iomem *base;
	struct udevice *panel;
	struct lcdc_desc *desc;	/* uncached */
	u16 *fb;		/* uncached */
	bool running;
	bool idle_low;		/* all pins low while the panel is not set up */
};

static void lcdc_writel(struct ingenic_lcdc_priv *priv, u32 reg, u32 val)
{
	writel(val, priv->base + reg);
}

static u32 lcdc_readl(struct ingenic_lcdc_priv *priv, u32 reg)
{
	return readl(priv->base + reg);
}

static u32 span(unsigned int start, unsigned int end)
{
	return (start & 0xfff) << 16 | (end & 0xfff);
}

static ofnode lcdc_panel_node(struct udevice *dev)
{
	return ofnode_parse_phandle(dev_ofnode(dev), "ingenic,panel", 0);
}

static int lcdc_setup(struct udevice *dev, const struct display_timing *t)
{
	struct ingenic_lcdc_priv *priv = dev_get_priv(dev);
	unsigned int hde = t->hsync_len.typ + t->hback_porch.typ;
	unsigned int vde = t->vsync_len.typ + t->vback_porch.typ;
	unsigned int htotal = hde + t->hactive.typ + t->hfront_porch.typ;
	unsigned int vtotal = vde + t->vactive.typ + t->vfront_porch.typ;
	u32 order = dev_read_u32_default(dev, "ingenic,color-order", 2);
	void __iomem *cpm = (void __iomem *)CPM_BASE;
	u32 val;
	int ret;

	clrbits_le32(cpm + CPM_CLKGR0, CPM_CLKGR_LCD);
	ret = x1600_cgu_set_rate(CPM_LPCDR, t->pixelclock.typ);
	if (ret) {
		dev_err(dev, "cannot set the pixel clock: %d\n", ret);
		return ret;
	}
	clrbits_le32(cpm + CPM_LPCDR, LPCDR_BIT26);

	if (priv->idle_low)
		x1600_pin_set_output(TFT_PORT, TFT_PINS, 0);
	else
		x1600_pin_set_func(TFT_PORT, TFT_PINS, TFT_FUNC);

	lcdc_writel(priv, LCDC_INT_EN, LCDC_ST_FRM_DONE | LCDC_ST_UNDERRUN |
		    LCDC_ST_STOPPED);
	lcdc_writel(priv, LCDC_CLR_ST, lcdc_readl(priv, LCDC_ST));
	lcdc_writel(priv, LCDC_CFG2, lcdc_readl(priv, LCDC_CFG2) | 0x30);

	/* RGB565 frame: no dithering; bits 6 and 5; interface 1 (TFT) */
	val = lcdc_readl(priv, LCDC_COM_CFG);
	val &= ~(BIT(4) | GENMASK(21, 16) | GENMASK(1, 0));
	val |= BIT(6) | BIT(5) | 1;
	lcdc_writel(priv, LCDC_COM_CFG, val);

	lcdc_writel(priv, LCDC_TFT_HSYNC, span(t->hsync_len.typ, htotal));
	lcdc_writel(priv, LCDC_TFT_VSYNC, span(t->vsync_len.typ, vtotal));
	lcdc_writel(priv, LCDC_TFT_HDE, span(hde, hde + t->hactive.typ));
	lcdc_writel(priv, LCDC_TFT_VDE, span(vde, vde + t->vactive.typ));

	/* levels active high, data on the rising edge, parallel 24-bit */
	lcdc_writel(priv, LCDC_TFT_CFG, (order & 7) << 19 | (order & 7) << 16);

	return 0;
}

static int lcdc_start(struct udevice *dev, unsigned int xres)
{
	struct ingenic_lcdc_priv *priv = dev_get_priv(dev);
	int i;

	priv->desc->next = CPHYSADDR(priv->desc);
	priv->desc->addr = CPHYSADDR(priv->fb);
	priv->desc->stride = xres;
	priv->desc->cfg = DESC_CFG_RGB565;
	priv->desc->ctrl = DESC_CTRL_BIT17;

	lcdc_writel(priv, LCDC_CLR_ST, LCDC_ST_FRM_DONE);
	lcdc_writel(priv, LCDC_FRM_DESC, CPHYSADDR(priv->desc));
	lcdc_writel(priv, LCDC_FRM_START, 1);
	priv->running = true;

	for (i = 0; i < START_WAIT_MS; i++) {
		if (lcdc_readl(priv, LCDC_ST) & LCDC_ST_FRM_DONE) {
			lcdc_writel(priv, LCDC_CLR_ST, LCDC_ST_FRM_DONE);
			return 0;
		}
		mdelay(1);
	}
	dev_err(dev, "no frame (ST 0x%08x)\n", lcdc_readl(priv, LCDC_ST));
	return -ETIMEDOUT;
}

static void lcdc_stop(struct ingenic_lcdc_priv *priv)
{
	int i;

	if (!priv->running)
		return;
	lcdc_writel(priv, LCDC_CTRL, LCDC_CTRL_GEN_STOP);
	for (i = 0; i < STOP_WAIT_MS; i++) {
		if (lcdc_readl(priv, LCDC_ST) & LCDC_ST_STOPPED)
			break;
		mdelay(1);
	}
	lcdc_writel(priv, LCDC_CLR_ST, lcdc_readl(priv, LCDC_ST));
	lcdc_writel(priv, LCDC_INT_EN, 0);
	priv->running = false;
}

/* Off: the controller stopped, then the panel and the pins in order */
static void lcdc_off(struct ingenic_lcdc_priv *priv, bool panel)
{
	lcdc_stop(priv);
	if (priv->idle_low)
		x1600_pin_set_output(TFT_PORT, TFT_PINS, 0);
	if (panel && priv->panel)
		device_remove(priv->panel, DM_REMOVE_NORMAL);
	if (!priv->idle_low)
		x1600_pin_set_output(TFT_PORT, PCLK_PIN, 0);
	setbits_le32((void __iomem *)CPM_BASE + CPM_CLKGR0, CPM_CLKGR_LCD);
}

static int ingenic_lcdc_probe(struct udevice *dev)
{
	struct video_uc_plat *plat = dev_get_uclass_plat(dev);
	struct video_priv *uc_priv = dev_get_uclass_priv(dev);
	struct ingenic_lcdc_priv *priv = dev_get_priv(dev);
	struct display_timing t;
	ofnode node;
	ulong fb_size;
	int ret;

	priv->base = dev_remap_addr(dev);
	if (!priv->base)
		return -EINVAL;
	priv->idle_low = dev_read_bool(dev, "ingenic,idle-pins-low");

	node = lcdc_panel_node(dev);
	ret = ofnode_decode_panel_timing(node, &t);
	if (ret) {
		dev_err(dev, "no panel timing\n");
		return ret;
	}

	/* the reserved frame, then the descriptor, both uncached */
	fb_size = ALIGN(t.hactive.typ * t.vactive.typ * 2, DESC_SIZE);
	plat->base = CKSEG1ADDR(plat->base);
	priv->fb = (u16 *)plat->base;
	priv->desc = (struct lcdc_desc *)(plat->base + fb_size);
	memset(priv->fb, 0, fb_size);

	uc_priv->xsize = t.hactive.typ;
	uc_priv->ysize = t.vactive.typ;
	uc_priv->bpix = VIDEO_BPP16;

	ret = lcdc_setup(dev, &t);
	if (ret)
		goto err_off;

	/* powers the panel up and sets it up */
	ret = uclass_get_device_by_ofnode(UCLASS_PANEL, node, &priv->panel);
	if (ret) {
		dev_err(dev, "no panel: %d\n", ret);
		goto err_off;
	}

	if (priv->idle_low)
		x1600_pin_set_func(TFT_PORT, TFT_PINS, TFT_FUNC);

	ret = lcdc_start(dev, t.hactive.typ);
	if (ret)
		goto err_panel;

	ret = panel_enable_backlight(priv->panel);
	if (ret)
		dev_warn(dev, "backlight: %d\n", ret);

	return 0;

err_panel:
	lcdc_off(priv, true);
	return ret;
err_off:
	lcdc_off(priv, false);
	return ret;
}

static int ingenic_lcdc_remove(struct udevice *dev)
{
	struct ingenic_lcdc_priv *priv = dev_get_priv(dev);

	if (priv->panel)
		panel_set_backlight(priv->panel, BACKLIGHT_OFF);
	lcdc_off(priv, true);
	return 0;
}

/* The frame size, for the video uclass to reserve it before relocation */
static int ingenic_lcdc_bind(struct udevice *dev)
{
	struct video_uc_plat *plat = dev_get_uclass_plat(dev);
	struct display_timing t;
	int ret;

	ret = ofnode_decode_panel_timing(lcdc_panel_node(dev), &t);
	if (ret)
		return ret;

	plat->size = ALIGN(t.hactive.typ * t.vactive.typ * 2, DESC_SIZE) +
		     DESC_SIZE;
	return 0;
}

static const struct udevice_id ingenic_lcdc_ids[] = {
	{ .compatible = "ingenic,x1600-lcd" },
	{ }
};

U_BOOT_DRIVER(ingenic_lcdc) = {
	.name		= "ingenic_lcdc",
	.id		= UCLASS_VIDEO,
	.of_match	= ingenic_lcdc_ids,
	.bind		= ingenic_lcdc_bind,
	.probe		= ingenic_lcdc_probe,
	.remove		= ingenic_lcdc_remove,
	.priv_auto	= sizeof(struct ingenic_lcdc_priv),
	.flags		= DM_FLAG_OS_PREPARE,
};
