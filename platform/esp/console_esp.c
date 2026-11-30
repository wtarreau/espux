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
#if !UX_ESP8266
#include "sdkconfig.h"
#endif
/* USB: the ROM's CDC-ACM on the chips with USB OTG (ESP32-S2, S3) when
 * ESP-IDF's console is set to "USB CDC", else the USB Serial/JTAG port
 */
#if CONFIG_ESP_CONSOLE_USB_CDC
#define CON_CDC 1
#include "freertos/semphr.h"
#include "esp_private/usb_console.h"
#elif SOC_USB_SERIAL_JTAG_SUPPORTED
#define CON_JTAG 1
#include "driver/usb_serial_jtag.h"
#endif

#define CON_UART UART_NUM_0

static int on_usb;

#if CON_CDC
/* ESP-IDF set the ROM's CDC-ACM up at boot, for its own logs too. Its
 * writes never wait: what does not fit stays in its buffer until the
 * next write or flush, which every read does, so that a prompt without
 * a newline goes out while the console waits for a key. The reads are
 * woken by the RX interrupt, and look every 10 ms anyway.
 */
static SemaphoreHandle_t cdc_rx;

static void cdc_rx_cb(void *arg)
{
	BaseType_t woken = pdFALSE;

	(void)arg;
	xSemaphoreGiveFromISR(cdc_rx, &woken);
	portYIELD_FROM_ISR(woken);
}

static ux_err_t cdc_open(void)
{
	if (esp_usb_console_available_for_read() < 0)
		return UX_EBUSY;
	if (!cdc_rx) {
		cdc_rx = xSemaphoreCreateBinary();
		if (!cdc_rx)
			return UX_ENOMEM;
		esp_usb_console_set_cb(cdc_rx_cb, NULL, NULL);
	}
	return UX_OK;
}

static int cdc_getc(int ms)
{
	TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms), left;
	char ch;

	for (;;) {
		esp_usb_console_flush();
		if (esp_usb_console_read_buf(&ch, 1) == 1)
			return (uint8_t)ch;
		left = end - xTaskGetTickCount();
		if (ms >= 0 && (int32_t)left <= 0)
			return UX_ETIMEOUT;
		if (ms < 0 || left > pdMS_TO_TICKS(10))
			left = pdMS_TO_TICKS(10);
		xSemaphoreTake(cdc_rx, left ? left : 1);
	}
}

/* about 100 ms without progress (no host reading) drops the rest */
static int cdc_write(const char *buf, int len)
{
	int done = 0, n, stuck = 0;

	while (done < len) {
		n = esp_usb_console_write_buf(buf + done, len - done);
		if (n < 0)
			break;
		if (n > 0) {
			done += n;
			stuck = 0;
			continue;
		}
		esp_usb_console_flush();
		if (++stuck > 10)
			break;
		vTaskDelay(pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1);
	}
	esp_usb_console_flush();
	return len;
}
#endif

ux_err_t ux_console_open(enum ux_console con, long baud, int rx_buf)
{
	if (con == UX_CON_USB) {
#if CON_CDC
		ux_err_t e = cdc_open();

		on_usb = e == UX_OK;
		return e;
#elif CON_JTAG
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

#if CON_CDC
	if (on_usb)
		return cdc_getc(ms);
#elif CON_JTAG
	if (on_usb)
		n = usb_serial_jtag_read_bytes(&ch, 1, to);
	else
#endif
		n = uart_read_bytes(CON_UART, &ch, 1, to);
	return n == 1 ? ch : UX_ETIMEOUT;
}

int ux_console_write(const void *buf, int len)
{
#if CON_CDC
	if (on_usb)
		return cdc_write(buf, len);
#elif CON_JTAG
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
