/* SPDX-License-Identifier: MIT */
/*
 * espux - the serial console, see espux_console.h.
 */
#include <stdint.h>
#include "espux_console.h"
#include "freertos/FreeRTOS.h"
#include "driver/uart.h"
#if !UX_ESP8266
#include "soc/soc_caps.h"
#endif
#if SOC_USB_SERIAL_JTAG_SUPPORTED
#include "driver/usb_serial_jtag.h"
#endif

#define CON_UART UART_NUM_0

static int on_usb;

ux_err_t ux_console_open(enum ux_console con, long baud, int rx_buf)
{
	if (con == UX_CON_USB) {
#if SOC_USB_SERIAL_JTAG_SUPPORTED
		usb_serial_jtag_driver_config_t uc = {
			.rx_buffer_size = rx_buf > 1024 ? rx_buf : 1024,
			.tx_buffer_size = 1024,
		};

		if (!usb_serial_jtag_is_driver_installed() &&
		    usb_serial_jtag_driver_install(&uc) != ESP_OK)
			return UX_EBUSY;
		on_usb = 1;
		return UX_OK;
#else
		return UX_ENOTSUP;
#endif
	}
	uart_config_t cfg = {
		.baud_rate = baud,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_DISABLE,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
#if !UX_ESP8266
		.source_clk = UART_SCLK_DEFAULT,
#endif
	};

	on_usb = 0;
	if (uart_is_driver_installed(CON_UART))
		return UX_OK;
	if (uart_driver_install(CON_UART, rx_buf > 256 ? rx_buf : 256, 1024, 0, NULL, 0) != ESP_OK)
		return UX_EBUSY;
	uart_param_config(CON_UART, &cfg);
	return UX_OK;
}

int ux_console_getc(int ms)
{
	TickType_t to = ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS(ms);
	uint8_t ch;
	int n;

#if SOC_USB_SERIAL_JTAG_SUPPORTED
	if (on_usb)
		n = usb_serial_jtag_read_bytes(&ch, 1, to);
	else
#endif
		n = uart_read_bytes(CON_UART, &ch, 1, to);
	return n == 1 ? ch : UX_ETIMEOUT;
}

int ux_console_write(const void *buf, int len)
{
#if SOC_USB_SERIAL_JTAG_SUPPORTED
	if (on_usb)
		return usb_serial_jtag_write_bytes(buf, len, pdMS_TO_TICKS(100));
#endif
	return uart_write_bytes(CON_UART, buf, len);
}

long ux_console_speed(void)
{
	uint32_t baud;

	if (on_usb)
		return UX_ENOTSUP;
	if (uart_get_baudrate(CON_UART, &baud) != ESP_OK)
		return UX_EIO;
	return (baud + 5) / 10 * 10;
}

ux_err_t ux_console_set_speed(long baud)
{
	if (on_usb)
		return UX_ENOTSUP;
	if (baud < 300 || baud > 5000000)
		return UX_EINVAL;
	uart_wait_tx_done(CON_UART, portMAX_DELAY);
	return uart_set_baudrate(CON_UART, baud) == ESP_OK ? UX_OK : UX_EIO;
}
