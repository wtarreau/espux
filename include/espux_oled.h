/* SPDX-License-Identifier: MIT */
/*
 * espux - SSD1306 monochrome OLED over I2C (drivers/: a chip driver over
 * espux's bus calls, no platform code): 128x32, 128x64 or 64x32 panels
 * showing a framebuffer of espux_gfx.h, normally at 1 bpp (512 bytes for
 * 128x32). Only the area changed since the last flush is sent, in short
 * I2C writes, the ESP8266's software I2C masking the interrupts during
 * each. No task, no allocation: the application keeps the struct.
 */
#ifndef ESPUX_OLED_H
#define ESPUX_OLED_H

#include "espux_gfx.h"

#ifndef UX_I2C_XFER_FN
#define UX_I2C_XFER_FN
/* an I2C transfer as ux_i2c_xfer() (espux_hw.h) does it */
typedef ux_err_t (*ux_i2c_xfer_fn)(int addr, const void *w, int wn, void *r, int rn);
#endif

struct ux_oled_cfg {
	int addr;               /* 7-bit address, 0 for 0x3c */
	int w, h;               /* 8 to 128 x 16 to 64 (multiple of 8): e.g.
	                         * 128x64, 128x32, 64x48, 72x40
	                         */
	int col_ofs;            /* the controller's column of x = 0: panels
	                         * narrower than 128 are centered, (128 - w) /
	                         * 2 (64-wide: 32, 72-wide: 28)
	                         */
	int iref;               /* not 0: the internal current reference
	                         * (0xad 0x30), which the 0.42" 72x40 panels
	                         * need
	                         */
	int flip;               /* not 0: rotated by 180 degrees */
	int compins;            /* 0: guessed (0x02 for 128x32, else 0x12) */
	ux_i2c_xfer_fn xfer;    /* NULL: ux_i2c_xfer(), the bus opened by
	                         * ux_i2c_open()
	                         */
};

struct ux_oled {
	struct ux_oled_cfg cfg;
	struct ux_fb *fb;       /* flushed by ux_oled_flush() */
	ux_err_t err;           /* the first error of the flushes, sticky */
};

/* the panel set up (cleared, then shown) on the I2C bus: UX_EINVAL for
 * a bad setting, else the bus' error (UX_EIO: nothing at addr, UX_EBUSY:
 * bus not opened, UX_ENOTSUP: no I2C there and no xfer given)
 */
ux_err_t ux_oled_open(struct ux_oled *o, const struct ux_oled_cfg *cfg);

/* f set up as o's framebuffer over px (ux_fb_size(w, h, 1) bytes, the
 * application's), black and white in pal (2 entries), flushed to o by
 * ux_fb_flush(); px is cleared
 */
ux_err_t ux_oled_fb_init(struct ux_oled *o, struct ux_fb *f, void *px, uint32_t *pal);

/* the flush function of a framebuffer (arg: the struct ux_oled): the
 * rectangle x,y,w,h of o->fb sent, any pixel but 0 lit; an error goes
 * to o->err
 */
void ux_oled_flush(void *arg, int x, int y, int w, int h);

/* the rectangle x,y,w,h of px sent, px being the panel's w x h pixels at
 * 1 bpp as espux_gfx.h lays them out (row after row, the leftmost pixel
 * in the high bit): for an application with a framebuffer of its own,
 * without struct ux_fb; an error goes to o->err
 */
void ux_oled_draw(struct ux_oled *o, const uint8_t *px, int x, int y, int w, int h);

/* the brightness, 0 to 100 % (the panel stays on at 0) */
ux_err_t ux_oled_contrast(struct ux_oled *o, int pct);

/* the panel on or off (sleeping, a few uA), its pixels kept */
ux_err_t ux_oled_power(struct ux_oled *o, int on);

/* the pixels shown inverted (not 0) or as they are */
ux_err_t ux_oled_invert(struct ux_oled *o, int on);

#endif
