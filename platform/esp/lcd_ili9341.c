/* SPDX-License-Identifier: MIT */
/*
 * espux - ILI9341 display, see espux_lcd.h.
 */
#include <string.h>
#include "espux_lcd.h"

#if UX_HAVE_LCD
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "espux_hw.h"
#include "espux_spi.h"
#include "espux_font.h"

#define BUF_PX   (16 * UX_LCD_W)        /* pixels per transfer */
#define BIT_IF(n) ((n) >= 0 && (n) < 64 ? 1ULL << (n) : 0)

static struct ux_lcd_cfg lc;
static spi_device_handle_t dev;
static SemaphoreHandle_t lock;
static uint16_t *buf;                   /* BUF_PX pixels, DMA capable */
static int bl_pwm;                      /* the backlight is on the LEDC */

/* sends a command byte (DC low) then its parameters (DC high) */
static void cmd(int c, const void *data, int len)
{
	spi_transaction_t t = { .length = 8, .flags = SPI_TRANS_USE_TXDATA };

	t.tx_data[0] = c;
	gpio_set_level(lc.dc, 0);
	spi_device_polling_transmit(dev, &t);
	if (len) {
		memset(&t, 0, sizeof(t));
		t.length = len * 8;
		t.tx_buffer = data;
		gpio_set_level(lc.dc, 1);
		spi_device_polling_transmit(dev, &t);
	}
}

/* initialization: power, gamma and timing values of most ILI9341 panels;
 * a length of 0x80 waits 120 ms after the command. The orientation
 * (0x36) is set afterwards.
 */
static const uint8_t init_seq[] = {
	0x01, 0x80,                                  /* software reset */
	0xef, 3, 0x03, 0x80, 0x02,
	0xcf, 3, 0x00, 0xc1, 0x30,                   /* power control B */
	0xed, 4, 0x64, 0x03, 0x12, 0x81,             /* power on sequence */
	0xe8, 3, 0x85, 0x00, 0x78,                   /* driver timing A */
	0xcb, 5, 0x39, 0x2c, 0x00, 0x34, 0x02,       /* power control A */
	0xf7, 1, 0x20,                               /* pump ratio */
	0xea, 2, 0x00, 0x00,                         /* driver timing B */
	0xc0, 1, 0x23,                               /* power control 1 */
	0xc1, 1, 0x10,                               /* power control 2 */
	0xc5, 2, 0x3e, 0x28,                         /* VCOM control 1 */
	0xc7, 1, 0x86,                               /* VCOM control 2 */
	0x3a, 1, 0x55,                               /* 16 bits per pixel */
	0xb1, 2, 0x00, 0x18,                         /* frame rate */
	0xb6, 3, 0x08, 0x82, 0x27,                   /* display function */
	0xf2, 1, 0x00,                               /* 3 gamma off */
	0x26, 1, 0x01,                               /* gamma curve */
	0xe0, 15, 0x0f, 0x31, 0x2b, 0x0c, 0x0e, 0x08, 0x4e, 0xf1,
	          0x37, 0x07, 0x10, 0x03, 0x0e, 0x09, 0x00,
	0xe1, 15, 0x00, 0x0e, 0x14, 0x03, 0x11, 0x07, 0x31, 0xc1,
	          0x48, 0x08, 0x0f, 0x0c, 0x31, 0x36, 0x0f,
	0x11, 0x80,                                  /* sleep out */
	0x29, 0,                                     /* display on */
};

/* the rectangle where the next pixels go, DC left high for them */
static void window(int x, int y, int w, int h)
{
	uint8_t a[4];

	a[0] = x >> 8, a[1] = x, a[2] = (x + w - 1) >> 8, a[3] = x + w - 1;
	cmd(0x2a, a, 4);                             /* columns */
	a[0] = y >> 8, a[1] = y, a[2] = (y + h - 1) >> 8, a[3] = y + h - 1;
	cmd(0x2b, a, 4);                             /* rows */
	cmd(0x2c, NULL, 0);                          /* memory write */
	gpio_set_level(lc.dc, 1);
}

static void send(int px)
{
	spi_transaction_t t = { .length = px * 16, .tx_buffer = buf };

	spi_device_polling_transmit(dev, &t);
}

/* clips x,y,w,h to the screen; 0 if nothing is left */
static int clip(int *x, int *y, int *w, int *h)
{
	if (*x < 0)
		*w += *x, *x = 0;
	if (*y < 0)
		*h += *y, *y = 0;
	if (*x + *w > UX_LCD_W)
		*w = UX_LCD_W - *x;
	if (*y + *h > UX_LCD_H)
		*h = UX_LCD_H - *y;
	return *w > 0 && *h > 0;
}

static void fill(int x, int y, int w, int h, uint16_t color)
{
	int n, i;

	if (!clip(&x, &y, &w, &h))
		return;
	window(x, y, w, h);
	for (i = 0; i < BUF_PX; i++)
		buf[i] = color;
	for (n = w * h; n > 0; n -= BUF_PX)
		send(n < BUF_PX ? n : BUF_PX);
}

static void bl_gpio(int on)
{
	if (bl_pwm) {
		ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
		bl_pwm = 0;
	}
	/* ux_pwm() may have taken the pin meanwhile */
	gpio_reset_pin(lc.bl);
	gpio_set_direction(lc.bl, GPIO_MODE_OUTPUT);
	gpio_set_level(lc.bl, on);
}

ux_err_t ux_lcd_open(const struct ux_lcd_cfg *cfg)
{
	spi_device_interface_config_t dc = {
		.mode = 0,
		.queue_size = 1,
		/* only written: no full duplex limits on the clock */
		.flags = SPI_DEVICE_HALFDUPLEX,
	};
	const uint8_t *p = init_seq;
	uint8_t madctl;
	int host;

	if (dev)
		return UX_EBUSY;
	if (cfg)
		lc = *cfg;
	else {
#if CONFIG_UX_LCD_ILI9341
		lc.cs = CONFIG_UX_LCD_CS;
		lc.dc = CONFIG_UX_LCD_DC;
		lc.bl = CONFIG_UX_LCD_BL;
		lc.mhz = CONFIG_UX_LCD_MHZ;
		lc.madctl = CONFIG_UX_LCD_MADCTL;
#else
		return UX_ENOTSUP;
#endif
	}
	if (!ux_pin_out_ok(lc.cs) || !ux_pin_out_ok(lc.dc) || (lc.bl >= 0 && !ux_pin_out_ok(lc.bl)) ||
	    lc.mhz < 1 || lc.mhz > 80)
		return UX_EINVAL;
	host = ux_spi_info(NULL);
	if (host < 0)
		host = ux_spi_bus(NULL);
	if (host < 0)
		return host;
	if (!lock)
		lock = xSemaphoreCreateMutex();
	if (!buf)
		buf = heap_caps_malloc(BUF_PX * 2, MALLOC_CAP_DMA);
	if (!lock || !buf)
		return UX_ENOMEM;
	dc.clock_speed_hz = lc.mhz * 1000000;
	dc.spics_io_num = lc.cs;
	if (spi_bus_add_device(host, &dc, &dev) != ESP_OK) {
		dev = NULL;
		return UX_EBUSY;
	}
	ux_pin_reserve(BIT_IF(lc.cs) | BIT_IF(lc.dc));
	/* the pins may start in another function (GPIO14 is JTAG's MTMS) */
	gpio_reset_pin(lc.dc);
	gpio_set_direction(lc.dc, GPIO_MODE_OUTPUT);
	if (lc.bl >= 0) {
		ux_pwm_reserve_first();
		bl_gpio(0);
	}
	while (p < init_seq + sizeof(init_seq)) {
		int n = p[1] & 0x7f;

		cmd(p[0], p + 2, n);
		if (p[1] & 0x80)
			vTaskDelay(pdMS_TO_TICKS(120));
		p += 2 + n;
	}
	madctl = lc.madctl;
	cmd(0x36, &madctl, 1);
	fill(0, 0, UX_LCD_W, UX_LCD_H, 0);
	return UX_OK;
}

int ux_lcd_ready(void)
{
	return dev != NULL;
}

ux_err_t ux_lcd_backlight(int pct)
{
	ledc_timer_config_t t = {
		.speed_mode = LEDC_LOW_SPEED_MODE,
		.duty_resolution = LEDC_TIMER_13_BIT,
		.timer_num = LEDC_TIMER_0,
		.freq_hz = 5000,
		.clk_cfg = LEDC_AUTO_CLK,
	};
	ledc_channel_config_t c = {
		.speed_mode = LEDC_LOW_SPEED_MODE,
		.channel = LEDC_CHANNEL_0,
		.timer_sel = LEDC_TIMER_0,
	};
	ux_err_t e = UX_OK;

	if (!dev || lc.bl < 0)
		return UX_ENOTSUP;
	if (pct < 0 || pct > 100)
		return UX_EINVAL;
	xSemaphoreTake(lock, portMAX_DELAY);
	if (pct == 0 || pct == 100)
		bl_gpio(pct != 0);
	else {
		/* configured each time: ux_pwm() may have taken the pin */
		c.gpio_num = lc.bl;
		c.duty = (uint32_t)pct * pct * 8191 / 10000;
		if (ledc_timer_config(&t) != ESP_OK || ledc_channel_config(&c) != ESP_OK)
			e = UX_EBUSY;
		else
			bl_pwm = 1;
	}
	xSemaphoreGive(lock);
	return e;
}

uint16_t ux_lcd_rgb(uint32_t c)
{
	uint16_t v = (c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f);

	return v >> 8 | v << 8;	/* sent most significant byte first */
}

ux_err_t ux_lcd_fill(int x, int y, int w, int h, uint16_t color)
{
	if (!dev)
		return UX_EBUSY;
	xSemaphoreTake(lock, portMAX_DELAY);
	fill(x, y, w, h, color);
	xSemaphoreGive(lock);
	return UX_OK;
}

/* glyph g of fh rows at x,y, scaled; only if it fits entirely */
static void glyph(int x, int y, const uint8_t *g, int fh, int scale, uint16_t fg, uint16_t bg)
{
	int w = 8 * scale, h = fh * scale, rows = BUF_PX / w, r, n, i, row;

	if (x < 0 || y < 0 || x + w > UX_LCD_W || y + h > UX_LCD_H)
		return;
	window(x, y, w, h);
	/* as many pixel rows per transfer as the buffer holds */
	for (r = 0; r < h; r += n) {
		n = h - r < rows ? h - r : rows;
		for (row = 0; row < n; row++)
			for (i = 0; i < w; i++)
				buf[row * w + i] = g[(r + row) / scale] & 0x80 >> (i / scale) ? fg : bg;
		send(n * w);
	}
}

int ux_lcd_text(int x, int y, const char *s, int fh, int scale, uint16_t fg, uint16_t bg)
{
	const uint8_t *font = fh == 16 ? ux_font8x16 : ux_font8x8;

	if (!dev || scale < 1 || scale > 8)
		return x;
	fh = fh == 16 ? 16 : 8;
	xSemaphoreTake(lock, portMAX_DELAY);
	while (*s) {
		glyph(x, y, font + ux_cp437_next(&s) * fh, fh, scale, fg, bg);
		x += 8 * scale;
	}
	xSemaphoreGive(lock);
	return x;
}

ux_err_t ux_lcd_draw_indexed(int x, int y, int w, int h, const uint8_t *fb, int fb_w,
                             int bpp, const uint32_t *pal)
{
	static uint16_t col[256];
	int r, n, i, j, px, rows;
	uint16_t *p;

	if (!dev)
		return UX_EBUSY;
	if (bpp != 4 && bpp != 8)
		return UX_EINVAL;
	if (!clip(&x, &y, &w, &h))
		return UX_OK;
	xSemaphoreTake(lock, portMAX_DELAY);
	for (i = 0; i < 1 << bpp; i++)
		col[i] = ux_lcd_rgb(pal[i]);
	window(x, y, w, h);
	rows = BUF_PX / w;
	for (r = 0; r < h; r += n) {
		n = h - r < rows ? h - r : rows;
		p = buf;
		for (j = y + r; j < y + r + n; j++) {
			for (i = x; i < x + w; i++) {
				if (bpp == 4) {
					px = fb[(j * fb_w + i) >> 1];
					px = i & 1 ? px & 15 : px >> 4;
				} else
					px = fb[j * fb_w + i];
				*p++ = col[px];
			}
		}
		send(n * w);
	}
	xSemaphoreGive(lock);
	return UX_OK;
}

ux_err_t ux_lcd_draw(int x, int y, int w, int h, const uint16_t *px)
{
	int n, done;

	if (!dev)
		return UX_EBUSY;
	if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > UX_LCD_W || y + h > UX_LCD_H)
		return UX_EINVAL;
	xSemaphoreTake(lock, portMAX_DELAY);
	window(x, y, w, h);
	for (done = 0; done < w * h; done += n) {
		n = w * h - done < BUF_PX ? w * h - done : BUF_PX;
		memcpy(buf, px + done, n * 2);
		send(n);
	}
	xSemaphoreGive(lock);
	return UX_OK;
}
#endif
