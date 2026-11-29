/* SPDX-License-Identifier: MIT */
/*
 * espux - the fonts of the displays: the 256 characters of the IBM PC's
 * code page 437 (accents, Greek, box drawing...), 8 pixels wide, one byte
 * per row from the top, bit 7 on the left. Plain C, also for a Unix build
 * of the application.
 */
#ifndef ESPUX_FONT_H
#define ESPUX_FONT_H

#include <stdint.h>
#include "espux.h"

extern const uint8_t ux_font8x8[256 * 8];     /* src/font8x8.c */
extern const uint8_t ux_font8x16[256 * 16];   /* src/font8x16.c */

/* the Unicode of CP437 character c (0 to 255) */
unsigned ux_cp437_unicode(int c);

/* the CP437 code of the character at *s, which moves past it: UTF-8, or
 * else one byte of ISO-8859-1 (Latin-1 terminals); 0xff (a blank) when
 * the code page has none. The control characters 0x00-0x1f and 0x7f are
 * returned as they are.
 */
int ux_cp437_next(const char **s);

#endif
