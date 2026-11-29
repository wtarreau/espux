/* SPDX-License-Identifier: MIT */
/*
 * espux - a text terminal drawn in a framebuffer (lib: plain C, no
 * platform needed), from ebasic's LCD console: the VT100 subset that
 * full-screen editors send (cursor moves, erasing, scrolling region,
 * inserted / deleted lines, colors, the cursor position query), with
 * the CP437 characters of espux's 8x8 or 8x16 font. The keys are the
 * application's: it only reads the answers to ESC[6n with ux_vt_reply().
 */
#ifndef ESPUX_VT_H
#define ESPUX_VT_H

#include "espux_gfx.h"

struct ux_vt {
	struct ux_fb *fb;               /* drawn there (shared with graphics) */
	int fh, cols, rows;             /* font height, size in characters */
	int cx, cy, top, bot;           /* cursor, scrolling region (rows) */
	uint8_t fg, bg;                 /* colors 0-15 */
	uint8_t hidden;                 /* ESC[?25l: no cursor wanted */
	/* private */
	uint8_t wrap, st, np, priv, cur;
	int par[6];
	char rep[16];
	uint8_t rlen, rpos;
	uint8_t under[16];              /* the pixels under the cursor */
};

/* the terminal over f with the font of height fh (8 or 16): f->w / 8
 * columns, f->h / fh rows, white on black, the cursor top left; nothing
 * is cleared. The rows of pixels must start on bytes (f->w even at 4
 * bpp, a multiple of 8 at 1 bpp, where any color but 0 is lit), else
 * the terminal has no cells and draws nothing.
 */
void ux_vt_init(struct ux_vt *v, struct ux_fb *f, int fh);

/* the n bytes of s drawn (CP437 characters, control characters and
 * escape sequences), then flushed (ux_fb_flush())
 */
void ux_vt_write(struct ux_vt *v, const void *s, int n);

/* the next byte of the answer to ESC[6n (ESC [ row ; col R), to give as
 * typed; -1 if none
 */
int ux_vt_reply(struct ux_vt *v);

/* the cursor (the two bottom pixel rows of its cell, in the text color)
 * shown or removed, flushed; to blink it while waiting for keys
 */
void ux_vt_cursor(struct ux_vt *v, int on);

#endif
