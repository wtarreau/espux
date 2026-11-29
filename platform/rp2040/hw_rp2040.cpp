/* SPDX-License-Identifier: MIT */
/*
 * espux - hardware access on the RP2040 (arduino-pico), see espux_hw.h.
 * Pins are the GPIO numbers 0 to 29 (26-29 are also ADC inputs 0-3).
 * PULSE, COUNT and the waits use the pins' interrupts, DHT sensors the
 * microsecond timer, PWM the eight slices (one frequency per slice, for
 * GPIO n and n ^ 1, and the same channel again 16 pins further: GPIO 0
 * and 16 cannot run at once), I2C the core's Wire (I2C0: SDA on 0, 4,
 * 8..., SCL the next pin) and Wire1 (I2C1: SDA on 2, 6, 10..., SCL the
 * next pin).
 *
 * The core always runs FreeRTOS: the calls take a recursive mutex.
 */
#include <Arduino.h>
#include <Wire.h>
#include <FreeRTOS.h>
#include <semphr.h>
#include <hardware/gpio.h>
#include <hardware/pwm.h>
#include <hardware/clocks.h>
#include <hardware/sync.h>
#include <hardware/pio.h>
#include "espux_hw.h"

#define NPINS 30

static SemaphoreHandle_t hw_mtx;

void ux_hw_init(void)
{
	if (!hw_mtx)
		hw_mtx = xSemaphoreCreateRecursiveMutex();
}

static void lock(void)
{
	if (hw_mtx)
		xSemaphoreTakeRecursive(hw_mtx, portMAX_DELAY);
}

static void unlock(void)
{
	if (hw_mtx)
		xSemaphoreGiveRecursive(hw_mtx);
}

/* ---- pins ---- */

static uint64_t reserved;
static uint32_t outputs;        /* driven by us */
static uint32_t opendrain;

static void pwm_release(int pin);

void ux_pin_reserve(uint64_t mask)
{
	reserved |= mask;
}

int ux_pin_ok(int n)
{
	return n >= 0 && n < NPINS && !(reserved >> n & 1);
}

int ux_pin_out_ok(int n)
{
	return ux_pin_ok(n);
}

/* the pin back to a GPIO input of the SIO, keeping its pull resistor */
static void pin_forget(int n)
{
	outputs &= ~(1UL << n);
	opendrain &= ~(1UL << n);
	gpio_set_dir(n, GPIO_IN);
	gpio_put(n, 0);
	gpio_set_input_enabled(n, true);
	gpio_set_function(n, GPIO_FUNC_SIO);
}

/* open drain, which the RP2040 does not have: low is driven, high is
 * the output turned off (an external pull-up then raises the line)
 */
static void od_set(int n, int v)
{
	gpio_put(n, 0);
	gpio_set_dir(n, v ? GPIO_IN : GPIO_OUT);
}

ux_err_t ux_pin_mode(int n, enum ux_mode m)
{
	if (!ux_pin_ok(n))
		return UX_EINVAL;
	lock();
	pwm_release(n);
	switch (m) {
	case UX_OUT:
		pin_forget(n);
		gpio_set_dir(n, GPIO_OUT);
		outputs |= 1UL << n;
		break;
	case UX_OD:
		pin_forget(n);
		od_set(n, 1);
		outputs |= 1UL << n;
		opendrain |= 1UL << n;
		break;
	case UX_IN:
		pin_forget(n);
		break;
	/* the RP2040 keeps a pull resistor on an output too */
	case UX_UP:
		gpio_pull_up(n);
		break;
	case UX_DOWN:
		gpio_pull_down(n);
		break;
	default:
		gpio_disable_pulls(n);
	}
	unlock();
	return UX_OK;
}

ux_err_t ux_pin_write(int n, int v)
{
	if (!ux_pin_ok(n))
		return UX_EINVAL;
	lock();
	if (!(outputs >> n & 1)) {
		pwm_release(n);
		pin_forget(n);
		gpio_put(n, v != 0);
		gpio_set_dir(n, GPIO_OUT);
		outputs |= 1UL << n;
	}
	if (opendrain >> n & 1)
		od_set(n, v != 0);
	else
		gpio_put(n, v != 0);
	unlock();
	return UX_OK;
}

int ux_pin_read(int n)
{
	int v;

	if (!ux_pin_ok(n))
		return UX_EINVAL;
	lock();
	/* a pin of the SIO not driven is made an input; the pads of the
	 * other functions (PWM, I2C) are read as they are
	 */
	if (!(outputs >> n & 1) && gpio_get_function(n) != GPIO_FUNC_PWM &&
	    gpio_get_function(n) != GPIO_FUNC_I2C) {
		gpio_set_input_enabled(n, true);
		gpio_set_dir(n, GPIO_IN);
		gpio_set_function(n, GPIO_FUNC_SIO);
	}
	v = gpio_get(n);
	unlock();
	return v;
}

void ux_pin_reset(int n)
{
	if (!ux_pin_ok(n))
		return;
	lock();
	pwm_release(n);
	pin_forget(n);
	unlock();
}

/* ---- pulses, edges and waits, by interrupts ---- */

static volatile struct {
	int pin, level, phase;  /* 0: in a pulse already, 1: before, 2: in it, 3: done */
	unsigned long t0, t1, count;
} irq;

static void pulse_isr(void)
{
	unsigned long now = time_us_32();

	if ((int)gpio_get(irq.pin) == irq.level) {
		if (irq.phase == 1) {
			irq.t0 = now;
			irq.phase = 2;
		}
	} else if (irq.phase == 2) {
		irq.t1 = now;
		irq.phase = 3;
	} else if (irq.phase == 0)
		irq.phase = 1;
}

static void count_isr(void)
{
	irq.count++;
}

static void irq_attach(int pin, void (*fn)(void), PinStatus mode)
{
	/* readable by the handler, as it is (input or output) */
	gpio_set_input_enabled(pin, true);
	attachInterrupt(digitalPinToInterrupt(pin), fn, mode);
}

static void irq_release(int pin)
{
	detachInterrupt(digitalPinToInterrupt(pin));
}

/* ---- latches: one handler per slot, as the core's give no argument ---- */

static struct {
	int pin1;                       /* the pin + 1, 0: free */
	PinStatus mode;
	volatile unsigned hits;         /* edges, counted by the interrupt */
	unsigned seen;                  /* hits when last asked */
} latches[UX_LATCH_PINS];

#define LATCH_ISR(i) static void latch_isr##i(void) { latches[i].hits++; }
LATCH_ISR(0) LATCH_ISR(1) LATCH_ISR(2) LATCH_ISR(3)
LATCH_ISR(4) LATCH_ISR(5) LATCH_ISR(6) LATCH_ISR(7)
static void (*const latch_isr[UX_LATCH_PINS])(void) = {
	latch_isr0, latch_isr1, latch_isr2, latch_isr3, latch_isr4, latch_isr5, latch_isr6, latch_isr7,
};

/* the slot of pin n, of a free one if n is -1; -1 if none */
static int latch_find(int n)
{
	int i;

	for (i = 0; i < UX_LATCH_PINS; i++)
		if (latches[i].pin1 == n + 1)
			return i;
	return -1;
}

/* the interrupt of pin given up: back to its latch, if any */
static void irq_detach(int pin)
{
	int i;

	irq_release(pin);
	if ((i = latch_find(pin)) >= 0)
		irq_attach(pin, latch_isr[i], latches[i].mode);
}

ux_err_t ux_pin_latch(int n, enum ux_edge edge)
{
	int i;

	if (!ux_pin_ok(n) || edge < UX_RISE || edge > UX_ANY)
		return UX_EINVAL;
	lock();
	if ((i = latch_find(n)) < 0 && (i = latch_find(-1)) < 0) {
		unlock();
		return UX_EBUSY;
	}
	latches[i].mode = edge == UX_RISE ? RISING : edge == UX_FALL ? FALLING : CHANGE;
	latches[i].seen = latches[i].hits;
	latches[i].pin1 = n + 1;
	irq_attach(n, latch_isr[i], latches[i].mode);
	unlock();
	return UX_OK;
}

int ux_pin_latched(int n)
{
	unsigned h;
	int i, r = 0;

	lock();
	if ((i = latch_find(n)) >= 0) {
		h = latches[i].hits;
		r = h != latches[i].seen;
		latches[i].seen = h;
	}
	unlock();
	return r;
}

void ux_pin_unlatch(int n)
{
	int i;

	lock();
	if ((i = latch_find(n)) >= 0) {
		latches[i].pin1 = 0;
		irq_release(n);
	}
	unlock();
}

ux_err_t ux_pulse(int n, int level, long ms, long *us, ux_break_fn brk, void *arg)
{
	unsigned long start;
	ux_err_t r = UX_OK;
	uint32_t s;

	if (!ux_pin_ok(n) || (level != 0 && level != 1) || ms < 1)
		return UX_EINVAL;
	lock();
	irq.pin = n;
	irq.level = level;
	irq.phase = 1;
	irq_attach(n, pulse_isr, CHANGE);
	s = save_and_disable_interrupts();
	if ((int)gpio_get(n) == level)
		irq.phase = 0;
	restore_interrupts(s);
	start = millis();
	while (millis() - start < (unsigned long)ms && irq.phase != 3) {
		if (brk && brk(arg)) {
			r = UX_EINTR;
			break;
		}
		delay(1);
	}
	irq_detach(n);
	*us = irq.phase == 3 ? (long)(irq.t1 - irq.t0) : 0;
	unlock();
	return r;
}

ux_err_t ux_count(int n, long ms, enum ux_edge edge, unsigned long *count,
                  ux_break_fn brk, void *arg)
{
	unsigned long start;
	ux_err_t r = UX_OK;

	if (!ux_pin_ok(n) || ms < 1 || ms > 3600000)
		return UX_EINVAL;
	lock();
	irq.count = 0;
	irq_attach(n, count_isr, edge == UX_RISE ? RISING : edge == UX_FALL ? FALLING : CHANGE);
	start = millis();
	while (millis() - start < (unsigned long)ms) {
		if (brk && brk(arg)) {
			r = UX_EINTR;
			break;
		}
		delay(1);
	}
	irq_detach(n);
	*count = irq.count;
	unlock();
	return r;
}

/* the waits: one handler per slot, as the core's give no argument */
static volatile int wait_hit = -1;

#define WAIT_ISR(i) static void wait_isr##i(void) { if (wait_hit < 0) wait_hit = i; }
WAIT_ISR(0) WAIT_ISR(1) WAIT_ISR(2) WAIT_ISR(3)
WAIT_ISR(4) WAIT_ISR(5) WAIT_ISR(6) WAIT_ISR(7)
static void (*const wait_isr[UX_WAIT_PINS])(void) = {
	wait_isr0, wait_isr1, wait_isr2, wait_isr3, wait_isr4, wait_isr5, wait_isr6, wait_isr7,
};

ux_err_t ux_pin_wait(const int *pins, int n, enum ux_wait cond, long ms, int *pin,
                     ux_break_fn brk, void *arg)
{
	unsigned long start = millis();
	ux_err_t r = UX_ETIMEOUT;
	PinStatus mode;
	int i;

	if (n < 1 || n > UX_WAIT_PINS)
		return UX_EINVAL;
	for (i = 0; i < n; i++)
		if (!ux_pin_ok(pins[i]))
			return UX_EINVAL;
	/* a level is its edge plus the check below: the RP2040's level
	 * interrupts would fire again and again until it changes
	 */
	mode = cond == UX_W_RISE || cond == UX_W_HIGH ? RISING :
	       cond == UX_W_FALL || cond == UX_W_LOW ? FALLING : CHANGE;
	lock();
	wait_hit = -1;
	for (i = 0; i < n; i++)
		irq_attach(pins[i], wait_isr[i], mode);
	for (;;) {
		/* a level already there counts at once */
		if (cond == UX_W_LOW || cond == UX_W_HIGH)
			for (i = 0; i < n && wait_hit < 0; i++)
				if ((int)gpio_get(pins[i]) == (cond == UX_W_HIGH))
					wait_hit = i;
		if (wait_hit >= 0) {
			*pin = pins[wait_hit];
			r = UX_OK;
			break;
		}
		if (brk && brk(arg)) {
			r = UX_EINTR;
			break;
		}
		if (ms >= 0 && (long)(millis() - start) >= ms)
			break;
		delay(1);
	}
	for (i = 0; i < n; i++)
		irq_detach(pins[i]);
	unlock();
	return r;
}

/* ---- DHT11 / DHT22 (AM2302) ---- */

/* how long the pin stays at level, in us; -1 beyond max */
static int dht_level(int pin, int level, int max)
{
	uint32_t t0 = time_us_32(), d;

	while ((int)gpio_get(pin) == level) {
		d = time_us_32() - t0;
		if (d > (uint32_t)max)
			return -1;
	}
	return time_us_32() - t0;
}

static struct {
	int pin, type, t, h, used;
	unsigned long ms;
} dht_last = { -1, 0, 0, 0, 0, 0 };

ux_err_t ux_dht(int pin, int type, int *t10, int *h10)
{
	unsigned char b[5] = { 0 };
	int i, h, err = 0;
	uint32_t s;

	if (!ux_pin_ok(pin) || (type != 11 && type != 22))
		return UX_EINVAL;
	lock();
	if (dht_last.pin == pin && dht_last.type == type && millis() - dht_last.ms < 2000)
		goto done;
	while (dht_last.used && millis() - dht_last.ms < 2000)
		delay(10);
	pwm_release(pin);
	pin_forget(pin);
	gpio_pull_up(pin);
	/* the start signal: low for 20 ms (DHT11) or 1.1 ms (DHT22) */
	gpio_set_dir(pin, GPIO_OUT);
	if (type == 11)
		delay(20);
	else
		delayMicroseconds(1100);
	/* this core only: the other one goes on with its tasks */
	s = save_and_disable_interrupts();
	/* released: the pull-up raises it */
	gpio_set_dir(pin, GPIO_IN);
	if (dht_level(pin, 1, 100) < 0 || dht_level(pin, 0, 120) < 0 || dht_level(pin, 1, 120) < 0)
		err = 1;
	for (i = 0; i < 40 && !err; i++) {
		if (dht_level(pin, 0, 100) < 0 || (h = dht_level(pin, 1, 120)) < 0)
			err = 2;
		else if (h > 45)
			b[i / 8] |= 0x80 >> (i % 8);
	}
	restore_interrupts(s);
	dht_last.ms = millis();
	dht_last.used = 1;
	dht_last.pin = -1;
	if (err == 1) {
		unlock();
		return UX_ETIMEOUT;
	}
	if (err || ((b[0] + b[1] + b[2] + b[3]) & 0xff) != b[4]) {
		unlock();
		return UX_EIO;
	}
	if (type == 11) {
		dht_last.h = b[0] * 10 + b[1] % 10;
		dht_last.t = (b[2] & 0x7f) * 10 + b[3] % 10;
		if (b[3] & 0x80)
			dht_last.t = -dht_last.t;
	} else {
		dht_last.h = b[0] << 8 | b[1];
		dht_last.t = (b[2] & 0x7f) << 8 | b[3];
		if (b[2] & 0x80)
			dht_last.t = -dht_last.t;
	}
	dht_last.pin = pin;
	dht_last.type = type;
done:
	*t10 = dht_last.t;
	*h10 = dht_last.h;
	unlock();
	return UX_OK;
}

/* ---- ADC: GPIO 26 to 29, 12 bits, 0 to 3300 mV ---- */

ux_err_t ux_adc_raw(int n, int *raw)
{
	static int ready;

	if (!ux_pin_ok(n) || n < 26)
		return UX_EINVAL;
	lock();
	if (!ready) {
		analogReadResolution(12);
		ready = 1;
	}
	pwm_release(n);
	outputs &= ~(1UL << n);
	opendrain &= ~(1UL << n);
	*raw = analogRead(n);
	unlock();
	return UX_OK;
}

ux_err_t ux_adc(int n, int *mv)
{
	int raw;
	ux_err_t r = ux_adc_raw(n, &raw);

	if (!r)
		*mv = raw * 3300L / 4095;
	return r;
}

/* ---- PWM, on the slices: GPIO n is slice (n >> 1) & 7, channel n & 1 ---- */

static struct {
	unsigned long freq;
	uint16_t top;           /* the period in counts, minus 1 */
} pwm_sl[8];
static uint32_t pwm_pins;

/* the other pin on the same slice and channel (n ^ 16), within 0-29 */
static int pwm_twin(int n)
{
	int t = n ^ 16;

	return t < NPINS ? t : -1;
}

/* is any pin of the slice but pin "but" running */
static int slice_used(int sl, int but)
{
	int p;

	for (p = 0; p < NPINS; p++)
		if (p != but && (pwm_pins >> p & 1) && pwm_gpio_to_slice_num(p) == (unsigned)sl)
			return 1;
	return 0;
}

static void pwm_release(int pin)
{
	int sl;

	if (!(pwm_pins >> pin & 1))
		return;
	sl = pwm_gpio_to_slice_num(pin);
	pwm_set_chan_level(sl, pwm_gpio_to_channel(pin), 0);
	pwm_pins &= ~(1UL << pin);
	if (!slice_used(sl, -1)) {
		pwm_set_enabled(sl, false);
		pwm_sl[sl].freq = 0;
	}
	pin_forget(pin);
}

void ux_pwm_reserve_first(void)
{
}

ux_err_t ux_pwm(int n, unsigned long freq, float duty)
{
	uint32_t clk, div16, top, level;
	int sl, t;

	if (!ux_pin_out_ok(n) || duty < 0 || duty > 100)
		return UX_EINVAL;
	lock();
	if (!freq) {
		pwm_release(n);
		unlock();
		return UX_OK;
	}
	sl = pwm_gpio_to_slice_num(n);
	t = pwm_twin(n);
	if (t >= 0 && (pwm_pins >> t & 1)) {
		/* the same output of the slice */
		unlock();
		return UX_EBUSY;
	}
	if (pwm_sl[sl].freq != freq && slice_used(sl, n)) {
		/* the other pin of the slice runs at another frequency */
		unlock();
		return UX_EBUSY;
	}
	if (pwm_sl[sl].freq != freq) {
		/* the smallest divider (1 to 255 15/16) which lets the period
		 * fit in 16 bits: the finest duty
		 */
		clk = clock_get_hz(clk_sys);
		div16 = (uint32_t)(((uint64_t)clk * 16 + (uint64_t)freq * 65536 - 1) / ((uint64_t)freq * 65536));
		if (div16 < 16)
			div16 = 16;
		if (div16 > 255 * 16 + 15) {
			unlock();
			return UX_EINVAL;
		}
		top = (uint32_t)((uint64_t)clk * 16 / ((uint64_t)div16 * freq));
		if (top < 2) {
			unlock();
			return UX_EINVAL;
		}
		top--;
		if (top > 65535)
			top = 65535;
		pwm_set_clkdiv_int_frac(sl, div16 >> 4, div16 & 15);
		pwm_set_wrap(sl, top);
		pwm_set_phase_correct(sl, false);
		pwm_sl[sl].freq = freq;
		pwm_sl[sl].top = top;
	}
	level = (uint32_t)((pwm_sl[sl].top + 1) * (double)duty / 100.0 + 0.5);
	pwm_set_chan_level(sl, pwm_gpio_to_channel(n), level);
	if (!(pwm_pins >> n & 1)) {
		outputs &= ~(1UL << n);
		opendrain &= ~(1UL << n);
		gpio_set_function(n, GPIO_FUNC_PWM);
		pwm_pins |= 1UL << n;
	}
	pwm_set_enabled(sl, true);
	unlock();
	return UX_OK;
}

/* ---- I2C: the core's Wire (I2C0) and Wire1 (I2C1) ---- */

static TwoWire *i2c_bus;
static int i2c_sda, i2c_scl;
static long i2c_hz;

ux_err_t ux_i2c_open(int sda, int scl, long hz)
{
	TwoWire *bus;

	if (!ux_pin_ok(sda) || !ux_pin_ok(scl) || hz < 1000 || hz > 1000000 || scl != sda + 1)
		return UX_EINVAL;
	if (sda % 4 == 0)
		bus = &Wire;
	else if (sda % 4 == 2)
		bus = &Wire1;
	else
		return UX_EINVAL;
	lock();
	if (i2c_bus)
		i2c_bus->end();
	pwm_release(sda);
	pwm_release(scl);
	outputs &= ~(3UL << sda);
	opendrain &= ~(3UL << sda);
	if (!bus->setSDA(sda) || !bus->setSCL(scl)) {
		i2c_bus = NULL;
		unlock();
		return UX_EINVAL;
	}
	i2c_bus = bus;
	i2c_bus->begin();
	i2c_bus->setClock(hz);
	i2c_sda = sda;
	i2c_scl = scl;
	i2c_hz = hz;
	unlock();
	return UX_OK;
}

void ux_i2c_close(void)
{
	lock();
	if (i2c_bus)
		i2c_bus->end();
	i2c_bus = NULL;
	unlock();
}

int ux_i2c_info(int *sda, int *scl, long *hz)
{
	if (!i2c_bus)
		return 0;
	*sda = i2c_sda;
	*scl = i2c_scl;
	*hz = i2c_hz;
	return 1;
}

ux_err_t ux_i2c_probe(int addr)
{
	ux_err_t r;

	if (addr < 0 || addr > 0x7f)
		return UX_EINVAL;
	lock();
	if (!i2c_bus) {
		unlock();
		return UX_EBUSY;
	}
	i2c_bus->beginTransmission(addr);
	r = i2c_bus->endTransmission() == 0 ? UX_OK : UX_EIO;
	unlock();
	return r;
}

/* the core's buffers hold 256 bytes: longer transfers are refused */
ux_err_t ux_i2c_xfer(int addr, const void *w, int wn, void *r, int rn)
{
	uint8_t *rp = (uint8_t *)r;
	ux_err_t e = UX_OK;
	int i;

	if (addr < 0 || addr > 0x7f || wn < 0 || rn < 0 || wn > 255 || rn > 255)
		return wn > 255 || rn > 255 ? UX_E2BIG : UX_EINVAL;
	lock();
	if (!i2c_bus) {
		unlock();
		return UX_EBUSY;
	}
	if (wn || !rn) {
		/* then a repeated start before reading */
		i2c_bus->beginTransmission(addr);
		if (wn)
			i2c_bus->write((const uint8_t *)w, wn);
		if (i2c_bus->endTransmission(rn ? false : true) != 0)
			e = UX_EIO;
	}
	if (!e && rn) {
		if (i2c_bus->requestFrom(addr, (size_t)rn) != (size_t)rn)
			e = UX_EIO;
		for (i = 0; !e && i < rn; i++)
			rp[i] = i2c_bus->read();
	}
	unlock();
	return e;
}

/* ---- WS2812: a PIO state machine at 8 MHz, 10 cycles a bit: high 2,
 * then the bit for 5 more, then low 3. The program, side-set 1 pin:
 *
 *   0  out x, 1        side 0 [2]
 *   1  jmp !x, 3       side 1 [1]
 *   2  jmp 0           side 1 [4]
 *   3  nop             side 0 [4]   (mov y, y)
 *
 * The pin is given back to the SIO afterwards, driven low.
 */
static const uint16_t ws_code[] = { 0x6221, 0x1123, 0x1400, 0xa442 };
static const struct pio_program ws_prog = { ws_code, 4, -1 };
static PIO ws_pio;
static int ws_sm = -1, ws_off;

ux_err_t ux_ws2812(int pin, const uint8_t *buf, int len)
{
	pio_sm_config c;
	int i;

	if (!ux_pin_ok(pin) || len < 0)
		return UX_EINVAL;
	lock();
	if (ws_sm < 0) {
		PIO p[] = { pio0, pio1 };

		for (i = 0; i < 2 && ws_sm < 0; i++) {
			if (!pio_can_add_program(p[i], &ws_prog))
				continue;
			ws_sm = pio_claim_unused_sm(p[i], false);
			if (ws_sm >= 0) {
				ws_pio = p[i];
				ws_off = pio_add_program(p[i], &ws_prog);
			}
		}
		if (ws_sm < 0) {
			unlock();
			return UX_EBUSY;
		}
	}
	pwm_release(pin);
	pin_forget(pin);
	gpio_put(pin, 0);
	gpio_set_dir(pin, GPIO_OUT);
	c = pio_get_default_sm_config();
	sm_config_set_wrap(&c, ws_off, ws_off + 3);
	sm_config_set_sideset(&c, 1, false, false);
	sm_config_set_sideset_pins(&c, pin);
	/* 8 bits a word, most significant first, pulled as needed */
	sm_config_set_out_shift(&c, false, true, 8);
	sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
	sm_config_set_clkdiv(&c, clock_get_hz(clk_sys) / 8000000.0f);
	pio_gpio_init(ws_pio, pin);
	pio_sm_set_consecutive_pindirs(ws_pio, ws_sm, pin, 1, true);
	pio_sm_init(ws_pio, ws_sm, ws_off, &c);
	pio_sm_set_enabled(ws_pio, ws_sm, true);
	for (i = 0; i < len; i++)
		pio_sm_put_blocking(ws_pio, ws_sm, (uint32_t)buf[i] << 24);
	/* the FIFO empty, then the last bit out (12.5 us at most) */
	while (!pio_sm_is_tx_fifo_empty(ws_pio, ws_sm))
		;
	delayMicroseconds(20);
	pio_sm_set_enabled(ws_pio, ws_sm, false);
	gpio_set_function(pin, GPIO_FUNC_SIO);
	gpio_put(pin, 0);
	gpio_set_dir(pin, GPIO_OUT);
	outputs |= 1UL << pin;
	delayMicroseconds(300);
	unlock();
	return UX_OK;
}
