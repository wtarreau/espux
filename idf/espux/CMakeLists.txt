# SPDX-License-Identifier: MIT
# espux as an ESP-IDF 5 (or ESP8266_RTOS_SDK 3.4) component, over the
# portable sources of ../../lib and the ESP ones of ../../platform/esp:
# add <espux>/idf to EXTRA_COMPONENT_DIRS and "espux" to REQUIRES. The parts a chip or the configuration lacks build
# to nothing; the requirements are listed in all cases, being resolved
# before the configuration is read.
set(L ../../lib)
set(S ../../platform/esp)
set(D ../../drivers)
set(srcs "${L}/cp437.c" "${L}/font8x8.c" "${L}/font8x16.c" "${L}/url.c" "${L}/json.c" "${L}/png.c"
         "${L}/gfx_fb.c" "${L}/http.c" "${L}/httpd.c" "${L}/vt.c" "${L}/seg7.c" "${L}/debounce.c" "${L}/icmp.c" "${L}/mqtt.c" "${D}/ssd1306.c" "${D}/rtc_ds.c" "${D}/hd44780.c"
         "${S}/hw_esp.c" "${S}/storage_esp.c" "${S}/console_esp.c" "${S}/net_esp.c"
         "${S}/sys_esp.c" "../../net/lwip/sock_lwip.c")

if(IDF_TARGET STREQUAL "esp8266")
	idf_component_register(SRCS ${srcs}
		INCLUDE_DIRS "../../include"
		REQUIRES esp8266 spiffs nvs_flash lwip tcpip_adapter)
	# the Wi-Fi libraries' INFO lines dropped (net_esp.c)
	target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ets_printf")
else()
	list(APPEND srcs "${S}/ramfs_esp.c" "${S}/spi_esp.c" "${S}/lcd_ili9341.c"
	                 "${S}/buttons_esp.c" "${S}/btkb_esp.c")
	idf_component_register(SRCS ${srcs}
		INCLUDE_DIRS "../../include"
		REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_pcnt esp_driver_rmt
		         esp_driver_spi esp_driver_sdmmc esp_driver_sdspi esp_driver_uart
		         esp_driver_usb_serial_jtag esp_adc esp_timer esp_rom vfs heap
		         fatfs sdmmc littlefs esp_partition bt esp_hid nvs_flash
		         esp_wifi esp_netif esp_event esp_eth lwip)
endif()
