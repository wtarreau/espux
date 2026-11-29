/* SPDX-License-Identifier: MIT */
/*
 * espux - HTTP (lib: plain C, no platform needed): a small file server,
 * one connection at a time, over the application's sockets and files.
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
};

/* the request on connection s served (the application closes s then):
 * GET and HEAD of the files under root, "/" or a directory giving its
 * index.html; the path is URL-decoded, its query dropped, ".." refused.
 * The answer is HTTP/1.0, with Content-Type from the extension,
 * Content-Length and no caching (pictures drawn again). Returns the
 * status sent (200, 400, 404, 405, 414), or < 0 if the connection
 * failed; the path asked for goes to req (size bytes, may be NULL).
 */
int ux_httpd_serve(const struct ux_httpd *h, int s, char *req, int size);

#endif
