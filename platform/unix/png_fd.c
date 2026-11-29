/* SPDX-License-Identifier: MIT */
/*
 * espux - Unix platform: the display of a Unix build is a framebuffer
 * in memory, saved as a PNG file (lib/png.c) when the program ends.
 */
#ifndef ESP_PLATFORM
#include <unistd.h>
#include "espux_png.h"

static int fd_out(void *arg, const void *buf, int n)
{
	int fd = *(int *)arg, w;

	while (n > 0) {
		w = write(fd, buf, n);
		if (w <= 0)
			return -1;
		buf = (const char *)buf + w;
		n -= w;
	}
	return 0;
}

ux_err_t ux_png_write_fd(int fd, const uint8_t *fb, int w, int h, int fb_w, int bpp,
                         const uint32_t *pal)
{
	return ux_png_write(fd_out, &fd, fb, w, h, fb_w, bpp, pal);
}
#endif
