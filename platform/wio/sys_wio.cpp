/* SPDX-License-Identifier: MIT */
/*
 * espux - the system on the Wio Terminal (ATSAMD51P19, Seeed's Arduino
 * core), see espux_sys.h. The strings kept across restarts are in
 * fs_wio.cpp, with the files.
 *
 * UX_WIO_RTOS tells that the application runs on FreeRTOS (which
 * rpcWiFi brings): its heap is then a pool of its own. Without it,
 * FreeRTOS is not even linked (its heap would take 48 kB).
 */
#include <Arduino.h>
#include <malloc.h>
#include <unistd.h>
#if UX_WIO_RTOS
#include <FreeRTOS.h>
#include <task.h>
#endif
#include "espux_sys.h"

unsigned long ux_ms(void)
{
	return millis();
}

void ux_sleep_ms(unsigned long ms)
{
	/* the core's delay() is FreeRTOS's once the scheduler runs */
	delay(ms ? ms : 1);
}

void ux_delay_us(unsigned us)
{
	delayMicroseconds(us);
}

void ux_restart(void)
{
	NVIC_SystemReset();
}

int ux_heap_info(struct ux_heap *h, int max)
{
	struct mallinfo mi = mallinfo();
	char top;
	int n = 0;

	if (max < 1)
		return 0;
	/* the C library's heap: what it holds free, and what it can still
	 * take below the stack of the main program (FreeRTOS's tasks have
	 * theirs in FreeRTOS's heap)
	 */
	h[n].name = "heap";
	h[n].free = mi.fordblks + (unsigned long)(&top - (char *)sbrk(0));
	h[n].total = mi.arena + (unsigned long)(&top - (char *)sbrk(0));
	h[n].lowest = 0;
	h[n].largest = (unsigned long)(&top - (char *)sbrk(0));
	n++;
#if UX_WIO_RTOS
	if (n < max) {
		h[n].name = "rtos";
		h[n].total = configTOTAL_HEAP_SIZE;
		h[n].free = xPortGetFreeHeapSize();
		h[n].lowest = xPortGetMinimumEverFreeHeapSize();
		h[n].largest = 0;
		n++;
	}
#endif
	return n;
}

uint32_t ux_random(void)
{
	static int on;

	if (!on) {
		MCLK->APBCMASK.bit.TRNG_ = 1;
		TRNG->CTRLA.bit.ENABLE = 1;
		on = 1;
	}
	while (!TRNG->INTFLAG.bit.DATARDY)
		;
	return TRNG->DATA.reg;
}

const char *ux_reset_reason(void)
{
	uint8_t r = RSTC->RCAUSE.reg;

	if (r & RSTC_RCAUSE_POR)
		return "poweron";
	if (r & (RSTC_RCAUSE_BODCORE | RSTC_RCAUSE_BODVDD))
		return "brownout";
	if (r & RSTC_RCAUSE_WDT)
		return "watchdog";
	if (r & RSTC_RCAUSE_SYST)
		return "software";
	if (r & RSTC_RCAUSE_EXT)
		return "reset";
	if (r & RSTC_RCAUSE_BACKUP)
		return "deepsleep";
	return "unknown";
}

ux_err_t ux_deep_sleep(long secs, int pin, int level)
{
	(void)secs;
	(void)pin;
	(void)level;
	return UX_ENOTSUP;
}

int ux_mem_ok(unsigned long a, int len, int width, int write)
{
	unsigned long e = a + len - 1;

	if (len <= 0 || e < a)
		return 0;
	if (a >= HSRAM_ADDR && e < HSRAM_ADDR + HSRAM_SIZE)
		return 1;
	if (!write && e < FLASH_SIZE)
		return 1;
	/* the peripherals (APB A to D), with aligned 32-bit accesses */
	return width == 4 && !(a & 3) && a >= 0x40000000UL && e < 0x44000000UL;
}
