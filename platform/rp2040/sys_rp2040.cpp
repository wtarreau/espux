/* SPDX-License-Identifier: MIT */
/*
 * espux - the system on the RP2040 (arduino-pico, with FreeRTOS), see
 * espux_sys.h. The strings kept across restarts are in fs_rp2040.cpp,
 * with the files.
 */
#include <Arduino.h>
#include <hardware/watchdog.h>
#include <hardware/structs/vreg_and_chip_reset.h>
#include "espux_sys.h"

unsigned long ux_ms(void)
{
	return millis();
}

void ux_sleep_ms(unsigned long ms)
{
	/* FreeRTOS's delay once the scheduler runs */
	delay(ms ? ms : 1);
}

void ux_delay_us(unsigned us)
{
	delayMicroseconds(us);
}

void ux_restart(void)
{
	rp2040.reboot();
}

int ux_heap_info(struct ux_heap *h, int max)
{
	if (max < 1)
		return 0;
	/* the C library's heap, which FreeRTOS's tasks take theirs from */
	h->name = "heap";
	h->total = rp2040.getTotalHeap();
	h->free = rp2040.getFreeHeap();
	h->lowest = 0;
	h->largest = 0;
	return 1;
}

uint32_t ux_random(void)
{
	return rp2040.hwrand32();
}

const char *ux_reset_reason(void)
{
	uint32_t r = vreg_and_chip_reset_hw->chip_reset;

	if (watchdog_enable_caused_reboot())
		return "watchdog";
	if (watchdog_caused_reboot())
		return "software";
	if (r & VREG_AND_CHIP_RESET_CHIP_RESET_HAD_RUN_BITS)
		return "reset";
	if (r & VREG_AND_CHIP_RESET_CHIP_RESET_HAD_POR_BITS)
		return "poweron";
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
	/* the SRAM, then the flash where it is mapped (XIP) */
	if (a >= 0x20000000UL && e < 0x20042000UL)
		return 1;
	if (!write && a >= 0x10000000UL && e < 0x10000000UL + PICO_FLASH_SIZE_BYTES)
		return 1;
	/* the peripherals (APB, AHB, SIO) with aligned 32-bit accesses */
	if (width != 4 || (a & 3))
		return 0;
	return (a >= 0x40000000UL && e < 0x40070000UL) ||
	       (a >= 0x50000000UL && e < 0x50400000UL) ||
	       (a >= 0xd0000000UL && e < 0xd0000200UL);
}
