/* SPDX-License-Identifier: MIT */
/*
 * espux - HD44780 character LCDs, see espux_hd44780.h.
 *
 * The instructions are first made as bytes laid out as on the usual
 * PCF8574 backpacks (bit 0 RS, 1 R/W, 2 E, 3 backlight, 4-7 D4-D7), two
 * per half byte (E high, then E low, the controller taking the data on
 * the falling edge), then sent by the bus: as they are (map applied) in
 * one I2C transfer, or one by one on the pins or through the 74HC595.
 * Without R/W the busy flag cannot be read: the bus waits the longest
 * time of an instruction (37 us, 1.52 ms for clear and home) instead.
 */
#include <stddef.h>
#include <string.h>
#include "espux_hd44780.h"
#include "espux_hw.h"
#if UX_BOARD
#include "espux_sys.h"
#endif

#define RS 0x01
#define RW 0x02
#define EN 0x04
#define BL 0x08

/* bit i of a logical byte goes to bit map[i], -1: nowhere */
static struct {
	int open;
	struct ux_hd_cfg c;
	char mapstr[9];
	signed char map[8];
	int bl;                 /* backlight */
	int disp;               /* display control: cursor, blink */
	ux_err_t err;
	int n;
	uint8_t buf[128];
} H;

static void wait_ms(int ms)
{
#if UX_BOARD
	ux_sleep_ms(ms);
#else
	(void)ms;
#endif
}

static uint8_t phys(uint8_t b)
{
	uint8_t p = 0;
	int i;

	for (i = 0; i < 8; i++)
		if ((b >> i & 1) && H.map[i] >= 0)
			p |= 1 << H.map[i];
	return p;
}

#if UX_BOARD
static void pin(int n, int v)
{
	if (ux_pin_write(n, v) && !H.err)
		H.err = UX_EIO;
}

/* the 74HC595: 8 bits, Q7 first */
static void shift(uint8_t v)
{
	int i;

	for (i = 7; i >= 0; i--) {
		pin(H.c.pins[0], v >> i & 1);
		pin(H.c.pins[1], 1);
		pin(H.c.pins[1], 0);
	}
}

/* one logical byte on the pins or through the 74HC595 */
static void out_byte(uint8_t b)
{
	uint8_t p;

	switch (H.c.bus) {
	case UX_HD_GPIO:
		if (b & EN) {
			pin(H.c.pins[0], b & RS);
			pin(H.c.pins[2], b >> 4 & 1);
			pin(H.c.pins[3], b >> 5 & 1);
			pin(H.c.pins[4], b >> 6 & 1);
			pin(H.c.pins[5], b >> 7 & 1);
		}
		pin(H.c.pins[1], !!(b & EN));
		break;
	case UX_HD_595:
		p = phys(b);
		if (H.c.pins[2] >= 0) {
			shift(p);
			pin(H.c.pins[2], 1);
			pin(H.c.pins[2], 0);
			break;
		}
		/* 2 wires: only the E high bytes do something. Zeros first,
		 * 9 as RCLK is one clock behind, so that Q7 stays low while
		 * data moves; then the bits with Q7 set, and the 9th clock
		 * again; then a pulse on data, which E follows through the
		 * AND with Q7
		 */
		if (!(b & EN))
			break;
		shift(0);
		pin(H.c.pins[1], 1);
		pin(H.c.pins[1], 0);
		shift(p | 0x80);
		pin(H.c.pins[0], 0);
		pin(H.c.pins[1], 1);
		pin(H.c.pins[1], 0);
		pin(H.c.pins[0], 1);
		ux_delay_us(1);
		pin(H.c.pins[0], 0);
		break;
	}
	/* E high at least 450 ns; after its fall, the instruction runs */
	ux_delay_us(b & EN ? 1 : 50);
}
#endif

/* sends what is buffered */
static void flush(void)
{
	uint8_t p[sizeof(H.buf)];
	ux_err_t e = UX_ENOTSUP;
	int i;

	if (!H.n)
		return;
	if (H.c.bus == UX_HD_I2C) {
		for (i = 0; i < H.n; i++)
			p[i] = phys(H.buf[i]);
		if (H.c.xfer)
			e = H.c.xfer(H.c.addr, p, H.n, NULL, 0);
#if UX_HAVE_I2C
		else
			e = ux_i2c_xfer(H.c.addr, p, H.n, NULL, 0);
#endif
		if (e && !H.err)
			H.err = e;
	}
#if UX_BOARD
	else
		for (i = 0; i < H.n; i++)
			out_byte(H.buf[i]);
#endif
	H.n = 0;
}

/* half a byte: E high, then low */
static void nib(int rs, int v)
{
	uint8_t b = (v & 15) << 4 | (rs ? RS : 0) | (H.bl ? BL : 0);

	if (H.n + 2 > (int)sizeof(H.buf))
		flush();
	H.buf[H.n++] = b | EN;
	H.buf[H.n++] = b;
}

static void byte(int rs, int v)
{
	nib(rs, v >> 4);
	nib(rs, v);
}

/* the outputs set, E low */
static void idle(void)
{
	if (H.n + 1 > (int)sizeof(H.buf))
		flush();
	H.buf[H.n++] = H.bl ? BL : 0;
}

static ux_err_t done(void)
{
	ux_err_t e;

	flush();
	e = H.err;
	H.err = UX_OK;
	return e;
}

static int parse_map(const char *m)
{
	int i;

	if (strlen(m) != 8)
		return -1;
	for (i = 0; i < 8; i++) {
		if (m[i] == '-')
			H.map[i] = -1;
		else if (m[i] >= '0' && m[i] <= '7' && !memchr(m, m[i], i))
			H.map[i] = m[i] - '0';
		else
			return -1;
	}
	/* the 2-wire 74HC595 has E on Q7, through the AND */
	if (H.c.bus == UX_HD_595 && H.c.pins[2] < 0)
		return memchr(m, '7', 8) || H.map[0] < 0 || H.map[4] < 0 || H.map[5] < 0 ||
		       H.map[6] < 0 || H.map[7] < 0 ? -1 : 0;
	return H.map[0] < 0 || H.map[2] < 0 || H.map[4] < 0 || H.map[5] < 0 ||
	       H.map[6] < 0 || H.map[7] < 0 ? -1 : 0;
}

static ux_err_t pins_setup(void)
{
#if UX_BOARD
	int i, n = H.c.bus == UX_HD_GPIO ? 6 : H.c.pins[2] >= 0 ? 3 : 2;

	for (i = 0; i < n; i++)
		if (!ux_pin_out_ok(H.c.pins[i]))
			return UX_EINVAL;
	for (i = 0; i < n; i++) {
		if (ux_pin_mode(H.c.pins[i], UX_OUT))
			return UX_EINVAL;
		ux_pin_write(H.c.pins[i], 0);
	}
	return UX_OK;
#else
	return UX_ENOTSUP;
#endif
}

ux_err_t ux_hd_open(const struct ux_hd_cfg *cfg)
{
	static const char *const maps[] = { "01234567", NULL, "1-276543", "2--13456" };
	const char *m;
	ux_err_t e;

	ux_hd_close();
	if (cfg->bus < UX_HD_I2C || cfg->bus > UX_HD_595 || cfg->cols < 8 || cfg->cols > 40 ||
	    (cfg->rows != 1 && cfg->rows != 2 && cfg->rows != 4) || cfg->cols * cfg->rows > 80)
		return UX_EINVAL;
	H.c = *cfg;
	if (H.c.bus == UX_HD_I2C && !H.c.addr)
		H.c.addr = 0x27;
	m = H.c.map;
	if (!m)
		m = maps[H.c.bus + (H.c.bus == UX_HD_595 && H.c.pins[2] < 0)];
	if (H.c.bus == UX_HD_GPIO)
		m = "01234567";
	if (parse_map(m))
		return UX_EINVAL;
	strcpy(H.mapstr, m);
	H.c.map = H.c.bus == UX_HD_GPIO ? NULL : H.mapstr;
	if (H.c.bus != UX_HD_I2C && (e = pins_setup()))
		return e;
	H.bl = 1;
	H.err = UX_OK;
	H.n = 0;
	/* 40 ms after power on, then 8 bits mode three times (whatever the
	 * mode it was in, even in the middle of a byte), then 4 bits
	 */
	idle();
	if ((e = done()))
		return e;
	wait_ms(50);
	nib(0, 3);
	flush();
	wait_ms(5);
	nib(0, 3);
	flush();
	wait_ms(1);
	nib(0, 3);
	nib(0, 2);
	byte(0, H.c.rows > 1 ? 0x28 : 0x20);    /* 4 bits, lines, 5x8 */
	H.disp = 0x0c;                          /* display on, no cursor */
	byte(0, H.disp);
	byte(0, 0x06);                          /* left to right */
	byte(0, 0x01);                          /* clear */
	flush();
	wait_ms(2);
	if ((e = done()))
		return e;
	H.open = 1;
	return UX_OK;
}

void ux_hd_close(void)
{
#if UX_BOARD
	int i, n;

	if (H.open && H.c.bus != UX_HD_I2C) {
		n = H.c.bus == UX_HD_GPIO ? 6 : H.c.pins[2] >= 0 ? 3 : 2;
		for (i = 0; i < n; i++)
			ux_pin_mode(H.c.pins[i], UX_IN);
	}
#endif
	H.open = 0;
}

int ux_hd_info(struct ux_hd_cfg *cfg)
{
	if (H.open && cfg)
		*cfg = H.c;
	return H.open;
}

/* DDRAM address of x, y: lines 2 and 3 follow lines 0 and 1 */
static void go(int x, int y)
{
	byte(0, 0x80 | ((y & 1) * 0x40 + (y >> 1) * H.c.cols + x));
}

ux_err_t ux_hd_print(int x, int y, const void *s, int n)
{
	const uint8_t *p = s;

	if (!H.open)
		return UX_EBUSY;
	if (x < 0 || y < 0 || y >= H.c.rows || n < 0)
		return UX_EINVAL;
	if (x >= H.c.cols)
		return UX_OK;
	if (n > H.c.cols - x)
		n = H.c.cols - x;
	go(x, y);
	while (n--)
		byte(1, *p++);
	return done();
}

ux_err_t ux_hd_clear(void)
{
	if (!H.open)
		return UX_EBUSY;
	byte(0, 0x01);
	flush();
	wait_ms(2);
	return done();
}

ux_err_t ux_hd_cursor(int x, int y, int mode)
{
	if (!H.open)
		return UX_EBUSY;
	if (x < 0 || x >= H.c.cols || y < 0 || y >= H.c.rows || mode < 0 || mode > 2)
		return UX_EINVAL;
	H.disp = 0x0c | (mode == 1 ? 0x02 : mode == 2 ? 0x01 : 0);
	byte(0, H.disp);
	go(x, y);
	return done();
}

ux_err_t ux_hd_backlight(int on)
{
	if (!H.open)
		return UX_EBUSY;
	if (H.c.bus == UX_HD_GPIO || H.map[3] < 0)
		return UX_ENOTSUP;
	H.bl = !!on;
	idle();
	return done();
}

ux_err_t ux_hd_glyph(int c, const uint8_t rows[8])
{
	int i;

	if (!H.open)
		return UX_EBUSY;
	if (c < 0 || c > 7)
		return UX_EINVAL;
	byte(0, 0x40 | c << 3);
	for (i = 0; i < 8; i++)
		byte(1, rows[i] & 0x1f);
	/* back to the text, which every write places anyway */
	byte(0, 0x80);
	return done();
}
