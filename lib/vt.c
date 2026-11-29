/* SPDX-License-Identifier: MIT */
/*
 * espux - a text terminal drawn in a framebuffer, see espux_vt.h.
 * The cells are written directly in the pixels (a console prints a lot),
 * the changed area given to ux_fb_dirty().
 */
#include <string.h>
#include "espux_vt.h"
#include "espux_font.h"

/* ANSI color numbers to CGA ones */
static const uint8_t ansi2cga[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

/* address of pixel row y, column x (a multiple of 8: a whole byte at
 * any depth, the rows starting on bytes as ux_vt_init() checked)
 */
static uint8_t *pix(struct ux_vt *v, int x, int y)
{
	return v->fb->px + ((unsigned)y * v->fb->w + x) * v->fb->bpp / 8;
}

/* character rows r0 to r1 (included) in the background color */
static void clear_rows(struct ux_vt *v, int r0, int r1)
{
	struct ux_fb *f = v->fb;
	int y;

	for (y = r0 * v->fh; y < (r1 + 1) * v->fh; y++)
		memset(pix(v, 0, y), f->bpp == 1 ? (v->bg ? 0xff : 0) : f->bpp == 4 ? v->bg * 0x11 : v->bg,
		       (unsigned)f->w * f->bpp / 8);
	ux_fb_dirty(f, 0, r0 * v->fh, f->w - 1, (r1 + 1) * v->fh - 1);
}

/* character c at cell (col, row), in fg on bg */
static void put_cell(struct ux_vt *v, int col, int row, int c, int fg, int bg)
{
	const uint8_t *g = (v->fh == 16 ? ux_font8x16 : ux_font8x8) + c * v->fh;
	uint8_t *p;
	int y, x, b;

	for (y = 0; y < v->fh; y++) {
		p = pix(v, col * 8, row * v->fh + y);
		b = g[y];
		if (v->fb->bpp == 1) {
			/* monochrome: any color but black is lit */
			*p = (fg ? b : 0) | (bg ? ~b & 0xff : 0);
		} else if (v->fb->bpp == 4) {
			for (x = 0; x < 8; x += 2, b <<= 2)
				*p++ = (b & 0x80 ? fg : bg) << 4 | (b & 0x40 ? fg : bg);
		} else {
			for (x = 0; x < 8; x++, b <<= 1)
				*p++ = b & 0x80 ? fg : bg;
		}
	}
	ux_fb_dirty(v->fb, col * 8, row * v->fh, col * 8 + 7, row * v->fh + v->fh - 1);
}

/* the rows of r0 to r1 moved up (n > 0) or down (n < 0) by one */
static void scroll(struct ux_vt *v, int r0, int r1, int n)
{
	unsigned rowb = (unsigned)v->fb->w * v->fb->bpp / 8 * v->fh;

	if (r1 < r0)
		return;
	if (n > 0) {
		memmove(pix(v, 0, r0 * v->fh), pix(v, 0, (r0 + 1) * v->fh), rowb * (r1 - r0));
		clear_rows(v, r1, r1);
	} else {
		memmove(pix(v, 0, (r0 + 1) * v->fh), pix(v, 0, r0 * v->fh), rowb * (r1 - r0));
		clear_rows(v, r0, r0);
	}
	ux_fb_dirty(v->fb, 0, r0 * v->fh, v->fb->w - 1, (r1 + 1) * v->fh - 1);
}

static void line_feed(struct ux_vt *v)
{
	if (v->cy == v->bot)
		scroll(v, v->top, v->bot, 1);
	else if (v->cy < v->rows - 1)
		v->cy++;
}

static void put_char(struct ux_vt *v, int c)
{
	if (v->wrap) {
		v->cx = 0;
		line_feed(v);
		v->wrap = 0;
	}
	put_cell(v, v->cx, v->cy, c, v->fg, v->bg);
	if (v->cx == v->cols - 1)
		v->wrap = 1;
	else
		v->cx++;
}

static char *put_num(char *p, int n)
{
	if (n >= 10)
		p = put_num(p, n / 10);
	*p++ = '0' + n % 10;
	return p;
}

static int clamp(int n, int lo, int hi)
{
	return n < lo ? lo : n > hi ? hi : n;
}

static void sgr(struct ux_vt *v)
{
	int i, p;

	for (i = 0; i < v->np || i == 0; i++) {
		p = v->np ? v->par[i] : 0;
		if (p == 0)
			v->fg = 7, v->bg = 0;
		else if (p >= 30 && p <= 37)
			v->fg = ansi2cga[p - 30];
		else if (p >= 90 && p <= 97)
			v->fg = ansi2cga[p - 90] + 8;
		else if (p >= 40 && p <= 47)
			v->bg = ansi2cga[p - 40];
		else if (p >= 100 && p <= 107)
			v->bg = ansi2cga[p - 100] + 8;
		else if (p == 1)
			v->fg |= 8;
		else if (p == 39)
			v->fg = 7;
		else if (p == 49)
			v->bg = 0;
	}
}

/* the final character of a CSI sequence */
static void csi(struct ux_vt *v, int c)
{
	int a = v->np > 0 && v->par[0] ? v->par[0] : 1;
	int b = v->np > 1 && v->par[1] ? v->par[1] : 1;
	int x;

	if (v->priv) {
		/* ESC[?25l / ESC[?25h: cursor shown or not */
		if (v->np && v->par[0] == 25 && (c == 'l' || c == 'h'))
			v->hidden = c == 'l';
		return;
	}
	v->wrap = 0;
	switch (c) {
	case 'H':
	case 'f':
		v->cy = clamp(a - 1, 0, v->rows - 1);
		v->cx = clamp(b - 1, 0, v->cols - 1);
		break;
	case 'A':
		v->cy = clamp(v->cy - a, 0, v->rows - 1);
		break;
	case 'B':
		v->cy = clamp(v->cy + a, 0, v->rows - 1);
		break;
	case 'C':
		v->cx = clamp(v->cx + a, 0, v->cols - 1);
		break;
	case 'D':
		v->cx = clamp(v->cx - a, 0, v->cols - 1);
		break;
	case 'J':
		/* 0: to the end of the screen, 1: from its start, 2: all */
		a = v->np ? v->par[0] : 0;
		if (a == 2) {
			clear_rows(v, 0, v->rows - 1);
			break;
		}
		for (x = a ? 0 : v->cx; a ? x <= v->cx : x < v->cols; x++)
			put_cell(v, x, v->cy, ' ', v->fg, v->bg);
		if (a && v->cy > 0)
			clear_rows(v, 0, v->cy - 1);
		else if (!a && v->cy < v->rows - 1)
			clear_rows(v, v->cy + 1, v->rows - 1);
		break;
	case 'K':
		a = v->np ? v->par[0] : 0;
		for (x = a ? 0 : v->cx; x < v->cols && (a != 1 || x <= v->cx); x++)
			put_cell(v, x, v->cy, ' ', v->fg, v->bg);
		break;
	case 'L':
		/* inserts lines at the cursor, inside the scrolling region */
		while (a-- && v->cy >= v->top && v->cy <= v->bot)
			scroll(v, v->cy, v->bot, -1);
		break;
	case 'M':
		while (a-- && v->cy >= v->top && v->cy <= v->bot)
			scroll(v, v->cy, v->bot, 1);
		break;
	case 'r':
		v->top = v->np > 0 && v->par[0] ? clamp(v->par[0] - 1, 0, v->rows - 1) : 0;
		v->bot = v->np > 1 && v->par[1] ? clamp(v->par[1] - 1, 0, v->rows - 1) : v->rows - 1;
		if (v->bot <= v->top)
			v->top = 0, v->bot = v->rows - 1;
		v->cx = v->cy = 0;
		break;
	case 'm':
		sgr(v);
		break;
	case 'n':
		/* ESC[6n: the cursor position, answered as typed keys */
		if (v->np && v->par[0] == 6) {
			char *p = v->rep;

			*p++ = 27, *p++ = '[';
			p = put_num(p, v->cy + 1);
			*p++ = ';';
			p = put_num(p, v->cx + 1);
			*p++ = 'R';
			v->rlen = p - v->rep;
			v->rpos = 0;
		}
		break;
	}
}

void ux_vt_init(struct ux_vt *v, struct ux_fb *f, int fh)
{
	memset(v, 0, sizeof(*v));
	v->fb = f;
	v->fh = fh == 16 ? 16 : 8;
	/* cells are whole bytes on rows starting on bytes; else (an odd
	 * width at 4 bpp, not a multiple of 8 at 1 bpp) no terminal at all:
	 * ux_vt_write() and ux_vt_cursor() do nothing
	 */
	if (f->w * f->bpp % 8 == 0) {
		v->cols = f->w / 8;
		v->rows = f->h / v->fh;
	}
	v->bot = v->rows - 1;
	v->fg = 7;
}

void ux_vt_write(struct ux_vt *v, const void *s, int n)
{
	const uint8_t *p = s;
	int i, c;

	if (v->cols < 1 || v->rows < 1)
		return;
	for (i = 0; i < n; i++) {
		c = p[i];
		switch (v->st) {
		case 1:		/* after ESC */
			if (c == '[') {
				v->st = 2;
				v->np = v->priv = 0;
				v->par[0] = 0;
			} else
				v->st = 0;	/* other sequences are ignored */
			continue;
		case 2:		/* in ESC[ ... */
			if (c == '?') {
				v->priv = 1;
			} else if (c >= '0' && c <= '9') {
				if (!v->np)
					v->np = 1;
				if (v->par[v->np - 1] < 1000)
					v->par[v->np - 1] = v->par[v->np - 1] * 10 + c - '0';
			} else if (c == ';') {
				if (!v->np)
					v->np = 1;
				if (v->np < 6)
					v->par[v->np++] = 0;
			} else {
				v->st = 0;
				if (c >= 0x40 && c <= 0x7e)
					csi(v, c);
			}
			continue;
		}
		switch (c) {
		case 27:
			v->st = 1;
			break;
		case 13:
			v->cx = 0;
			v->wrap = 0;
			break;
		case 10:
			line_feed(v);
			v->wrap = 0;
			break;
		case 8:
			if (v->cx > 0)
				v->cx--;
			v->wrap = 0;
			break;
		case 9:
			v->cx = clamp((v->cx + 8) & ~7, 0, v->cols - 1);
			break;
		case 7:
		case 0:
			break;
		default:
			put_char(v, c);
		}
	}
	ux_fb_flush(v->fb);
}

int ux_vt_reply(struct ux_vt *v)
{
	return v->rpos < v->rlen ? (uint8_t)v->rep[v->rpos++] : -1;
}

void ux_vt_cursor(struct ux_vt *v, int on)
{
	struct ux_fb *f = v->fb;
	int x, y, i = 0, cx = v->cx * 8;
	int col = v->fg == v->bg ? 15 - v->bg : v->fg;

	if (v->cols < 1 || v->rows < 1)
		return;
	if (f->bpp == 1)
		col = !v->bg;
	on = !!on;
	if (on == v->cur)
		return;
	v->cur = on;
	for (y = (v->cy + 1) * v->fh - 2; y < (v->cy + 1) * v->fh; y++) {
		for (x = cx; x < cx + 8; x++, i++) {
			if (on)
				v->under[i] = ux_gfx_get(f, x, y);
			ux_gfx_pset(f, x, y, on ? col : v->under[i]);
		}
	}
	ux_fb_flush(f);
}
