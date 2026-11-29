/* SPDX-License-Identifier: MIT */
/*
 * espux - storage, see espux_storage.h.
 */
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include "espux_storage.h"
#include "esp_log.h"
#include "esp_err.h"

#if UX_ESP8266
#include "esp_spiffs.h"
#else
#include "esp_littlefs.h"
#include "esp_partition.h"
#endif

/* ---- flash ---- */

ux_err_t ux_flash_mount(const char *path, const char *label, int max_files)
{
#if UX_ESP8266
	esp_vfs_spiffs_conf_t conf = {
		.base_path = path,
		.partition_label = label,
		.max_files = max_files,
		.format_if_mount_failed = true,
	};
	esp_err_t e = esp_vfs_spiffs_register(&conf);

	if (e != ESP_OK)
		return e == ESP_ERR_NOT_FOUND ? UX_ENOENT : UX_EIO;
	return UX_OK;
#else
	esp_vfs_littlefs_conf_t conf = {
		.base_path = path,
		.partition_label = label,
		.format_if_mount_failed = true,
	};

	(void)max_files;
	if (!esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label))
		return UX_ENOENT;
	/* a blank flash is reported as corrupted before being formatted */
	esp_log_level_set("esp_littlefs", ESP_LOG_NONE);
	return esp_vfs_littlefs_register(&conf) == ESP_OK ? UX_OK : UX_EIO;
#endif
}

ux_err_t ux_flash_info(const char *label, long *total, long *used)
{
	size_t t, u;

#if UX_ESP8266
	if (esp_spiffs_info(label, &t, &u) != ESP_OK)
#else
	if (esp_littlefs_info(label, &t, &u) != ESP_OK)
#endif
		return UX_EIO;
	*total = t >> 10;
	*used = u >> 10;
	return UX_OK;
}

int ux_flash_flat(void)
{
#if UX_ESP8266
	return 1;
#else
	return 0;
#endif
}

/* ---- SD card ---- */

#if UX_HAVE_SD
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "soc/soc_caps.h"
#if SOC_SDMMC_HOST_SUPPORTED
#include "driver/sdmmc_host.h"
#endif
#include "espux_hw.h"
#include "espux_spi.h"

#define BIT_IF(n) ((n) >= 0 && (n) < 64 ? 1ULL << (n) : 0)

/* the ESP32's SD/MMC host has fixed pins, which the board's display must
 * not use
 */
#if CONFIG_UX_SD_SDMMC && CONFIG_UX_LCD_ILI9341 && CONFIG_IDF_TARGET_ESP32
#define SDMMC_PIN(p) ((p) == 14 || (p) == 15 || (p) == 2 || (CONFIG_UX_SDMMC_WIDTH == 4 && \
                      ((p) == 4 || (p) == 12 || (p) == 13)))
#if SDMMC_PIN(CONFIG_UX_LCD_BL) || SDMMC_PIN(CONFIG_UX_LCD_DC) || SDMMC_PIN(CONFIG_UX_LCD_CS)
#error "the SD/MMC host (GPIO 14, 15, 2...) takes a pin of the display: put the SD card on SPI"
#endif
#endif

static struct ux_sd_cfg sc;
static char *sd_path;
static int sd_files;
static SemaphoreHandle_t sd_lock;
static sdmmc_card_t *card;
static uint8_t *sec0, *sbuf;           /* sector 0 at mount time, read buffer */
static int64_t checked;                /* last time the card answered, us */

ux_err_t ux_sd_init(const char *path, int max_files, const struct ux_sd_cfg *cfg)
{
	uint64_t pins = 0;

	if (sd_lock)
		return UX_EBUSY;
	if (cfg)
		sc = *cfg;
	else {
		memset(&sc, 0, sizeof(sc));
#if CONFIG_UX_SD_SPI
		sc.bus = UX_SD_ON_SPI;
		sc.cs = CONFIG_UX_SD_CS;
		sc.other_cs = CONFIG_UX_SD_OTHER_CS;
#elif CONFIG_UX_SD_SDMMC
		sc.bus = UX_SD_ON_SDMMC;
		sc.width = CONFIG_UX_SDMMC_WIDTH;
#if CONFIG_IDF_TARGET_ESP32
		sc.clk = 14, sc.cmd = 15, sc.d0 = 2, sc.d1 = 4, sc.d2 = 12, sc.d3 = 13;
#else
		sc.clk = CONFIG_UX_SDMMC_CLK, sc.cmd = CONFIG_UX_SDMMC_CMD;
		sc.d0 = CONFIG_UX_SDMMC_D0, sc.d1 = CONFIG_UX_SDMMC_D1;
		sc.d2 = CONFIG_UX_SDMMC_D2, sc.d3 = CONFIG_UX_SDMMC_D3;
#endif
#else
		return UX_ENOTSUP;
#endif
	}
	if (sc.bus == UX_SD_ON_SPI) {
		if (!ux_pin_out_ok(sc.cs))
			return UX_EINVAL;
		if (ux_spi_info(NULL) < 0 && ux_spi_bus(NULL) < 0)
			return UX_EBUSY;
		pins = BIT_IF(sc.cs);
		/* unless its driver already holds it (the display's) */
		if (sc.other_cs >= 0 && ux_pin_out_ok(sc.other_cs)) {
			gpio_reset_pin(sc.other_cs);
			gpio_set_direction(sc.other_cs, GPIO_MODE_OUTPUT);
			gpio_set_level(sc.other_cs, 1);
			pins |= BIT_IF(sc.other_cs);
		}
	} else {
#if SOC_SDMMC_HOST_SUPPORTED
		if (sc.width != 1 && sc.width != 4)
			return UX_EINVAL;
#if !SOC_SDMMC_USE_GPIO_MATRIX
		/* the ESP32's host has fixed pins */
		sc.clk = 14, sc.cmd = 15, sc.d0 = 2, sc.d1 = 4, sc.d2 = 12, sc.d3 = 13;
#endif
		pins = BIT_IF(sc.clk) | BIT_IF(sc.cmd) | BIT_IF(sc.d0);
		if (sc.width == 4)
			pins |= BIT_IF(sc.d1) | BIT_IF(sc.d2) | BIT_IF(sc.d3);
#else
		return UX_ENOTSUP;
#endif
	}
	sd_path = strdup(path);
	/* DMA capable, for the SD/MMC and SPI hosts */
	sec0 = heap_caps_malloc(512, MALLOC_CAP_DMA);
	sbuf = heap_caps_malloc(512, MALLOC_CAP_DMA);
	sd_lock = xSemaphoreCreateMutex();
	if (!sd_path || !sec0 || !sbuf || !sd_lock) {
		free(sd_path);
		free(sec0);
		free(sbuf);
		if (sd_lock)
			vSemaphoreDelete(sd_lock);
		sd_path = NULL;
		sd_lock = NULL;
		return UX_ENOMEM;
	}
	sd_files = max_files;
	ux_pin_reserve(pins);
	return UX_OK;
}

/* mounts the card in the slot, with sd_lock held */
static ux_err_t sd_mount(void)
{
	esp_vfs_fat_sdmmc_mount_config_t mc = {
		.format_if_mount_failed = false,
		.max_files = sd_files,
		.allocation_unit_size = 16 * 1024,
	};
	esp_err_t e = ESP_FAIL;

	/* without a card, the drivers' errors would fill the console */
	esp_log_level_set("*", ESP_LOG_NONE);
	if (sc.bus == UX_SD_ON_SPI) {
		sdmmc_host_t host = SDSPI_HOST_DEFAULT();
		sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();

		host.slot = ux_spi_info(NULL);
		slot.gpio_cs = sc.cs;
		slot.host_id = host.slot;
		e = esp_vfs_fat_sdspi_mount(sd_path, &host, &slot, &mc, &card);
	}
#if SOC_SDMMC_HOST_SUPPORTED
	else {
		sdmmc_host_t host = SDMMC_HOST_DEFAULT();
		sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();

		slot.width = sc.width;
		slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
#if SOC_SDMMC_USE_GPIO_MATRIX
		slot.clk = sc.clk;
		slot.cmd = sc.cmd;
		slot.d0 = sc.d0;
		slot.d1 = sc.d1;
		slot.d2 = sc.d2;
		slot.d3 = sc.d3;
#endif
		e = esp_vfs_fat_sdmmc_mount(sd_path, &host, &slot, &mc, &card);
	}
#endif
	if (e == ESP_OK && sdmmc_read_sectors(card, sec0, 0, 1) != ESP_OK) {
		esp_vfs_fat_sdcard_unmount(sd_path, card);
		e = ESP_FAIL;
	}
	esp_log_level_set("*", ESP_LOG_ERROR);
	if (e != ESP_OK) {
		card = NULL;
		return UX_ENOENT;
	}
	checked = esp_timer_get_time();
	return UX_OK;
}

/* 1 if the mounted card is still there and the same, with sd_lock held */
static int sd_same(void)
{
	int64_t now = esp_timer_get_time();
	esp_err_t e;

	if (now - checked < 250000)
		return 1;
	esp_log_level_set("*", ESP_LOG_NONE);
	e = sdmmc_read_sectors(card, sbuf, 0, 1);
	esp_log_level_set("*", ESP_LOG_ERROR);
	if (e != ESP_OK || memcmp(sbuf, sec0, 512))
		return 0;
	checked = now;
	return 1;
}

ux_err_t ux_sd_check(void)
{
	ux_err_t r;

	if (!sd_lock)
		return UX_ENOTSUP;
	xSemaphoreTake(sd_lock, portMAX_DELAY);
	if (card && !sd_same()) {
		/* removed or swapped: the old card's FAT state must go */
		esp_vfs_fat_sdcard_unmount(sd_path, card);
		card = NULL;
	}
	r = card ? UX_OK : sd_mount();
	xSemaphoreGive(sd_lock);
	return r;
}

void ux_sd_error(int err)
{
	if (!sd_lock || (err != EIO && err != ENODEV))
		return;
	xSemaphoreTake(sd_lock, portMAX_DELAY);
	if (card) {
		esp_vfs_fat_sdcard_unmount(sd_path, card);
		card = NULL;
	}
	xSemaphoreGive(sd_lock);
}

ux_err_t ux_sd_unmount(void)
{
	ux_err_t r = UX_ENOENT;

	if (!sd_lock)
		return UX_ENOTSUP;
	xSemaphoreTake(sd_lock, portMAX_DELAY);
	if (card) {
		esp_vfs_fat_sdcard_unmount(sd_path, card);
		card = NULL;
		r = UX_OK;
	}
	xSemaphoreGive(sd_lock);
	return r;
}

ux_err_t ux_sd_info(struct ux_sd_info *i)
{
	ux_err_t r = ux_sd_check();

	if (r != UX_OK)
		return r;
	xSemaphoreTake(sd_lock, portMAX_DELAY);
	if (!card)
		r = UX_ENOENT;
	else {
		memset(i->name, 0, sizeof(i->name));
		strncpy(i->name, card->cid.name, sizeof(i->name) - 1);
		i->type = card->is_mmc ? "MMC" : (card->ocr & (1 << 30)) ? "SDHC/SDXC" : "SDSC";
		i->mb = (uint64_t)card->csd.capacity * card->csd.sector_size >> 20;
	}
	xSemaphoreGive(sd_lock);
	return r;
}

ux_err_t ux_sd_df(long *total, long *used)
{
	uint64_t tb, fb;

	if (!sd_path || esp_vfs_fat_info(sd_path, &tb, &fb) != ESP_OK)
		return UX_EIO;
	*total = tb >> 10;
	*used = (tb - fb) >> 10;
	return UX_OK;
}
#endif
