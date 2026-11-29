/* SPDX-License-Identifier: MIT */
/*
 * espux - URL encoding, see espux_url.h; from ebasic and e32shell.
 */
#include "espux_url.h"

static int url_hexval(int c)
{
	return c >= '0' && c <= '9' ? c - '0' :
	       (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

int ux_url_enc(char *o, int max, const char *s, int n)
{
	static const char hex[] = "0123456789ABCDEF";
	int i, k = 0, c;

	for (i = 0; i < n; i++) {
		c = (unsigned char)s[i];
		if ((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') ||
		    c == '-' || c == '_' || c == '.' || c == '~') {
			if (k >= max)
				return UX_E2BIG;
			o[k++] = c;
			continue;
		}
		if (k + 3 > max)
			return UX_E2BIG;
		o[k++] = '%';
		o[k++] = hex[c >> 4];
		o[k++] = hex[c & 15];
	}
	return k;
}

int ux_url_dec(char *o, const char *s, int n)
{
	int i, k = 0;

	for (i = 0; i < n; i++) {
		if (s[i] == '%' && i + 2 < n && url_hexval(s[i + 1]) >= 0 && url_hexval(s[i + 2]) >= 0) {
			o[k++] = url_hexval(s[i + 1]) << 4 | url_hexval(s[i + 2]);
			i += 2;
		} else
			o[k++] = s[i] == '+' ? ' ' : s[i];
	}
	return k;
}
