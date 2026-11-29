/* SPDX-License-Identifier: MIT */
/*
 * espux - strings kept across restarts on Unix (ux_kv_*): "ns/key=value"
 * lines in a file, $ESPUX_KV or ".espux_kv" in the current directory,
 * rewritten whole like the Wio's. Only plain POSIX calls, for nolibc.
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "espux_sys.h"

#define KV_MAX 4096

static char kv[KV_MAX];

/* the length of s before any of the characters in r (nolibc has no
 * strcspn)
 */
static int kv_span(const char *s, const char *r)
{
	int n = 0;

	while (s[n] && !strchr(r, s[n]))
		n++;
	return n;
}

static const char *kv_path(void)
{
	const char *p = getenv("ESPUX_KV");

	return p && *p ? p : ".espux_kv";
}

/* the file into kv (terminated): its length, 0 if missing */
static int kv_load(void)
{
	int fd = open(kv_path(), O_RDONLY), n = 0, r;

	if (fd >= 0) {
		while (n < KV_MAX - 1 && (r = read(fd, kv + n, KV_MAX - 1 - n)) > 0)
			n += r;
		close(fd);
	}
	kv[n] = 0;
	return n;
}

static ux_err_t kv_save(int n)
{
	int fd = open(kv_path(), O_WRONLY | O_CREAT | O_TRUNC, 0644), w = 0, r;

	if (fd < 0)
		return UX_EIO;
	while (w < n && (r = write(fd, kv + w, n - w)) > 0)
		w += r;
	close(fd);
	return w == n ? UX_OK : UX_EIO;
}

/* a line "ns/..." (key NULL) or "ns/key=": does l start with it */
static int kv_match(const char *l, const char *ns, const char *key)
{
	int nl = strlen(ns), kl;

	if (strncmp(l, ns, nl) || l[nl] != '/')
		return 0;
	if (!key)
		return 1;
	kl = strlen(key);
	return !strncmp(l + nl + 1, key, kl) && l[nl + 1 + kl] == '=';
}

/* the length of the line at l, with its LF */
static int kv_len(const char *l)
{
	const char *e = strchr(l, '\n');

	return e ? e + 1 - l : (int)strlen(l);
}

/* the lines of ns/key (all of ns if key is NULL) removed from kv (n
 * bytes): the new length, *found set if any
 */
static int kv_cut(int n, const char *ns, const char *key, int *found)
{
	char *l = kv;
	int len;

	*found = 0;
	while (*l) {
		len = kv_len(l);
		if (kv_match(l, ns, key)) {
			memmove(l, l + len, n - (l - kv) - len + 1);
			n -= len;
			*found = 1;
		} else
			l += len;
	}
	return n;
}

ux_err_t ux_kv_get(const char *ns, const char *key, char *buf, int size)
{
	char *l;
	int vl;

	kv_load();
	for (l = kv; *l; l += kv_len(l)) {
		if (!kv_match(l, ns, key))
			continue;
		l += strlen(ns) + strlen(key) + 2;
		vl = kv_span(l, "\n");
		if (vl >= size)
			return UX_E2BIG;
		memcpy(buf, l, vl);
		buf[vl] = 0;
		return UX_OK;
	}
	return UX_ENOENT;
}

ux_err_t ux_kv_set(const char *ns, const char *key, const char *val)
{
	int n, found, nl = strlen(ns), kl = strlen(key), vl = strlen(val);

	if (nl > 15 || kl > 15 || strchr(val, '\n') || strchr(ns, '/'))
		return UX_EINVAL;
	n = kv_cut(kv_load(), ns, key, &found);
	if (n + nl + kl + vl + 3 >= KV_MAX)
		return UX_E2BIG;
	memcpy(kv + n, ns, nl);
	n += nl;
	kv[n++] = '/';
	memcpy(kv + n, key, kl);
	n += kl;
	kv[n++] = '=';
	memcpy(kv + n, val, vl);
	n += vl;
	kv[n++] = '\n';
	kv[n] = 0;
	return kv_save(n);
}

ux_err_t ux_kv_del(const char *ns, const char *key)
{
	int n, found;

	n = kv_cut(kv_load(), ns, key, &found);
	return found ? kv_save(n) : UX_ENOENT;
}

/* the line l (namespace of nl characters) is the first of its namespace
 * in buf
 */
static int kv_first_ns(const char *buf, const char *l, int nl)
{
	const char *p;

	for (p = buf; p < l; p += kv_len(p))
		if (!strncmp(p, l, nl + 1))
			return 0;
	return 1;
}

int ux_kv_list(const char *ns, int (*cb)(void *arg, const char *key), void *arg)
{
	char key[16], *l;
	int nl = ns ? strlen(ns) : 0, n = 0, kl;

	kv_load();
	for (l = kv; *l; l += kv_len(l)) {
		if (!ns) {
			/* each namespace once */
			kl = kv_span(l, "/\n");
			if (l[kl] != '/' || kl > 15 || !kv_first_ns(kv, l, kl))
				continue;
			memcpy(key, l, kl);
		} else {
			if (!kv_match(l, ns, NULL))
				continue;
			kl = kv_span(l + nl + 1, "=\n");
			if (kl > 15)
				continue;
			memcpy(key, l + nl + 1, kl);
		}
		key[kl] = 0;
		n++;
		if (cb(arg, key))
			break;
	}
	return n;
}
