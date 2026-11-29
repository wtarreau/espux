/* SPDX-License-Identifier: MIT */
/*
 * espux - storage: the file system of the internal flash, and the SD
 * card, both as VFS mounts which the application's POSIX file calls use.
 * On the Wio Terminal, the 4 MB QSPI flash and the microSD card, both
 * FAT, through espux_fs.h's calls (the same as POSIX's elsewhere): the
 * labels, max_files and the card's settings are ignored there, the card
 * is mounted by ux_sd_check() or the first file call below its path.
 */
#ifndef ESPUX_STORAGE_H
#define ESPUX_STORAGE_H

#include "espux.h"

#if defined(ESP_PLATFORM) || defined(UX_WIO)
#ifdef __cplusplus
extern "C" {
#endif
/* mounts the file system of the flash partition label (e.g. "storage")
 * at path (e.g. "/f"), formatted if it cannot be mounted (a blank flash):
 * LittleFS on ESP-IDF, with directories, SPIFFS on the ESP8266, with flat
 * names only (see ux_flash_flat()). max_files is the number of files
 * open at once (SPIFFS only). UX_ENOENT without such a partition (the
 * firmware flashed without its partition table), UX_EIO if it cannot be
 * mounted.
 */
ux_err_t ux_flash_mount(const char *path, const char *label, int max_files);

/* its size and use in kB */
ux_err_t ux_flash_info(const char *label, long *total_kb, long *used_kb);

/* 1 when the flash's file system has no directories (SPIFFS) */
int ux_flash_flat(void);
#ifdef __cplusplus
}
#endif
#endif

#if UX_ESP_IDF || UX_WIO
#define UX_HAVE_SD 1
#ifdef __cplusplus
extern "C" {
#endif

/* An SD card (FAT, long names) which may be removed, inserted or swapped
 * between two uses: ux_sd_check() mounts what is in the slot, and before
 * each use reads the card's first sector again, which a card inserted
 * since cannot return (on SPI it is not even in SPI mode, and its silence
 * reads as a valid status) or returns different (another card has
 * another partition table or boot sector, which writing files does not
 * change). All calls are locked: several tasks may use the card.
 */
enum ux_sd_bus { UX_SD_ON_SPI, UX_SD_ON_SDMMC };

struct ux_sd_cfg {
	enum ux_sd_bus bus;
	int cs;                  /* SPI: chip select */
	int other_cs;            /* SPI: another device's to keep high, or -1 */
	int width;               /* SD/MMC: 1 or 4 data lines */
	int clk, cmd, d0, d1, d2, d3;  /* SD/MMC pins where the host has no
	                                * fixed ones (not the ESP32) */
};

/* the card's settings (NULL: the board's, from menuconfig), mounted at
 * path (e.g. "/sd") with max_files files open at once; its pins are
 * reserved, and on SPI the bus is set up with the board's pins if not
 * yet. Nothing is mounted before ux_sd_check(). UX_ENOTSUP when the
 * board has no card slot.
 */
ux_err_t ux_sd_init(const char *path, int max_files, const struct ux_sd_cfg *cfg);

/* UX_OK if a card is mounted and still the same, after mounting the one
 * in the slot if needed; UX_ENOENT if there is none (or not FAT). The
 * card is read at most every 250 ms while it answers.
 */
ux_err_t ux_sd_check(void);

/* after a file call failed with errno err: EIO or ENODEV tell that the
 * card was probably removed, it is mounted again at the next check
 */
void ux_sd_error(int err);

/* unmounts the card (its files must be closed), before a removal; it is
 * mounted again by the next check. UX_ENOENT if none was mounted.
 */
ux_err_t ux_sd_unmount(void);

struct ux_sd_info {
	char name[8];            /* from the card's CID */
	const char *type;        /* "SDSC", "SDHC/SDXC" or "MMC" */
	unsigned long mb;        /* capacity */
};

/* the card's identity, after a check */
ux_err_t ux_sd_info(struct ux_sd_info *i);

/* the size and use in kB of the FAT file system mounted */
ux_err_t ux_sd_df(long *total_kb, long *used_kb);
#ifdef __cplusplus
}
#endif
#endif

#endif
