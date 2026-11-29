/* SPDX-License-Identifier: MIT */
/*
 * espux - ILI9341 320x240 display on the SPI bus (ESP-IDF only). The
 * calls draw directly on the display, from any task (they are locked);
 * an application with a framebuffer sends it with ux_lcd_draw_indexed().
 * Colors are RGB565 in the order sent (ux_lcd_rgb() makes them).
 */
#ifndef ESPUX_LCD_H
#define ESPUX_LCD_H

#include <stdint.h>
#include "espux.h"

/* also on the Wio Terminal (platform/wio/lcd_wio.cpp, over TFT_eSPI):
 * the configuration is ignored there, and the colors are in the CPU's
 * byte order
 */
#if UX_ESP_IDF || UX_WIO
#define UX_HAVE_LCD 1

#define UX_LCD_W 320
#define UX_LCD_H 240

#ifdef __cplusplus
extern "C" {
#endif
struct ux_lcd_cfg {
	int cs, dc;              /* chip select, data/command */
	int bl;                  /* backlight, -1 if none */
	int mhz;                 /* SPI clock, 40 for most panels */
	int madctl;              /* orientation: 0x28 landscape */
};

/* sets the display up (NULL: the board's, from menuconfig), on the SPI
 * bus (set up with the board's pins if not yet), clears it, backlight
 * off. CS and DC are reserved (ux_pin_reserve), not the backlight: a
 * shell may dim it with ux_pwm(). Open the display before the SD card on
 * the same bus, whose commands it would answer otherwise. UX_ENOTSUP
 * when the board has none.
 */
ux_err_t ux_lcd_open(const struct ux_lcd_cfg *cfg);

/* 1 once ux_lcd_open() succeeded */
int ux_lcd_ready(void);

/* the backlight, 0 (off) to 100 %: a plain GPIO at 0 and 100, PWM on
 * LEDC timer and channel 0 in between (kept from ux_pwm() by
 * ux_lcd_open()), the duty growing with the square of pct, closer to the
 * perceived brightness. UX_ENOTSUP without backlight pin.
 */
ux_err_t ux_lcd_backlight(int pct);

/* 0xRRGGBB as an RGB565 color ready to send */
uint16_t ux_lcd_rgb(uint32_t rgb);

/* a rectangle of one color, clipped to the screen */
ux_err_t ux_lcd_fill(int x, int y, int w, int h, uint16_t color);

/* the text s (UTF-8 or Latin-1, see ux_cp437_next()) at x,y with the
 * 8x8 or 8x16 font (fh 8 or 16), each pixel drawn as scale x scale (1 to
 * 8). Characters which do not fit entirely are not drawn. Returns the x
 * after the text.
 */
int ux_lcd_text(int x, int y, const char *s, int fh, int scale, uint16_t fg, uint16_t bg);

/* the rectangle x,y,w,h of a framebuffer of palette indexes (bpp 4 or
 * 8 bits per pixel, the high nibble on the left, fb_w pixels per row, the
 * same origin as the screen), pal giving 0xRRGGBB for each index
 */
ux_err_t ux_lcd_draw_indexed(int x, int y, int w, int h, const uint8_t *fb, int fb_w,
                             int bpp, const uint32_t *pal);

/* w x h pixels, RGB565 in the order sent, row after row */
ux_err_t ux_lcd_draw(int x, int y, int w, int h, const uint16_t *px);
#ifdef __cplusplus
}
#endif
#endif
#endif
