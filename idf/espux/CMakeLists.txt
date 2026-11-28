# SPDX-License-Identifier: MIT
# espux as an ESP-IDF 5 (or ESP8266_RTOS_SDK 3.4) component, over the
# sources of ../../src: add <espux>/idf to EXTRA_COMPONENT_DIRS and
# "espux" to REQUIRES.
set(srcs "../../src/hw_esp.c" "../../src/ramfs_esp.c")

if(IDF_TARGET STREQUAL "esp8266")
	idf_component_register(SRCS ${srcs}
		INCLUDE_DIRS "../../include"
		REQUIRES esp8266)
else()
	idf_component_register(SRCS ${srcs}
		INCLUDE_DIRS "../../include"
		REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_pcnt
		         esp_adc esp_timer esp_rom vfs heap)
endif()
