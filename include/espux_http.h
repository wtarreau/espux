/* SPDX-License-Identifier: MIT */
/*
 * espux - HTTP (lib: plain C, no platform needed): a client and a small
 * file server, one connection at a time, over the application's sockets
 * and files. Plain http:// only, HTTP/1.0 in close mode.
 */
#ifndef ESPUX_HTTP_H
#define ESPUX_HTTP_H

#include "espux.h"

struct ux_httpd {
	/* the connection: bytes received (0 when closed, < 0 on error or
	 * after ms without data), bytes sent (< 0 on error)
	 */
	int (*recv)(void *arg, int s, void *buf, int len, int ms);
	int (*send)(void *arg, int s, const void *buf, int len);
	/* a file of the server: its handle and its size, NULL if none or a
	 * directory; then its bytes (0 at the end), and closing it
	 */
	void *(*open)(void *arg, const char *path, long *size);
	int (*read)(void *arg, void *f, void *buf, int len);
	void (*close)(void *arg, void *f);
	void *arg;
	/* the directory served, prepended to the paths ("/f" + "/a.png");
	 * "" gives them without their leading '/' ("a.png", "" for "/")
	 */
	const char *root;
	/* optional: a page made by the application for GET and HEAD, in
	 * place of the files: path decoded, query as sent ("" if none). It
	 * returns the body (*len bytes, which the application keeps until
	 * ux_httpd_serve() returns), its *status (200 when called) and
	 * *type (text/plain); NULL to serve the files instead.
	 */
	const char *(*page)(void *arg, const char *path, const char *query, int *status,
	                    const char **type, int *len);
};

/* the request on connection s served (the application closes s then):
 * GET and HEAD of the files under root, "/" or a directory giving its
 * index.html; the path is URL-decoded, its query dropped, ".." refused.
 * The answer is HTTP/1.0, with Content-Type from the extension,
 * Content-Length and no caching (pictures drawn again). Returns the
 * status sent (200, 400, 404, 405, 414, or the page's), or < 0 if the
 * connection failed; the path asked for goes to req (size bytes, may be
 * NULL). One request per call: the application serves its connections
 * one after the other, which bounds what a client can make it hold.
 */
int ux_httpd_serve(const struct ux_httpd *h, int s, char *req, int size);

/* its two halves, for an application which writes the answer itself:
 * the request read (only h's recv and send are used), 0 with the path
 * (URL-decoded, ".." refused) in path, the query as sent in query, and
 * *is_head 1 for HEAD (no body to send); otherwise the error already
 * answered (400, 404, 405, 414), or < 0 if the connection failed.
 */
int ux_httpd_request(const struct ux_httpd *h, int s, char *path, int psize, char *query,
                     int qsize, int *is_head);

/* the status line and the headers (Server, Connection: close, no
 * caching, type, Content-Length if len >= 0, else none: the body then
 * ends with the connection): 0, < 0 if the connection failed
 */
int ux_httpd_head(const struct ux_httpd *h, int s, int status, const char *type, long len);

/* ---- client ---- */

struct ux_http {
	/* the application's: a connection to host:port (>= 0, < 0 if it
	 * failed), bytes received within ms (0 when closed, UX_ETIMEOUT, <
	 * 0 on errors), bytes sent (< 0 on errors), closing; brk (may be
	 * NULL) is polled while waiting, a non-zero return stopping
	 */
	int (*connect)(void *arg, const char *host, int port);
	int (*recv)(void *arg, int s, void *buf, int len, int ms);
	int (*send)(void *arg, int s, const void *buf, int len);
	void (*close)(void *arg, int s);
	ux_break_fn brk;
	void *arg;
	const char *agent;      /* User-Agent, may be NULL */
	int idle_ms;            /* without data at most (0: 10 s) */
	/* the answer: */
	int status;             /* 200..., 0 before the reply */
	long clen;              /* Content-Length, -1 if none */
	char reason[40];        /* "Not Found"... */
	/* private */
	int s, rpos, rlen;
	long got;
	unsigned char rb[256];
};

/* h set up (callbacks, arg, agent, idle_ms filled by the application
 * afterwards), not connected
 */
void ux_http_init(struct ux_http *h);

/* connects to the server of "http://host[:port][/path][?query]" and
 * sends the request: method, Host, User-Agent, Content-Type (type, may
 * be NULL), Content-Length (blen, if >= 0, the body to follow with
 * ux_http_send()), then the nhdrs lines of hdrs ("Name: value"). Errors:
 * UX_EINVAL (bad URL), UX_ENOTSUP (https://), UX_E2BIG (request too
 * long, over 640 bytes), UX_ENOENT (no connection), UX_EIO (lost).
 */
ux_err_t ux_http_request(struct ux_http *h, const char *method, const char *url,
                         const char *type, long blen, const char *const *hdrs, int nhdrs);

/* n bytes of the request's body: UX_EIO if the connection was lost */
ux_err_t ux_http_send(struct ux_http *h, const void *buf, int n);

/* the status line and the headers, into status, reason and clen,
 * whatever the status: UX_EIO (not HTTP, or closed), UX_ETIMEOUT,
 * UX_EINTR (brk)
 */
ux_err_t ux_http_reply(struct ux_http *h);

/* up to n bytes of the body: their number, 0 at its end (Content-Length
 * reached, or closed without one), UX_EIO (closed before the
 * Content-Length), UX_ETIMEOUT, UX_EINTR
 */
int ux_http_read(struct ux_http *h, void *buf, int n);

/* the connection closed (also safe when not connected) */
void ux_http_close(struct ux_http *h);

#endif
