/* SPDX-License-Identifier: MIT */
/*
 * espux - a RAM disk (ESP-IDF only): up to 16 files with flat names of up
 * to 32 characters, lost at restart. Their data is in PSRAM when there is
 * some, else in the internal heap, grows as written (by half again) and
 * is trimmed to its size when the file is closed. It is a VFS, so that
 * fopen() and the others work on it, as well as opendir() on its root.
 */
#ifndef ESPUX_RAMFS_H
#define ESPUX_RAMFS_H

#include "espux.h"

#if UX_ESP_IDF
/* registers the RAM disk at path, e.g. "/ram"; once */
ux_err_t ux_ramfs_mount(const char *path);

/* the files, the bytes they hold and, if avail is not NULL, the bytes
 * left for them (the free PSRAM, or the free internal heap)
 */
void ux_ramfs_usage(int *files, long *bytes, long *avail);
#endif

#endif
