/* SPDX-License-Identifier: MIT */
/*
 * espux - DS1307 / DS3231 / DS3232 real-time clocks, see espux_rtc.h.
 * The first 7 registers are the same on all: seconds (bit 7: the
 * DS1307's clock halt), minutes, hours (bit 6: 12-hour mode), weekday
 * (1-7), day, month (bit 7: the DS3231's century), year, in BCD.
 */
#include <stddef.h>
#include <stdint.h>
#include "espux_rtc.h"
#include "espux_hw.h"

#define ADDR 0x68

static ux_err_t xfer(ux_i2c_xfer_fn f, const void *w, int wn, void *r, int rn)
{
	if (f)
		return f(ADDR, w, wn, r, rn);
#if UX_HAVE_I2C
	return ux_i2c_xfer(ADDR, w, wn, r, rn);
#else
	return UX_ENOTSUP;
#endif
}

static int bcd(uint8_t b, int max)
{
	int v = (b >> 4) * 10 + (b & 15);

	return (b & 15) > 9 || v > max ? -1 : v;
}

/* days since 1970-01-01 of y-m-d (Howard Hinnant's algorithm) */
static long days_of(long y, int m, int d)
{
	long era;
	unsigned yoe, doy;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void date_of(long z, int *y, int *m, int *d)
{
	long era, yr;
	unsigned doe, yoe, doy, mp;

	z += 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	yr = yoe + era * 400;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp < 10 ? mp + 3 : mp - 9;
	*y = yr + (*m <= 2);
}

ux_err_t ux_rtc_read(ux_i2c_xfer_fn f, long long *t)
{
	uint8_t reg = 0, r[7];
	int s, mi, h, d, mo, y;
	ux_err_t e;

	e = xfer(f, &reg, 1, r, 7);
	if (e)
		return e;
	if (r[0] & 0x80)
		return UX_ENOENT;
	s = bcd(r[0] & 0x7f, 59);
	mi = bcd(r[1] & 0x7f, 59);
	if (r[2] & 0x40) {
		/* 12-hour mode, as another program may have left it */
		h = bcd(r[2] & 0x1f, 12);
		if (h == 12)
			h = 0;
		if (h >= 0 && (r[2] & 0x20))
			h += 12;
	} else
		h = bcd(r[2] & 0x3f, 23);
	d = bcd(r[4] & 0x3f, 31);
	mo = bcd(r[5] & 0x1f, 12);
	y = bcd(r[6], 99);
	if (s < 0 || mi < 0 || h < 0 || d < 1 || mo < 1 || y < 24)
		return UX_ENOENT;
	*t = (long long)days_of(2000 + y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
	return UX_OK;
}

ux_err_t ux_rtc_write(ux_i2c_xfer_fn f, long long t)
{
	long days;
	int y, mo, d, sod;
	uint8_t w[8];

	if (t < 946684800LL || t >= 4102444800LL)
		return UX_EINVAL;
	days = t / 86400;
	sod = t % 86400;
	date_of(days, &y, &mo, &d);
	y -= 2000;
#define BCD(v) (uint8_t)((v) / 10 << 4 | (v) % 10)
	w[0] = 0;
	w[1] = BCD(sod % 60);           /* clock halt off */
	w[2] = BCD(sod / 60 % 60);
	w[3] = BCD(sod / 3600);         /* 24-hour mode */
	w[4] = (days + 4) % 7 + 1;      /* 1 Sunday... 1970-01-01 a Thursday */
	w[5] = BCD(d);
	w[6] = BCD(mo);
	w[7] = BCD(y);
#undef BCD
	return xfer(f, w, 8, NULL, 0);
}
