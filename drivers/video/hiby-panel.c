// SPDX-License-Identifier: GPL-2.0+
/*
 * HiBy X1600 players' LCD panels, parallel RGB, set up over a bit-banged
 * SPI; supplies VCCIO and VCC (the AXP2101's BLDO2 and BLDO1), at 3.0 V
 * for the LG35583 and 2.8 V for the ST7701S.
 *
 * "hiby,r1-panel": 480x800, an LG35583 or an ST7701S, told apart by the
 * voltage on an ADC channel (below 1000 mV: the LG35583); 16-bit SPI
 * words for the LG35583, 9-bit (D/C first) for the ST7701S. Powered as
 * the R1's lcd_lg35583 module of firmware 2.1 does it, and Linux's
 * panel-hiby.c. The LG35583: both supplies off in one write and for at
 * least 610 ms, VCCIO, CS high, VCC. The ST7701S: as the R3 Pro II's, but
 * for the reset pulse. The LCD pins are low until the panel is set up and
 * once it is to go off (ingenic_lcdc.c, "ingenic,idle-pins-low").
 *
 * "hiby,r3proii-panel": 480x720 ST7701S (SBTC033001), 9-bit SPI. The R3
 * Pro II's lcd_st7701_sbtc033001 module: VCCIO, 5 ms, VCC, 5 ms, reset,
 * the set-up, 120 ms, Display On; off, reset low, VCCIO, VCC, no
 * commands.
 *
 * By way of the vendor U-Boot's board/ingenic/hiby_x1600/panel_*.c.
 */

#include <adc.h>
#include <axp_pmic.h>
#include <backlight.h>
#include <dm.h>
#include <errno.h>
#include <panel.h>
#include <asm/gpio.h>
#include <dm/device_compat.h>
#include <linux/delay.h>
#include <power/regulator.h>

#define LCD_ID_ST7701S_UV	1000000	/* at or above: the ST7701S */
#define LG35583_UV		3000000
#define ST7701S_UV		2800000
#define LG35583_MIN_OFF_MS	610	/* firmware 2.1 */

enum hiby_panel_model {
	PANEL_R1,
	PANEL_R3PROII,
};

struct hiby_panel_priv {
	struct gpio_desc reset, cs, sck, mosi;
	struct udevice *vcc, *vccio;
	struct udevice *backlight;
	enum hiby_panel_model model;
	bool st7701s;		/* else the LG35583 */
};

/* --- bit-banged SPI -------------------------------------------------- */

/* One 16-bit word, MSB first (lcd_lg35583.c) */
static void spi_write16(struct hiby_panel_priv *priv, u16 val)
{
	int i;

	dm_gpio_set_value(&priv->sck, 0);
	dm_gpio_set_value(&priv->cs, 0);
	udelay(1);
	for (i = 0; i < 16; i++) {
		dm_gpio_set_value(&priv->mosi, !!(val & 0x8000));
		val <<= 1;
		dm_gpio_set_value(&priv->sck, 1);
		dm_gpio_set_value(&priv->sck, 0);
	}
	udelay(1);
	dm_gpio_set_value(&priv->cs, 1);
	dm_gpio_set_value(&priv->mosi, 0);
	udelay(1);
}

/* One 9-bit word, MSB first, bit 8 set for data (the ST7701S) */
static void spi_write9(struct hiby_panel_priv *priv, u16 val)
{
	int i;

	dm_gpio_set_value(&priv->sck, 0);
	dm_gpio_set_value(&priv->cs, 0);
	udelay(1);
	for (i = 0; i < 9; i++) {
		dm_gpio_set_value(&priv->mosi, !!(val & 0x100));
		val <<= 1;
		dm_gpio_set_value(&priv->sck, 0);
		udelay(1);
		dm_gpio_set_value(&priv->sck, 1);
		udelay(1);
	}
	udelay(1);
	dm_gpio_set_value(&priv->cs, 1);
	dm_gpio_set_value(&priv->mosi, 0);
	udelay(1);
}

/* --- LG35583 --------------------------------------------------------- */

#define LG_ADDR_HI	0x2000
#define LG_ADDR_LO	0x0000
#define LG_DATA		0x4000

struct lg_write {
	u16 reg;	/* 0: a delay of val ms */
	s16 val;	/* -1: no data */
};

#define LG_REG(r, v)	{ (r), (v) }
#define LG_CMD(r)	{ (r), -1 }
#define LG_DELAY(ms)	{ 0, (ms) }

/* From reset to Display On and Memory Write */
static const struct lg_write lg35583_init_seq[] = {
	LG_REG(0xb100, 0x06),
	LG_REG(0xb101, 0x01),
	LG_REG(0xb102, 0x54),
	LG_REG(0xb104, 0x07),
	LG_REG(0xb105, 0x06),
	LG_REG(0xb106, 0x06),
	LG_REG(0xb107, 0x4a),
	LG_REG(0xb108, 0x21),
	LG_REG(0xb109, 0x08),
	LG_REG(0xf101, 0xc0),
	LG_REG(0xf103, 0x01),
	LG_DELAY(5),
	LG_REG(0xb400, 0x01),
	LG_REG(0xb600, 0x10),
	LG_REG(0x3a00, 0x77),
	LG_REG(0x3b00, 0x03),
	LG_REG(0x5e04, 0x02),
	LG_REG(0x3600, 0x08),
	LG_DELAY(5),
	LG_REG(0xe000, 0x00),
	LG_REG(0xe001, 0x2f),
	LG_REG(0xe002, 0x3f),
	LG_REG(0xe003, 0x1f),
	LG_REG(0xe004, 0x21),
	LG_REG(0xe005, 0x2c),
	LG_REG(0xe006, 0x2c),
	LG_REG(0xe007, 0x61),
	LG_REG(0xe008, 0x1c),
	LG_REG(0xe009, 0x18),
	LG_REG(0xe00a, 0xbc),
	LG_REG(0xe00b, 0x27),
	LG_REG(0xe00c, 0x59),
	LG_REG(0xe00d, 0x6a),
	LG_REG(0xe00e, 0xbb),
	LG_REG(0xe00f, 0xbe),
	LG_REG(0xe010, 0x3e),
	LG_REG(0xe011, 0x48),
	LG_REG(0xe100, 0x00),
	LG_REG(0xe101, 0x32),
	LG_REG(0xe102, 0x45),
	LG_REG(0xe103, 0x26),
	LG_REG(0xe104, 0x21),
	LG_REG(0xe105, 0x2c),
	LG_REG(0xe106, 0x5c),
	LG_REG(0xe107, 0x63),
	LG_REG(0xe108, 0x1c),
	LG_REG(0xe109, 0x19),
	LG_REG(0xe10a, 0xd3),
	LG_REG(0xe10b, 0x28),
	LG_REG(0xe10c, 0x59),
	LG_REG(0xe10d, 0x6b),
	LG_REG(0xe10e, 0xdb),
	LG_REG(0xe10f, 0xde),
	LG_REG(0xe110, 0x5f),
	LG_REG(0xe111, 0x6b),
	LG_REG(0xe200, 0x7f),
	LG_REG(0xe201, 0x7d),
	LG_REG(0xe202, 0x86),
	LG_REG(0xe203, 0x89),
	LG_REG(0xe204, 0x10),
	LG_REG(0xe205, 0x1e),
	LG_REG(0xe206, 0x41),
	LG_REG(0xe207, 0x77),
	LG_REG(0xe208, 0x0d),
	LG_REG(0xe209, 0x1d),
	LG_REG(0xe20a, 0xc8),
	LG_REG(0xe20b, 0x30),
	LG_REG(0xe20c, 0x5f),
	LG_REG(0xe20d, 0x71),
	LG_REG(0xe20e, 0xc3),
	LG_REG(0xe20f, 0xbe),
	LG_REG(0xe210, 0x3e),
	LG_REG(0xe211, 0x48),
	LG_REG(0xe300, 0x7f),
	LG_REG(0xe301, 0x7f),
	LG_REG(0xe302, 0x86),
	LG_REG(0xe303, 0x93),
	LG_REG(0xe304, 0x10),
	LG_REG(0xe305, 0x1e),
	LG_REG(0xe306, 0x41),
	LG_REG(0xe307, 0x89),
	LG_REG(0xe308, 0x0d),
	LG_REG(0xe309, 0x1d),
	LG_REG(0xe30a, 0xe0),
	LG_REG(0xe30b, 0x30),
	LG_REG(0xe30c, 0x5f),
	LG_REG(0xe30d, 0x70),
	LG_REG(0xe30e, 0xe4),
	LG_REG(0xe30f, 0xdf),
	LG_REG(0xe310, 0x5f),
	LG_REG(0xe311, 0x6b),
	LG_REG(0xe400, 0x00),
	LG_REG(0xe401, 0x43),
	LG_REG(0xe402, 0x6f),
	LG_REG(0xe403, 0x60),
	LG_REG(0xe404, 0x21),
	LG_REG(0xe405, 0x2c),
	LG_REG(0xe406, 0x5a),
	LG_REG(0xe407, 0x6d),
	LG_REG(0xe408, 0x1c),
	LG_REG(0xe409, 0x18),
	LG_REG(0xe40a, 0xc6),
	LG_REG(0xe40b, 0x27),
	LG_REG(0xe40c, 0x59),
	LG_REG(0xe40d, 0x6a),
	LG_REG(0xe40e, 0xbb),
	LG_REG(0xe40f, 0xbe),
	LG_REG(0xe410, 0x3e),
	LG_REG(0xe411, 0x48),
	LG_REG(0xe500, 0x00),
	LG_REG(0xe501, 0x46),
	LG_REG(0xe502, 0x75),
	LG_REG(0xe503, 0x67),
	LG_REG(0xe504, 0x21),
	LG_REG(0xe505, 0x2c),
	LG_REG(0xe506, 0x5a),
	LG_REG(0xe507, 0x7e),
	LG_REG(0xe508, 0x1c),
	LG_REG(0xe509, 0x19),
	LG_REG(0xe50a, 0xdd),
	LG_REG(0xe50b, 0x28),
	LG_REG(0xe50c, 0x59),
	LG_REG(0xe50d, 0x6b),
	LG_REG(0xe50e, 0xdb),
	LG_REG(0xe50f, 0xde),
	LG_REG(0xe510, 0x5f),
	LG_REG(0xe511, 0x6b),
	LG_DELAY(5),
	LG_REG(0xc200, 0x70),
	LG_REG(0xc202, 0x70),
	LG_REG(0xc203, 0x44),
	LG_DELAY(20),
	LG_REG(0xc200, 0x51),
	LG_REG(0xc201, 0x06),
	LG_REG(0xc202, 0x51),
	LG_REG(0xc203, 0x66),
	LG_DELAY(20),
	LG_REG(0xc100, 0x45),
	LG_DELAY(5),
	LG_REG(0xc700, 0x46),
	LG_REG(0xc000, 0xa3),
	LG_REG(0xc002, 0x8a),
	LG_DELAY(5),
	LG_CMD(0x1100),
	LG_DELAY(130),
	LG_CMD(0x2900),
	LG_CMD(0x2c00),
};

/* --- ST7701S --------------------------------------------------------- */

#define CMD(c)		(c)
#define DAT(d)		(0x100 | (d))
#define DELAY(ms)	(0x8000 | (ms))

/* From reset to Display On */
static const u16 st7701s_init_seq[] = {
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x13),
	CMD(0xef), DAT(0x08),
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x10),
	CMD(0xc0), DAT(0x63), DAT(0x00),
	CMD(0xc1), DAT(0x09), DAT(0x0c),
	CMD(0xc2), DAT(0x07), DAT(0x08),
	CMD(0xcc), DAT(0x30),
	CMD(0xb0), DAT(0x00), DAT(0x0d), DAT(0x14), DAT(0x0d), DAT(0x11),
		 DAT(0x07), DAT(0x04), DAT(0x08), DAT(0x08), DAT(0x20),
		 DAT(0x05), DAT(0x14), DAT(0x12), DAT(0x25), DAT(0x2d),
		 DAT(0x1c),
	CMD(0xb1), DAT(0x00), DAT(0x0c), DAT(0x14), DAT(0x0d), DAT(0x11),
		 DAT(0x06), DAT(0x03), DAT(0x08), DAT(0x08), DAT(0x1f),
		 DAT(0x05), DAT(0x14), DAT(0x12), DAT(0x25), DAT(0x2e),
		 DAT(0x1c),
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x11),
	CMD(0xb0), DAT(0x58),
	CMD(0xb1), DAT(0x4a),
	CMD(0xb2), DAT(0x87),
	CMD(0xb3), DAT(0x80),
	CMD(0xb5), DAT(0x4c),
	CMD(0xb7), DAT(0x8a),
	CMD(0xb8), DAT(0x21),
	CMD(0xc0), DAT(0x03),
	CMD(0xc1), DAT(0x78),
	CMD(0xc2), DAT(0x78),
	CMD(0xd0), DAT(0x88),
	CMD(0xe0), DAT(0x00), DAT(0x00), DAT(0x02),
	CMD(0xe1), DAT(0x01), DAT(0xa0), DAT(0x03), DAT(0xa0), DAT(0x02),
		 DAT(0xa0), DAT(0x04), DAT(0xa0), DAT(0x00), DAT(0x44),
		 DAT(0x44),
	CMD(0xe2), DAT(0x00), DAT(0x00), DAT(0x00), DAT(0x00), DAT(0x00),
		 DAT(0x00), DAT(0x00), DAT(0x00), DAT(0x00), DAT(0x00),
		 DAT(0x00), DAT(0x00),
	CMD(0xe3), DAT(0x00), DAT(0x00), DAT(0x33), DAT(0x33),
	CMD(0xe4), DAT(0x44), DAT(0x44),
	CMD(0xe5), DAT(0x01), DAT(0x26), DAT(0xa0), DAT(0xa0), DAT(0x03),
		 DAT(0x28), DAT(0xa0), DAT(0xa0), DAT(0x05), DAT(0x2a),
		 DAT(0xa0), DAT(0xa0), DAT(0x07), DAT(0x2c), DAT(0xa0),
		 DAT(0xa0),
	CMD(0xe6), DAT(0x00), DAT(0x00), DAT(0x33), DAT(0x33),
	CMD(0xe7), DAT(0x44), DAT(0x44),
	CMD(0xe8), DAT(0x02), DAT(0x26), DAT(0xa0), DAT(0xa0), DAT(0x04),
		 DAT(0x28), DAT(0xa0), DAT(0xa0), DAT(0x06), DAT(0x2a),
		 DAT(0xa0), DAT(0xa0), DAT(0x08), DAT(0x2c), DAT(0xa0),
		 DAT(0xa0),
	CMD(0xeb), DAT(0x00), DAT(0x00), DAT(0xe4), DAT(0xe4), DAT(0x44),
		 DAT(0x00), DAT(0x40),
	CMD(0xed), DAT(0xff), DAT(0xf7), DAT(0x65), DAT(0x4f), DAT(0x0b),
		 DAT(0xa1), DAT(0xcf), DAT(0xff), DAT(0xff), DAT(0xfc),
		 DAT(0x1a), DAT(0xb0), DAT(0xf4), DAT(0x56), DAT(0x7f),
		 DAT(0xff),
	CMD(0xef), DAT(0x08), DAT(0x08), DAT(0x08), DAT(0x45), DAT(0x3f),
		 DAT(0x54),
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x13),
	CMD(0xe8), DAT(0x00), DAT(0x0e),
	CMD(0x3a), DAT(0x66),
	CMD(0x36), DAT(0x08),
	CMD(0x11),
	DELAY(120),
	CMD(0xe8), DAT(0x00), DAT(0x0c),
	DELAY(20),
	CMD(0xe8), DAT(0x00), DAT(0x00),
	CMD(0xe6), DAT(0x16), DAT(0x7c),
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x00),
	CMD(0x29),
};

/* R3 Pro II: up to Sleep Out (0x11); Display On follows 120 ms later */
static const u16 r3proii_init_seq[] = {
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x13),
	CMD(0xef), DAT(0x08),
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x10),
	CMD(0xc0), DAT(0x59), DAT(0x00),
	CMD(0xc1), DAT(0x10), DAT(0x0c),
	CMD(0xc2), DAT(0x17), DAT(0x0a),
	CMD(0xc3), DAT(0x02),
	CMD(0xcc), DAT(0x10),
	CMD(0xb0), DAT(0x0f), DAT(0x15), DAT(0x1d), DAT(0x10), DAT(0x13),
		 DAT(0x07), DAT(0x0b), DAT(0x08), DAT(0x08), DAT(0x26),
		 DAT(0x05), DAT(0x11), DAT(0x0f), DAT(0x2b), DAT(0x32),
		 DAT(0x1f),
	CMD(0xb1), DAT(0x0f), DAT(0x1c), DAT(0x21), DAT(0x0b), DAT(0x0f),
		 DAT(0x05), DAT(0x0c), DAT(0x09), DAT(0x08), DAT(0x24),
		 DAT(0x04), DAT(0x13), DAT(0x11), DAT(0x28), DAT(0x30),
		 DAT(0x1f),
	CMD(0xff), DAT(0x77), DAT(0x01), DAT(0x00), DAT(0x00), DAT(0x11),
	CMD(0xb0), DAT(0x4d),
	CMD(0xb1), DAT(0x4b),
	CMD(0xb2), DAT(0x81),
	CMD(0xb3), DAT(0x80),
	CMD(0xb5), DAT(0x4e),
	CMD(0xb7), DAT(0x85),
	CMD(0xb8), DAT(0x20),
	CMD(0xc1), DAT(0x78),
	CMD(0xc2), DAT(0x78),
	CMD(0xd0), DAT(0x88),
	CMD(0xc0), DAT(0x07),
	CMD(0xe0), DAT(0x00), DAT(0x00), DAT(0x02),
	CMD(0xe1), DAT(0x06), DAT(0x30), DAT(0x08), DAT(0x30), DAT(0x05),
		 DAT(0x30), DAT(0x07), DAT(0x30), DAT(0x00), DAT(0x33),
		 DAT(0x33),
	CMD(0xe2), DAT(0x22), DAT(0x22), DAT(0x33), DAT(0x33), DAT(0xe4),
		 DAT(0x00), DAT(0x00), DAT(0x00), DAT(0xe4), DAT(0x00),
		 DAT(0x00), DAT(0x00),
	CMD(0xe3), DAT(0x00), DAT(0x00), DAT(0x22), DAT(0x22),
	CMD(0xe4), DAT(0x44), DAT(0x44),
	CMD(0xe5), DAT(0x0d), DAT(0xe3), DAT(0x30), DAT(0xe6), DAT(0x0f),
		 DAT(0xe5), DAT(0x30), DAT(0xe6), DAT(0x09), DAT(0xdf),
		 DAT(0x30), DAT(0xe6), DAT(0x0b), DAT(0xe1), DAT(0x30),
		 DAT(0xe6),
	CMD(0xe6), DAT(0x00), DAT(0x00), DAT(0x22), DAT(0x22),
	CMD(0xe7), DAT(0x44), DAT(0x44),
	CMD(0xe8), DAT(0x0c), DAT(0xe2), DAT(0x30), DAT(0xe6), DAT(0x0e),
		 DAT(0xe4), DAT(0x30), DAT(0xe6), DAT(0x08), DAT(0xde),
		 DAT(0x30), DAT(0xe6), DAT(0x0a), DAT(0xe0), DAT(0x30),
		 DAT(0xe6),
	CMD(0xe9), DAT(0x36), DAT(0x01),
	CMD(0xeb), DAT(0x00), DAT(0x01), DAT(0xe4), DAT(0xe4), DAT(0x44),
		 DAT(0x88), DAT(0x40),
	CMD(0xed), DAT(0xff), DAT(0x56), DAT(0x7f), DAT(0xab), DAT(0x01),
		 DAT(0x42), DAT(0xcf), DAT(0xff), DAT(0xff), DAT(0xfc),
		 DAT(0x24), DAT(0x10), DAT(0xba), DAT(0xf7), DAT(0x65),
		 DAT(0xff),
	CMD(0xef), DAT(0x10), DAT(0x0d), DAT(0x04), DAT(0x08), DAT(0x3f),
		 DAT(0x1f),
	CMD(0x35), DAT(0x00),
	CMD(0x3a), DAT(0x66),
	CMD(0x11),
};

static void lg_writecomm(struct hiby_panel_priv *priv, u16 reg)
{
	spi_write16(priv, LG_ADDR_HI | (reg >> 8));
	spi_write16(priv, LG_ADDR_LO | (reg & 0xff));
}

static void lg35583_init(struct hiby_panel_priv *priv)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(lg35583_init_seq); i++) {
		const struct lg_write *w = &lg35583_init_seq[i];

		if (!w->reg) {
			mdelay(w->val);
			continue;
		}
		lg_writecomm(priv, w->reg);
		if (w->val >= 0)
			spi_write16(priv, LG_DATA | w->val);
	}
}

static void send9(struct hiby_panel_priv *priv, const u16 *seq, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		if (seq[i] & 0x8000)
			mdelay(seq[i] & 0x7fff);
		else
			spi_write9(priv, seq[i]);
	}
}

/* --- power ----------------------------------------------------------- */

static int supply_on(struct udevice *dev, struct udevice *reg, bool on)
{
	int ret = regulator_set_enable(reg, on);

	if (ret)
		dev_err(dev, "%s %s: %d\n", reg->name, on ? "on" : "off", ret);
	return ret;
}

/* Reset pulse: high 50 ms (R3 Pro II: 5), low 50 ms, high, 50 ms (30) */
static void panel_reset(struct hiby_panel_priv *priv)
{
	bool r1 = priv->model == PANEL_R1;

	dm_gpio_set_value(&priv->reset, 1);
	mdelay(r1 ? 50 : 5);
	dm_gpio_set_value(&priv->reset, 0);
	mdelay(50);
	dm_gpio_set_value(&priv->reset, 1);
	mdelay(r1 ? 50 : 30);
}

static void spi_lines_low(struct hiby_panel_priv *priv)
{
	dm_gpio_set_value(&priv->mosi, 0);
	dm_gpio_set_value(&priv->sck, 0);
	dm_gpio_set_value(&priv->cs, 0);
}

/* VCC and VCCIO off in one write to the PMIC */
static int lg35583_supplies_off(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);
	int ret, tries;

	for (tries = 0; tries < 3; tries++) {
		if (tries)
			mdelay(1);
		ret = axp_regulator_disable_pair(priv->vcc, priv->vccio);
		if (!ret)
			return 0;
	}
	dev_err(dev, "supplies off: %d\n", ret);
	return ret;
}

/*
 * Both supplies off for their whole off time, as a reset may have left them
 * on or only just off; VCCIO, CS high, VCC, 1 ms, then reset and the set-up
 */
static int lg35583_power_on(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);
	int ret;

	ret = lg35583_supplies_off(dev);
	if (ret)
		return ret;
	mdelay(LG35583_MIN_OFF_MS);

	ret = supply_on(dev, priv->vccio, true);
	if (ret)
		return ret;
	dm_gpio_set_value(&priv->cs, 1);
	ret = supply_on(dev, priv->vcc, true);
	if (ret) {
		dm_gpio_set_value(&priv->cs, 0);
		supply_on(dev, priv->vccio, false);
		return ret;
	}
	mdelay(1);
	panel_reset(priv);

	lg35583_init(priv);
	return 0;
}

/* Display Off, Sleep In, reset and CS low, both supplies */
static void lg35583_power_off(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);

	lg_writecomm(priv, 0x2800);
	mdelay(1);
	lg_writecomm(priv, 0x1000);
	mdelay(1);
	dm_gpio_set_value(&priv->reset, 0);
	dm_gpio_set_value(&priv->cs, 0);
	lg35583_supplies_off(dev);
	spi_lines_low(priv);
}

/* CS high, VCCIO, 5 ms, VCC, 5 ms, reset, the set-up */
static int st7701s_power_on(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);
	int ret;

	dm_gpio_set_value(&priv->cs, 1);
	ret = supply_on(dev, priv->vccio, true);
	if (ret)
		return ret;
	mdelay(5);
	ret = supply_on(dev, priv->vcc, true);
	if (ret) {
		supply_on(dev, priv->vccio, false);
		return ret;
	}
	mdelay(5);
	panel_reset(priv);

	if (priv->model == PANEL_R3PROII) {
		send9(priv, r3proii_init_seq, ARRAY_SIZE(r3proii_init_seq));
		mdelay(120);
		spi_write9(priv, CMD(0x29));
	} else {
		send9(priv, st7701s_init_seq, ARRAY_SIZE(st7701s_init_seq));
	}
	return 0;
}

/* Reset low, VCCIO, VCC: no commands */
static void st7701s_power_off(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);

	dm_gpio_set_value(&priv->reset, 0);
	supply_on(dev, priv->vccio, false);
	supply_on(dev, priv->vcc, false);
	spi_lines_low(priv);
}

/* The supplies at the voltage of the panel found */
static int supplies_set_voltage(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);
	int uv = priv->st7701s ? ST7701S_UV : LG35583_UV;
	int ret;

	ret = regulator_set_value(priv->vccio, uv);
	if (!ret)
		ret = regulator_set_value(priv->vcc, uv);
	if (ret)
		dev_err(dev, "supplies not set to %d uV: %d\n", uv, ret);
	return ret;
}

/* The panel ID voltage, on the ADC channel "io-channels" names */
static int r1_panel_id_uv(struct udevice *dev)
{
	struct ofnode_phandle_args args;
	struct udevice *adc;
	unsigned int raw;
	int ret, uv;

	ret = dev_read_phandle_with_args(dev, "io-channels",
					 "#io-channel-cells", 0, 0, &args);
	if (ret)
		return ret;
	ret = uclass_get_device_by_ofnode(UCLASS_ADC, args.node, &adc);
	if (ret)
		return ret;
	ret = adc_start_channel(adc, args.args[0]);
	if (!ret)
		ret = adc_channel_data(adc, args.args[0], &raw);
	if (!ret)
		ret = adc_raw_to_uV(adc, raw, &uv);
	adc_stop(adc);
	return ret ? ret : uv;
}

/* --- panel ops ------------------------------------------------------- */

static int hiby_panel_enable_backlight(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);

	if (!priv->backlight)
		return 0;
	return backlight_enable(priv->backlight);
}

static int hiby_panel_set_backlight(struct udevice *dev, int percent)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);

	if (!priv->backlight)
		return 0;
	return backlight_set_brightness(priv->backlight, percent);
}

static int hiby_panel_get_display_timing(struct udevice *dev,
					 struct display_timing *timing)
{
	return ofnode_decode_panel_timing(dev_ofnode(dev), timing);
}

static const struct panel_ops hiby_panel_ops = {
	.enable_backlight	= hiby_panel_enable_backlight,
	.set_backlight		= hiby_panel_set_backlight,
	.get_display_timing	= hiby_panel_get_display_timing,
};

static int hiby_panel_probe(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);
	int ret, uv;

	/* all low until the power-up sequence: the panel has no supplies yet */
	ret = gpio_request_by_name(dev, "reset-gpios", 0, &priv->reset,
				   GPIOD_IS_OUT);
	if (!ret)
		ret = gpio_request_by_name(dev, "spi-cs-gpios", 0, &priv->cs,
					   GPIOD_IS_OUT);
	if (!ret)
		ret = gpio_request_by_name(dev, "spi-sck-gpios", 0, &priv->sck,
					   GPIOD_IS_OUT);
	if (!ret)
		ret = gpio_request_by_name(dev, "spi-mosi-gpios", 0,
					   &priv->mosi, GPIOD_IS_OUT);
	if (ret) {
		dev_err(dev, "gpios: %d\n", ret);
		return ret;
	}

	ret = device_get_supply_regulator(dev, "vcc-supply", &priv->vcc);
	if (!ret)
		ret = device_get_supply_regulator(dev, "vccio-supply",
						  &priv->vccio);
	if (ret) {
		dev_err(dev, "supplies: %d\n", ret);
		return ret;
	}

	ret = uclass_get_device_by_phandle(UCLASS_PANEL_BACKLIGHT, dev,
					   "backlight", &priv->backlight);
	if (ret) {
		dev_warn(dev, "no backlight: %d\n", ret);
		priv->backlight = NULL;
	}

	priv->model = dev_get_driver_data(dev);
	if (priv->model == PANEL_R3PROII) {
		priv->st7701s = true;
	} else {
		uv = r1_panel_id_uv(dev);
		if (uv < 0)
			dev_warn(dev, "panel ID: %d, taking the LG35583\n", uv);
		priv->st7701s = uv >= LCD_ID_ST7701S_UV;
		dev_info(dev, "panel ID %d mV: %s\n", uv / 1000,
			 priv->st7701s ? "ST7701S" : "LG35583");
	}

	ret = supplies_set_voltage(dev);
	if (ret)
		return ret;
	return priv->st7701s ? st7701s_power_on(dev) : lg35583_power_on(dev);
}

static int hiby_panel_remove(struct udevice *dev)
{
	struct hiby_panel_priv *priv = dev_get_priv(dev);

	if (priv->st7701s)
		st7701s_power_off(dev);
	else
		lg35583_power_off(dev);
	return 0;
}

static const struct udevice_id hiby_panel_ids[] = {
	{ .compatible = "hiby,r1-panel", .data = PANEL_R1 },
	{ .compatible = "hiby,r3proii-panel", .data = PANEL_R3PROII },
	{ }
};

U_BOOT_DRIVER(hiby_panel) = {
	.name		= "hiby_panel",
	.id		= UCLASS_PANEL,
	.of_match	= hiby_panel_ids,
	.ops		= &hiby_panel_ops,
	.probe		= hiby_panel_probe,
	.remove		= hiby_panel_remove,
	.priv_auto	= sizeof(struct hiby_panel_priv),
};
