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

extern const uint8_t ux_font8x8[256 * 8];     /* lib/font8x8.c */
extern const uint8_t ux_font8x16[256 * 16];   /* lib/font8x16.c */

/* the character set of the fonts */
#include "espux_cp437.h"

#endif
