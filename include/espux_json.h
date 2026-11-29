/* SPDX-License-Identifier: MIT */
/*
 * espux - JSON: one value picked from a document by its path, and strings
 * encoded for JSON (lib: plain C, no platform needed). Small and without
 * allocation: the document is read once, from memory or a stream (a
 * file), and only the value asked for is kept.
 */
#ifndef ESPUX_JSON_H
#define ESPUX_JSON_H

#include <stdint.h>
#include "espux.h"

/* the character set of the application's strings */
enum ux_charset {
	UX_CS_UTF8,             /* UTF-8 */
	UX_CS_CP437,            /* one byte per character, code page 437 */
};

struct ux_json {
	/* set by the application: */
	const char *s;          /* the document, or its first n bytes */
	int n;
	int (*read)(void *arg, void *buf, int len);   /* then the rest: */
	void *arg;              /* bytes read, 0 at the end; or NULL */
	enum ux_charset cs;     /* of the strings returned and the path */
	/* private: */
	const uint8_t *p, *e;
	int la, err;
	uint8_t buf[128];
};

/* the value at path in the document: "a.b[2].c" (members by name,
 * array elements from 0), "" for the whole document. A string is
 * returned unescaped, a number, true, false and null as their text, an
 * object or an array as its JSON text without blanks; in o (at most max
 * bytes, not terminated). Returns the length, UX_ENOENT if the path is
 * missing, UX_EINVAL if the document or the path is malformed, UX_E2BIG
 * if the value does not fit. Characters missing from CP437 read as '?'.
 */
int ux_json_get(struct ux_json *j, const char *path, char *o, int max);

/* the n bytes of string s quoted and escaped for JSON, in ASCII (\uXXXX
 * beyond), into o (at most max bytes). Returns the length, or UX_E2BIG.
 */
int ux_json_enc(char *o, int max, const char *s, int n, enum ux_charset cs);

#endif
