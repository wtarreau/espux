/* SPDX-License-Identifier: MIT */
/*
 * espux - hardware access: GPIO, pulses, DHT sensors, ADC, PWM, I2C.
 *
 * Plain C calls returning a ux_err_t (espux.h), for an application to
 * give them its own syntax (a shell's commands, BASIC statements...):
 *
 *   UX_OK        done
 *   UX_EINVAL    bad pin or value, a reserved pin
 *   UX_EBUSY     resource not set up or busy (I2C bus not opened, ADC2
 *                taken by Wi-Fi, no PWM timer left...)
 *   UX_ENOTSUP   not on this chip
 *   UX_ETIMEOUT  a device did not answer at all (DHT)
 *   UX_EIO       a device answered wrong or not (I2C NACK, DHT checksum)
 *   UX_ENOMEM    out of memory
 *
 * Pins are GPIO numbers. Those the system uses are refused, even for
 * reading (switching a pin to an input may be enough to break it): the
 * flash and PSRAM pins (GPIO6-11, and 16-17 on an ESP32 WROVER), the
 * ones taken by drivers before the first espux call (e.g. a backlight's
 * LEDC), and those the application gives to ux_pin_reserve() (its
 * display, SD card, buttons, console...).
 *
 * The calls that wait (ux_pulse, ux_count) poll a break function given
 * with its argument (e.g. a shell's context), and return early when it
 * returns non-zero (^C); NULL for none. The calls may be made from
 * several tasks at once (a shell's jobs) once ux_hw_init() was called.
 */
#ifndef ESPUX_HW_H
#define ESPUX_HW_H

#include <stdint.h>
#include "espux.h"

#if UX_ESP_IDF
#include "esp_adc/adc_oneshot.h"
#define UX_HAVE_PWM 1
#define UX_HAVE_I2C 1
#endif

/* the ESP8266: the SDK's software I2C master and its PWM, one frequency
 * for all pins
 */
#if UX_ESP8266
#define UX_HAVE_PWM 1
#define UX_HAVE_I2C 1
#endif

/* the Wio Terminal (platform/wio/hw_wio.cpp): Arduino pin numbers, I2C
 * on the core's two buses only (46, 45 and 78, 77)
 */
#if UX_WIO
#define UX_HAVE_PWM 1
#define UX_HAVE_I2C 1
#endif

/* the RP2040 (platform/rp2040/hw_rp2040.cpp): GPIO numbers 0-29, PWM on
 * its slices (one frequency for both pins of a slice: n and n ^ 1, and
 * n + 16), I2C on any pins of one controller (SDA 0, 4, 8... on I2C0, 2,
 * 6, 10... on I2C1, SCL the next pin)
 */
#if UX_RP2040
#define UX_HAVE_PWM 1
#define UX_HAVE_I2C 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum ux_mode { UX_IN, UX_OUT, UX_OD, UX_UP, UX_DOWN, UX_FLOAT };
enum ux_edge { UX_RISE, UX_FALL, UX_ANY };

/* the lock of the calls, at startup before any other call */
void ux_hw_init(void);

/* the pins of mask (bit n for GPIO n) refused from now on */
void ux_pin_reserve(uint64_t mask);

/* GPIO n exists and is not reserved / may also be an output */
int ux_pin_ok(int n);
int ux_pin_out_ok(int n);

/* the direction (UX_IN, UX_OUT, UX_OD for open drain) or the pull
 * resistor (UX_UP, UX_DOWN, UX_FLOAT, keeping the direction) of pin n
 */
ux_err_t ux_pin_mode(int n, enum ux_mode m);

/* drives pin n to v (0 or not), making it an output first if needed */
ux_err_t ux_pin_write(int n, int v);

/* the level of pin n, also of a driven one; an input if not driven */
int ux_pin_read(int n);

/* the pad of pin n back to its GPIO function, no longer driven */
void ux_pin_reset(int n);

/* *us: the length of the next pulse at level (0 or 1) on pin n, one
 * already there being skipped (like Arduino's pulseIn()); 0 when none
 * ended within ms
 */
ux_err_t ux_pulse(int n, int level, long ms, long *us, ux_break_fn brk, void *arg);

/* *count: the edges seen on pin n during ms (1 to 3600000), by the pulse
 * counter where the chip has one (MHz), else by interrupts
 */
ux_err_t ux_count(int n, long ms, enum ux_edge edge, unsigned long *count,
                   ux_break_fn brk, void *arg);

/* waits for cond on one of the n pins (1 to UX_WAIT_PINS), by
 * interrupt so that short pulses count: an edge, or a level (one already
 * there returns at once). *pin gets the one which fired. UX_ETIMEOUT
 * after ms (forever if < 0), UX_EINTR on a break. The pins are watched as
 * they are (inputs or outputs).
 */
#define UX_WAIT_PINS 8
enum ux_wait { UX_W_RISE, UX_W_FALL, UX_W_ANY, UX_W_LOW, UX_W_HIGH };
ux_err_t ux_pin_wait(const int *pins, int n, enum ux_wait cond, long ms, int *pin,
                     ux_break_fn brk, void *arg);

/* a latch on pin n set by an interrupt at each edge, so that a pulse
 * shorter than the application's polls is not missed (a button tap):
 * ux_pin_latched() is 1 if an edge came since last asked, and forgets
 * it. UX_EBUSY when UX_LATCH_PINS pins are latched already or the pin
 * has no interrupt. ux_pulse, ux_count and ux_pin_wait borrow the pin's
 * interrupt and give it back.
 */
#define UX_LATCH_PINS 8
ux_err_t ux_pin_latch(int n, enum ux_edge edge);
int ux_pin_latched(int n);
void ux_pin_unlatch(int n);

/* *t10, *h10: temperature and humidity in tenths from a DHT22 (AM2302)
 * or DHT11 (type 22 or 11) on pin n; a reading within 2 s of the last
 * one on the same pin gives the same values (the sensor needs the
 * delay). UX_ETIMEOUT: no sensor, UX_EIO: damaged answer.
 */
ux_err_t ux_dht(int n, int type, int *t10, int *h10);

/* *mv: millivolts on analog pin n, calibrated where the chip allows; on
 * the ESP8266, n is 0 (TOUT, 0 to 1000 mV at the chip)
 */
ux_err_t ux_adc(int n, int *mv);

/* *raw: the reading of analog pin n, uncalibrated (0 to 4095 on the
 * ESP32, 0 to 1023 on the ESP8266)
 */
ux_err_t ux_adc_raw(int n, int *raw);

#if UX_ESP_IDF
/* the one-shot handle of ADC unit (ADC_UNIT_1...), shared with ux_adc():
 * an application reading a joystick on ADC1 uses this one
 */
ux_err_t ux_adc_unit(adc_unit_t unit, adc_oneshot_unit_handle_t *h);
#endif

/* sends len bytes to a chain of WS2812 (NeoPixel, SK6812...) LEDs on
 * pin n at 800 kHz, as they are: 3 bytes per LED in the chain's order,
 * G, R, B for most (4 for RGBW ones), then holds the line low for the
 * 300 us which latch them. The pin stays an output, low. ESP32: by the
 * RMT; RP2040: by a PIO state machine; ESP8266 (GPIO 0-15) and Wio: by
 * the CPU with interrupts off, 30 us per LED (300 LEDs: 9 ms).
 */
ux_err_t ux_ws2812(int n, const uint8_t *buf, int len);

#if UX_HAVE_PWM
/* a square wave of freq Hz on pin n, high during duty % of the period;
 * freq 0 stops it and gives the pin back as an input. Pins share up to
 * 4 timers (one per frequency). ESP8266: up to 8 pins (not GPIO16) at
 * one frequency (1 to 50000 Hz), duty in microseconds; another
 * frequency is UX_EBUSY while other pins run.
 */
ux_err_t ux_pwm(int n, unsigned long freq, float duty);

/* keeps the first LEDC timer and channel for the application (e.g. a
 * display's backlight), before any ux_pwm(); nothing on the ESP8266
 */
void ux_pwm_reserve_first(void);
#endif

#if UX_HAVE_I2C
/* the I2C bus on these pins with the internal pull-ups, at hz (1000 to
 * 1000000); ux_i2c_close() frees them; ux_i2c_info() returns 0 if closed.
 * ESP8266: a software master (not GPIO16) at about 100 kHz whatever hz,
 * running each transfer with the interrupts masked: keep them short.
 */
ux_err_t ux_i2c_open(int sda, int scl, long hz);
void ux_i2c_close(void);
int ux_i2c_info(int *sda, int *scl, long *hz);

/* ESP_OK if a device answers at addr (0 to 127) */
ux_err_t ux_i2c_probe(int addr);

/* writes wn bytes of w (none if 0), then reads rn bytes into r (none if
 * 0), with a repeated start between both
 */
ux_err_t ux_i2c_xfer(int addr, const void *w, int wn, void *r, int rn);
#endif

#ifdef __cplusplus
}
#endif

#endif
