/* SPDX-License-Identifier: MIT */
/*
 * espux - the serial console on the Wio Terminal, see espux_console.h:
 * UX_CON_USB is the USB CDC port (Serial: its speed means nothing),
 * UX_CON_UART the header's UART (Serial1, pins 8 and 10 of the header).
 * Without a host on USB, the output is dropped.
 */
#include <Arduino.h>
#if UX_WIO_RTOS
#include <FreeRTOS.h>
#include <semphr.h>
#endif
#include "espux_console.h"

static Stream *con;
static int usb;
static long speed;

#if UX_WIO_RTOS
static SemaphoreHandle_t wr_mtx;        /* writers of several tasks */
#endif

ux_err_t ux_console_open(enum ux_console c, long baud, int rx_buf)
{
	(void)rx_buf;
#if UX_WIO_RTOS
	if (!wr_mtx)
		wr_mtx = xSemaphoreCreateMutex();
#endif
	if (c == UX_CON_USB) {
		Serial.begin(115200);
		con = &Serial;
		usb = 1;
	} else {
		Serial1.begin(baud);
		con = &Serial1;
		usb = 0;
		speed = baud;
	}
	return UX_OK;
}

int ux_console_getc(int ms)
{
	unsigned long t0 = millis();

	if (!con)
		return UX_ETIMEOUT;
	for (;;) {
		if (con->available() > 0)
			return con->read();
		if (ms >= 0 && (long)(millis() - t0) >= ms)
			return UX_ETIMEOUT;
		/* lets the other tasks run (FreeRTOS's delay once it runs) */
		delay(1);
	}
}

int ux_console_write(const void *buf, int len)
{
	if (!con || (usb && !Serial))
		return len;
#if UX_WIO_RTOS
	if (wr_mtx)
		xSemaphoreTake(wr_mtx, portMAX_DELAY);
#endif
	con->write((const uint8_t *)buf, len);
#if UX_WIO_RTOS
	if (wr_mtx)
		xSemaphoreGive(wr_mtx);
#endif
	return len;
}

long ux_console_speed(void)
{
	return usb || !con ? UX_ENOTSUP : speed;
}

ux_err_t ux_console_set_speed(long baud)
{
	if (usb || !con)
		return UX_ENOTSUP;
	if (baud < 300 || baud > 5000000)
		return UX_EINVAL;
	Serial1.flush();
	Serial1.begin(baud);
	speed = baud;
	return UX_OK;
}
