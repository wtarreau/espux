# SPDX-License-Identifier: MIT
# espux as an ESP-IDF 5 (or ESP8266_RTOS_SDK 3.4) component, over the
# sources of ../../src: add <espux>/idf to EXTRA_COMPONENT_DIRS and
# "espux" to REQUIRES. The parts a chip or the configuration lacks build
# to nothing; the requirements are listed in all cases, being resolved
# before the configuration is read.
set(S ../../src)
set(srcs "${S}/hw_esp.c" "${S}/storage_esp.c" "${S}/console_esp.c" "${S}/net_esp.c"
         "${S}/cp437.c" "${S}/font8x8.c" "${S}/font8x16.c")

if(IDF_TARGET STREQUAL "esp8266")
	idf_component_register(SRCS ${srcs}
		INCLUDE_DIRS "../../include"
		REQUIRES esp8266 spiffs nvs_flash lwip tcpip_adapter)
else()
	list(APPEND srcs "${S}/ramfs_esp.c" "${S}/spi_esp.c" "${S}/lcd_ili9341.c"
	                 "${S}/buttons_esp.c" "${S}/btkb_esp.c")
	idf_component_register(SRCS ${srcs}
		INCLUDE_DIRS "../../include"
		REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_pcnt
		         esp_driver_spi esp_driver_sdmmc esp_driver_sdspi esp_driver_uart
		         esp_driver_usb_serial_jtag esp_adc esp_timer esp_rom vfs heap
		         fatfs sdmmc littlefs esp_partition bt esp_hid nvs_flash
		         esp_wifi esp_netif esp_event esp_eth lwip)
endif()
