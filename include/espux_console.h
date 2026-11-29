/* SPDX-License-Identifier: MIT */
/*
 * espux - the serial console: UART0, or the USB Serial/JTAG port of the
 * chips which have one, read and written byte streams without any
 * conversion (no CR added). On the Wio Terminal, UX_CON_USB is its USB
 * port, UX_CON_UART the UART of its header (platform/wio/console_wio.cpp).
 */
#ifndef ESPUX_CONSOLE_H
#define ESPUX_CONSOLE_H

#include "espux.h"

#if defined(ESP_PLATFORM) || defined(UX_WIO)
#ifdef __cplusplus
extern "C" {
#endif
enum ux_console { UX_CON_UART, UX_CON_USB };

/* the console on UART0 at baud (8N1), with rx_buf bytes of input buffer
 * for pasted text, or on the USB Serial/JTAG port (UX_ENOTSUP without
 * one). The driver an application already installed is kept with its
 * settings.
 */
ux_err_t ux_console_open(enum ux_console con, long baud, int rx_buf);

/* the next byte, waiting at most ms (forever if < 0); UX_ETIMEOUT */
int ux_console_getc(int ms);

/* writes len bytes; on USB, without a host reading, they are dropped
 * after a short wait. Returns the bytes written.
 */
int ux_console_write(const void *buf, int len);

/* the UART's speed (rounded to 10 bauds: the driver reports what it
 * obtained, e.g. 115201); UX_ENOTSUP on USB
 */
long ux_console_speed(void);

/* changes it (300 to 5000000) once what is pending is sent */
ux_err_t ux_console_set_speed(long baud);
#ifdef __cplusplus
}
#endif
#endif

#endif
