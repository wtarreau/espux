/* SPDX-License-Identifier: MIT */
/* espux: tests of the portable code (make test) */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include "espux_url.h"
#include "espux_json.h"
#include "espux_png.h"
#include "espux_cp437.h"
#include "espux_gfx.h"
#include "espux_http.h"

static int fails;

static void check(const char *what, const char *got, int n, const char *want)
{
	if (n < 0 ? want != NULL : (!want || (int)strlen(want) != n || memcmp(got, want, n))) {
		printf("FAIL %s: got %d '%.*s', want '%s'\n", what, n, n > 0 ? n : 0, got, want ? want : "(error)");
		fails++;
	}
}

static const char *doc;
static int pos;

/* the document given 3 bytes at a time, as a file would */
static int rd(void *arg, void *buf, int len)
{
	int n = strlen(doc + pos);

	(void)arg;
	n = n < 3 ? n : 3;
	n = n < len ? n : len;
	memcpy(buf, doc + pos, n);
	pos += n;
	return n;
}

static int jget(const char *d, const char *path, char *o, int max, enum ux_charset cs, int stream)
{
	struct ux_json j = { 0 };

	j.cs = cs;
	if (stream) {
		doc = d, pos = 0;
		j.read = rd;
	} else {
		j.s = d;
		j.n = strlen(d);
	}
	return ux_json_get(&j, path, o, max);
}

/* the HTTP server over memory: a request in, the answer out, one file */
static const char *hreq;
static char hout[2048];
static int hpos, hlen;

static int h_recv(void *a, int s, void *buf, int len, int ms)
{
	(void)a, (void)s, (void)ms, (void)len;
	if (!hreq[hpos])
		return 0;
	*(char *)buf = hreq[hpos++];
	return 1;
}

static int h_send(void *a, int s, const void *buf, int len)
{
	(void)a, (void)s;
	memcpy(hout + hlen, buf, len);
	hlen += len;
	hout[hlen] = 0;
	return len;
}

static int h_fpos;

static void *h_open(void *a, const char *path, long *size)
{
	(void)a;
	if (strcmp(path, "/www/pic.png") && strcmp(path, "/www/d/index.html") &&
	    strcmp(path, "pic.png") && strcmp(path, "index.html"))
		return NULL;
	*size = 5;
	h_fpos = 0;
	return (void *)1;
}

static int h_read(void *a, void *f, void *buf, int len)
{
	(void)a, (void)f, (void)len;
	if (h_fpos)
		return 0;
	memcpy(buf, "hello", 5);
	h_fpos = 5;
	return 5;
}

static void h_close(void *a, void *f)
{
	(void)a, (void)f;
}

static const char *hroot = "/www/";

static void httpd_check(const char *rq, int want, const char *in_out)
{
	struct ux_httpd h = { h_recv, h_send, h_open, h_read, h_close, NULL, hroot };
	char path[64];
	int st;

	hreq = rq, hpos = 0, hlen = 0, hout[0] = 0;
	st = ux_httpd_serve(&h, 0, path, sizeof(path));
	if (st != want || !strstr(hout, in_out)) {
		printf("FAIL httpd '%s': %d, '%s'\n", rq, st, hout);
		fails++;
	}
}

int main(int argc, char **argv)
{
	static const char *d = "{ \"a\": {\"b\": [1, \"x\\\"y\", {\"c\": true}]}, \"s\": \"\\u00e9t\\u00e9 \\ud83d\\ude00\","
	                       " \"u\": \"caf\xc3\xa9\", \"n\": -1.5e3, \"z\": null }";
	char o[256];
	int n, st;
	uint8_t fb[3 * 2];
	uint32_t pal[16] = { 0x000000, 0xff0000, 0x00ff00 };

	n = ux_url_enc(o, sizeof(o), "a b&c=\xe9~", 8);
	check("url_enc", o, n, "a%20b%26c%3D%E9~");
	check("url_enc 2big", o, ux_url_enc(o, 3, "a b", 3), NULL);
	n = ux_url_dec(o, "a%20b+c%3d%zz%4", 15);
	check("url_dec", o, n, "a b c=%zz%4");

	for (st = 0; st < 2; st++) {
		check("json a.b[0]", o, jget(d, "a.b[0]", o, sizeof(o), UX_CS_UTF8, st), "1");
		check("json a.b[1]", o, jget(d, "a.b[1]", o, sizeof(o), UX_CS_UTF8, st), "x\"y");
		check("json a.b[2].c", o, jget(d, "a.b[2].c", o, sizeof(o), UX_CS_UTF8, st), "true");
		check("json a.b[2]", o, jget(d, "a.b[2]", o, sizeof(o), UX_CS_UTF8, st), "{\"c\":true}");
		check("json a.b[3]", o, jget(d, "a.b[3]", o, sizeof(o), UX_CS_UTF8, st), NULL);
		check("json n", o, jget(d, "n", o, sizeof(o), UX_CS_UTF8, st), "-1.5e3");
		check("json z", o, jget(d, "z", o, sizeof(o), UX_CS_UTF8, st), "null");
		check("json s utf8", o, jget(d, "s", o, sizeof(o), UX_CS_UTF8, st), "\xc3\xa9t\xc3\xa9 \xef\xbf\xbd");
		check("json s cp437", o, jget(d, "s", o, sizeof(o), UX_CS_CP437, st), "\x82t\x82 ?");
		check("json u cp437", o, jget(d, "u", o, sizeof(o), UX_CS_CP437, st), "caf\x82");
		check("json missing", o, jget(d, "q", o, sizeof(o), UX_CS_UTF8, st), NULL);
		check("json 2big", o, jget(d, "a", o, 5, UX_CS_UTF8, st), NULL);
		check("json bad", o, jget("{\"a\": [1, ", "a[1]", o, sizeof(o), UX_CS_UTF8, st), NULL);
	}
	if (jget(d, "q", o, sizeof(o), UX_CS_UTF8, 0) != UX_ENOENT ||
	    jget(d, "a", o, 5, UX_CS_UTF8, 0) != UX_E2BIG ||
	    jget("{\"a\": \"x", "a", o, sizeof(o), UX_CS_UTF8, 0) != UX_EINVAL) {
		printf("FAIL json error codes\n");
		fails++;
	}
	n = ux_json_enc(o, sizeof(o), "a\"\n\x82\x01", 5, UX_CS_CP437);
	check("json_enc cp437", o, n, "\"a\\\"\\n\\u00e9\\u263a\"");
	n = ux_json_enc(o, sizeof(o), "\xc3\xa9\xf0\x9f\x98\x80\xe9", 7, UX_CS_UTF8);
	check("json_enc utf8", o, n, "\"\\u00e9\\ud83d\\ude00\\u00e9\"");

	/* 3x2 pixels, 4 bpp: checked by tests/png_check.py */
	fb[0] = 0x01, fb[1] = 0x20, fb[2] = 0x12, fb[3] = 0x00;
	if (argc > 1) {
		int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0666);

		if (ux_png_write_fd(fd, fb, 3, 2, 4, 4, pal) != UX_OK) {
			printf("FAIL png\n");
			fails++;
		}
		close(fd);
	}
	{
		/* graphics in a 64x32 framebuffer, at both depths */
		static uint8_t px[64 * 32];
		static uint32_t gp[256];
		static int16_t stk[256];
		int fl[4] = { 0 }, bpp, x, y, cnt;
		struct ux_fb f;

		for (bpp = 4; bpp <= 8; bpp += 4) {
			memset(px, 0, sizeof(px));
			ux_fb_init(&f, px, 64, 32, bpp, gp, NULL, NULL);
			ux_fb_palette_default(&f);
			if (ux_fb_rgb(&f, 0xff5555) != 12 || ux_fb_rgb(&f, 0xfefefe) != 15) {
				printf("FAIL fb_rgb %d\n", bpp);
				fails++;
			}
			ux_gfx_box(&f, 2, 2, 20, 20, 15);
			if (ux_gfx_paint(&f, 10, 10, 4, 15, stk, 256) != UX_OK)
				fails++, printf("FAIL paint\n");
			for (cnt = 0, y = 0; y < 32; y++)
				for (x = 0; x < 64; x++)
					cnt += ux_gfx_get(&f, x, y) == 4;
			if (cnt != 17 * 17)
				fails++, printf("FAIL paint area %d (%d bpp)\n", cnt, bpp);
			ux_gfx_circle(&f, 40, 16, 10, 2);
			if (ux_gfx_get(&f, 50, 16) != 2 || ux_gfx_get(&f, 40, 6) != 2 || ux_gfx_get(&f, 40, 16) != 0)
				fails++, printf("FAIL circle\n");
			ux_gfx_line(&f, 0, 31, 63, 0, 9);
			if (ux_gfx_get(&f, 0, 31) != 9 || ux_gfx_get(&f, 63, 0) != 9)
				fails++, printf("FAIL line\n");
			/* 'A' of the 8x8 font at x 2: the top row 0x30 */
			x = ux_gfx_text(&f, 2, 22, "A\xc3\xa9", 3, 1, 8, 1, 14, -1);
			if (x != 18 || ux_gfx_get(&f, 4, 22) != 14 || ux_gfx_get(&f, 2, 22) == 14)
				fails++, printf("FAIL text %d\n", x);
			ux_gfx_pset(&f, -1, 5, 3);
			ux_gfx_pset(&f, 64, 5, 3);
			if (ux_gfx_get(&f, 64, 5) != -1)
				fails++, printf("FAIL clip\n");
		}
		(void)fl;
	}
	httpd_check("GET /pic.png?t=1 HTTP/1.1\r\nHost: x\r\n\r\n", 200, "Content-Type: image/png\r\nContent-Length: 5\r\n\r\nhello");
	httpd_check("GET /p%69c.png HTTP/1.0\r\n\r\n", 200, "\r\n\r\nhello");
	httpd_check("HEAD /pic.png HTTP/1.0\r\n\r\n", 200, "Content-Length: 5\r\n\r\n");
	httpd_check("GET /d HTTP/1.0\r\n\r\n", 200, "text/html");
	httpd_check("GET /none HTTP/1.0\r\n\r\n", 404, "404 Not Found");
	httpd_check("GET /d/../pic.png HTTP/1.0\r\n\r\n", 404, "Not found");
	httpd_check("POST /pic.png HTTP/1.0\r\n\r\n", 405, "405");
	httpd_check("GET /pic.png\r\n", 200, "hello");
	httpd_check("", -1, "");
	hroot = "";
	httpd_check("GET /pic.png HTTP/1.0\r\n\r\n", 200, "hello");
	httpd_check("GET / HTTP/1.0\r\n\r\n", 200, "text/html");
	printf(fails ? "%d FAILED\n" : "all OK\n", fails);
	return !!fails;
}
