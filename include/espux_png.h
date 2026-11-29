/* SPDX-License-Identifier: MIT */
/*
 * espux - PNG writing (lib: plain C, no platform needed): a framebuffer
 * of palette indexes, the layout of ux_lcd_draw_indexed()'s, as an
 * indexed PNG image. The data goes in uncompressed deflate blocks, which
 * needs no zlib and every PNG reader accepts; the bytes go to the
 * application's function (a file, a socket...).
 */
#ifndef ESPUX_PNG_H
#define ESPUX_PNG_H

#include <stdint.h>
#include "espux.h"

/* writes n bytes, returns < 0 on error */
typedef int (*ux_out_fn)(void *arg, const void *buf, int n);

/* the w x h pixels of fb (bpp 1, 4 or 8, the leftmost pixel in the high
 * bits, fb_w pixels per row: espux_gfx.h's layout) with the 1 << bpp colors of pal (0xRRGGBB) as a PNG
 * image sent to out(arg, ...). UX_EIO when out fails, UX_EINVAL.
 */
ux_err_t ux_png_write(ux_out_fn out, void *arg, const uint8_t *fb, int w, int h,
                      int fb_w, int bpp, const uint32_t *pal);

#ifndef ESP_PLATFORM
/* (Unix platform) the same written to file descriptor fd, left open */
ux_err_t ux_png_write_fd(int fd, const uint8_t *fb, int w, int h, int fb_w, int bpp,
                         const uint32_t *pal);
#endif

#endif
