/* SPDX-License-Identifier: MIT */
/*
 * espux - files by path, with the same calls everywhere so that an
 * application's file code does not depend on the platform:
 *
 *   - on ESP-IDF and ESP8266_RTOS_SDK (and Unix), they are the C
 *     library's, through the VFS where ux_flash_mount() and ux_sd_init()
 *     put the file systems;
 *   - on the Wio Terminal, which has no VFS, they go to FatFs: the paths
 *     given to ux_flash_mount() (the 4 MB QSPI flash) and ux_sd_init()
 *     (the microSD card, mounted on first use and again after an error)
 *     lead to their drives. A few descriptors at once (UX_FS_FILES).
 *   - on the RP2040, they go to the core's LittleFS, on the flash
 *     space set aside by the board's settings, under the path given to
 *     ux_flash_mount(); no SD card.
 *
 * The calls follow POSIX: -1 (and errno set on the C library) on errors;
 * ux_stat() fills st_mode (S_IFDIR or S_IFREG) and st_size at least.
 */
#ifndef ESPUX_FS_H
#define ESPUX_FS_H

#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include "espux.h"

#if UX_WIO || UX_RP2040

#include <stdio.h>              /* SEEK_SET... */

#ifdef __cplusplus
extern "C" {
#endif

#define UX_FS_FILES 8

typedef struct ux_dir ux_dir_t;

int ux_open(const char *path, int flags, int mode);
int ux_read(int fd, void *buf, int len);
int ux_write(int fd, const void *buf, int len);
long ux_lseek(int fd, long off, int whence);
int ux_close(int fd);
int ux_unlink(const char *path);
int ux_rename(const char *from, const char *to);
int ux_mkdir(const char *path, int mode);
int ux_rmdir(const char *path);
int ux_stat(const char *path, struct stat *st);
ux_dir_t *ux_opendir(const char *path);
/* the next name, NULL at the end; valid until the next call */
const char *ux_readdir(ux_dir_t *d);
int ux_closedir(ux_dir_t *d);

#ifdef __cplusplus
}
#endif

#else /* the C library */

#include <unistd.h>
#include <dirent.h>
#include <stdio.h>

typedef DIR ux_dir_t;

static inline int ux_open(const char *path, int flags, int mode) { return open(path, flags, mode); }
static inline int ux_read(int fd, void *buf, int len) { return read(fd, buf, len); }
static inline int ux_write(int fd, const void *buf, int len) { return write(fd, buf, len); }
static inline long ux_lseek(int fd, long off, int whence) { return lseek(fd, off, whence); }
static inline int ux_close(int fd) { return close(fd); }
static inline int ux_unlink(const char *path) { return unlink(path); }
static inline int ux_rename(const char *from, const char *to) { return rename(from, to); }
static inline int ux_mkdir(const char *path, int mode) { return mkdir(path, mode); }
static inline int ux_rmdir(const char *path) { return rmdir(path); }
static inline int ux_stat(const char *path, struct stat *st) { return stat(path, st); }
static inline ux_dir_t *ux_opendir(const char *path) { return opendir(path); }
static inline const char *ux_readdir(ux_dir_t *d)
{
	struct dirent *e = readdir(d);

	return e ? e->d_name : NULL;
}
static inline int ux_closedir(ux_dir_t *d) { return closedir(d); }

#endif
#endif
