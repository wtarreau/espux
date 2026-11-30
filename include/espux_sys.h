/* SPDX-License-Identifier: MIT */
/*
 * espux - the system: time, memory, restart, randomness, why the chip
 * started, deep sleep, memory addresses safe to read, and a few strings
 * kept across restarts. ESP-IDF, ESP8266_RTOS_SDK and the Wio Terminal.
 *
 * espux_rtos.h gives FreeRTOS's API (tasks, semaphores) on the three.
 */
#ifndef ESPUX_SYS_H
#define ESPUX_SYS_H

#include <stdint.h>
#include "espux.h"

#if UX_BOARD

#ifdef __cplusplus
extern "C" {
#endif

/* monotonic milliseconds since the start */
unsigned long ux_ms(void);

/* waits ms (at least one tick), letting other tasks run */
void ux_sleep_ms(unsigned long ms);

/* waits at least us microseconds, without yielding (a few hundred at
 * most): for the timings of devices, not exact
 */
void ux_delay_us(unsigned us);

void ux_restart(void);

/* a memory pool where malloc() takes memory (the internal RAM, PSRAM,
 * on the Wio the C library's heap and FreeRTOS's): sizes in bytes, 0
 * when the platform does not tell
 */
struct ux_heap {
	const char *name;
	unsigned long total, free;
	unsigned long lowest;           /* the least free since the start */
	unsigned long largest;          /* the largest block free */
};

/* fills up to max pools, returns their number */
int ux_heap_info(struct ux_heap *h, int max);

/* 32 random bits from the hardware's generator */
uint32_t ux_random(void);

/* why the chip started: "poweron", "reset" (the pin), "software",
 * "panic", "watchdog", "brownout", after a deep sleep "timer", "pin" or
 * "deepsleep" (another cause), else "unknown"
 */
const char *ux_reset_reason(void);

/* sleeps for secs seconds (0: no timer) or until pin reaches level (pin
 * < 0: none), then restarts; returns only on errors: UX_EINVAL (nothing
 * to wake up, a pin which cannot), UX_ENOTSUP (the ESP8266 has the timer
 * only, with GPIO16 wired to RST; the Wio has none)
 */
ux_err_t ux_deep_sleep(long secs, int pin, int level);

/* 1 if the len bytes at addr may be read (and written if write) with
 * accesses of width bytes (1, 2 or 4) without crashing the chip: RAM,
 * the flash where it is mapped (read only), peripheral registers with
 * aligned 32-bit accesses
 */
int ux_mem_ok(unsigned long addr, int len, int width, int write);

/* the wall clock starts at 1970 on a board: a time (seconds since 1970,
 * UTC) from 2024 on means that something set it (NTP, an RTC, a user)
 */
#define UX_CLOCK_SET 1704067200LL       /* 2024-01-01 00:00 UTC */

static inline int ux_clock_valid(long long t)
{
	return t >= UX_CLOCK_SET;
}

#ifdef __cplusplus
}
#endif

#endif /* UX_BOARD */

/* also on Unix (platform/unix/kv_unix.c) */
#ifdef __cplusplus
extern "C" {
#endif

/* strings kept across restarts, by namespace and key (15 characters at
 * most each): NVS on ESP (ux_nvs_init() first), a file in the flash's
 * file system on the Wio (ux_flash_mount() first), the file $ESPUX_KV
 * or ./.espux_kv on Unix. UX_ENOENT if not set,
 * UX_E2BIG if the buffer is too small, UX_EIO when it cannot be saved.
 */
ux_err_t ux_kv_get(const char *ns, const char *key, char *buf, int size);
ux_err_t ux_kv_set(const char *ns, const char *key, const char *val);

/* key removed, or the whole namespace if key is NULL: UX_ENOENT if
 * there was nothing, UX_EIO
 */
ux_err_t ux_kv_del(const char *ns, const char *key);

/* cb() called with each key of ns (in no given order) until it returns
 * non-zero: the number of keys seen, or UX_EIO. With ns NULL, cb() gets
 * each namespace holding strings instead, once.
 */
int ux_kv_list(const char *ns, int (*cb)(void *arg, const char *key), void *arg);

#ifdef __cplusplus
}
#endif

#endif
