/* SPDX-License-Identifier: MIT */
/*
 * espux - code page 437 (the IBM PC's: accents, Greek, box drawing), the
 * character set of the fonts and of ebasic's strings, and UTF-8 (lib:
 * plain C, no platform needed).
 */
#ifndef ESPUX_CP437_H
#define ESPUX_CP437_H

#include <stdint.h>
#include "espux.h"

/* the Unicode of CP437 character c (0 to 255) */
unsigned ux_cp437_unicode(int c);

/* the CP437 code of Unicode u, 0xff when there is none; the control
 * characters below 0x20 and 0x7f are their own codes
 */
int ux_cp437_find(unsigned u);

/* the CP437 code of the character at *s, which moves past it: UTF-8, or
 * else one byte of ISO-8859-1 (Latin-1 terminals); 0xff (a blank) when
 * the code page has none. The control characters 0x00-0x1f and 0x7f are
 * returned as they are.
 */
int ux_cp437_next(const char **s);

/* the Unicode of the UTF-8 sequence starting with byte b, whose other
 * bytes are read with get(arg) (< 0 when there is none); b itself below
 * 0x80, -1 for an invalid sequence
 */
long ux_utf8_get(int b, int (*get)(void *arg), void *arg);

/* the UTF-8 of Unicode u (up to 0xffff) in buf, returns its length (1-3) */
int ux_utf8_put(char *buf, unsigned u);

#endif
