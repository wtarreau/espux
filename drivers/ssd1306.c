/* SPDX-License-Identifier: MIT */
/*
 * espux - SSD1306 OLED over I2C, see espux_oled.h. The init sequence
 * follows the controller's datasheet: internal charge pump, horizontal
 * addressing so that a rectangle is one window filled by a stream of
 * bytes, each byte 8 vertical pixels of a page (bit 0 on top).
 */
#include <string.h>
#include "espux_oled.h"
#include "espux_hw.h"

#define CHUNK 32                /* data bytes per I2C write */

/* the bus of the platform, unless the application gave one */
static ux_err_t xfer(struct ux_oled *o, const void *w, int wn)
{
	if (o->cfg.xfer)
		return o->cfg.xfer(o->cfg.addr, w, wn, NULL, 0);
#if UX_HAVE_I2C
	return ux_i2c_xfer(o->cfg.addr, w, wn, NULL, 0);
#else
	return UX_ENOTSUP;
#endif
}

/* n command bytes, after the control byte 0x00 (Co = 0, D/C# = 0: all
 * that follows are commands)
 */
static ux_err_t cmds(struct ux_oled *o, const uint8_t *c, int n)
{
	uint8_t b[CHUNK + 1];

	b[0] = 0x00;
	memcpy(b + 1, c, n);
	return xfer(o, b, n + 1);
}

/* the window of columns x0-x1 and pages p0-p1, for the data to come */
static ux_err_t window(struct ux_oled *o, int x0, int x1, int p0, int p1)
{
	uint8_t c[6] = { 0x21, x0 + o->cfg.col_ofs, x1 + o->cfg.col_ofs, 0x22, p0, p1 };

	return cmds(o, c, 6);
}

ux_err_t ux_oled_open(struct ux_oled *o, const struct ux_oled_cfg *cfg)
{
	uint8_t c[28], b[CHUNK + 1];
	ux_err_t e;
	int n = 0, i;

	if (cfg->w < 8 || cfg->w > 128 || cfg->h < 16 || cfg->h > 64 || cfg->h % 8 ||
	    cfg->col_ofs < 0 || cfg->col_ofs + cfg->w > 128 || cfg->addr < 0 || cfg->addr > 0x7f)
		return UX_EINVAL;
	o->cfg = *cfg;
	if (!o->cfg.addr)
		o->cfg.addr = 0x3c;
	if (!o->cfg.compins)
		o->cfg.compins = cfg->w == 128 && cfg->h == 32 ? 0x02 : 0x12;
	o->fb = NULL;
	o->err = UX_OK;

	c[n++] = 0xae;                          /* display off */
	c[n++] = 0xd5, c[n++] = 0x80;           /* clock: reset value */
	c[n++] = 0xa8, c[n++] = cfg->h - 1;     /* multiplex ratio */
	c[n++] = 0xd3, c[n++] = 0x00;           /* no vertical offset */
	c[n++] = 0x40;                          /* start line 0 */
	c[n++] = 0x8d, c[n++] = 0x14;           /* charge pump on */
	c[n++] = 0x20, c[n++] = 0x00;           /* horizontal addressing */
	/* modules are wired mirrored: segments and COM reversed show them
	 * upright, as they come is rotated by 180
	 */
	c[n++] = cfg->flip ? 0xa0 : 0xa1;
	c[n++] = cfg->flip ? 0xc0 : 0xc8;
	c[n++] = 0xda, c[n++] = o->cfg.compins; /* COM pins: 32 or 64 rows */
	c[n++] = 0x81, c[n++] = 0x7f;           /* contrast: the middle */
	c[n++] = 0xd9, c[n++] = 0xf1;           /* pre-charge, charge pump */
	c[n++] = 0xdb, c[n++] = 0x40;           /* VCOMH deselect level */
	if (cfg->iref)
		c[n++] = 0xad, c[n++] = 0x30;   /* internal current reference */
	c[n++] = 0x2e;                          /* no scrolling */
	c[n++] = 0xa4;                          /* show the RAM */
	c[n++] = 0xa6;                          /* not inverted */
	e = cmds(o, c, n);
	if (e != UX_OK)
		return e;

	/* the whole RAM cleared while the display is off: what is not
	 * flushed later must not show the garbage of power on
	 */
	o->cfg.col_ofs = 0;
	e = window(o, 0, 127, 0, 7);
	o->cfg.col_ofs = cfg->col_ofs;
	memset(b, 0, sizeof(b));
	b[0] = 0x40;
	for (i = 0; e == UX_OK && i < 128 * 8; i += CHUNK)
		e = xfer(o, b, CHUNK + 1);
	if (e != UX_OK)
		return e;
	c[0] = 0xaf;                            /* display on */
	return cmds(o, c, 1);
}

ux_err_t ux_oled_fb_init(struct ux_oled *o, struct ux_fb *f, void *px, uint32_t *pal)
{
	ux_err_t e = ux_fb_init(f, px, o->cfg.w, o->cfg.h, 1, pal, ux_oled_flush, o);

	if (e != UX_OK)
		return e;
	memset(px, 0, ux_fb_size(o->cfg.w, o->cfg.h, 1));
	ux_fb_palette_default(f);
	o->fb = f;
	return UX_OK;
}

void ux_oled_flush(void *arg, int x, int y, int w, int h)
{
	struct ux_oled *o = arg;

	if (o->fb && o->fb->bpp == 1 && o->fb->w == o->cfg.w)
		ux_oled_draw(o, o->fb->px, x, y, w, h);
}

void ux_oled_draw(struct ux_oled *o, const uint8_t *px, int x, int y, int w, int h)
{
	uint8_t b[CHUNK + 1];
	unsigned i;
	int p, p0, p1, c, k, n = 0, v, row;
	ux_err_t e;

	if (!px || w <= 0 || h <= 0)
		return;
	/* clipped to the panel, whole pages */
	if (x < 0)
		w += x, x = 0;
	if (x + w > o->cfg.w)
		w = o->cfg.w - x;
	if (y < 0)
		h += y, y = 0;
	if (y + h > o->cfg.h)
		h = o->cfg.h - y;
	if (w <= 0 || h <= 0)
		return;
	p0 = y / 8;
	p1 = (y + h - 1) / 8;
	e = window(o, x, x + w - 1, p0, p1);
	/* the window is filled column after column, page after page */
	b[0] = 0x40;
	for (p = p0; e == UX_OK && p <= p1; p++) {
		for (c = x; c < x + w; c++) {
			for (v = 0, k = 0; k < 8; k++) {
				row = p * 8 + k;
				if (row >= o->cfg.h)
					break;
				i = (unsigned)row * o->cfg.w + c;
				if (px[i >> 3] & (0x80 >> (i & 7)))
					v |= 1 << k;
			}
			b[++n] = v;
			if (n == CHUNK) {
				e = xfer(o, b, n + 1);
				n = 0;
				if (e != UX_OK)
					break;
			}
		}
	}
	if (e == UX_OK && n)
		e = xfer(o, b, n + 1);
	if (e != UX_OK && o->err == UX_OK)
		o->err = e;
}

ux_err_t ux_oled_contrast(struct ux_oled *o, int pct)
{
	uint8_t c[2] = { 0x81, 0 };

	if (pct < 0 || pct > 100)
		return UX_EINVAL;
	c[1] = pct * 255 / 100;
	return cmds(o, c, 2);
}

ux_err_t ux_oled_power(struct ux_oled *o, int on)
{
	uint8_t c = on ? 0xaf : 0xae;

	return cmds(o, &c, 1);
}

ux_err_t ux_oled_invert(struct ux_oled *o, int on)
{
	uint8_t c = on ? 0xa7 : 0xa6;

	return cmds(o, &c, 1);
}
