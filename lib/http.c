/* SPDX-License-Identifier: MIT */
/*
 * espux - an HTTP client, see espux_http.h. No stdio: it also builds
 * with nolibc.
 */
#include <string.h>
#include "espux_http.h"

#define REQ_MAX   640           /* the request line and headers */
#define SLICE_MS  100           /* brk polled that often */

static int hc_lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

/* 1 if s starts with pfx (in lower case), whatever the case */
static int hc_prefix(const char *s, const char *pfx)
{
	while (*pfx && hc_lower(*s) == *pfx)
		s++, pfx++;
	return !*pfx;
}

/* appends n bytes of s to the request (n < 0: all), *o past the end of
 * r + REQ_MAX when it does not fit
 */
static void hc_put(char *r, int *o, const char *s, int n)
{
	if (n < 0)
		n = strlen(s);
	if (*o + n <= REQ_MAX)
		memcpy(r + *o, s, n);
	*o += n;
}

static void hc_put_num(char *r, int *o, unsigned long v)
{
	char d[12];
	int n = sizeof(d);

	do
		d[--n] = '0' + v % 10;
	while (v /= 10);
	hc_put(r, o, d + n, sizeof(d) - n);
}

void ux_http_init(struct ux_http *h)
{
	memset(h, 0, sizeof(*h));
	h->s = -1;
	h->clen = -1;
}

void ux_http_close(struct ux_http *h)
{
	if (h->s >= 0)
		h->close(h->arg, h->s);
	h->s = -1;
}

ux_err_t ux_http_send(struct ux_http *h, const void *buf, int n)
{
	if (n > 0 && h->send(h->arg, h->s, buf, n) != n)
		return UX_EIO;
	return UX_OK;
}

ux_err_t ux_http_request(struct ux_http *h, const char *method, const char *url,
                         const char *type, long blen, const char *const *hdrs, int nhdrs)
{
	char req[REQ_MAX], host[64];
	const char *p, *e;
	long port = 80;
	int n, o = 0, i;

	ux_http_close(h);
	h->status = 0;
	h->clen = -1;
	h->reason[0] = 0;
	h->rpos = h->rlen = 0;
	h->got = 0;
	if (hc_prefix(url, "https://"))
		return UX_ENOTSUP;
	if (!hc_prefix(url, "http://"))
		return UX_EINVAL;
	p = url + 7;
	for (e = p; *e && *e != '/' && *e != ':' && *e != '?'; e++)
		;
	n = e - p;
	if (!n || n >= (int)sizeof(host))
		return UX_EINVAL;
	memcpy(host, p, n);
	host[n] = 0;
	if (*e == ':') {
		for (port = 0, e++; *e >= '0' && *e <= '9' && port <= 65535; e++)
			port = port * 10 + *e - '0';
		if (port < 1 || port > 65535)
			return UX_EINVAL;
	}
	if (*e && *e != '/' && *e != '?')
		return UX_EINVAL;
	hc_put(req, &o, method, -1);
	hc_put(req, &o, " ", 1);
	if (*e != '/')
		hc_put(req, &o, "/", 1);
	hc_put(req, &o, e, -1);
	hc_put(req, &o, " HTTP/1.0\r\nHost: ", -1);
	/* host[:port] as in the URL */
	for (i = 0; p + i < e && p[i] != '/' && p[i] != '?'; i++)
		;
	hc_put(req, &o, p, i);
	if (h->agent) {
		hc_put(req, &o, "\r\nUser-Agent: ", -1);
		hc_put(req, &o, h->agent, -1);
	}
	hc_put(req, &o, "\r\nConnection: close\r\n", -1);
	if (type) {
		hc_put(req, &o, "Content-Type: ", -1);
		hc_put(req, &o, type, -1);
		hc_put(req, &o, "\r\n", 2);
	}
	if (blen >= 0) {
		hc_put(req, &o, "Content-Length: ", -1);
		hc_put_num(req, &o, blen);
		hc_put(req, &o, "\r\n", 2);
	}
	for (i = 0; i < nhdrs; i++) {
		hc_put(req, &o, hdrs[i], -1);
		hc_put(req, &o, "\r\n", 2);
	}
	hc_put(req, &o, "\r\n", 2);
	if (o > REQ_MAX)
		return UX_E2BIG;
	h->s = h->connect(h->arg, host, port);
	if (h->s < 0) {
		h->s = -1;
		return UX_ENOENT;
	}
	return ux_http_send(h, req, o);
}

/* bytes of the connection, through the buffer when it has some: their
 * number, 0 when closed, UX_ETIMEOUT, UX_EINTR, UX_EIO
 */
static int hc_read(struct ux_http *h, void *buf, int len)
{
	int n, t, idle = h->idle_ms > 0 ? h->idle_ms : 10000;

	if (h->rpos < h->rlen) {
		n = h->rlen - h->rpos;
		if (n > len)
			n = len;
		memcpy(buf, h->rb + h->rpos, n);
		h->rpos += n;
		return n;
	}
	if (h->s < 0)
		return 0;
	for (t = 0;; t += SLICE_MS) {
		n = h->recv(h->arg, h->s, buf, len, SLICE_MS);
		if (n != UX_ETIMEOUT)
			return n < 0 ? UX_EIO : n;
		if (h->brk && h->brk(h->arg))
			return UX_EINTR;
		if (t >= idle)
			return UX_ETIMEOUT;
	}
}

/* a byte, -1 when closed, < -1 on errors */
static int hc_getc(struct ux_http *h)
{
	int n;

	if (h->rpos >= h->rlen) {
		n = hc_read(h, h->rb, sizeof(h->rb));
		if (n <= 0)
			return n < 0 ? n : -1;
		h->rpos = 0;
		h->rlen = n;
	}
	return h->rb[h->rpos++];
}

ux_err_t ux_http_reply(struct ux_http *h)
{
	char line[128];
	const char *p;
	int n, ch, first = 1;

	h->clen = -1;
	for (;;) {
		for (n = 0;;) {
			ch = hc_getc(h);
			if (ch == -1)
				return UX_EIO;
			if (ch < 0)
				return ch;
			if (ch == '\n')
				break;
			if (ch != '\r' && n < (int)sizeof(line) - 1)
				line[n++] = ch;
		}
		line[n] = 0;
		if (first) {
			p = strchr(line, ' ');
			if (!hc_prefix(line, "http/") || !p)
				return UX_EIO;
			while (*p == ' ')
				p++;
			for (h->status = 0; *p >= '0' && *p <= '9'; p++)
				h->status = h->status * 10 + *p - '0';
			while (*p == ' ')
				p++;
			n = strlen(p);
			if (n >= (int)sizeof(h->reason))
				n = sizeof(h->reason) - 1;
			memcpy(h->reason, p, n);
			h->reason[n] = 0;
			first = 0;
			continue;
		}
		if (!n)
			break;
		if (hc_prefix(line, "content-length:")) {
			for (p = line + 15; *p == ' '; p++)
				;
			for (h->clen = 0; *p >= '0' && *p <= '9'; p++)
				h->clen = h->clen * 10 + *p - '0';
		}
	}
	h->got = 0;
	return UX_OK;
}

int ux_http_read(struct ux_http *h, void *buf, int n)
{
	int r;

	if (h->clen >= 0) {
		if (h->got >= h->clen)
			return 0;
		if (n > h->clen - h->got)
			n = h->clen - h->got;
	}
	r = hc_read(h, buf, n);
	if (r == 0 && h->clen >= 0)
		return UX_EIO;          /* truncated */
	if (r > 0)
		h->got += r;
	return r;
}
