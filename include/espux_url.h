/* SPDX-License-Identifier: MIT */
/*
 * espux - URL encoding (lib: plain C, no platform needed)
 */
#ifndef ESPUX_URL_H
#define ESPUX_URL_H

#include "espux.h"

/* the n bytes of s encoded for a URL or a form into o (at most max
 * bytes, not terminated): all but A-Z a-z 0-9 - _ . ~ as %XX. Returns the
 * length, or UX_E2BIG.
 */
int ux_url_enc(char *o, int max, const char *s, int n);

/* the n bytes of s decoded into o (which may be s; never longer): %XX,
 * and '+' as a space (forms). Returns the length.
 */
int ux_url_dec(char *o, const char *s, int n);

#endif
