/* SPDX-License-Identifier: MIT */
/*
 * espux - the system on ESP-IDF and ESP8266_RTOS_SDK, see espux_sys.h.
 */
#include <string.h>
#include "sdkconfig.h"
#include "espux_rtos.h"
#include "esp_system.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "nvs.h"
#if CONFIG_IDF_TARGET_ESP8266
#include "esp8266/eagle_soc.h"
#include "rom/ets_sys.h"
#else
#include "esp_rom_sys.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "soc/soc.h"
#include "soc/soc_caps.h"
#endif
#include "espux_sys.h"

unsigned long ux_ms(void)
{
	return (unsigned long)(esp_timer_get_time() / 1000);
}

void ux_sleep_ms(unsigned long ms)
{
	vTaskDelay(ms >= portTICK_PERIOD_MS ? pdMS_TO_TICKS(ms) : 1);
}

void ux_delay_us(unsigned us)
{
#if CONFIG_IDF_TARGET_ESP8266
	os_delay_us(us);
#else
	esp_rom_delay_us(us);
#endif
}

void ux_restart(void)
{
	esp_restart();
}

int ux_heap_info(struct ux_heap *h, int max)
{
	int n = 0;

	if (max < 1)
		return 0;
#if CONFIG_IDF_TARGET_ESP8266
	/* one heap in DRAM (the IRAM one, when enabled, is counted with it) */
	h[n].name = "ram";
	h[n].total = 0;
	h[n].free = esp_get_free_heap_size();
	h[n].lowest = esp_get_minimum_free_heap_size();
	h[n].largest = 0;
	n++;
#else
	h[n].name = "internal";
	h[n].total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	h[n].free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	h[n].lowest = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	h[n].largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	n++;
	if (n < max && heap_caps_get_total_size(MALLOC_CAP_SPIRAM)) {
		h[n].name = "psram";
		h[n].total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
		h[n].free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
		h[n].lowest = heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
		h[n].largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
		n++;
	}
#endif
	return n;
}

uint32_t ux_random(void)
{
	return esp_random();
}

const char *ux_reset_reason(void)
{
	switch (esp_reset_reason()) {
	case ESP_RST_POWERON:  return "poweron";
	case ESP_RST_EXT:      return "reset";
	case ESP_RST_SW:       return "software";
	case ESP_RST_PANIC:    return "panic";
	case ESP_RST_INT_WDT:
	case ESP_RST_TASK_WDT:
	case ESP_RST_WDT:      return "watchdog";
	case ESP_RST_BROWNOUT: return "brownout";
	case ESP_RST_DEEPSLEEP:
#if CONFIG_IDF_TARGET_ESP8266
		return "timer";
#else
		switch (esp_sleep_get_wakeup_cause()) {
		case ESP_SLEEP_WAKEUP_TIMER: return "timer";
		case ESP_SLEEP_WAKEUP_EXT0:
		case ESP_SLEEP_WAKEUP_EXT1:
		case ESP_SLEEP_WAKEUP_GPIO:  return "pin";
		default:                     return "deepsleep";
		}
#endif
	default:               return "unknown";
	}
}

ux_err_t ux_deep_sleep(long secs, int pin, int level)
{
#if CONFIG_IDF_TARGET_ESP8266
	(void)level;
	/* only the timer, with GPIO16 wired to RST */
	if (pin >= 0 || !secs)
		return UX_ENOTSUP;
	esp_deep_sleep((uint64_t)secs * 1000000);
	return UX_OK;
#else
	if (!secs && pin < 0)
		return UX_EINVAL;
	esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
	if (secs)
		esp_sleep_enable_timer_wakeup((uint64_t)secs * 1000000);
	if (pin >= 0) {
#if SOC_PM_SUPPORT_EXT0_WAKEUP
		/* RTC pins only */
		if (esp_sleep_enable_ext0_wakeup(pin, level != 0) != ESP_OK)
			return UX_EINVAL;
#elif SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
		if (esp_deep_sleep_enable_gpio_wakeup(1ULL << pin, level ? ESP_GPIO_WAKEUP_GPIO_HIGH :
		                                      ESP_GPIO_WAKEUP_GPIO_LOW) != ESP_OK)
			return UX_EINVAL;
#else
		return UX_EINVAL;
#endif
	}
	esp_deep_sleep_start();
	return UX_OK;
#endif
}

/* peripheral registers */
#if CONFIG_IDF_TARGET_ESP8266
#define PERIPH_LOW  0x60000000
#define PERIPH_HIGH 0x60002000
#elif CONFIG_IDF_TARGET_ESP32
#define PERIPH_LOW  0x3ff00000
#define PERIPH_HIGH 0x3ff80000
#elif CONFIG_IDF_TARGET_ESP32S2
#define PERIPH_LOW  0x3f400000
#define PERIPH_HIGH 0x3f500000
#elif defined(SOC_PERIPHERAL_LOW)
#define PERIPH_LOW  SOC_PERIPHERAL_LOW
#define PERIPH_HIGH SOC_PERIPHERAL_HIGH
#else	/* ESP32-S3 */
#define PERIPH_LOW  0x60000000
#define PERIPH_HIGH 0x600d1000
#endif

int ux_mem_ok(unsigned long a, int len, int width, int write)
{
	unsigned long e = a + len - 1;

	if (len <= 0 || e < a)
		return 0;
#if CONFIG_IDF_TARGET_ESP8266
	if (IS_DRAM(a) && IS_DRAM(e))
		return 1;
#else
	if (esp_ptr_byte_accessible((void *)a) && esp_ptr_byte_accessible((void *)e))
		return 1;
	if (!write && esp_ptr_in_drom((void *)a) && esp_ptr_in_drom((void *)e))
		return 1;
#endif
	/* other accesses to the registers would crash the chip */
	return width == 4 && !(a & 3) && a >= PERIPH_LOW && e < PERIPH_HIGH;
}

ux_err_t ux_kv_get(const char *ns, const char *key, char *buf, int size)
{
	size_t len = size;
	nvs_handle_t h;
	esp_err_t e;

	if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK)
		return UX_ENOENT;
	e = nvs_get_str(h, key, buf, &len);
	nvs_close(h);
	if (e == ESP_ERR_NVS_INVALID_LENGTH)
		return UX_E2BIG;
	return e == ESP_OK ? UX_OK : UX_ENOENT;
}

ux_err_t ux_kv_del(const char *ns, const char *key)
{
	nvs_handle_t h;
	esp_err_t e;

	if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK)
		return UX_ENOENT;
	e = key ? nvs_erase_key(h, key) : nvs_erase_all(h);
	if (e == ESP_OK)
		e = nvs_commit(h);
	nvs_close(h);
	return e == ESP_OK ? UX_OK : e == ESP_ERR_NVS_NOT_FOUND ? UX_ENOENT : UX_EIO;
}

/* the entry (a string) is the first of its namespace: what a search in
 * that namespace alone finds first, as both walk the pages in order
 */
static int kv_first_ns(const nvs_entry_info_t *info)
{
	nvs_entry_info_t f;
	nvs_iterator_t it;
	int r = 0;

#if UX_ESP_IDF
	if (nvs_entry_find(NVS_DEFAULT_PART_NAME, info->namespace_name, NVS_TYPE_STR, &it) !=
	    ESP_OK)
		return 0;
#else
	it = nvs_entry_find(NVS_DEFAULT_PART_NAME, info->namespace_name, NVS_TYPE_STR);
	if (!it)
		return 0;
#endif
	nvs_entry_info(it, &f);
	r = !strcmp(f.key, info->key);
	nvs_release_iterator(it);
	return r;
}

/* the key, or with ns NULL the namespace (once, at its first string) */
static int kv_entry(const char *ns, nvs_entry_info_t *info,
		    int (*cb)(void *arg, const char *key), void *arg, int *n)
{
	if (!ns && !kv_first_ns(info))
		return 0;
	(*n)++;
	return cb(arg, ns ? info->key : info->namespace_name);
}

int ux_kv_list(const char *ns, int (*cb)(void *arg, const char *key), void *arg)
{
	nvs_entry_info_t info;
	nvs_iterator_t it;
	int n = 0;

	/* ESP-IDF 5 gives errors and takes the iterator by reference, the
	 * ESP8266 SDK returns it, NULL at the end
	 */
#if UX_ESP_IDF
	esp_err_t e = nvs_entry_find(NVS_DEFAULT_PART_NAME, ns, NVS_TYPE_STR, &it);

	for (; e == ESP_OK; e = nvs_entry_next(&it)) {
		nvs_entry_info(it, &info);
		if (kv_entry(ns, &info, cb, arg, &n))
			break;
	}
#else
	for (it = nvs_entry_find(NVS_DEFAULT_PART_NAME, ns, NVS_TYPE_STR); it;
	     it = nvs_entry_next(it)) {
		nvs_entry_info(it, &info);
		if (kv_entry(ns, &info, cb, arg, &n))
			break;
	}
#endif
	nvs_release_iterator(it);
	return n;
}

ux_err_t ux_kv_set(const char *ns, const char *key, const char *val)
{
	nvs_handle_t h;
	int ok;

	if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK)
		return UX_EIO;
	ok = nvs_set_str(h, key, val) == ESP_OK && nvs_commit(h) == ESP_OK;
	nvs_close(h);
	return ok ? UX_OK : UX_EIO;
}
