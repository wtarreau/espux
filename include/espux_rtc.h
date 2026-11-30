/* SPDX-License-Identifier: MIT */
/*
 * espux - DS1307, DS3231 and DS3232 real-time clocks over I2C (drivers/:
 * a chip driver over espux's bus calls, no platform code), at address
 * 0x68, keeping the time when the board is off thanks to their battery.
 * The time is kept in UTC, 24-hour mode, for the years 2000 to 2099;
 * seconds since 1970 as time() counts them, so that the application
 * sets its clock from it (settimeofday()) before any network, and
 * writes it back once SNTP set the clock.
 */
#ifndef ESPUX_RTC_H
#define ESPUX_RTC_H

#include "espux.h"

#ifndef UX_I2C_XFER_FN
#define UX_I2C_XFER_FN
/* an I2C transfer as ux_i2c_xfer() (espux_hw.h) does it */
typedef ux_err_t (*ux_i2c_xfer_fn)(int addr, const void *w, int wn, void *r, int rn);
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* the time of the clock in *t: UX_ENOENT if it was never set or lost
 * it (stopped, or before 2024: after a power loss without battery the
 * chips start at 2000-01-01), else the bus' error (UX_EIO: no chip,
 * UX_EBUSY: bus not opened). xfer NULL: ux_i2c_xfer(), the bus of
 * ux_i2c_open().
 */
ux_err_t ux_rtc_read(ux_i2c_xfer_fn xfer, long long *t);

/* sets the clock to t (2000 to 2099, else UX_EINVAL), starting it if
 * it was stopped
 */
ux_err_t ux_rtc_write(ux_i2c_xfer_fn xfer, long long t);

#ifdef __cplusplus
}
#endif

#endif
