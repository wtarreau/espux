/* SPDX-License-Identifier: MIT */
/*
 * espux - JSON, see espux_json.h; from ebasic's JSONDEC$ and JSONENC$.
 * Errors stop the reading (the look ahead becomes the end) and are
 * returned at the end, which keeps the parser free of setjmp().
 */
#include <string.h>
#include "espux_json.h"
#include "espux_cp437.h"

#define KEY_MAX 64              /* longer member names are cut */

static void js_fail(struct ux_json *j, int e)
{
	if (!j->err)
		j->err = e;
	j->p = j->e;
	j->read = NULL;
	j->la = -1;
}

static void js_next(struct ux_json *j)
{
	int n;

	if (j->p == j->e && j->read) {
		n = j->read(j->arg, j->buf, sizeof(j->buf));
		if (n <= 0)
			j->read = NULL;
		j->p = j->buf;
		j->e = j->buf + (n > 0 ? n : 0);
	}
	j->la = j->p < j->e ? *j->p++ : -1;
}

static int js_get(void *arg)
{
	struct ux_json *j = arg;
	int c = j->la;

	js_next(j);
	return c;
}

static void js_ws(struct ux_json *j)
{
	while (j->la == ' ' || j->la == '\t' || j->la == '\r' || j->la == '\n')
		js_next(j);
}

static int js_hexval(int c)
{
	return c >= '0' && c <= '9' ? c - '0' :
	       (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

/* n bytes appended to o at *k, within max: E2BIG if strict, else cut */
static void js_put(struct ux_json *j, char *o, int *k, int max, const char *b, int n, int strict)
{
	if (*k + n > max) {
		if (strict)
			js_fail(j, UX_E2BIG);
		return;
	}
	memcpy(o + *k, b, n);
	*k += n;
}

/* Unicode u in the application's character set */
static int js_uchar(struct ux_json *j, unsigned long u, char *b)
{
	int c;

	if (j->cs == UX_CS_UTF8)
		return ux_utf8_put(b, u > 0xffff ? 0xfffd : u);
	c = ux_cp437_find(u);
	b[0] = c == 0xff && u != 0xa0 ? '?' : c;
	return 1;
}

/* the string at the look ahead '"', unescaped into o, returns its length */
static int js_str(struct ux_json *j, char *o, int max, int strict)
{
	unsigned long u, v;
	int k = 0, c, i, n;
	long w;
	char b[4];

	js_next(j);
	while ((c = js_get(j)) != '"') {
		if (c < 0) {
			js_fail(j, UX_EINVAL);
			break;
		}
		b[0] = c, n = 1;
		if (c == '\\') {
			c = js_get(j);
			switch (c) {
			case 'b': b[0] = 8; break;
			case 'f': b[0] = 12; break;
			case 'n': b[0] = 10; break;
			case 'r': b[0] = 13; break;
			case 't': b[0] = 9; break;
			case 'u':
				for (u = 0, i = 0; i < 4; i++) {
					v = js_hexval(js_get(j));
					if (v > 15)
						js_fail(j, UX_EINVAL);
					u = u << 4 | v;
				}
				/* a pair of surrogates: one character beyond 0xffff */
				if (u >= 0xd800 && u < 0xdc00 && j->la == '\\') {
					js_next(j);
					if (js_get(j) != 'u')
						js_fail(j, UX_EINVAL);
					for (v = 0, i = 0; i < 4; i++)
						v = v << 4 | (js_hexval(js_get(j)) & 15);
					u = 0x10000 + ((u - 0xd800) << 10) + (v - 0xdc00);
				}
				n = js_uchar(j, u, b);
				break;
			default:
				b[0] = c;
			}
		} else if (c >= 0x80 && j->cs == UX_CS_CP437) {
			w = ux_utf8_get(c, js_get, j);
			b[0] = w < 0 ? 0xff : ux_cp437_find(w);
		}
		js_put(j, o, &k, max, b, n, strict);
	}
	return k;
}

/* skips the value at the look ahead, copied without blanks into o when
 * not NULL
 */
static void js_skip(struct ux_json *j, char *o, int *k, int max)
{
	int depth = 0, instr = 0, c;
	char b;

	js_ws(j);
	if (j->la == '"' || j->la == '{' || j->la == '[') {
		do {
			c = js_get(j);
			if (c < 0) {
				js_fail(j, UX_EINVAL);
				return;
			}
			if (instr) {
				if (c == '\\') {
					b = c;
					if (o)
						js_put(j, o, k, max, &b, 1, 1);
					c = js_get(j);
				} else if (c == '"')
					instr = 0;
			} else if (c == '"')
				instr = 1;
			else if (c == '{' || c == '[')
				depth++;
			else if (c == '}' || c == ']')
				depth--;
			else if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
				continue;
			b = c;
			if (o)
				js_put(j, o, k, max, &b, 1, 1);
		} while (depth || instr);
		return;
	}
	/* numbers, true, false, null */
	while (j->la >= 0 && !strchr(",}] \t\r\n", j->la)) {
		b = j->la;
		if (o)
			js_put(j, o, k, max, &b, 1, 1);
		js_next(j);
	}
}

int ux_json_get(struct ux_json *j, const char *path, char *o, int max)
{
	char key[KEY_MAX];
	const char *q, *e;
	int k = 0, kl;
	long idx;

	j->p = (const uint8_t *)j->s;
	j->e = j->p + (j->s ? j->n : 0);
	j->err = 0;
	js_next(j);
	for (q = path; *q;) {
		js_ws(j);
		if (*q == '[') {
			for (idx = 0, e = q + 1; *e >= '0' && *e <= '9' && idx < 100000; e++)
				idx = idx * 10 + *e - '0';
			if (e == q + 1 || *e != ']')
				return UX_EINVAL;
			q = e + 1;
			if (j->la != '[')
				goto missing;
			js_next(j);
			for (;; idx--) {
				js_ws(j);
				if (j->la == ']')
					goto missing;
				if (!idx)
					break;
				js_skip(j, NULL, NULL, 0);
				js_ws(j);
				if (j->la != ',')
					goto missing;
				js_next(j);
			}
		} else {
			if (*q == '.')
				q++;
			for (e = q; *e && *e != '.' && *e != '['; e++)
				;
			if (j->la != '{')
				goto missing;
			js_next(j);
			for (;;) {
				js_ws(j);
				if (j->la != '"')
					goto missing;
				kl = js_str(j, key, sizeof(key), 0);
				js_ws(j);
				if (j->la != ':')
					js_fail(j, UX_EINVAL);
				js_next(j);
				if (kl == e - q && !memcmp(key, q, kl))
					break;
				js_skip(j, NULL, NULL, 0);
				js_ws(j);
				if (j->la != ',')
					goto missing;
				js_next(j);
			}
			q = e;
		}
	}
	js_ws(j);
	if (j->la == '"')
		k = js_str(j, o, max, 1);
	else if (j->la >= 0)
		js_skip(j, o, &k, max);
	else
		goto missing;
	return j->err ? j->err : k;
missing:
	return j->err ? j->err : UX_ENOENT;
}

int ux_json_enc(char *o, int max, const char *s, int n, enum ux_charset cs)
{
	static const char hex[] = "0123456789abcdef";
	const char *end = s + n, *p;
	unsigned long u;
	int k = 0, c, i, m;

	if (max < 2)
		return UX_E2BIG;
	o[k++] = '"';
	while (s < end) {
		c = (unsigned char)*s++;
		if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\') {
			if (k + 2 > max)
				return UX_E2BIG;
			o[k++] = c;
			continue;
		}
		if (c == '"' || c == '\\' || c == '\n' || c == '\r' || c == '\t') {
			if (k + 3 > max)
				return UX_E2BIG;
			o[k++] = '\\';
			o[k++] = c == '\n' ? 'n' : c == '\r' ? 'r' : c == '\t' ? 't' : c;
			continue;
		}
		if (cs == UX_CS_CP437)
			u = ux_cp437_unicode(c);    /* the PC's glyphs below 0x20 too */
		else if (c >= 0x80) {
			/* UTF-8, or a byte of Latin-1 where it is not valid */
			p = s;
			m = c >= 0xf0 && c < 0xf5 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc2 && c < 0xe0 ? 1 : 0;
			u = m ? c & (0x3f >> m) : c;
			for (i = 0; i < m && p + i < end && (p[i] & 0xc0) == 0x80; i++)
				u = u << 6 | (p[i] & 0x3f);
			if (i < m)
				u = c;
			else
				s += m;
		} else
			u = c;
		/* beyond 0xffff: a pair of surrogates */
		for (m = u > 0xffff ? 2 : 1; m; m--) {
			unsigned v = u > 0xffff ? (m == 2 ? 0xd800 + ((u - 0x10000) >> 10) : 0xdc00 + (u & 0x3ff)) : u;

			if (k + 7 > max)
				return UX_E2BIG;
			o[k++] = '\\';
			o[k++] = 'u';
			o[k++] = hex[v >> 12];
			o[k++] = hex[(v >> 8) & 15];
			o[k++] = hex[(v >> 4) & 15];
			o[k++] = hex[v & 15];
		}
	}
	o[k++] = '"';
	return k;
}
