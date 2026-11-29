/* SPDX-License-Identifier: MIT */
/*
 * espux - graphics in a framebuffer, see espux_gfx.h; from ebasic.
 */
#include <string.h>
#include "espux_gfx.h"
#include "espux_font.h"

static void clean(struct ux_fb *f)
{
	int i;

	for (i = 0; i < UX_FB_BANDS; i++) {
		f->dx0[i] = f->dy0[i] = 0xffff;
		f->dx1[i] = f->dy1[i] = 0;
	}
}

long ux_fb_size(int w, int h, int bpp)
{
	return ((long)w * h * bpp + 7) / 8;
}

ux_err_t ux_fb_init(struct ux_fb *f, void *px, int w, int h, int bpp, uint32_t *pal,
                    void (*flush)(void *arg, int x, int y, int w, int h), void *arg)
{
	if (!px || w < 1 || h < 1 || w > 32767 || h > 32767 || (bpp != 1 && bpp != 4 && bpp != 8))
		return UX_EINVAL;
	f->px = px;
	f->w = w;
	f->h = h;
	f->bpp = bpp;
	f->pal = pal;
	f->flush = flush;
	f->arg = arg;
	for (f->bsh = 0; (h - 1) >> f->bsh >= UX_FB_BANDS; f->bsh++)
		;
	clean(f);
	return UX_OK;
}

void ux_fb_palette_default(struct ux_fb *f)
{
	static const uint8_t cga[16] = {
		0x00, 0x02, 0x08, 0x0a, 0x20, 0x22, 0x24, 0x2a,
		0x15, 0x17, 0x1d, 0x1f, 0x35, 0x37, 0x3d, 0x3f,
	};
	int i, c, n = 1 << f->bpp;

	if (n == 2) {
		/* a monochrome display: off and on */
		f->pal[0] = 0x000000;
		f->pal[1] = 0xffffff;
		return;
	}
	for (i = 0; i < n; i++) {
		/* 6 bits rrggbb, 2 bits per component, scaled to 8 bits */
		c = i < 16 ? cga[i] : i - 16;
		f->pal[i] = i >= 80 ? 0 : (uint32_t)(c >> 4) * 0x550000 + (uint32_t)(c >> 2 & 3) * 0x5500 +
		                          (c & 3) * 0x55;
	}
}

int ux_fb_rgb(const struct ux_fb *f, uint32_t rgb)
{
	long d, best = -1;
	int i, n = 1 << f->bpp, r, g, b, c = 0;

	for (i = 0; i < n; i++) {
		r = (int)(f->pal[i] >> 16 & 255) - (int)(rgb >> 16 & 255);
		g = (int)(f->pal[i] >> 8 & 255) - (int)(rgb >> 8 & 255);
		b = (int)(f->pal[i] & 255) - (int)(rgb & 255);
		/* weighted as the eye sees them */
		d = 3L * r * r + 4L * g * g + 2L * b * b;
		if (best < 0 || d < best)
			best = d, c = i;
	}
	return c;
}

void ux_fb_dirty(struct ux_fb *f, int x0, int y0, int x1, int y1)
{
	int b;

	for (b = y0 >> f->bsh; b <= y1 >> f->bsh && b < UX_FB_BANDS; b++) {
		int t = b << f->bsh, e = t + (1 << f->bsh) - 1;

		if (x0 < f->dx0[b])
			f->dx0[b] = x0;
		if (x1 > f->dx1[b])
			f->dx1[b] = x1;
		if ((y0 > t ? y0 : t) < f->dy0[b])
			f->dy0[b] = y0 > t ? y0 : t;
		if ((y1 < e ? y1 : e) > f->dy1[b])
			f->dy1[b] = y1 < e ? y1 : e;
	}
}

void ux_fb_flush(struct ux_fb *f)
{
	long a, b, u;
	int i, x0 = 0, y0 = 0, x1 = -1, y1 = 0;

	for (i = 0; i <= UX_FB_BANDS; i++) {
		if (i < UX_FB_BANDS && f->dx0[i] > f->dx1[i])
			continue;
		if (x1 >= 0 && i < UX_FB_BANDS && f->dy0[i] <= y1 + (1 << f->bsh)) {
			a = (long)(x1 - x0 + 1) * (y1 - y0 + 1);
			b = (long)(f->dx1[i] - f->dx0[i] + 1) * (f->dy1[i] - f->dy0[i] + 1);
			u = (long)((x1 > f->dx1[i] ? x1 : f->dx1[i]) - (x0 < f->dx0[i] ? x0 : f->dx0[i]) + 1) *
			    (f->dy1[i] - y0 + 1);
			if (u <= a + b + 2048) {
				x0 = x0 < f->dx0[i] ? x0 : f->dx0[i];
				x1 = x1 > f->dx1[i] ? x1 : f->dx1[i];
				y1 = f->dy1[i];
				continue;
			}
		}
		if (x1 >= 0 && f->flush)
			f->flush(f->arg, x0, y0, x1 - x0 + 1, y1 - y0 + 1);
		x1 = -1;
		if (i < UX_FB_BANDS) {
			x0 = f->dx0[i];
			x1 = f->dx1[i];
			y0 = f->dy0[i];
			y1 = f->dy1[i];
		}
	}
	clean(f);
}

/* Bresenham */
void ux_gfx_line(struct ux_fb *f, int x0, int y0, int x1, int y1, int c)
{
	int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
	int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
	int e = dx + dy, e2;

	for (;;) {
		ux_gfx_pset(f, x0, y0, c);
		if (x0 == x1 && y0 == y1)
			break;
		e2 = 2 * e;
		if (e2 >= dy)
			e += dy, x0 += sx;
		if (e2 <= dx)
			e += dx, y0 += sy;
	}
}

void ux_gfx_box(struct ux_fb *f, int x0, int y0, int x1, int y1, int c)
{
	ux_gfx_line(f, x0, y0, x1, y0, c);
	ux_gfx_line(f, x1, y0, x1, y1, c);
	ux_gfx_line(f, x1, y1, x0, y1, c);
	ux_gfx_line(f, x0, y1, x0, y0, c);
}

void ux_gfx_boxf(struct ux_fb *f, int x0, int y0, int x1, int y1, int c)
{
	int x;

	if (x0 > x1)
		x = x0, x0 = x1, x1 = x;
	if (y0 > y1)
		x = y0, y0 = y1, y1 = x;
	/* clipped first, for huge boxes */
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 >= f->w)
		x1 = f->w - 1;
	if (y1 >= f->h)
		y1 = f->h - 1;
	for (; y0 <= y1; y0++)
		for (x = x0; x <= x1; x++)
			ux_gfx_pset(f, x, y0, c);
}

/* midpoint: the 8 octants at once */
void ux_gfx_circle(struct ux_fb *f, int x, int y, int r, int c)
{
	int dx = r, dy = 0, e = 1 - r;

	if (r < 0)
		return;
	while (dx >= dy) {
		ux_gfx_pset(f, x + dx, y + dy, c);
		ux_gfx_pset(f, x - dx, y + dy, c);
		ux_gfx_pset(f, x + dx, y - dy, c);
		ux_gfx_pset(f, x - dx, y - dy, c);
		ux_gfx_pset(f, x + dy, y + dx, c);
		ux_gfx_pset(f, x - dy, y + dx, c);
		ux_gfx_pset(f, x + dy, y - dx, c);
		ux_gfx_pset(f, x - dy, y - dx, c);
		dy++;
		if (e < 0)
			e += 2 * dy + 1;
		else {
			dx--;
			e += 2 * (dy - dx) + 1;
		}
	}
}

/* the circle's points joined by rows */
void ux_gfx_disc(struct ux_fb *f, int x, int y, int r, int c)
{
	int dx = r, dy = 0, e = 1 - r;

	if (r < 0)
		return;
	while (dx >= dy) {
		ux_gfx_boxf(f, x - dx, y + dy, x + dx, y + dy, c);
		ux_gfx_boxf(f, x - dx, y - dy, x + dx, y - dy, c);
		ux_gfx_boxf(f, x - dy, y + dx, x + dy, y + dx, c);
		ux_gfx_boxf(f, x - dy, y - dx, x + dy, y - dx, c);
		dy++;
		if (e < 0)
			e += 2 * dy + 1;
		else {
			dx--;
			e += 2 * (dy - dx) + 1;
		}
	}
}

ux_err_t ux_gfx_paint(struct ux_fb *f, int x, int y, int c, int bd, int16_t *base, int n)
{
	int16_t *sp = base, *lim = base + n - 2;
	int xl, xr, ny, in, p;
	ux_err_t r = UX_OK;

	/* as pset stores them, else a color beyond the depth never
	 * matches what was painted, and the fill never ends
	 */
	c &= (1 << f->bpp) - 1;
	if (bd >= 0)
		bd &= (1 << f->bpp) - 1;
#define INSIDE(x, y) ((p = ux_gfx_get(f, x, y)) >= 0 && p != bd && p != c)
	if (!INSIDE(x, y))
		return UX_OK;
	if (n < 2)
		return UX_ENOMEM;
	*sp++ = x, *sp++ = y;
	while (sp > base) {
		y = *--sp, x = *--sp;
		if (!INSIDE(x, y))
			continue;
		for (xl = x; INSIDE(xl - 1, y); xl--)
			;
		for (xr = x; INSIDE(xr + 1, y); xr++)
			;
		for (x = xl; x <= xr; x++)
			ux_gfx_pset(f, x, y, c);
		for (ny = y - 1; ny <= y + 1; ny += 2) {
			for (in = 0, x = xl; x <= xr; x++) {
				if (!INSIDE(x, ny))
					in = 0;
				else if (!in) {
					if (sp > lim) {
						r = UX_ENOMEM;
						continue;
					}
					*sp++ = x, *sp++ = ny;
					in = 1;
				}
			}
		}
	}
#undef INSIDE
	return r;
}

void ux_gfx_char(struct ux_fb *f, int x, int y, int ch, int fh, int scale, int fg, int bg)
{
	const uint8_t *g = fh == 16 ? ux_font8x16 + (ch & 255) * 16 : ux_font8x8 + (ch & 255) * 8;
	int r, b, i, j, c;

	if (scale < 1)
		scale = 1;
	for (r = 0; r < fh; r++)
		for (b = 0; b < 8; b++) {
			c = g[r] & (0x80 >> b) ? fg : bg;
			if (c < 0)
				continue;
			for (i = 0; i < scale; i++)
				for (j = 0; j < scale; j++)
					ux_gfx_pset(f, x + b * scale + j, y + r * scale + i, c);
		}
}

int ux_gfx_text(struct ux_fb *f, int x, int y, const char *s, int n, int utf8, int fh,
                int scale, int fg, int bg)
{
	const char *e = s + n;
	int ch;

	if (scale < 1)
		scale = 1;
	while (s < e) {
		ch = utf8 ? ux_cp437_next(&s) : (unsigned char)*s++;
		ux_gfx_char(f, x, y, ch, fh, scale, fg, bg);
		x += 8 * scale;
	}
	return x;
}
