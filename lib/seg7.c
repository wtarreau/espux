/* SPDX-License-Identifier: MIT */
/*
 * espux - 7-segment characters in a framebuffer, see espux_seg7.h; the
 * geometry of iot-alarm's clock (doc/digits.txt), any size.
 */
#include "espux_seg7.h"
#include "espux_cp437.h"

/* segments a to g of 0x20-0x7f, 0 for blanks and what 7 segments cannot
 * show (K, M, V, W, X, Z...)
 */
static const uint8_t font[96] = {
	/*  sp     !     "     #     $     %     &     '  */
	0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x00, 0x02,
	/*   (     )     *     +     ,     -     .     /  */
	0x39, 0x0f, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00,
	/*   0     1     2     3     4     5     6     7  */
	0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07,
	/*   8     9     :     ;     <     =     >     ?  */
	0x7f, 0x6f, 0x00, 0x00, 0x00, 0x48, 0x00, 0x53,
	/*   @     A     B     C     D     E     F     G  */
	0x00, 0x77, 0x7c, 0x39, 0x5e, 0x79, 0x71, 0x3d,
	/*   H     I     J     K     L     M     N     O  */
	0x76, 0x30, 0x1e, 0x00, 0x38, 0x00, 0x37, 0x3f,
	/*   P     Q     R     S     T     U     V     W  */
	0x73, 0x67, 0x50, 0x6d, 0x78, 0x3e, 0x00, 0x00,
	/*   X     Y     Z     [     \     ]     ^     _  */
	0x00, 0x6e, 0x00, 0x39, 0x00, 0x0f, 0x00, 0x08,
	/*   `     a     b     c     d     e     f     g  */
	0x00, 0x77, 0x7c, 0x39, 0x5e, 0x79, 0x71, 0x6f,
	/*   h     i     j     k     l     m     n     o  */
	0x74, 0x10, 0x1e, 0x00, 0x30, 0x00, 0x54, 0x5c,
	/*   p     q     r     s     t     u     v     w  */
	0x73, 0x67, 0x50, 0x6d, 0x78, 0x1c, 0x00, 0x00,
	/*   x     y     z     {     |     }     ~    del */
	0x00, 0x6e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* the ends of segments 0-7 in units of len, x << 4 | y: start, end (the
 * underline's y is set apart)
 */
static const uint8_t ends[8][2] = {
	{ 0x00, 0x10 }, { 0x10, 0x11 }, { 0x11, 0x12 }, { 0x02, 0x12 },
	{ 0x01, 0x02 }, { 0x00, 0x01 }, { 0x01, 0x11 }, { 0x03, 0x13 },
};

/* len, thickness and gap of a size */
static void geom(int size, int *len, int *t, int *gap)
{
	if (size >= 256) {
		*len = size >> 8;
		*t = size & 255;
	} else {
		if (size < 1)
			size = 1;
		*len = 9 * size;
		*t = 3 * size;
	}
	if (*t < 1)
		*t = 1;
	if (*len < 1)
		*len = 1;
	/* 1 at the default size, growing with the thickness */
	*gap = (*t + 2) / 3;
}

void ux_seg7_dim(int size, struct ux_seg7_dim *d)
{
	int len, t, gap;

	geom(size, &len, &t, &gap);
	d->w = len + t;
	d->h = 2 * len + t;
	d->uh = d->h + gap + t;
	d->adv = d->w + gap;
}

int ux_seg7_segs(int c)
{
	if (c >= 0x20 && c < 0x80)
		return font[c - 0x20];
	if (c == 0xb0)
		return 0x63;	/* degree: the upper square */
	return 0;
}

void ux_seg7_draw(struct ux_fb *f, int x, int y, int segs, int size, int fg)
{
	int len, t, gap, s, k, d, x0, y0, cl, cr;

	geom(size, &len, &t, &gap);
	/* the line through the middle of a segment runs from the centre of
	 * one end to the other, the lines beside it are shorter by their
	 * distance to it at both ends: 45 degree bevels which the next
	 * segments complete. An even thickness has two middle lines.
	 */
	cl = (t - 1) / 2;
	cr = t / 2;
	for (s = 0; s < 8; s++) {
		if (!(segs >> s & 1))
			continue;
		x0 = x + (ends[s][0] >> 4) * len;
		y0 = y + (s == 7 ? 2 * len + t + gap : (ends[s][0] & 15) * len);
		for (k = 0; k < t; k++) {
			d = (2 * k > t - 1 ? 2 * k - t + 1 : t - 1 - 2 * k) / 2;
			if (ends[s][0] >> 4 == ends[s][1] >> 4)  /* vertical */
				ux_gfx_boxf(f, x0 + k, y0 + cl + d, x0 + k, y0 + len + cr - d, fg);
			else
				ux_gfx_boxf(f, x0 + cl + d, y0 + k, x0 + len + cr - d, y0 + k, fg);
		}
	}
}

int ux_seg7_char(struct ux_fb *f, int x, int y, int c, int size, int fg, int bg, int underline)
{
	struct ux_seg7_dim dm;
	int len, t, gap, r, cx, cy;

	ux_seg7_dim(size, &dm);
	geom(size, &len, &t, &gap);
	if (bg >= 0)
		ux_gfx_boxf(f, x, y, x + dm.adv - 1, y + dm.uh - 1, bg);
	/* the discs of the clock: radius 2 for segments 3 thick */
	r = 5 * t / 6;
	cx = x + t / 2 + len / 2;
	cy = y + t / 2 + len / 2;
	if (c == ':') {
		ux_gfx_disc(f, cx, cy, r, fg);
		ux_gfx_disc(f, cx, cy + len - 1, r, fg);
	} else if (c == '.')
		ux_gfx_disc(f, cx, y + dm.h - 1 - r, r, fg);
	ux_seg7_draw(f, x, y, ux_seg7_segs(c) | (underline ? 0x80 : 0), size, fg);
	return dm.adv;
}

int ux_seg7_str(struct ux_fb *f, int x, int y, const char *s, int size, int fg, int bg, int uidx)
{
	int i;

	/* UTF-8 or Latin-1 through CP437 and back: the decoding of
	 * ux_gfx_text(); what CP437 lacks comes as 0xff, a blank
	 */
	for (i = 0; *s; i++)
		x += ux_seg7_char(f, x, y, ux_cp437_unicode(ux_cp437_next(&s)), size, fg, bg, i == uidx);
	return x;
}
