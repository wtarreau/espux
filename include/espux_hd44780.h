/* SPDX-License-Identifier: MIT */
/*
 * espux - HD44780 character LCDs (and compatibles: KS0066, ST7066...),
 * the common 1, 2 or 4 lines of 8 to 40 characters (drivers/: a chip
 * driver over espux's pin and I2C calls). Text is placed at a column and
 * a line, the driver turning it into the controller's instructions, sent
 * 4 bits at a time over one of:
 *
 *   UX_HD_I2C   a PCF8574 (or PCF8574A) "I2C backpack", on the bus of
 *               ux_i2c_open(), at 0x27 by default (0x3F for the A);
 *               the backlight follows ux_hd_backlight()
 *   UX_HD_GPIO  6 pins: RS, E, D4, D5, D6, D7 (R/W to the ground)
 *   UX_HD_595   a 74HC595 shift register: data, clock and latch pins
 *               (RCLK); latch -1 for the 2-wire wiring, where RCLK is
 *               tied to the clock and E is data AND Q7 (a diode and a
 *               resistor, as for LiquidCrystal_SR2W)
 *
 * The bits of the PCF8574 or 74HC595 going to the LCD differ between
 * boards: map gives them as 8 characters, the bit (0-7) of RS, R/W, E,
 * backlight, D4, D5, D6, D7, '-' for none. NULL: "01234567" for the
 * PCF8574 (the usual backpacks), "1-276543" for a 74HC595 with a latch
 * (Adafruit's backpack), "2--13456" for the 2-wire one (Q7 drives E).
 *
 * Bytes are sent as they are: ASCII, and 0 to 7 the glyphs defined with
 * ux_hd_glyph(). Most 16x1 modules are wired as 8x2 (the right half is
 * the second line): open them as 8 columns and 2 lines.
 */
#ifndef ESPUX_HD44780_H
#define ESPUX_HD44780_H

#include <stdint.h>
#include "espux.h"

#ifndef UX_I2C_XFER_FN
#define UX_I2C_XFER_FN
/* an I2C transfer as ux_i2c_xfer() (espux_hw.h) does it */
typedef ux_err_t (*ux_i2c_xfer_fn)(int addr, const void *w, int wn, void *r, int rn);
#endif

#define UX_HD_I2C  0
#define UX_HD_GPIO 1
#define UX_HD_595  2

struct ux_hd_cfg {
	int bus;                /* UX_HD_* */
	int pins[6];            /* GPIO: RS, E, D4-D7; 595: data, clock, latch */
	int addr;               /* I2C: 0 for 0x27 */
	int cols, rows;         /* 8 to 40, 1, 2 or 4; 80 characters at most */
	const char *map;        /* PCF8574 / 74HC595 bits, NULL: the usual */
	ux_i2c_xfer_fn xfer;    /* I2C: NULL for ux_i2c_xfer() */
};

#ifdef __cplusplus
extern "C" {
#endif

/* sets the display up (cleared, backlight on, no cursor), closing the
 * one opened before. UX_EINVAL: bad geometry, map or pin; UX_EIO: no
 * PCF8574 answers; UX_ENOTSUP: the bus is missing on this platform.
 */
ux_err_t ux_hd_open(const struct ux_hd_cfg *cfg);

/* forgets the display (its pins become inputs) */
void ux_hd_close(void);

/* 1 and its settings in *cfg (if not NULL) when one is open */
int ux_hd_info(struct ux_hd_cfg *cfg);

/* n bytes of s at column x of line y (from 0), cut at the end of the
 * line. UX_EBUSY: no display open
 */
ux_err_t ux_hd_print(int x, int y, const void *s, int n);

/* clears the display */
ux_err_t ux_hd_clear(void);

/* the cursor at x, y: mode 0 hidden, 1 underline, 2 blinking block */
ux_err_t ux_hd_cursor(int x, int y, int mode);

/* the backlight on or off: UX_ENOTSUP when not wired (GPIO, map) */
ux_err_t ux_hd_backlight(int on);

/* glyph c (0-7) from 8 rows of 5 pixels (bit 4 the leftmost) */
ux_err_t ux_hd_glyph(int c, const uint8_t rows[8]);

#ifdef __cplusplus
}
#endif

#endif
