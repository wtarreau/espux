/* SPDX-License-Identifier: MIT */
/*
 * espux - hardware access on the Wio Terminal (ATSAMD51P19), see
 * espux_hw.h. Pins are the Arduino numbers of Seeed's core: 0-8 for the
 * header's and Grove's D0-D8 (A0-A8 too), 12 the buzzer, the board's own
 * above. PULSE, COUNT and the waits use the pins' external interrupts,
 * DHT sensors the cycle counter, PWM the pins' TC or TCC timers, I2C the
 * core's Wire (46, 45: the left Grove port, the header's BCM2, BCM3) and
 * Wire1 (78, 77: the accelerometer's, the header's BCM0, BCM1).
 *
 * With UX_WIO_RTOS (an application with several tasks), the calls take
 * a recursive FreeRTOS mutex.
 */
#include <Arduino.h>
#include <Wire.h>
#include "wiring_private.h"
#if UX_WIO_RTOS
#include <FreeRTOS.h>
#include <semphr.h>
#endif
#include "espux_hw.h"

#if UX_WIO_RTOS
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
#else
void ux_hw_init(void) { }
static void lock(void) { }
static void unlock(void) { }
#endif

/* ---- pins ---- */

static uint64_t reserved;
static uint8_t outputs[(PINS_COUNT + 7) / 8];  /* driven by us */
static uint8_t opendrain[(PINS_COUNT + 7) / 8];

#define BIT(a, n)    ((a)[(n) >> 3] >> ((n) & 7) & 1)
#define SET(a, n)    ((a)[(n) >> 3] |= 1 << ((n) & 7))
#define CLR(a, n)    ((a)[(n) >> 3] &= ~(1 << ((n) & 7)))

#define PIN_GROUP(n) (PORT->Group[g_APinDescription[n].ulPort])
#define PIN_MASK(n)  (1UL << g_APinDescription[n].ulPin)

static void pwm_release(int pin);

void ux_pin_reserve(uint64_t mask)
{
	reserved |= mask;
}

int ux_pin_ok(int n)
{
	return n >= 0 && n < (int)PINS_COUNT && g_APinDescription[n].ulPinType != PIO_NOT_A_PIN &&
	       (n > 63 || !(reserved >> n & 1));
}

int ux_pin_out_ok(int n)
{
	return ux_pin_ok(n);
}

/* the pin goes back to a plain GPIO, no longer driven */
static void pin_forget(int n)
{
	CLR(outputs, n);
	CLR(opendrain, n);
}

/* open drain, which the SAMD51 does not have: low is driven, high is
 * the output turned off (an external pull-up then raises the line)
 */
static void od_set(int n, int v)
{
	PIN_GROUP(n).OUTCLR.reg = PIN_MASK(n);
	if (v)
		PIN_GROUP(n).DIRCLR.reg = PIN_MASK(n);
	else
		PIN_GROUP(n).DIRSET.reg = PIN_MASK(n);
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
		pinMode(n, OUTPUT);
		SET(outputs, n);
		break;
	case UX_OD:
		pin_forget(n);
		pinMode(n, INPUT);	/* the input buffer stays on */
		od_set(n, 1);
		SET(outputs, n);
		SET(opendrain, n);
		break;
	case UX_IN:
		pin_forget(n);
		pinMode(n, INPUT);
		break;
	/* the pulls make the pin an input: the SAMD51 has no pull on an
	 * output
	 */
	case UX_UP:
		pin_forget(n);
		pinMode(n, INPUT_PULLUP);
		break;
	case UX_DOWN:
		pin_forget(n);
		pinMode(n, INPUT_PULLDOWN);
		break;
	default:
		if (!BIT(outputs, n))
			pinMode(n, INPUT);
	}
	unlock();
	return UX_OK;
}

ux_err_t ux_pin_write(int n, int v)
{
	if (!ux_pin_ok(n))
		return UX_EINVAL;
	lock();
	if (!BIT(outputs, n)) {
		pwm_release(n);
		pinMode(n, OUTPUT);
		SET(outputs, n);
	}
	if (BIT(opendrain, n))
		od_set(n, v != 0);
	else
		digitalWrite(n, v ? HIGH : LOW);
	unlock();
	return UX_OK;
}

int ux_pin_read(int n)
{
	int v;

	if (!ux_pin_ok(n))
		return UX_EINVAL;
	lock();
	if (!BIT(outputs, n)) {
		/* an input keeps its pull resistor */
		PIN_GROUP(n).DIRCLR.reg = PIN_MASK(n);
		PIN_GROUP(n).PINCFG[g_APinDescription[n].ulPin].bit.INEN = 1;
	}
	v = (PIN_GROUP(n).IN.reg & PIN_MASK(n)) != 0;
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
	pinMode(n, INPUT);
	unlock();
}

/* ---- pulses, edges and waits, by interrupts ---- */

static volatile struct {
	int pin, level, phase;  /* 0: in a pulse already, 1: before, 2: in it, 3: done */
	unsigned long t0, t1, count;
} irq;

static void pulse_isr(void)
{
	unsigned long now = micros();

	if (((PIN_GROUP(irq.pin).IN.reg & PIN_MASK(irq.pin)) != 0) == irq.level) {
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

static int irq_ok(int pin)
{
	return ux_pin_ok(pin) && g_APinDescription[pin].ulExtInt != NOT_AN_INTERRUPT;
}

static void irq_attach(int pin, void (*fn)(void), int mode)
{
	/* readable by the handler, whatever its pull resistor */
	PIN_GROUP(pin).PINCFG[g_APinDescription[pin].ulPin].bit.INEN = 1;
	attachInterrupt(pin, fn, mode);
}

static void irq_release(int pin)
{
	detachInterrupt(pin);
	/* back to a GPIO, keeping its pull resistor */
	PIN_GROUP(pin).PINCFG[g_APinDescription[pin].ulPin].bit.PMUXEN = 0;
}

/* ---- latches: one handler per slot, as the core's give no argument ---- */

static struct {
	int pin1;                       /* the pin + 1, 0: free */
	int mode;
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
	if (!irq_ok(n))
		return UX_EBUSY;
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

	if (!irq_ok(n) || (level != 0 && level != 1) || ms < 1)
		return UX_EINVAL;
	lock();
	irq.pin = n;
	irq.level = level;
	irq.phase = 1;
	irq_attach(n, pulse_isr, CHANGE);
	noInterrupts();
	if (((PIN_GROUP(n).IN.reg & PIN_MASK(n)) != 0) == level)
		irq.phase = 0;
	interrupts();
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

	if (!irq_ok(n) || ms < 1 || ms > 3600000)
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
	int i, mode;

	if (n < 1 || n > UX_WAIT_PINS)
		return UX_EINVAL;
	for (i = 0; i < n; i++)
		if (!irq_ok(pins[i]))
			return UX_EINVAL;
	mode = cond == UX_W_RISE ? RISING : cond == UX_W_FALL ? FALLING : cond == UX_W_ANY ? CHANGE :
	       cond == UX_W_LOW ? LOW : HIGH;
	lock();
	wait_hit = -1;
	for (i = 0; i < n; i++)
		irq_attach(pins[i], wait_isr[i], mode);
	for (;;) {
		/* a level already there counts at once */
		if (cond == UX_W_LOW || cond == UX_W_HIGH)
			for (i = 0; i < n && wait_hit < 0; i++)
				if (((PIN_GROUP(pins[i]).IN.reg & PIN_MASK(pins[i])) != 0) ==
				    (cond == UX_W_HIGH))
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

#define CYC_US (F_CPU / 1000000)

/* how long the pin stays at level, in us, timed by the cycle counter;
 * -1 beyond max
 */
static int dht_level(volatile uint32_t *in, uint32_t mask, int level, int max)
{
	uint32_t t0 = DWT->CYCCNT, d;

	while (!!(*in & mask) == level) {
		d = DWT->CYCCNT - t0;
		if (d > (uint32_t)max * CYC_US)
			return -1;
	}
	return (DWT->CYCCNT - t0) / CYC_US;
}

static struct {
	int pin, type, t, h, used;
	unsigned long ms;
} dht_last = { -1, 0, 0, 0, 0, 0 };

ux_err_t ux_dht(int pin, int type, int *t10, int *h10)
{
	volatile uint32_t *in;
	uint32_t mask;
	unsigned char b[5] = { 0 };
	int i, h, err = 0;

	if (!ux_pin_ok(pin) || (type != 11 && type != 22))
		return UX_EINVAL;
	lock();
	if (dht_last.pin == pin && dht_last.type == type && millis() - dht_last.ms < 2000)
		goto done;
	while (dht_last.used && millis() - dht_last.ms < 2000)
		delay(10);
	in = &PIN_GROUP(pin).IN.reg;
	mask = PIN_MASK(pin);
	pwm_release(pin);
	pin_forget(pin);
	CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
	DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
	pinMode(pin, INPUT_PULLUP);
	/* the start signal: low for 20 ms (DHT11) or 1.1 ms (DHT22) */
	PIN_GROUP(pin).OUTCLR.reg = mask;
	PIN_GROUP(pin).DIRSET.reg = mask;
	if (type == 11)
		delay(20);
	else
		delayMicroseconds(1100);
	noInterrupts();
	/* released: the pull-up (OUT at 1 with the output off) raises it */
	PIN_GROUP(pin).DIRCLR.reg = mask;
	PIN_GROUP(pin).OUTSET.reg = mask;
	if (dht_level(in, mask, 1, 100) < 0 || dht_level(in, mask, 0, 120) < 0 ||
	    dht_level(in, mask, 1, 120) < 0)
		err = 1;
	for (i = 0; i < 40 && !err; i++) {
		if (dht_level(in, mask, 0, 100) < 0 || (h = dht_level(in, mask, 1, 120)) < 0)
			err = 2;
		else if (h > 45)
			b[i / 8] |= 0x80 >> (i % 8);
	}
	interrupts();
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

/* ---- ADC: 12 bits, 0 to 3300 mV ---- */

ux_err_t ux_adc_raw(int n, int *raw)
{
	static int ready;

	if (!ux_pin_ok(n) || g_APinDescription[n].ulADCChannelNumber == No_ADC_Channel)
		return UX_EINVAL;
	lock();
	if (!ready) {
		analogReadResolution(12);
		ready = 1;
	}
	pwm_release(n);
	pin_forget(n);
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

/* ---- PWM, on the timers of the pins (TC or TCC) ---- */

#define PWM_TIMERS (TCC_INST_NUM + TC_INST_NUM)

static struct {
	unsigned long freq;
	uint32_t top;           /* the period in timer counts, minus 1 */
	uint8_t users, mode;    /* 0: TCC, 1: TC 8 bits, 2: TC 16 bits (MPWM) */
} pwm_tim[PWM_TIMERS];
static uint8_t pwm_pins[(PINS_COUNT + 7) / 8];

static const uint8_t tcc_cc[] = { 6, 4, 3, 2, 2 };	/* compare channels */

/* the prescaler (as a shift) and top for freq with tops up to max;
 * -1 if too slow
 */
static int pwm_div(unsigned long freq, uint32_t max, uint32_t *top)
{
	static const uint8_t shift[] = { 0, 1, 2, 3, 4, 6, 8, 10 };
	unsigned i;

	for (i = 0; i < sizeof(shift); i++) {
		uint32_t t = (F_CPU >> shift[i]) / freq;

		if (t >= 2 && t - 1 <= max) {
			*top = t - 1;
			return i;
		}
	}
	return -1;
}

static void pwm_release(int pin)
{
	uint32_t ch;
	int t;

	if (!BIT(pwm_pins, pin))
		return;
	CLR(pwm_pins, pin);
	ch = g_APinDescription[pin].ulPWMChannel;
	t = GetTCNumber(ch);
	if (!--pwm_tim[t].users) {
		if (t < TCC_INST_NUM) {
			Tcc *tcc = (Tcc *)GetTC(ch);

			tcc->CTRLA.bit.ENABLE = 0;
			while (tcc->SYNCBUSY.bit.ENABLE)
				;
		} else {
			Tc *tc = (Tc *)GetTC(ch);

			tc->COUNT8.CTRLA.bit.ENABLE = 0;
			while (tc->COUNT8.SYNCBUSY.bit.ENABLE)
				;
		}
	}
	pinMode(pin, INPUT);
}

void ux_pwm_reserve_first(void)
{
}

/* pins sharing a timer (D0 and D1, D2 and D8) share their frequency */
ux_err_t ux_pwm(int pin, unsigned long freq, float d)
{
	const PinDescription *pd;
	uint32_t ch, top, duty;
	int t, c, div;

	if (!ux_pin_ok(pin) || freq > 1000000 || d < 0 || d > 100)
		return UX_EINVAL;
	pd = &g_APinDescription[pin];
	if (!(pd->ulPinAttribute & (PIN_ATTR_PWM_E | PIN_ATTR_PWM_F | PIN_ATTR_PWM_G)) ||
	    pd->ulPWMChannel == NOT_ON_PWM)
		return UX_EINVAL;
	lock();
	pwm_release(pin);
	pin_forget(pin);
	if (!freq) {
		unlock();
		return UX_OK;
	}
	ch = pd->ulPWMChannel;
	t = GetTCNumber(ch);
	c = GetTCChannelNumber(ch);
	if (pwm_tim[t].users) {
		/* the timer runs already for another pin: same frequency, and
		 * a 16-bit TC gives its channel 0 to the period
		 */
		if (pwm_tim[t].freq != freq || (pwm_tim[t].mode == 2 && c == 0)) {
			unlock();
			return UX_EBUSY;
		}
		top = pwm_tim[t].top;
	} else {
		div = -1;
		if (t < TCC_INST_NUM) {
			div = pwm_div(freq, 0xffff, &top);
			pwm_tim[t].mode = 0;
		} else if (c == 1 && (div = pwm_div(freq, 0xffff, &top)) >= 0)
			pwm_tim[t].mode = 2;    /* 16 bits, CC0 holds the period */
		else {
			div = pwm_div(freq, 0xff, &top);
			pwm_tim[t].mode = 1;
		}
		if (div < 0) {
			unlock();
			return UX_EINVAL;       /* too slow for this pin */
		}
		GCLK->PCHCTRL[GCLK_CLKCTRL_IDs[t]].reg = GCLK_PCHCTRL_GEN_GCLK0 | GCLK_PCHCTRL_CHEN;
		while (!(GCLK->PCHCTRL[GCLK_CLKCTRL_IDs[t]].reg & GCLK_PCHCTRL_CHEN))
			;
		if (t < TCC_INST_NUM) {
			Tcc *tcc = (Tcc *)GetTC(ch);

			tcc->CTRLA.bit.SWRST = 1;
			while (tcc->SYNCBUSY.bit.SWRST)
				;
			tcc->CTRLA.reg = TCC_CTRLA_PRESCALER(div) | TCC_CTRLA_PRESCSYNC_GCLK;
			tcc->WAVE.reg = TCC_WAVE_WAVEGEN_NPWM;
			while (tcc->SYNCBUSY.bit.WAVE)
				;
			tcc->PER.reg = top;
			while (tcc->SYNCBUSY.bit.PER)
				;
		} else {
			Tc *tc = (Tc *)GetTC(ch);

			tc->COUNT8.CTRLA.bit.SWRST = 1;
			while (tc->COUNT8.SYNCBUSY.bit.SWRST)
				;
			if (pwm_tim[t].mode == 1) {
				tc->COUNT8.CTRLA.reg = TC_CTRLA_MODE_COUNT8 | TC_CTRLA_PRESCALER(div);
				tc->COUNT8.WAVE.reg = TC_WAVE_WAVEGEN_NPWM;
				tc->COUNT8.PER.reg = top;
				while (tc->COUNT8.SYNCBUSY.bit.PER)
					;
			} else {
				tc->COUNT16.CTRLA.reg = TC_CTRLA_MODE_COUNT16 | TC_CTRLA_PRESCALER(div);
				tc->COUNT16.WAVE.reg = TC_WAVE_WAVEGEN_MPWM;
				tc->COUNT16.CC[0].reg = top;
				while (tc->COUNT16.SYNCBUSY.bit.CC0)
					;
			}
		}
		pwm_tim[t].freq = freq;
		pwm_tim[t].top = top;
	}
	duty = (uint32_t)(d * (top + 1) / 100 + 0.5f);
	if (t < TCC_INST_NUM) {
		Tcc *tcc = (Tcc *)GetTC(ch);

		tcc->CC[c % tcc_cc[t]].reg = duty;
		while (tcc->SYNCBUSY.reg & (TCC_SYNCBUSY_CC0 << (c % tcc_cc[t])))
			;
		tcc->CTRLA.bit.ENABLE = 1;
		while (tcc->SYNCBUSY.bit.ENABLE)
			;
	} else {
		Tc *tc = (Tc *)GetTC(ch);

		if (pwm_tim[t].mode == 1) {
			tc->COUNT8.CC[c].reg = duty > 0xff ? 0xff : duty;
			while (tc->COUNT8.SYNCBUSY.reg & (TC_SYNCBUSY_CC0 << c))
				;
		} else {
			tc->COUNT16.CC[1].reg = duty;
			while (tc->COUNT16.SYNCBUSY.bit.CC1)
				;
		}
		tc->COUNT8.CTRLA.bit.ENABLE = 1;
		while (tc->COUNT8.SYNCBUSY.bit.ENABLE)
			;
	}
	if (pd->ulPinAttribute & PIN_ATTR_PWM_E)
		pinPeripheral(pin, PIO_TIMER);
	else if (pd->ulPinAttribute & PIN_ATTR_PWM_F)
		pinPeripheral(pin, PIO_TIMER_ALT);
	else
		pinPeripheral(pin, PIO_TCC_PDEC);
	pwm_tim[t].users++;
	SET(pwm_pins, pin);
	unlock();
	return UX_OK;
}

/* ---- I2C: the core's Wire and Wire1, on their own pins only ---- */

static TwoWire *i2c_bus;
static long i2c_hz;

ux_err_t ux_i2c_open(int sda, int scl, long hz)
{
	TwoWire *bus;

	if (sda == PIN_WIRE_SDA && scl == PIN_WIRE_SCL)
		bus = &Wire;
	else if (sda == PIN_WIRE1_SDA && scl == PIN_WIRE1_SCL)
		bus = &Wire1;
	else
		return UX_EINVAL;
	if (hz < 1000 || hz > 1000000 || !ux_pin_ok(sda) || !ux_pin_ok(scl))
		return UX_EINVAL;
	lock();
	if (i2c_bus)
		i2c_bus->end();
	pwm_release(sda);
	pwm_release(scl);
	pin_forget(sda);
	pin_forget(scl);
	i2c_bus = bus;
	i2c_bus->begin();
	i2c_bus->setClock(hz);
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
	*sda = i2c_bus == &Wire ? PIN_WIRE_SDA : PIN_WIRE1_SDA;
	*scl = i2c_bus == &Wire ? PIN_WIRE_SCL : PIN_WIRE1_SCL;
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

/* ---- WS2812: by the cycle counter, with interrupts off; 0.4 us high
 * for a 0, 0.8 for a 1, a bit every 1.25 us ----
 */
ux_err_t ux_ws2812(int pin, const uint8_t *buf, int len)
{
	const uint32_t mhz = F_CPU / 1000000;
	const uint32_t t0 = mhz * 40 / 100, t1 = mhz * 80 / 100, per = mhz * 125 / 100;
	volatile uint32_t *set, *clr;
	uint32_t mask, start, t;
	int i, m;

	if (!ux_pin_ok(pin) || len < 0)
		return UX_EINVAL;
	lock();
	pwm_release(pin);
	pin_forget(pin);
	pinMode(pin, OUTPUT);
	SET(outputs, pin);
	set = &PIN_GROUP(pin).OUTSET.reg;
	clr = &PIN_GROUP(pin).OUTCLR.reg;
	mask = PIN_MASK(pin);
	*clr = mask;
	CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
	DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
	noInterrupts();
	start = DWT->CYCCNT - per;
	for (i = 0; i < len; i++)
		for (m = 0x80; m; m >>= 1) {
			t = buf[i] & m ? t1 : t0;
			while (DWT->CYCCNT - start < per)
				;
			start = DWT->CYCCNT;
			*set = mask;
			while (DWT->CYCCNT - start < t)
				;
			*clr = mask;
		}
	interrupts();
	delayMicroseconds(300);
	unlock();
	return UX_OK;
}
