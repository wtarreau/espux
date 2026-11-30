/* SPDX-License-Identifier: MIT */
/*
 * espux - the serial console: UART0, or USB: the USB Serial/JTAG port of
 * the chips which have one, or the ROM's CDC-ACM on those with USB OTG
 * (ESP32-S2, S3) when ESP-IDF's console is "USB CDC"; read and written byte streams without any
 * conversion (no CR added). On the Wio Terminal, UX_CON_USB is its USB
 * port, UX_CON_UART the UART of its header (platform/wio/console_wio.cpp).
 */
#ifndef ESPUX_CONSOLE_H
#define ESPUX_CONSOLE_H

#include "espux.h"

#if UX_BOARD
#ifdef __cplusplus
extern "C" {
#endif
enum ux_console { UX_CON_UART, UX_CON_USB };

/* the console on UART0 at baud (8N1), with rx_buf bytes of input buffer
 * for pasted text, or on USB (UX_ENOTSUP without it; with CDC-ACM the
 * input buffer is CONFIG_ESP_CONSOLE_USB_CDC_RX_BUF_SIZE). The driver an application already installed is kept with its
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
