/* SPDX-License-Identifier: MIT */
/*
 * espux - graphics (lib: plain C, no platform needed): drawing in a
 * framebuffer of palette indexes, from ebasic's graphics statements. The
 * area changed since the last flush is kept per band of rows, and
 * ux_fb_flush() passes it to the application's function as a few
 * rectangles (a display driver: ux_lcd_draw_indexed()); or the whole
 * framebuffer is saved as PNG (espux_png.h).
 *
 * Pixels: bpp 1 (2 colors, eight pixels per byte, the left one in the
 * most significant bit: a monochrome OLED), 4 (16 colors, two pixels per
 * byte, the left one in the high nibble) or 8 (256 colors), w pixels per
 * row, the rows following each other without padding (a row starts on a
 * byte when w * bpp is a multiple of 8). Colors are palette indexes,
 * masked to the depth (c & 1 at 1 bpp); ux_fb_rgb() finds the nearest
 * one of a 0xRRGGBB color.
 */
#ifndef ESPUX_GFX_H
#define ESPUX_GFX_H

#include <stdint.h>
#include "espux.h"

#define UX_FB_BANDS 32

struct ux_fb {
	uint8_t *px;            /* the pixels */
	int w, h, bpp;
	uint32_t *pal;          /* 1 << bpp colors, 0xRRGGBB */
	/* the changed rectangles are passed there by ux_fb_flush() */
	void (*flush)(void *arg, int x, int y, int w, int h);
	void *arg;
	/* private: the changed area of each band of 1 << bsh rows, empty
	 * if dx0 > dx1
	 */
	int bsh;
	uint16_t dx0[UX_FB_BANDS], dy0[UX_FB_BANDS], dx1[UX_FB_BANDS], dy1[UX_FB_BANDS];
};

/* sets f up over px (w x h pixels of bpp 1, 4 or 8) with the colors of pal
 * (1 << bpp entries), which keep their values; flush may be NULL.
 * UX_EINVAL for bad sizes. Nothing is cleared.
 */
ux_err_t ux_fb_init(struct ux_fb *f, void *px, int w, int h, int bpp, uint32_t *pal,
                    void (*flush)(void *arg, int x, int y, int w, int h), void *arg);

/* the bytes of a framebuffer of w x h pixels */
long ux_fb_size(int w, int h, int bpp);

/* the default palette: black and white at 1 bpp; else 0-15 the 16 CGA
 * colors, then (8 bpp) the 64 colors of 4 levels of red, green and
 * blue, the others black
 */
void ux_fb_palette_default(struct ux_fb *f);

/* the index of the palette color nearest to rgb (0xRRGGBB) */
int ux_fb_rgb(const struct ux_fb *f, uint32_t rgb);

/* the rectangle x0,y0 - x1,y1 (inclusive, within the framebuffer) was
 * changed by writing the pixels directly
 */
void ux_fb_dirty(struct ux_fb *f, int x0, int y0, int x1, int y1);

/* passes the changed area to f->flush (adjacent bands together when
 * this does not send many more unchanged pixels), then forgets it
 */
void ux_fb_flush(struct ux_fb *f);

/* a pixel set to c, clipped; inline, being the base of all drawing */
static inline void ux_gfx_pset(struct ux_fb *f, int x, int y, int c)
{
	unsigned i;

	if ((unsigned)x >= (unsigned)f->w || (unsigned)y >= (unsigned)f->h)
		return;
	i = (unsigned)y * f->w + x;
	if (f->bpp == 8)
		f->px[i] = c;
	else if (f->bpp == 4)
		f->px[i >> 1] = i & 1 ? (f->px[i >> 1] & 0xf0) | (c & 15) :
		                        (f->px[i >> 1] & 0x0f) | (c & 15) << 4;
	else if (c & 1)
		f->px[i >> 3] |= 0x80 >> (i & 7);
	else
		f->px[i >> 3] &= ~(0x80 >> (i & 7));
	i = y >> f->bsh;
	if (x < f->dx0[i])
		f->dx0[i] = x;
	if (x > f->dx1[i])
		f->dx1[i] = x;
	if (y < f->dy0[i])
		f->dy0[i] = y;
	if (y > f->dy1[i])
		f->dy1[i] = y;
}

/* the color of a pixel, -1 outside */
static inline int ux_gfx_get(const struct ux_fb *f, int x, int y)
{
	unsigned i;

	if ((unsigned)x >= (unsigned)f->w || (unsigned)y >= (unsigned)f->h)
		return -1;
	i = (unsigned)y * f->w + x;
	if (f->bpp == 8)
		return f->px[i];
	if (f->bpp == 4)
		return i & 1 ? f->px[i >> 1] & 15 : f->px[i >> 1] >> 4;
	return f->px[i >> 3] >> (7 - (i & 7)) & 1;
}

/* a line (both ends drawn), the outline of a box, a filled box, a
 * circle of radius r, all clipped
 */
void ux_gfx_line(struct ux_fb *f, int x0, int y0, int x1, int y1, int c);
void ux_gfx_box(struct ux_fb *f, int x0, int y0, int x1, int y1, int c);
void ux_gfx_boxf(struct ux_fb *f, int x0, int y0, int x1, int y1, int c);
void ux_gfx_circle(struct ux_fb *f, int x, int y, int r, int c);

/* a disc: the circle of radius r and its inside (radius 2: 5x5 pixels
 * less the corners)
 */
void ux_gfx_disc(struct ux_fb *f, int x, int y, int r, int c);

/* fills with c from x,y the pixels neither of color border nor already
 * c (border = c: the area of the color at x,y... up to c), scanline by
 * scanline; the seeds go in stack (n int16_t, the application's memory:
 * a few hundred for most shapes). UX_ENOMEM when it is too small (the
 * area is then partly filled).
 */
ux_err_t ux_gfx_paint(struct ux_fb *f, int x, int y, int c, int border, int16_t *stack, int n);

/* CP437 character ch with the 8x8 or 8x16 font (fh 8 or 16), each pixel
 * scale x scale, in fg on bg (bg < 0: transparent), its top left corner
 * at x,y
 */
void ux_gfx_char(struct ux_fb *f, int x, int y, int ch, int fh, int scale, int fg, int bg);

/* the n bytes of s, CP437 (utf8 = 0) or UTF-8 / Latin-1 (utf8 = 1),
 * from x,y; returns the x after the text
 */
int ux_gfx_text(struct ux_fb *f, int x, int y, const char *s, int n, int utf8, int fh,
                int scale, int fg, int bg);

#endif
