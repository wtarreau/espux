/* SPDX-License-Identifier: MIT */
/*
 * espux - a small HTTP file server, see espux_http.h.
 */
#include <string.h>
#include "espux_http.h"
#include "espux_url.h"

#define REQ_MS    5000          /* for the request to come */
#define LINE_MAX  256           /* request line, header lines */
#define PATH_MAX_ 160           /* root and path */

static const struct { const char *ext, *type; } types[] = {
	{ "html", "text/html; charset=utf-8" }, { "htm", "text/html; charset=utf-8" },
	{ "txt", "text/plain; charset=utf-8" }, { "bas", "text/plain; charset=utf-8" },
	{ "sh", "text/plain; charset=utf-8" }, { "csv", "text/csv; charset=utf-8" },
	{ "log", "text/plain; charset=utf-8" }, { "json", "application/json" },
	{ "css", "text/css" }, { "js", "text/javascript" }, { "png", "image/png" },
	{ "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" }, { "gif", "image/gif" },
	{ "svg", "image/svg+xml" }, { "ico", "image/x-icon" },
};

static int lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static const char *ctype(const char *path)
{
	const char *dot = strrchr(path, '.'), *e;
	unsigned i;

	if (!dot || strchr(dot, '/'))
		return "application/octet-stream";
	for (i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		for (e = types[i].ext; *e && lower(dot[1 + (e - types[i].ext)]) == *e; e++)
			;
		if (!*e && !dot[1 + (e - types[i].ext)])
			return types[i].type;
	}
	return "application/octet-stream";
}

/* one line (CR LF or LF) into buf, terminated; its length, -1 if the
 * connection ended or failed first. A longer line is cut: *cut set.
 */
static int get_line(const struct ux_httpd *h, int s, char *buf, int size, int *cut)
{
	int n = 0, r;
	char ch;

	*cut = 0;
	for (;;) {
		r = h->recv(h->arg, s, &ch, 1, REQ_MS);
		if (r <= 0)
			return -1;
		if (ch == '\n')
			break;
		if (n < size - 1)
			buf[n++] = ch;
		else
			*cut = 1;
	}
	if (n && buf[n - 1] == '\r')
		n--;
	buf[n] = 0;
	return n;
}

static int send_str(const struct ux_httpd *h, int s, const char *str)
{
	int n = strlen(str);

	return h->send(h->arg, s, str, n) == n ? 0 : -1;
}

static char *put_dec(char *o, unsigned long v)
{
	char t[12];
	int n = 0;

	do
		t[n++] = '0' + v % 10;
	while (v /= 10);
	while (n)
		*o++ = t[--n];
	*o = 0;
	return o;
}

int ux_httpd_head(const struct ux_httpd *h, int s, int status, const char *type, long len)
{
	static const struct { int st; const char *msg; } msgs[] = {
		{ 200, "OK" }, { 201, "Created" }, { 204, "No Content" },
		{ 301, "Moved Permanently" }, { 302, "Found" }, { 304, "Not Modified" },
		{ 400, "Bad Request" }, { 403, "Forbidden" }, { 404, "Not Found" },
		{ 405, "Method Not Allowed" }, { 414, "URI Too Long" },
		{ 500, "Internal Server Error" }, { 503, "Service Unavailable" },
	};
	const char *msg = "Unknown";
	char b[256], *o;
	unsigned i;

	for (i = 0; i < sizeof(msgs) / sizeof(msgs[0]); i++)
		if (msgs[i].st == status)
			msg = msgs[i].msg;
	o = b;
	strcpy(o, "HTTP/1.0 ");
	o = put_dec(o + strlen(o), status);
	*o++ = ' ';
	strcpy(o, msg);
	o += strlen(o);
	strcpy(o, "\r\nServer: espux\r\nConnection: close\r\nCache-Control: no-cache\r\nContent-Type: ");
	o += strlen(o);
	/* a type of the application's page: cut, not overflowing */
	strncpy(o, type, 60);
	o[60] = 0;
	o += strlen(o);
	if (len >= 0) {
		strcpy(o, "\r\nContent-Length: ");
		o = put_dec(o + strlen(o), len);
	}
	strcpy(o, "\r\n\r\n");
	return send_str(h, s, b);
}

/* an error, with its message as the body */
static int fail(const struct ux_httpd *h, int s, int status, int body)
{
	static const char *const txt[] = { "Bad request\n", "Not found\n", "Method not allowed\n",
	                                   "URI too long\n" };
	const char *t = txt[status == 404 ? 1 : status == 405 ? 2 : status == 414 ? 3 : 0];

	if (ux_httpd_head(h, s, status, "text/plain; charset=utf-8", strlen(t)) < 0 || (body && send_str(h, s, t) < 0))
		return -1;
	return status;
}

int ux_httpd_request(const struct ux_httpd *h, int s, char *path, int psize, char *query,
                     int qsize, int *is_head)
{
	char line[LINE_MAX], buf[LINE_MAX];
	char *p, *q, *e;
	int n, cut, get, rl;

	*path = *query = 0;
	*is_head = 0;
	if (get_line(h, s, line, sizeof(line), &cut) < 0)
		return -1;
	/* METHOD SP target [SP version] */
	p = strchr(line, ' ');
	if (!p)
		return fail(h, s, 400, 1);
	*p++ = 0;
	q = strchr(p, ' ');
	if (q)
		*q = 0;
	get = !strcmp(line, "GET");
	/* the headers, unused, up to the empty line */
	if (q) {
		do
			rl = get_line(h, s, buf, sizeof(buf), &n);
		while (rl > 0);
		if (rl < 0)
			return -1;
	}
	if (!get && strcmp(line, "HEAD"))
		return fail(h, s, 405, 1);
	if (cut)
		return fail(h, s, 414, get);
	if (*p != '/')
		return fail(h, s, 400, get);
	e = strchr(p, '?');
	if (e) {
		*e++ = 0;
		if ((int)strlen(e) >= qsize)
			return fail(h, s, 414, get);
		strcpy(query, e);
	}
	n = ux_url_dec(p, p, strlen(p));
	p[n] = 0;
	/* no way out of root: ".." refused as a component, NULs too */
	if ((int)strlen(p) != n)
		return fail(h, s, 400, get);
	for (q = p; (q = strstr(q, "..")); q += 2)
		if (q[-1] == '/' && (!q[2] || q[2] == '/'))
			return fail(h, s, 404, get);
	if (n >= psize)
		return fail(h, s, 414, get);
	strcpy(path, p);
	*is_head = !get;
	return 0;
}

int ux_httpd_serve(const struct ux_httpd *h, int s, char *req, int size)
{
	char p[PATH_MAX_], query[LINE_MAX], path[PATH_MAX_], buf[512];
	int n, get, r, plen;
	long len;
	void *f;

	if (req && size)
		*req = 0;
	r = ux_httpd_request(h, s, p, sizeof(p), query, sizeof(query), &get);
	get = !get;
	if (r)
		return r;
	if (req && size) {
		/* for the logs: the path, decoded, and the query */
		strncpy(req, p, size - 1);
		req[size - 1] = 0;
		n = strlen(req);
		if (*query && n < size - 2) {
			req[n] = '?';
			strncpy(req + n + 1, query, size - n - 2);
			req[size - 1] = 0;
		}
	}
	if (h->page) {
		const char *body, *type = "text/plain; charset=utf-8";
		int st = 200, blen = 0;

		body = h->page(h->arg, p, query, &st, &type, &blen);
		if (body) {
			if (ux_httpd_head(h, s, st, type, blen) < 0 ||
			    (get && blen && h->send(h->arg, s, body, blen) != blen))
				return -1;
			return st;
		}
	}
	n = strlen(p);
	plen = strlen(h->root);
	if (plen + n + 11 >= (int)sizeof(path))
		return fail(h, s, 414, get);
	memcpy(path, h->root, plen);
	if (plen && path[plen - 1] == '/')
		plen--;
	/* below an empty root, the paths have no leading '/' */
	strcpy(path + plen, plen ? p : p + 1);
	f = h->open(h->arg, path, &len);
	if (!f) {
		/* a directory: its index.html */
		n = strlen(path);
		strcpy(path + n, !n || path[n - 1] == '/' ? "index.html" : "/index.html");
		f = h->open(h->arg, path, &len);
		if (!f)
			return fail(h, s, 404, get);
	}
	if (ux_httpd_head(h, s, 200, ctype(path), len) < 0) {
		h->close(h->arg, f);
		return -1;
	}
	while (get && (n = h->read(h->arg, f, buf, sizeof(buf))) > 0)
		if (h->send(h->arg, s, buf, n) != n) {
			h->close(h->arg, f);
			return -1;
		}
	h->close(h->arg, f);
	return 200;
}
