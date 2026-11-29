/* SPDX-License-Identifier: MIT */
/*
 * espux - PNG writing, see espux_png.h; from ebasic's Unix port. The rows
 * are made in pieces of a small buffer, which suits small stacks.
 */
#include "espux_png.h"

#define PIECE 256               /* pixels converted at once */

struct png {
	ux_out_fn out;
	void *arg;
	int err;
	uint32_t crc;
};

static uint32_t crc32(uint32_t c, const uint8_t *p, unsigned n)
{
	int k;

	while (n--) {
		c ^= *p++;
		for (k = 0; k < 8; k++)
			c = c & 1 ? 0xedb88320 ^ (c >> 1) : c >> 1;
	}
	return c;
}

static void raw(struct png *p, const void *buf, unsigned n)
{
	if (!p->err && p->out(p->arg, buf, n) < 0)
		p->err = 1;
}

static void put(struct png *p, const void *buf, unsigned n)
{
	p->crc = crc32(p->crc, buf, n);
	raw(p, buf, n);
}

static void be32(uint8_t *b, uint32_t v)
{
	b[0] = v >> 24, b[1] = v >> 16, b[2] = v >> 8, b[3] = v;
}

/* a chunk is written in pieces: chunk_start(), put()..., chunk_end() */
static void chunk_start(struct png *p, const char *type, uint32_t len)
{
	uint8_t b[4];

	be32(b, len);
	raw(p, b, 4);
	p->crc = 0xffffffff;
	put(p, type, 4);
}

static void chunk_end(struct png *p)
{
	uint8_t b[4];

	be32(b, ~p->crc);
	raw(p, b, 4);
}

ux_err_t ux_png_write(ux_out_fn out, void *arg, const uint8_t *fb, int w, int h,
                      int fb_w, int bpp, const uint32_t *pal)
{
	static const uint8_t sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
	uint8_t b[13], px[PIECE];
	uint32_t a1 = 1, a2 = 0, total, left = 0, i;
	unsigned long k;
	int x, y, n, m, ncol = 1 << bpp;
	unsigned blk;
	struct png p;

	if ((bpp != 1 && bpp != 4 && bpp != 8) || w <= 0 || h <= 0 || fb_w < w)
		return UX_EINVAL;
	p.out = out;
	p.arg = arg;
	p.err = 0;
	total = (uint32_t)(w + 1) * h;
	raw(&p, sig, 8);

	be32(b, w);
	be32(b + 4, h);
	b[8] = 8;	/* bits per pixel */
	b[9] = 3;	/* indexed colors */
	b[10] = b[11] = b[12] = 0;
	chunk_start(&p, "IHDR", 13);
	put(&p, b, 13);
	chunk_end(&p);

	chunk_start(&p, "PLTE", ncol * 3);
	for (i = 0; i < (uint32_t)ncol; i++) {
		b[0] = pal[i] >> 16, b[1] = pal[i] >> 8, b[2] = pal[i];
		put(&p, b, 3);
	}
	chunk_end(&p);

	/* zlib header, stored blocks of at most 65535 bytes, Adler-32; each
	 * row (a 0 filter byte and the pixels) goes in pieces cut across the
	 * blocks
	 */
	blk = (total + 65534) / 65535;
	chunk_start(&p, "IDAT", 2 + total + 5 * blk + 4);
	put(&p, "\x78\x01", 2);
	for (y = 0; y < h; y++) {
		for (x = -1; x < w; x += n) {
			/* the filter byte, then up to PIECE pixels */
			if (x < 0) {
				px[0] = 0;
				n = 1;
			} else {
				/* always 8 bits per pixel in the file: the
				 * pixels of the framebuffer by their index
				 */
				n = w - x < PIECE ? w - x : PIECE;
				for (i = 0; i < (uint32_t)n; i++) {
					k = (unsigned long)y * fb_w + x + i;
					px[i] = bpp == 8 ? fb[k] :
					        bpp == 4 ? (fb[k >> 1] >> (k & 1 ? 0 : 4)) & 15 :
					        (fb[k >> 3] >> (7 - (k & 7))) & 1;
				}
			}
			for (i = 0; i < (uint32_t)n; i++) {
				a1 = (a1 + px[i]) % 65521;
				a2 = (a2 + a1) % 65521;
			}
			for (i = 0; i < (uint32_t)n; i += m) {
				if (!left) {
					left = total > 65535 ? 65535 : total;
					total -= left;
					b[0] = !total;	/* last block */
					b[1] = left, b[2] = left >> 8;
					b[3] = ~left, b[4] = ~left >> 8;
					put(&p, b, 5);
				}
				m = n - i < left ? n - i : left;
				put(&p, px + i, m);
				left -= m;
			}
		}
	}
	be32(b, a2 << 16 | a1);
	put(&p, b, 4);
	chunk_end(&p);

	chunk_start(&p, "IEND", 0);
	chunk_end(&p);
	return p.err ? UX_EIO : UX_OK;
}
