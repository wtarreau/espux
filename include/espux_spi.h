/* SPDX-License-Identifier: MIT */
/*
 * espux - the SPI bus (ESP-IDF only), shared by the display, the SD card
 * on SPI and the application's devices. There is one bus: SPI3 (VSPI) on
 * the ESP32, whose native pins (MOSI 23, MISO 19, SCK 18) avoid the GPIO
 * matrix and its speed limits, SPI2 on the other chips.
 */
#ifndef ESPUX_SPI_H
#define ESPUX_SPI_H

#include "espux.h"

#if UX_ESP_IDF
#define UX_HAVE_SPI 1

struct ux_spi_cfg {
	int mosi, miso, sck;     /* miso may be -1 */
};

/* sets the bus up on these pins (NULL: the board's, from menuconfig) at
 * the first call, which also resets the SPI controllers left in use by a
 * previous firmware (the ODROID-GO launcher), and reserves the pins.
 * Returns the host (spi_host_device_t) for spi_bus_add_device(), or
 * UX_EBUSY when it is already set up on other pins, UX_ENOTSUP when the
 * board has no bus, UX_EINVAL for a bad or reserved pin.
 */
int ux_spi_bus(const struct ux_spi_cfg *cfg);

/* the host if the bus is set up, else UX_EBUSY; *cfg, if not NULL, gets
 * its pins
 */
int ux_spi_info(struct ux_spi_cfg *cfg);

/* full duplex transfer of n bytes (1 to 4096) with the device whose
 * chip select is cs (-1: none, the application drives it), at hz in SPI
 * mode 0 to 3; rx may be NULL. The bus must be set up.
 */
ux_err_t ux_spi_xfer(int cs, long hz, int mode, const void *tx, void *rx, int n);
#endif

#endif
