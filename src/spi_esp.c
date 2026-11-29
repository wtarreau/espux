/* SPDX-License-Identifier: MIT */
/*
 * espux - the SPI bus, see espux_spi.h.
 */
#include <string.h>
#include "espux_spi.h"

#if UX_HAVE_SPI
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "espux_hw.h"

#if CONFIG_IDF_TARGET_ESP32
#include "soc/dport_reg.h"
#define HOST SPI3_HOST
#else
#define HOST SPI2_HOST
#endif

#define BIT_IF(n) ((n) >= 0 && (n) < 64 ? 1ULL << (n) : 0)

static struct ux_spi_cfg bus;
static int state;                 /* 0: not set up, 1: ready */
static SemaphoreHandle_t lock;

/* What a previous firmware left in the SPI controllers and their DMA
 * survives a software restart: the ODROID-GO launcher, after flashing,
 * restarts with its HSPI still connected to DMA channel 1. The driver
 * connects our host to the first free channel, also 1, without
 * disconnecting HSPI, and no transfer works until a power cycle. All of
 * it is reset before the first use, as recent IDFs do when restarting.
 */
static void spi_reset(void)
{
#if CONFIG_IDF_TARGET_ESP32
	DPORT_SET_PERI_REG_MASK(DPORT_PERIP_RST_EN_REG,
	                        DPORT_SPI2_RST | DPORT_SPI3_RST | DPORT_SPI_DMA_RST);
	DPORT_CLEAR_PERI_REG_MASK(DPORT_PERIP_RST_EN_REG,
	                          DPORT_SPI2_RST | DPORT_SPI3_RST | DPORT_SPI_DMA_RST);
	DPORT_REG_WRITE(DPORT_SPI_DMA_CHAN_SEL_REG, 0);
#endif
}

int ux_spi_bus(const struct ux_spi_cfg *cfg)
{
	struct ux_spi_cfg c;
	spi_bus_config_t bc = {
		.quadwp_io_num = -1,
		.quadhd_io_num = -1,
		/* a few rows of the display per transfer */
		.max_transfer_sz = 16384,
	};

	if (cfg)
		c = *cfg;
	else {
#if CONFIG_UX_SD_SPI || CONFIG_UX_LCD_ILI9341
		c.mosi = CONFIG_UX_SPI_MOSI;
		c.miso = CONFIG_UX_SPI_MISO;
		c.sck = CONFIG_UX_SPI_SCK;
#else
		return state ? HOST : UX_ENOTSUP;
#endif
	}
	if (state)
		return memcmp(&c, &bus, sizeof(c)) ? UX_EBUSY : HOST;
	if (!ux_pin_out_ok(c.mosi) || !ux_pin_out_ok(c.sck) || (c.miso >= 0 && !ux_pin_ok(c.miso)))
		return UX_EINVAL;
	lock = xSemaphoreCreateMutex();
	if (!lock)
		return UX_ENOMEM;
	spi_reset();
	bc.mosi_io_num = c.mosi;
	bc.miso_io_num = c.miso;
	bc.sclk_io_num = c.sck;
	if (spi_bus_initialize(HOST, &bc, SPI_DMA_CH_AUTO) != ESP_OK)
		return UX_EBUSY;
	bus = c;
	state = 1;
	ux_pin_reserve(BIT_IF(c.mosi) | BIT_IF(c.miso) | BIT_IF(c.sck));
	return HOST;
}

int ux_spi_info(struct ux_spi_cfg *cfg)
{
	if (!state)
		return UX_EBUSY;
	if (cfg)
		*cfg = bus;
	return HOST;
}

ux_err_t ux_spi_xfer(int cs, long hz, int mode, const void *tx, void *rx, int n)
{
	spi_device_interface_config_t dc = {
		.spics_io_num = cs,
		.queue_size = 1,
	};
	spi_transaction_t t = { .length = n * 8, .tx_buffer = tx, .rx_buffer = rx };
	spi_device_handle_t dev;
	esp_err_t e;

	if (!state)
		return UX_EBUSY;
	if ((cs >= 0 && !ux_pin_out_ok(cs)) || cs < -1 || hz < 1000 || hz > 80000000 ||
	    mode < 0 || mode > 3 || n < 1 || n > 4096)
		return UX_EINVAL;
	dc.clock_speed_hz = hz;
	dc.mode = mode;
	if (rx)
		t.rxlength = n * 8;
	xSemaphoreTake(lock, portMAX_DELAY);
	e = spi_bus_add_device(HOST, &dc, &dev);
	if (e == ESP_OK) {
		e = spi_device_polling_transmit(dev, &t);
		spi_bus_remove_device(dev);
		e = e == ESP_OK ? UX_OK : UX_EIO;
	} else
		e = UX_EBUSY;
	xSemaphoreGive(lock);
	return e;
}
#endif
