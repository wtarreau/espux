/* SPDX-License-Identifier: MIT */
/*
 * espux - 7-segment characters drawn in a framebuffer of espux_gfx.h
 * (lib: plain C, no platform needed): big digits for a clock on a small
 * OLED, or bigger ones on an LCD. The default size is the one of the
 * iot-alarm clock: segments 10 pixels long and 3 thick, characters of
 * 12x21 pixels, an optional underline on rows 22-24, advanced by 13.
 *
 * Segments, numbered as the bits of a mask (bit 7: the underline):
 *
 *      0000
 *     5    1
 *     5    1
 *      6666
 *     4    2
 *     4    2
 *      3333
 *
 *      7777
 *
 * Adjacent segments share their ends, which are bevelled. ':' and '.'
 * are discs. The characters are the codes of Latin-1 / Unicode.
 */
#ifndef ESPUX_SEG7_H
#define ESPUX_SEG7_H

#include "espux_gfx.h"

/* the size argument: 0 or 1 the default size, 2 to 255 that many times
 * bigger (segments 9 * n apart and 3 * n thick), or UX_SEG7_SIZE() of
 * the distance between the segments' ends (the default is 9) and their
 * thickness (3)
 */
#define UX_SEG7_SIZE(len, thick) ((len) << 8 | (thick))

struct ux_seg7_dim {
	int w, h;       /* a character: len + thick wide, 2 len + thick high */
	int uh;         /* the height with the underline (2 thick + 1 lower) */
	int adv;        /* from a character to the next one (w + a gap) */
};

/* the dimensions of the characters of this size */
void ux_seg7_dim(int size, struct ux_seg7_dim *d);

/* the segments of character c (bits 0-6), 0 when it has none: digits,
 * the hex letters A-F of both cases (A b C d E F), letters which 7
 * segments show (G g H h I i J j L l N n O o P p Q q R r S s T t U u Y
 * y), ' ', '-', '_', '=', '"', '\'', '[', ']', '?' and the degree sign
 * (0xB0); ':' and '.' are discs, not segments
 */
int ux_seg7_segs(int c);

/* the segments of mask segs (bits 0-7) drawn in color fg with their top
 * left corner at x,y
 */
void ux_seg7_draw(struct ux_fb *f, int x, int y, int segs, int size, int fg);

/* character c at x,y in fg; its cell (adv x uh) first cleared to bg
 * unless bg < 0 (transparent); underlined if underline is not 0 (any
 * character, also a blank). Others than ux_seg7_segs()' and ':' or '.'
 * are blank. Returns the advance (d.adv).
 */
int ux_seg7_char(struct ux_fb *f, int x, int y, int c, int size, int fg, int bg, int underline);

/* the characters of s (UTF-8, or else Latin-1 bytes) from x,y, the one
 * at index uidx (from 0, < 0 for none) underlined; returns the x after
 * the text
 */
int ux_seg7_str(struct ux_fb *f, int x, int y, const char *s, int size, int fg, int bg, int uidx);

#endif
