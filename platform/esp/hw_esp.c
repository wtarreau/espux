/* SPDX-License-Identifier: MIT */
/*
 * espux - hardware access, see espux_hw.h. ESP-IDF 5 (ESP32 family) and
 * ESP8266_RTOS_SDK 3.4.
 */
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP8266
#include "rom/ets_sys.h"
#include "driver/adc.h"
#include "driver/i2c.h"
#include "driver/pwm.h"
#else
#include "esp_rom_sys.h"
#include "esp_rom_gpio.h"
#include "esp_private/esp_gpio_reserve.h"
#include "soc/soc_caps.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#endif
#if SOC_PCNT_SUPPORTED
#include "driver/pulse_cnt.h"
#endif
#if !CONFIG_IDF_TARGET_ESP8266
#include "driver/rmt_tx.h"
#else
#include "esp_clk.h"
#include "esp8266/gpio_struct.h"
#endif
#include "espux_hw.h"

static SemaphoreHandle_t lock;

void ux_hw_init(void)
{
	if (!lock)
		lock = xSemaphoreCreateRecursiveMutex();
}

static void take(void)
{
	if (lock)
		xSemaphoreTakeRecursive(lock, portMAX_DELAY);
}

/* gives the lock back, returning e */
static ux_err_t give(ux_err_t e)
{
	if (lock)
		xSemaphoreGiveRecursive(lock);
	return e;
}


static unsigned long now_ms(void)
{
	return esp_timer_get_time() / 1000;
}

/* waits ms milliseconds by slices of up to 50, the break stopping it */
static void wait_ms(long ms, ux_break_fn brk, void *arg)
{
	unsigned long start = now_ms(), left;

	while ((left = ms - (now_ms() - start)) <= (unsigned long)ms && left && !(brk && brk(arg)))
		vTaskDelay(pdMS_TO_TICKS(left < 50 ? left : 50) ?: 1);
}

/* ---- pins ---- */

static uint64_t outputs;	/* pins driven by ux_pin_write / ux_pin_mode */

#if CONFIG_IDF_TARGET_ESP8266
/* GPIO6-11 are the flash; the input buffer stays on with the output */
#define OUT_MODE GPIO_MODE_OUTPUT
#define OD_MODE  GPIO_MODE_OUTPUT_OD
#else
#define OUT_MODE GPIO_MODE_INPUT_OUTPUT
#define OD_MODE  GPIO_MODE_INPUT_OUTPUT_OD
#endif

#if CONFIG_IDF_TARGET_ESP8266
#define GPIO_IS_VALID_OUTPUT_GPIO(n) GPIO_IS_VALID_GPIO(n)
#endif

static uint64_t reserved;
static int reserved_ready;

/* the pins refused: those the system had reserved at the first call
 * (later ones are LEDC's, which reserves the pins it drives, forever)
 * and the application's
 */
static uint64_t pins_reserved(void)
{
	if (!reserved_ready) {
		reserved_ready = 1;
#if CONFIG_IDF_TARGET_ESP8266
		reserved |= 0xfc0;	/* GPIO6-11: the flash */
#else
		/* IDF's mask starts with the input-only pins, whose output
		 * path is "reserved": they are not taken by anything
		 */
		for (int n = 0; n < GPIO_NUM_MAX; n++)
			if (GPIO_IS_VALID_OUTPUT_GPIO(n) && esp_gpio_is_reserved(1ULL << n))
				reserved |= 1ULL << n;
#endif
	}
	return reserved;
}

void ux_pin_reserve(uint64_t mask)
{
	reserved = pins_reserved() | mask;
}

int ux_pin_ok(int n)
{
	/* GPIO_IS_VALID_GPIO() shifts by n, undefined past 63 */
	return n >= 0 && n < GPIO_NUM_MAX && n < 64 && GPIO_IS_VALID_GPIO(n) &&
	       !(pins_reserved() >> n & 1);
}

int ux_pin_out_ok(int n)
{
	return ux_pin_ok(n) && GPIO_IS_VALID_OUTPUT_GPIO(n);
}

#if UX_HAVE_PWM
static void pwm_release(int n);
#else
#define pwm_release(n)
#endif

/* the pad to its GPIO function: gpio_set_direction() leaves the one it
 * had, which on GPIO12-15 is JTAG after a reset (the pin then reads but
 * does not drive)
 */
static void pad_gpio(int n)
{
#if CONFIG_IDF_TARGET_ESP8266
	gpio_config_t c = { .pin_bit_mask = 1UL << n, .mode = GPIO_MODE_INPUT };

	esp_log_level_set("gpio", ESP_LOG_WARN);
	gpio_config(&c);
#else
	esp_rom_gpio_pad_select_gpio(n);
#endif
}

/* the pin taken from PWM and from the outputs, as a GPIO */
static void ws_release(int n);

static void pin_take(int n)
{
	pwm_release(n);
	ws_release(n);
	outputs &= ~(1ULL << n);
	pad_gpio(n);
}

void ux_pin_reset(int n)
{
	if (!ux_pin_ok(n))
		return;
	take();
	pin_take(n);
	gpio_set_direction(n, GPIO_MODE_INPUT);
	give(UX_OK);
}

ux_err_t ux_pin_mode(int n, enum ux_mode m)
{
	ux_err_t e = UX_OK;

	if (!ux_pin_ok(n) || ((m == UX_OUT || m == UX_OD) && !ux_pin_out_ok(n)))
		return UX_EINVAL;
	take();
	switch (m) {
	case UX_IN:
		ux_pin_reset(n);
		break;
	case UX_OUT:
	case UX_OD:
		pin_take(n);
		gpio_set_direction(n, m == UX_OUT ? OUT_MODE : OD_MODE);
		outputs |= 1ULL << n;
		break;
	case UX_UP:
		gpio_set_pull_mode(n, GPIO_PULLUP_ONLY);
		break;
	case UX_DOWN:
		gpio_set_pull_mode(n, GPIO_PULLDOWN_ONLY);
		break;
	case UX_FLOAT:
		gpio_set_pull_mode(n, GPIO_FLOATING);
		break;
	default:
		e = UX_EINVAL;
	}
	return give(e);
}

ux_err_t ux_pin_write(int n, int v)
{
	if (!ux_pin_out_ok(n))
		return UX_EINVAL;
	take();
	if (!(outputs >> n & 1))
		ux_pin_mode(n, UX_OUT);
	gpio_set_level(n, v != 0);
	return give(UX_OK);
}

int ux_pin_read(int n)
{
	int v;

	if (!ux_pin_ok(n))
		return 0;
	take();
	if (!(outputs >> n & 1))
		gpio_set_direction(n, GPIO_MODE_INPUT);
	v = gpio_get_level(n);
	give(UX_OK);
	return v;
}

static int isr_ready;	/* the GPIO interrupt service is installed */

static int isr_service(void)
{
	int e;

	/* the application may have installed it, which the driver would
	 * complain about
	 */
	if (!isr_ready) {
		esp_log_level_set("gpio", ESP_LOG_NONE);
		e = gpio_install_isr_service(0);
		esp_log_level_set("gpio", ESP_LOG_ERROR);
		isr_ready = e == ESP_OK || e == ESP_ERR_INVALID_STATE;
	}
	return isr_ready ? 0 : -1;
}

/* ---- latches ---- */

static struct latch {
	int pin1;                       /* the pin + 1, 0: free */
	gpio_int_type_t type;
	volatile unsigned hits;         /* edges, counted by the interrupt */
	unsigned seen;                  /* hits when last asked */
} latches[UX_LATCH_PINS];

static void IRAM_ATTR latch_isr(void *arg)
{
	((struct latch *)arg)->hits++;
}

static struct latch *latch_find(int n)
{
	int i;

	for (i = 0; i < UX_LATCH_PINS; i++)
		if (latches[i].pin1 == n + 1)
			return &latches[i];
	return NULL;
}

static int latch_arm(struct latch *l, int n)
{
	if (gpio_set_intr_type(n, l->type) != ESP_OK ||
	    gpio_isr_handler_add(n, latch_isr, l) != ESP_OK)
		return -1;
#if !CONFIG_IDF_TARGET_ESP8266
	gpio_intr_enable(n);
#endif
	return 0;
}

/* the interrupt of pin n back to its latch, if any, after another use */
static void latch_restore(int n)
{
	struct latch *l;

	take();
	if ((l = latch_find(n)))
		latch_arm(l, n);
	give(UX_OK);
}

ux_err_t ux_pin_latch(int n, enum ux_edge edge)
{
	static const gpio_int_type_t types[] = {
		GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_ANYEDGE
	};
	struct latch *l;

	if (!ux_pin_ok(n) || edge < UX_RISE || edge > UX_ANY)
		return UX_EINVAL;
	take();
	if (isr_service() < 0)
		return give(UX_EBUSY);
	l = latch_find(n);
	if (!l && !(l = latch_find(-1)))
		return give(UX_EBUSY);
	l->type = types[edge];
	l->seen = l->hits;
	l->pin1 = n + 1;
	if (latch_arm(l, n) < 0) {
		l->pin1 = 0;
		return give(UX_EBUSY);
	}
	return give(UX_OK);
}

int ux_pin_latched(int n)
{
	struct latch *l;
	unsigned h;
	int r = 0;

	take();
	if ((l = latch_find(n))) {
		h = l->hits;
		r = h != l->seen;
		l->seen = h;
	}
	give(UX_OK);
	return r;
}

void ux_pin_unlatch(int n)
{
	struct latch *l;

	take();
	if ((l = latch_find(n))) {
		gpio_isr_handler_remove(n);
		gpio_set_intr_type(n, GPIO_INTR_DISABLE);
		l->pin1 = 0;
	}
	give(UX_OK);
}

/* ---- pulses ---- */

struct gpulse {
	SemaphoreHandle_t sem;
	int pin, level;
	volatile int phase;     /* 0: in a pulse already, 1: before, 2: in it, 3: done */
	volatile int64_t t0, t1;
};

static void IRAM_ATTR pulse_isr(void *arg)
{
	struct gpulse *p = arg;
	int64_t now = esp_timer_get_time();
	BaseType_t woken = pdFALSE;

	if (gpio_get_level(p->pin) == p->level) {
		if (p->phase == 1) {
			p->t0 = now;
			p->phase = 2;
		}
	} else if (p->phase == 2) {
		p->t1 = now;
		p->phase = 3;
		xSemaphoreGiveFromISR(p->sem, &woken);
	} else if (p->phase == 0)
		p->phase = 1;
	if (woken)
		portYIELD_FROM_ISR();
}

ux_err_t ux_pulse(int n, int level, long ms, long *us, ux_break_fn brk, void *arg)
{
	struct gpulse p = { 0 };
	unsigned long start;

	*us = 0;
	if (!ux_pin_ok(n) || (level != 0 && level != 1) || ms < 1)
		return UX_EINVAL;
	p.pin = n;
	p.level = level;
	p.sem = xSemaphoreCreateBinary();
	if (!p.sem)
		return UX_ENOMEM;
	p.phase = gpio_get_level(n) == level ? 0 : 1;
	if (isr_service() || gpio_set_intr_type(n, GPIO_INTR_ANYEDGE) != ESP_OK ||
	    gpio_isr_handler_add(n, pulse_isr, &p) != ESP_OK) {
		vSemaphoreDelete(p.sem);
		latch_restore(n);
		return UX_EBUSY;
	}
#if !CONFIG_IDF_TARGET_ESP8266
	gpio_intr_enable(n);
#endif
	start = now_ms();
	while (now_ms() - start < (unsigned long)ms && !(brk && brk(arg))) {
		if (xSemaphoreTake(p.sem, pdMS_TO_TICKS(50)) == pdTRUE) {
			*us = p.t1 - p.t0;
			break;
		}
	}
	gpio_isr_handler_remove(n);
	gpio_set_intr_type(n, GPIO_INTR_DISABLE);
	latch_restore(n);
	vSemaphoreDelete(p.sem);
	return UX_OK;
}

#if !SOC_PCNT_SUPPORTED
static void IRAM_ATTR count_isr(void *arg)
{
	++*(volatile unsigned long *)arg;
}
#endif

ux_err_t ux_count(int n, long ms, enum ux_edge edge, unsigned long *count,
                   ux_break_fn brk, void *arg)
{
	volatile unsigned long c = 0;

	*count = 0;
	if (!ux_pin_ok(n) || ms < 1 || ms > 3600000 || edge < UX_RISE || edge > UX_ANY)
		return UX_EINVAL;
#if SOC_PCNT_SUPPORTED
	{
		pcnt_unit_config_t uc = {
			.low_limit = -1, .high_limit = 32767, .flags.accum_count = 1,
		};
		pcnt_chan_config_t cc = { .edge_gpio_num = n, .level_gpio_num = -1 };
		pcnt_unit_handle_t u = NULL;
		pcnt_channel_handle_t ch = NULL;
		int v;

		if (pcnt_new_unit(&uc, &u) != ESP_OK ||
		    pcnt_new_channel(u, &cc, &ch) != ESP_OK ||
		    pcnt_channel_set_edge_action(ch,
		        edge != UX_FALL ? PCNT_CHANNEL_EDGE_ACTION_INCREASE : PCNT_CHANNEL_EDGE_ACTION_HOLD,
		        edge != UX_RISE ? PCNT_CHANNEL_EDGE_ACTION_INCREASE : PCNT_CHANNEL_EDGE_ACTION_HOLD) != ESP_OK ||
		    pcnt_unit_add_watch_point(u, 32767) != ESP_OK ||
		    pcnt_unit_enable(u) != ESP_OK || pcnt_unit_clear_count(u) != ESP_OK) {
			if (ch)
				pcnt_del_channel(ch);
			if (u)
				pcnt_del_unit(u);
			return UX_EBUSY;
		}
		pcnt_unit_start(u);
		wait_ms(ms, brk, arg);
		pcnt_unit_stop(u);
		pcnt_unit_get_count(u, &v);
		c = v;
		pcnt_unit_disable(u);
		pcnt_del_channel(ch);
		pcnt_del_unit(u);
	}
#else
	if (isr_service() ||
	    gpio_set_intr_type(n, edge == UX_RISE ? GPIO_INTR_POSEDGE : edge == UX_FALL ?
	                          GPIO_INTR_NEGEDGE : GPIO_INTR_ANYEDGE) != ESP_OK ||
	    gpio_isr_handler_add(n, count_isr, (void *)&c) != ESP_OK) {
		latch_restore(n);
		return UX_EBUSY;
	}
#if !CONFIG_IDF_TARGET_ESP8266
	gpio_intr_enable(n);
#endif
	wait_ms(ms, brk, arg);
	gpio_isr_handler_remove(n);
	gpio_set_intr_type(n, GPIO_INTR_DISABLE);
	latch_restore(n);
#endif
	*count = c;
	return UX_OK;
}

/* ---- waiting for pins ---- */

struct gwait {
	SemaphoreHandle_t sem;
	volatile int pin;               /* the first which fired, -1 before */
	struct gwpin {
		struct gwait *w;
		int pin;
	} p[UX_WAIT_PINS];
};

static void IRAM_ATTR wait_isr(void *arg)
{
	struct gwpin *p = arg;
	BaseType_t woken = pdFALSE;

	if (p->w->pin < 0)
		p->w->pin = p->pin;
	xSemaphoreGiveFromISR(p->w->sem, &woken);
	if (woken)
		portYIELD_FROM_ISR();
}

ux_err_t ux_pin_wait(const int *pins, int n, enum ux_wait cond, long ms, int *pin,
                     ux_break_fn brk, void *arg)
{
	static const gpio_int_type_t types[] = {
		GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_ANYEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_POSEDGE
	};
	struct gwait w = { .pin = -1 };
	unsigned long start;
	ux_err_t r = UX_ETIMEOUT;
	int k;

	if (n < 1 || n > UX_WAIT_PINS || cond < UX_W_RISE || cond > UX_W_HIGH)
		return UX_EINVAL;
	for (k = 0; k < n; k++) {
		if (!ux_pin_ok(pins[k]))
			return UX_EINVAL;
		w.p[k].w = &w;
		w.p[k].pin = pins[k];
	}
	/* a level already there */
	for (k = 0; cond >= UX_W_LOW && k < n; k++) {
		if (gpio_get_level(pins[k]) == (cond == UX_W_HIGH)) {
			*pin = pins[k];
			return UX_OK;
		}
	}
	w.sem = xSemaphoreCreateBinary();
	if (!w.sem)
		return UX_ENOMEM;
	take();
	if (isr_service() < 0)
		k = 0, r = UX_EBUSY;
	else
		for (k = 0; k < n; k++) {
			if (gpio_set_intr_type(pins[k], types[cond]) != ESP_OK ||
			    gpio_isr_handler_add(pins[k], wait_isr, &w.p[k]) != ESP_OK) {
				latch_restore(pins[k]);
				r = UX_EBUSY;
				break;
			}
#if !CONFIG_IDF_TARGET_ESP8266
			gpio_intr_enable(pins[k]);
#endif
		}
	give(UX_OK);
	if (k == n) {
		start = now_ms();
		for (;;) {
			if (xSemaphoreTake(w.sem, pdMS_TO_TICKS(50)) == pdTRUE) {
				r = UX_OK;
				*pin = w.pin;
				break;
			}
			if (brk && brk(arg)) {
				r = UX_EINTR;
				break;
			}
			if (ms >= 0 && now_ms() - start >= (unsigned long)ms)
				break;
		}
	}
	/* k pins have a handler */
	take();
	while (k-- > 0) {
		gpio_isr_handler_remove(pins[k]);
		gpio_set_intr_type(pins[k], GPIO_INTR_DISABLE);
		latch_restore(pins[k]);
	}
	give(UX_OK);
	vSemaphoreDelete(w.sem);
	return r;
}

/* ---- DHT11 / DHT22 (AM2302) ---- */

#if CONFIG_IDF_TARGET_ESP8266
#define DHT_ENTER() portENTER_CRITICAL()
#define DHT_EXIT()  portEXIT_CRITICAL()
#define dht_delay_us(us) os_delay_us(us)
#else
static portMUX_TYPE dht_mux = portMUX_INITIALIZER_UNLOCKED;
#define DHT_ENTER() portENTER_CRITICAL(&dht_mux)
#define DHT_EXIT()  portEXIT_CRITICAL(&dht_mux)
#define dht_delay_us(us) esp_rom_delay_us(us)
#endif

/* how long the pin stays at level, in us; -1 beyond max */
static int dht_level(int pin, int level, int max)
{
	int64_t t0 = esp_timer_get_time();

	while (gpio_get_level(pin) == level)
		if (esp_timer_get_time() - t0 > max)
			return -1;
	return esp_timer_get_time() - t0;
}

static struct {
	int pin, type, t, h, used;
	unsigned long ms;
} dht_last = { .pin = -1 };

ux_err_t ux_dht(int n, int type, int *t10, int *h10)
{
	unsigned char b[5] = { 0 };
	int i, h, err = 0;

	if (!ux_pin_out_ok(n) || (type != 11 && type != 22))
		return UX_EINVAL;
	if (dht_last.pin != n || dht_last.type != type || now_ms() - dht_last.ms >= 2000) {
		/* 2 s apart from the previous reading, of any sensor */
		while (dht_last.used && now_ms() - dht_last.ms < 2000)
			vTaskDelay(pdMS_TO_TICKS(50));
		take();
		pin_take(n);
		gpio_set_pull_mode(n, GPIO_PULLUP_ONLY);
		gpio_set_direction(n, OD_MODE);
		/* the start signal: low for 20 ms (DHT11) or 1.1 ms (DHT22) */
		gpio_set_level(n, 0);
		if (type == 11)
			vTaskDelay(pdMS_TO_TICKS(20));
		else
			dht_delay_us(1100);
		/* the answer takes about 4 ms, timed with interrupts off */
		DHT_ENTER();
		gpio_set_level(n, 1);
		/* the sensor pulls low after 20-40 us, for 80 us, then high for 80 */
		if (dht_level(n, 1, 100) < 0 || dht_level(n, 0, 120) < 0 || dht_level(n, 1, 120) < 0)
			err = 1;
		/* 40 bits: low for 50 us, then high for 26-28 us (0) or 70 us (1) */
		for (i = 0; i < 40 && !err; i++) {
			if (dht_level(n, 0, 100) < 0 || (h = dht_level(n, 1, 120)) < 0)
				err = 2;
			else if (h > 45)
				b[i / 8] |= 0x80 >> (i % 8);
		}
		DHT_EXIT();
		gpio_set_direction(n, GPIO_MODE_INPUT);
		dht_last.ms = now_ms();
		dht_last.used = 1;
		dht_last.pin = -1;
		if (err == 1)
			return give(UX_ETIMEOUT);
		if (err || ((b[0] + b[1] + b[2] + b[3]) & 0xff) != b[4])
			return give(UX_EIO);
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
		dht_last.pin = n;
		dht_last.type = type;
		give(UX_OK);
	}
	*t10 = dht_last.t;
	*h10 = dht_last.h;
	return UX_OK;
}

/* ---- ADC ---- */

#if CONFIG_IDF_TARGET_ESP8266
ux_err_t ux_adc_raw(int n, int *raw)
{
	static int ready;
	uint16_t v;

	if (n != 0)
		return UX_EINVAL;
	take();
	if (!ready) {
		adc_config_t c = { .mode = ADC_READ_TOUT_MODE, .clk_div = 8 };

		if (adc_init(&c) != ESP_OK)
			return give(UX_EBUSY);
		ready = 1;
	}
	if (adc_read(&v) != ESP_OK)
		return give(UX_EIO);
	*raw = v;
	return give(UX_OK);
}

ux_err_t ux_adc(int n, int *mv)
{
	ux_err_t e = ux_adc_raw(n, mv);

	if (e == UX_OK)
		*mv = *mv * 1000L / 1023;
	return e;
}
#else
static adc_oneshot_unit_handle_t adc_unit[SOC_ADC_PERIPH_NUM];
static adc_cali_handle_t adc_cali[SOC_ADC_PERIPH_NUM];
static int adc_cali_tried[SOC_ADC_PERIPH_NUM];

ux_err_t ux_adc_unit(adc_unit_t unit, adc_oneshot_unit_handle_t *h)
{
	if (unit < 0 || unit >= SOC_ADC_PERIPH_NUM)
		return UX_EINVAL;
	take();
	if (!adc_unit[unit]) {
		adc_oneshot_unit_init_cfg_t uc = { .unit_id = unit };

		if (adc_oneshot_new_unit(&uc, &adc_unit[unit]) != ESP_OK) {
			adc_unit[unit] = NULL;
			return give(UX_EBUSY);
		}
	}
	*h = adc_unit[unit];
	return give(UX_OK);
}

/* the raw reading and the unit of pin n, with the lock taken */
static ux_err_t adc_read(int n, int *raw, adc_unit_t *unit)
{
	adc_oneshot_chan_cfg_t cc = {
		.atten = ADC_ATTEN_DB_12,
		.bitwidth = ADC_BITWIDTH_DEFAULT,
	};
	adc_oneshot_unit_handle_t h;
	adc_channel_t ch;

	if (!ux_pin_ok(n) || adc_oneshot_io_to_channel(n, unit, &ch) != ESP_OK)
		return UX_EINVAL;
	if (ux_adc_unit(*unit, &h) != UX_OK)
		return UX_EBUSY;
	pwm_release(n);
	outputs &= ~(1ULL << n);
	adc_oneshot_config_channel(h, ch, &cc);
	/* on the ESP32, Wi-Fi takes ADC2  */
	if (adc_oneshot_read(h, ch, raw) != ESP_OK)
		return UX_EBUSY;
	return UX_OK;
}

ux_err_t ux_adc_raw(int n, int *raw)
{
	adc_unit_t unit;

	take();
	return give(adc_read(n, raw, &unit));
}

ux_err_t ux_adc(int n, int *mv)
{
	adc_unit_t unit;
	ux_err_t e;
	int raw;

	take();
	e = adc_read(n, &raw, &unit);
	if (e != UX_OK)
		return give(e);
	if (!adc_cali_tried[unit]) {
		adc_cali_tried[unit] = 1;
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
		adc_cali_curve_fitting_config_t cf = {
			.unit_id = unit, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT,
		};
		if (adc_cali_create_scheme_curve_fitting(&cf, &adc_cali[unit]) != ESP_OK)
			adc_cali[unit] = NULL;
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
		adc_cali_line_fitting_config_t lf = {
			.unit_id = unit, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT,
		};
		if (adc_cali_create_scheme_line_fitting(&lf, &adc_cali[unit]) != ESP_OK)
			adc_cali[unit] = NULL;
#endif
	}
	if (!adc_cali[unit] || adc_cali_raw_to_voltage(adc_cali[unit], raw, mv) != ESP_OK)
		*mv = raw * 3100 / ((1 << SOC_ADC_RTC_MAX_BITWIDTH) - 1);	/* uncalibrated */
	return give(UX_OK);
}
#endif

/* ---- PWM (LEDC, low speed mode) ---- */

#if UX_HAVE_PWM && !CONFIG_IDF_TARGET_ESP8266
#define PWM_CH  SOC_LEDC_CHANNEL_NUM
#define PWM_TIM 4                       /* LEDC timers on all chips */

static struct {
	int pin;                        /* -1: free */
	int timer;
} pwm_ch[PWM_CH];
static struct {
	unsigned long freq;
	int res, users;
} pwm_tim[PWM_TIM];
static int pwm_init, pwm_first;

void ux_pwm_reserve_first(void)
{
	pwm_first = 1;
}

static void pwm_setup(void)
{
	int i;

	if (!pwm_init) {
		for (i = 0; i < PWM_CH; i++)
			pwm_ch[i].pin = -1;
		pwm_init = 1;
	}
}

/* the pin's channel and timer given back, the pin left as it is */
static void pwm_release(int n)
{
	int ch;

	pwm_setup();
	for (ch = pwm_first; ch < PWM_CH; ch++)
		if (pwm_ch[ch].pin == n) {
			ledc_stop(LEDC_LOW_SPEED_MODE, ch, 0);
			pwm_tim[pwm_ch[ch].timer].users--;
			pwm_ch[ch].pin = -1;
		}
}

/* a timer running at freq, set up if needed; -1 if all are used */
static int pwm_timer(unsigned long freq)
{
	ledc_timer_config_t tc = {
		.speed_mode = LEDC_LOW_SPEED_MODE,
		.clk_cfg = LEDC_AUTO_CLK,
	};
	int i, res;

	for (i = pwm_first; i < PWM_TIM; i++)
		if (pwm_tim[i].users && pwm_tim[i].freq == freq)
			return i;
	for (i = pwm_first; i < PWM_TIM && pwm_tim[i].users; i++)
		;
	if (i == PWM_TIM)
		return -1;
	/* the finest duty resolution the 80 MHz clock allows */
	for (res = 1; res < 13 && (freq << (res + 1)) <= 80000000UL; res++)
		;
	tc.timer_num = i;
	tc.freq_hz = freq;
	tc.duty_resolution = res;
	if (ledc_timer_config(&tc) != ESP_OK)
		return -1;
	pwm_tim[i].freq = freq;
	pwm_tim[i].res = res;
	return i;
}

static ux_err_t pwm_set(int n, unsigned long freq, float duty)
{
	ledc_channel_config_t cc = {
		.speed_mode = LEDC_LOW_SPEED_MODE,
		.intr_type = LEDC_INTR_DISABLE,
	};
	int ch, t;

	if (!ux_pin_out_ok(n) || freq > 40000000 || duty < 0 || duty > 100)
		return UX_EINVAL;
	pwm_release(n);
	outputs &= ~(1ULL << n);
	if (!freq) {
		/* given back as an input, not left driven low by the LEDC */
		gpio_reset_pin(n);
		return UX_OK;
	}
	for (ch = pwm_first; ch < PWM_CH && pwm_ch[ch].pin >= 0; ch++)
		;
	if (ch == PWM_CH)
		return UX_EBUSY;
	t = pwm_timer(freq);
	if (t < 0)
		return UX_EBUSY;
	cc.gpio_num = n;
	cc.channel = ch;
	cc.timer_sel = t;
	cc.duty = (unsigned long)(duty * (1UL << pwm_tim[t].res) / 100 + 0.5f);
	if (ledc_channel_config(&cc) != ESP_OK)
		return UX_EINVAL;
	pwm_tim[t].users++;
	pwm_ch[ch].pin = n;
	pwm_ch[ch].timer = t;
	return UX_OK;
}

ux_err_t ux_pwm(int n, unsigned long freq, float duty)
{
	take();
	return give(pwm_set(n, freq, duty));
}

#elif UX_HAVE_PWM
/* ESP8266: the SDK's PWM toggles up to 8 pins from a timer interrupt,
 * all with the same period, and takes its pins once at pwm_init(): a
 * pin added or removed restarts it with the new list.
 */
#define PWM_CH 8

static uint32_t pwm_pins[PWM_CH], pwm_duty[PWM_CH];    /* duty in us */
static int pwm_n, pwm_on;
static uint32_t pwm_period;                             /* us */

void ux_pwm_reserve_first(void)
{
	/* no LEDC there: nothing to keep */
}

/* the PWM restarted over pwm_pins[], or stopped if none */
static ux_err_t pwm_restart(void)
{
	esp_log_level_set("pwm", ESP_LOG_WARN);
	if (pwm_on)
		pwm_deinit();
	pwm_on = 0;
	if (!pwm_n)
		return UX_OK;
	if (pwm_init(pwm_period, pwm_duty, pwm_n, pwm_pins) != ESP_OK)
		return UX_ENOMEM;
	pwm_on = 1;
	return pwm_start() == ESP_OK ? UX_OK : UX_EIO;
}

static int pwm_find(int n)
{
	int ch;

	for (ch = 0; ch < pwm_n && pwm_pins[ch] != (uint32_t)n; ch++)
		;
	return ch < pwm_n ? ch : -1;
}

/* the pin's channel given back (the pin left as it is), the others
 * restarted without it
 */
static void pwm_release(int n)
{
	int ch = pwm_find(n);

	if (ch < 0)
		return;
	pwm_n--;
	pwm_pins[ch] = pwm_pins[pwm_n];
	pwm_duty[ch] = pwm_duty[pwm_n];
	pwm_restart();
}

static ux_err_t pwm_set(int n, unsigned long freq, float duty)
{
	uint32_t period;
	int ch;

	/* GPIO16 is not on the GPIO output register the interrupt drives;
	 * periods under 20 us are not kept by the SDK
	 */
	if (!ux_pin_out_ok(n) || n == 16 || freq > 50000 || duty < 0 || duty > 100)
		return UX_EINVAL;
	if (!freq) {
		pwm_release(n);
		outputs &= ~(1ULL << n);
		pad_gpio(n);
		return UX_OK;
	}
	period = 1000000UL / freq;
	ch = pwm_find(n);
	/* one frequency for all: another pin running keeps its own */
	if (pwm_n && period != pwm_period && !(pwm_n == 1 && ch == 0))
		return UX_EBUSY;
	if (ch >= 0 && period == pwm_period) {
		/* only the duty changes: no restart, no glitch on the others */
		pwm_duty[ch] = (uint32_t)(duty * period / 100 + 0.5f);
		if (pwm_set_duty(ch, pwm_duty[ch]) != ESP_OK || pwm_start() != ESP_OK)
			return UX_EIO;
		return UX_OK;
	}
	if (ch < 0) {
		if (pwm_n == PWM_CH)
			return UX_EBUSY;
		outputs &= ~(1ULL << n);
		pad_gpio(n);
		ch = pwm_n++;
		pwm_pins[ch] = n;
	}
	pwm_period = period;
	pwm_duty[ch] = (uint32_t)(duty * period / 100 + 0.5f);
	return pwm_restart();
}

ux_err_t ux_pwm(int n, unsigned long freq, float duty)
{
	take();
	return give(pwm_set(n, freq, duty));
}
#endif

/* ---- I2C ---- */

#if UX_HAVE_I2C && !CONFIG_IDF_TARGET_ESP8266
static i2c_master_bus_handle_t i2c_bus;
static int i2c_sda, i2c_scl;
static long i2c_hz;

static void i2c_close(void)
{
	if (i2c_bus)
		i2c_del_master_bus(i2c_bus);
	i2c_bus = NULL;
}

void ux_i2c_close(void)
{
	take();
	i2c_close();
	give(UX_OK);
}

static ux_err_t i2c_open(int sda, int scl, long hz)
{
	i2c_master_bus_config_t bc = {
		.i2c_port = -1,
		.clk_source = I2C_CLK_SRC_DEFAULT,
		.glitch_ignore_cnt = 7,
		.flags.enable_internal_pullup = true,
	};

	if (!ux_pin_out_ok(sda) || !ux_pin_out_ok(scl) || sda == scl || hz < 1000 || hz > 1000000)
		return UX_EINVAL;
	/* a device which does not answer is the caller's error to report */
	esp_log_level_set("i2c.master", ESP_LOG_NONE);
	i2c_close();
	pin_take(sda);
	pin_take(scl);
	bc.sda_io_num = sda;
	bc.scl_io_num = scl;
	if (i2c_new_master_bus(&bc, &i2c_bus) != ESP_OK) {
		i2c_bus = NULL;
		return UX_EINVAL;
	}
	i2c_sda = sda;
	i2c_scl = scl;
	i2c_hz = hz;
	return UX_OK;
}

ux_err_t ux_i2c_open(int sda, int scl, long hz)
{
	take();
	return give(i2c_open(sda, scl, hz));
}

int ux_i2c_info(int *sda, int *scl, long *hz)
{
	int r = 0;

	take();
	if (i2c_bus) {
		*sda = i2c_sda;
		*scl = i2c_scl;
		*hz = i2c_hz;
		r = 1;
	}
	give(UX_OK);
	return r;
}

ux_err_t ux_i2c_probe(int addr)
{
	ux_err_t e;

	if (addr < 0 || addr > 0x7f)
		return UX_EINVAL;
	take();
	if (!i2c_bus)
		e = UX_EBUSY;
	else
		e = i2c_master_probe(i2c_bus, addr, 50) == ESP_OK ? UX_OK : UX_EIO;
	return give(e);
}

ux_err_t ux_i2c_xfer(int addr, const void *w, int wn, void *r, int rn)
{
	i2c_device_config_t dc = {
		.dev_addr_length = I2C_ADDR_BIT_LEN_7,
		.device_address = addr,
	};
	i2c_master_dev_handle_t dev;
	esp_err_t e;

	if (addr < 0 || addr > 0x7f || wn < 0 || rn < 0 || (!wn && !rn))
		return UX_EINVAL;
	take();
	if (!i2c_bus)
		return give(UX_EBUSY);
	dc.scl_speed_hz = i2c_hz;
	if (i2c_master_bus_add_device(i2c_bus, &dc, &dev) != ESP_OK)
		return give(UX_EBUSY);
	if (wn && rn)
		e = i2c_master_transmit_receive(dev, w, wn, r, rn, 200);
	else if (rn)
		e = i2c_master_receive(dev, r, rn, 200);
	else
		e = i2c_master_transmit(dev, w, wn, 200);
	i2c_master_bus_rm_device(dev);
	return give(e == ESP_OK ? UX_OK : UX_EIO);
}

#elif UX_HAVE_I2C
/* ESP8266: the SDK's software master on any two pins. It runs a whole
 * transfer with the interrupts masked, at its own pace (about 100 kHz,
 * hz is only remembered): callers keep transfers short.
 */
static int i2c_sda = -1, i2c_scl = -1;
static long i2c_hz;

static void i2c_close(void)
{
	if (i2c_sda >= 0)
		i2c_driver_delete(I2C_NUM_0);
	i2c_sda = i2c_scl = -1;
}

void ux_i2c_close(void)
{
	take();
	i2c_close();
	give(UX_OK);
}

static ux_err_t i2c_open(int sda, int scl, long hz)
{
	i2c_config_t cf = {
		.mode = I2C_MODE_MASTER,
		.sda_pullup_en = GPIO_PULLUP_ENABLE,
		.scl_pullup_en = GPIO_PULLUP_ENABLE,
		.clk_stretch_tick = 300,        /* the SDK's example's */
	};

	/* GPIO16 has no open drain output */
	if (!ux_pin_out_ok(sda) || !ux_pin_out_ok(scl) || sda == scl || sda == 16 || scl == 16 ||
	    hz < 1000 || hz > 1000000)
		return UX_EINVAL;
	i2c_close();
	pin_take(sda);
	pin_take(scl);
	cf.sda_io_num = sda;
	cf.scl_io_num = scl;
	if (i2c_driver_install(I2C_NUM_0, I2C_MODE_MASTER) != ESP_OK)
		return UX_ENOMEM;
	if (i2c_param_config(I2C_NUM_0, &cf) != ESP_OK) {
		i2c_driver_delete(I2C_NUM_0);
		return UX_EINVAL;
	}
	i2c_sda = sda;
	i2c_scl = scl;
	i2c_hz = hz;
	return UX_OK;
}

ux_err_t ux_i2c_open(int sda, int scl, long hz)
{
	take();
	return give(i2c_open(sda, scl, hz));
}

int ux_i2c_info(int *sda, int *scl, long *hz)
{
	int r = 0;

	take();
	if (i2c_sda >= 0) {
		*sda = i2c_sda;
		*scl = i2c_scl;
		*hz = i2c_hz;
		r = 1;
	}
	give(UX_OK);
	return r;
}

/* the commands of a transfer, then run: the address and w acknowledged,
 * a repeated start before reading r, the last byte read not
 * acknowledged; a probe is the address alone
 */
static ux_err_t i2c_run(int addr, const void *w, int wn, void *r, int rn)
{
	i2c_cmd_handle_t cmd;
	esp_err_t e = ESP_OK;

	if (i2c_sda < 0)
		return UX_EBUSY;
	cmd = i2c_cmd_link_create();
	if (!cmd)
		return UX_ENOMEM;
	if (wn || !rn) {
		e |= i2c_master_start(cmd);
		e |= i2c_master_write_byte(cmd, addr << 1 | I2C_MASTER_WRITE, true);
		if (wn)
			e |= i2c_master_write(cmd, (uint8_t *)w, wn, true);
	}
	if (rn) {
		e |= i2c_master_start(cmd);
		e |= i2c_master_write_byte(cmd, addr << 1 | I2C_MASTER_READ, true);
		e |= i2c_master_read(cmd, r, rn, I2C_MASTER_LAST_NACK);
	}
	e |= i2c_master_stop(cmd);
	if (e == ESP_OK)
		e = i2c_master_cmd_begin(I2C_NUM_0, cmd, pdMS_TO_TICKS(200));
	else
		e = ESP_ERR_NO_MEM;
	i2c_cmd_link_delete(cmd);
	if (e == ESP_OK)
		return UX_OK;
	/* the failed transfer leaves the bus as it was: a stop releases it */
	if (e != ESP_ERR_NO_MEM && (cmd = i2c_cmd_link_create())) {
		i2c_master_stop(cmd);
		i2c_master_cmd_begin(I2C_NUM_0, cmd, pdMS_TO_TICKS(200));
		i2c_cmd_link_delete(cmd);
	}
	return e == ESP_ERR_NO_MEM ? UX_ENOMEM : UX_EIO;
}

ux_err_t ux_i2c_probe(int addr)
{
	if (addr < 0 || addr > 0x7f)
		return UX_EINVAL;
	take();
	return give(i2c_run(addr, NULL, 0, NULL, 0));
}

ux_err_t ux_i2c_xfer(int addr, const void *w, int wn, void *r, int rn)
{
	if (addr < 0 || addr > 0x7f || wn < 0 || rn < 0 || (!wn && !rn))
		return UX_EINVAL;
	take();
	return give(i2c_run(addr, w, wn, r, rn));
}
#endif

/* ---- WS2812 ---- */

#if !CONFIG_IDF_TARGET_ESP8266
/* an RMT channel at 10 MHz, kept on its pin between calls (deleting it
 * would leave the line floating) until the pin is taken for another use
 */
static rmt_channel_handle_t ws_ch;
static rmt_encoder_handle_t ws_enc;
static int ws_pin = -1;

static void ws_release(int n)
{
	if (n != ws_pin || !ws_ch)
		return;
	rmt_disable(ws_ch);
	rmt_del_channel(ws_ch);
	ws_ch = NULL;
	ws_pin = -1;
}

ux_err_t ux_ws2812(int n, const uint8_t *buf, int len)
{
	rmt_transmit_config_t t = { .loop_count = 0 };
	esp_err_t e;

	if (!ux_pin_out_ok(n) || len < 0)
		return UX_EINVAL;
	take();
	if (n != ws_pin) {
		rmt_tx_channel_config_t c = {
			.gpio_num = n,
			.clk_src = RMT_CLK_SRC_DEFAULT,
			.resolution_hz = 10000000,
			.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL,
			.trans_queue_depth = 1,
		};

		if (ws_ch)
			ws_release(ws_pin);
		pin_take(n);
		if (!ws_enc) {
			/* 0: 0.3 us high, 0.9 low; 1: 0.9 high, 0.3 low */
			rmt_bytes_encoder_config_t b = {
				.bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
				.bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3 },
				.flags.msb_first = 1,
			};

			if (rmt_new_bytes_encoder(&b, &ws_enc) != ESP_OK) {
				ws_enc = NULL;
				return give(UX_ENOMEM);
			}
		}
		if (rmt_new_tx_channel(&c, &ws_ch) != ESP_OK) {
			ws_ch = NULL;
			return give(UX_EBUSY);
		}
		rmt_enable(ws_ch);
		ws_pin = n;
		outputs |= 1ULL << n;
	}
	e = len ? rmt_transmit(ws_ch, ws_enc, buf, len, &t) : ESP_OK;
	if (e == ESP_OK)
		e = rmt_tx_wait_all_done(ws_ch, 1000 + len / 30);
	esp_rom_delay_us(300);
	return give(e == ESP_OK ? UX_OK : UX_EIO);
}
#else
static void ws_release(int n)
{
	(void)n;
}

static inline uint32_t ccount(void)
{
	uint32_t c;

	__asm__ __volatile__("rsr %0, ccount" : "=a"(c));
	return c;
}

/* by the cycle counter, with interrupts off: 0.4 us high for a 0, 0.8
 * for a 1, a bit every 1.25 us
 */
ux_err_t ux_ws2812(int n, const uint8_t *buf, int len)
{
	uint32_t mhz = esp_clk_cpu_freq() / 1000000, mask = 1UL << n;
	uint32_t t0 = mhz * 40 / 100, t1 = mhz * 80 / 100, per = mhz * 125 / 100;
	uint32_t start, t;
	int i, m;

	if (!ux_pin_out_ok(n) || n > 15 || len < 0)
		return UX_EINVAL;
	take();
	pin_take(n);
	gpio_set_direction(n, GPIO_MODE_OUTPUT);
	gpio_set_level(n, 0);
	outputs |= 1ULL << n;
	portENTER_CRITICAL();
	start = ccount() - per;
	for (i = 0; i < len; i++)
		for (m = 0x80; m; m >>= 1) {
			t = buf[i] & m ? t1 : t0;
			while (ccount() - start < per)
				;
			start = ccount();
			GPIO.out_w1ts = mask;
			while (ccount() - start < t)
				;
			GPIO.out_w1tc = mask;
		}
	portEXIT_CRITICAL();
	os_delay_us(300);
	return give(UX_OK);
}
#endif
