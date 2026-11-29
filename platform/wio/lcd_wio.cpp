/* SPDX-License-Identifier: MIT */
/*
 * espux - the Wio Terminal's 320x240 ILI9341, see espux_lcd.h, through
 * the TFT_eSPI library of Seeed's core (which knows its wiring), in
 * landscape with the buttons on top. The backlight pin has no PWM: any
 * level above 0 is full brightness. Colors are RGB565 in the CPU's order
 * (TFT_eSPI swaps the bytes when sending).
 *
 * With UX_WIO_RTOS, the calls take a FreeRTOS mutex.
 */
#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#if UX_WIO_RTOS
#include <FreeRTOS.h>
#include <semphr.h>
#endif
#include "espux_lcd.h"
#include "espux_font.h"
#include "espux_cp437.h"

static TFT_eSPI tft;
static int ready;
static uint16_t line[UX_LCD_W];

#if UX_WIO_RTOS
static SemaphoreHandle_t mtx;
#define LOCK()   xSemaphoreTake(mtx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(mtx)
#else
#define LOCK()   do { } while (0)
#define UNLOCK() do { } while (0)
#endif

ux_err_t ux_lcd_open(const struct ux_lcd_cfg *cfg)
{
	(void)cfg;
	if (ready)
		return UX_OK;
#if UX_WIO_RTOS
	mtx = xSemaphoreCreateMutex();
	if (!mtx)
		return UX_ENOMEM;
#endif
	tft.begin();
	tft.setRotation(3);
	tft.fillScreen(TFT_BLACK);
	pinMode(LCD_BACKLIGHT, OUTPUT);
	digitalWrite(LCD_BACKLIGHT, LOW);
	ready = 1;
	return UX_OK;
}

int ux_lcd_ready(void)
{
	return ready;
}

ux_err_t ux_lcd_backlight(int pct)
{
	if (!ready)
		return UX_EBUSY;
	if (pct < 0 || pct > 100)
		return UX_EINVAL;
	digitalWrite(LCD_BACKLIGHT, pct ? HIGH : LOW);
	return UX_OK;
}

uint16_t ux_lcd_rgb(uint32_t c)
{
	return (c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f);
}

/* the rectangle clipped to the screen; 0 if nothing is left */
static int clip(int *x, int *y, int *w, int *h)
{
	if (*x < 0) {
		*w += *x;
		*x = 0;
	}
	if (*y < 0) {
		*h += *y;
		*y = 0;
	}
	if (*x + *w > UX_LCD_W)
		*w = UX_LCD_W - *x;
	if (*y + *h > UX_LCD_H)
		*h = UX_LCD_H - *y;
	return *w > 0 && *h > 0;
}

ux_err_t ux_lcd_fill(int x, int y, int w, int h, uint16_t color)
{
	if (!ready)
		return UX_EBUSY;
	if (!clip(&x, &y, &w, &h))
		return UX_OK;
	LOCK();
	tft.fillRect(x, y, w, h, color);
	UNLOCK();
	return UX_OK;
}

int ux_lcd_text(int x, int y, const char *s, int fh, int scale, uint16_t fg, uint16_t bg)
{
	const uint8_t *font = fh == 16 ? ux_font8x16 : ux_font8x8, *g;
	int r, i, k, w;

	if (!ready || scale < 1 || scale > 8)
		return x;
	fh = fh == 16 ? 16 : 8;
	w = 8 * scale;
	LOCK();
	tft.startWrite();
	while (*s) {
		g = font + ux_cp437_next(&s) * fh;
		/* whole characters only */
		if (x >= 0 && y >= 0 && x + w <= UX_LCD_W && y + fh * scale <= UX_LCD_H) {
			tft.setAddrWindow(x, y, w, fh * scale);
			for (r = 0; r < fh; r++) {
				for (i = 0; i < 8; i++)
					for (k = 0; k < scale; k++)
						line[i * scale + k] = g[r] & (0x80 >> i) ? fg : bg;
				for (k = 0; k < scale; k++)
					tft.pushColors(line, w, true);
			}
		}
		x += w;
	}
	tft.endWrite();
	UNLOCK();
	return x;
}

ux_err_t ux_lcd_draw_indexed(int x, int y, int w, int h, const uint8_t *fb, int fb_w,
                             int bpp, const uint32_t *pal)
{
	static uint16_t col[256];
	int i, j, px;

	if (!ready)
		return UX_EBUSY;
	if (bpp != 1 && bpp != 4 && bpp != 8)
		return UX_EINVAL;
	if (!clip(&x, &y, &w, &h))
		return UX_OK;
	LOCK();
	for (i = 0; i < 1 << bpp; i++)
		col[i] = ux_lcd_rgb(pal[i]);
	tft.startWrite();
	tft.setAddrWindow(x, y, w, h);
	for (j = y; j < y + h; j++) {
		for (i = x; i < x + w; i++) {
			if (bpp == 8) {
				px = fb[j * fb_w + i];
			} else if (bpp == 4) {
				px = fb[(j * fb_w + i) >> 1];
				px = i & 1 ? px & 15 : px >> 4;
			} else
				px = fb[(j * fb_w + i) >> 3] >> (7 - (i & 7)) & 1;
			line[i - x] = col[px];
		}
		tft.pushColors(line, w, true);
	}
	tft.endWrite();
	UNLOCK();
	return UX_OK;
}

ux_err_t ux_lcd_draw(int x, int y, int w, int h, const uint16_t *px)
{
	int j;

	if (!ready)
		return UX_EBUSY;
	if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > UX_LCD_W || y + h > UX_LCD_H)
		return UX_EINVAL;
	LOCK();
	tft.startWrite();
	tft.setAddrWindow(x, y, w, h);
	for (j = 0; j < h; j++)
		tft.pushColors((uint16_t *)px + j * w, w, true);
	tft.endWrite();
	UNLOCK();
	return UX_OK;
}
