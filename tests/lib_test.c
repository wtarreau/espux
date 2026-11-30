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
#include "espux_vt.h"
#include "espux_font.h"
#include "espux_seg7.h"
#include "espux_debounce.h"
#include "espux_icmp.h"
#include "espux_mqtt.h"
#include "espux_oled.h"
#include "espux_rtc.h"
#include "espux_hd44780.h"
#include "espux_sys.h"
#include <stdlib.h>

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

/* the client over memory: the server's answer in, the request out */
static const char *creply;
static int cpos, cconn;
static char creq[1024];
static int creqlen;

static int c_connect(void *a, const char *host, int port)
{
	(void)a;
	cconn = port;
	return strcmp(host, "nowhere") ? 3 : -1;
}

static int c_recv(void *a, int s, void *buf, int len, int ms)
{
	(void)a, (void)s, (void)ms;
	if (!creply[cpos])
		return 0;
	if (creply[cpos] == '~') {      /* a pause: a timeout */
		cpos++;
		return UX_ETIMEOUT;
	}
	*(char *)buf = creply[cpos++];
	(void)len;
	return 1;
}

static int c_send(void *a, int s, const void *buf, int len)
{
	(void)a, (void)s;
	memcpy(creq + creqlen, buf, len);
	creqlen += len;
	creq[creqlen] = 0;
	return len;
}

static void c_close(void *a, int s)
{
	(void)a, (void)s;
}

/* the body read in pieces: its length, or the error which ended it */
static int read_all(struct ux_http *h, char *buf, int size)
{
	int n = 0, r;

	while ((r = ux_http_read(h, buf + n, size - n)) > 0)
		n += r;
	return r < 0 ? r : n;
}

static void http_client_checks(void)
{
	static const char *const hdr[] = { "X-A: 1" };
	struct ux_http h;
	char body[64];
	int n, r;

#define HC_INIT() (ux_http_init(&h), h.connect = c_connect, h.recv = c_recv, h.send = c_send, \
	h.close = c_close, h.agent = "t/1", creqlen = 0, cpos = 0)
	HC_INIT();
	creply = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhelloEXTRA";
	r = ux_http_request(&h, "GET", "http://ex.org:8080?q=1", NULL, -1, hdr, 1);
	if (r || cconn != 8080 || strcmp(creq, "GET /?q=1 HTTP/1.0\r\nHost: ex.org:8080\r\n"
	    "User-Agent: t/1\r\nConnection: close\r\nX-A: 1\r\n\r\n")) {
		printf("FAIL http request: %d '%s'\n", r, creq);
		fails++;
	}
	r = ux_http_reply(&h);
	n = read_all(&h, body, sizeof(body));
	if (r || h.status != 200 || h.clen != 5 || strcmp(h.reason, "OK") || n != 5 ||
	    memcmp(body, "hello", 5)) {
		printf("FAIL http reply: %d %d %ld '%s' %d\n", r, h.status, h.clen, h.reason, n);
		fails++;
	}
	ux_http_close(&h);
	HC_INIT();
	creply = "HTTP/1.0 404 Not Found\r\n\r\ngone";
	r = ux_http_request(&h, "POST", "http://ex.org/a/b", "text/plain", 3, NULL, 0);
	r |= ux_http_send(&h, "abc", 3);
	if (r || !strstr(creq, "POST /a/b HTTP/1.0\r\nHost: ex.org\r\n") ||
	    !strstr(creq, "Content-Type: text/plain\r\nContent-Length: 3\r\n\r\nabc")) {
		printf("FAIL http post: '%s'\n", creq);
		fails++;
	}
	r = ux_http_reply(&h);
	n = read_all(&h, body, sizeof(body));
	if (r || h.status != 404 || strcmp(h.reason, "Not Found") || h.clen != -1 || n != 4) {
		printf("FAIL http 404: %d %d '%s' %d\n", r, h.status, h.reason, n);
		fails++;
	}
	HC_INIT();
	creply = "HTTP/1.0 200 OK\r\nContent-Length: 9\r\n\r\nshort";
	ux_http_request(&h, "GET", "http://ex.org/", NULL, -1, NULL, 0);
	ux_http_reply(&h);
	r = read_all(&h, body, sizeof(body));
	n = h.got;
	if (n != 5 || r != UX_EIO) {
		printf("FAIL http truncated: %d %d\n", n, r);
		fails++;
	}
	HC_INIT();
	h.idle_ms = 1;
	creply = "HTTP/1.0 200 OK\r~~~~\n";
	ux_http_request(&h, "GET", "http://ex.org/", NULL, -1, NULL, 0);
	r = ux_http_reply(&h);
	if (r != UX_ETIMEOUT) {
		printf("FAIL http timeout: %d\n", r);
		fails++;
	}
	HC_INIT();
	if (ux_http_request(&h, "GET", "https://ex.org/", NULL, -1, NULL, 0) != UX_ENOTSUP ||
	    ux_http_request(&h, "GET", "ftp://ex.org/", NULL, -1, NULL, 0) != UX_EINVAL ||
	    ux_http_request(&h, "GET", "http://ex.org:0/", NULL, -1, NULL, 0) != UX_EINVAL ||
	    ux_http_request(&h, "GET", "http://nowhere/", NULL, -1, NULL, 0) != UX_ENOENT) {
		printf("FAIL http errors\n");
		fails++;
	}
}

/* a broker: what it sends (mqin, then nothing, or closed if mqeof),
 * what it got (mqout)
 */
static uint8_t mqin[64], mqout[256];
static int mqinlen, mqinpos, mqoutlen, mqeof, mqcloses;

static int mq_connect(void *a, const char *host, int port)
{
	(void)a;
	return strcmp(host, "broker") || port != 1883 ? -1 : 3;
}

static int mq_recv(void *a, int s, void *buf, int len, int ms)
{
	(void)a, (void)s, (void)ms, (void)len;
	if (mqinpos == mqinlen)
		return mqeof ? 0 : UX_ETIMEOUT;
	*(uint8_t *)buf = mqin[mqinpos++];
	return 1;
}

static int mq_send(void *a, int s, const void *buf, int len)
{
	(void)a, (void)s;
	memcpy(mqout + mqoutlen, buf, len);
	mqoutlen += len;
	return len;
}

static void mq_close(void *a, int s)
{
	(void)a, (void)s;
	mqcloses++;
}

static void mq_script(const char *in, int n)
{
	memcpy(mqin, in, n);
	mqinlen = n, mqinpos = 0, mqoutlen = 0, mqeof = 0;
}

static void mq_expect(const char *what, int got, int want, const char *out, int n)
{
	if (got != want || mqoutlen != n || memcmp(mqout, out, n)) {
		int i;

		printf("FAIL mqtt %s: %d (%d), sent", what, got, want);
		for (i = 0; i < mqoutlen; i++)
			printf(" %02x", mqout[i]);
		printf("\n");
		fails++;
	}
}

static void mqtt_checks(void)
{
	struct ux_mqtt m;

	ux_mqtt_init(&m);
	m.connect = mq_connect, m.recv = mq_recv, m.send = mq_send, m.close = mq_close;
	mq_script("", 0);
	mq_expect("not connected", ux_mqtt_publish(&m, "t", "x", 1, 0, 0, 100), UX_EBUSY, "", 0);
	mq_expect("no broker", ux_mqtt_connect(&m, "none", 1883, "id", NULL, NULL, 0, 100),
	          UX_ENOENT, "", 0);
	/* CONNECT with user and password, keepalive 60; CONNACK 0 */
	mq_script("\x20\x02\x00\x00", 4);
	mq_expect("connect", ux_mqtt_connect(&m, "broker", 1883, "id", "u", "pw", 60, 100), UX_OK,
	          "\x10\x15\0\4MQTT\4\xc2\0\x3c\0\2id\0\1u\0\2pw", 23);
	mq_script("", 0);
	mq_expect("alive", ux_mqtt_alive(&m), 1, "", 0);
	mq_expect("qos 0 retained", ux_mqtt_publish(&m, "a/b", "21.5", 4, 0, 1, 100), UX_OK,
	          "\x31\x09\0\3a/b21.5", 11);
	/* a late PINGRESP skipped, then the PUBACK of message 1 */
	mq_script("\xd0\x00\x40\x02\x00\x01", 6);
	mq_expect("qos 1", ux_mqtt_publish(&m, "t", "", 0, 1, 0, 100), UX_OK,
	          "\x32\x05\0\1t\0\1", 7);
	mq_script("\xd0\x00", 2);
	mq_expect("ping", ux_mqtt_ping(&m, 100), UX_OK, "\xc0\x00", 2);
	mq_script("", 0);
	mq_expect("bad qos", ux_mqtt_publish(&m, "t", "", 0, 2, 0, 100), UX_EINVAL, "", 0);
	/* no PUBACK: closed */
	mqcloses = 0;
	mq_expect("no puback", ux_mqtt_publish(&m, "t", "x", 1, 1, 0, 100), UX_ETIMEOUT,
	          "\x32\x06\0\1t\0\2x", 8);
	mq_expect("closed", mqcloses + ux_mqtt_alive(&m), 1, "\x32\x06\0\1t\0\2x", 8);
	/* no user, an empty id, closed by the broker afterwards */
	mq_script("\x20\x02\x00\x00", 4);
	mq_expect("connect 2", ux_mqtt_connect(&m, "broker", 1883, "", NULL, NULL, 0, 100), UX_OK,
	          "\x10\x0c\0\4MQTT\4\x02\0\0\0\0", 14);
	mq_script("", 0);
	mqeof = 1;
	mq_expect("broker closed", ux_mqtt_alive(&m), 0, "", 0);
	/* refused: bad user name or password */
	mq_script("\x20\x02\x00\x04", 4);
	mq_expect("refused", ux_mqtt_connect(&m, "broker", 1883, "id", NULL, NULL, 0, 100) * 10 +
	          m.rc, UX_EIO * 10 + 4, "\x10\x0e\0\4MQTT\4\x02\0\0\0\2id", 16);
	mq_script("", 0);
	mq_expect("refused closed", ux_mqtt_alive(&m), 0, "", 0);
	/* a long message: 2 bytes of remaining length */
	mq_script("\x20\x02\x00\x00", 4);
	ux_mqtt_connect(&m, "broker", 1883, "", NULL, NULL, 0, 100);
	mq_script("", 0);
	{
		static const char big[200];

		ux_mqtt_publish(&m, "t", big, sizeof(big), 0, 0, 100);
	}
	mq_expect("long", mqoutlen > 5 && mqout[1] == 0xcb && mqout[2] == 0x01, 1, (char *)mqout,
	          mqoutlen);
	mq_script("", 0);
	ux_mqtt_close(&m);
	mq_expect("disconnect", ux_mqtt_alive(&m), 0, "\xe0\x00", 2);
}

/* an application's page: "/t" gives the path and query, "/e" a 500, the
 * rest the files
 */
static const char *h_page(void *arg, const char *path, const char *query, int *status,
                          const char **type, int *len)
{
	static char body[64];

	(void)arg;
	if (!strcmp(path, "/e"))
		*status = 500;
	else if (strcmp(path, "/t"))
		return NULL;
	*type = "application/json";
	*len = snprintf(body, sizeof(body), "{\"p\":\"%s\",\"q\":\"%s\"}", path, query);
	return body;
}

static int hpage;               /* httpd_check() with h_page */

static void httpd_check(const char *rq, int want, const char *in_out)
{
	struct ux_httpd h = { h_recv, h_send, h_open, h_read, h_close, NULL, hroot,
	                      hpage ? h_page : NULL };
	char path[64];
	int st;

	hreq = rq, hpos = 0, hlen = 0, hout[0] = 0;
	st = ux_httpd_serve(&h, 0, path, sizeof(path));
	if (st != want || !strstr(hout, in_out)) {
		printf("FAIL httpd '%s': %d, '%s'\n", rq, st, hout);
		fails++;
	}
}

/* a PNG written to memory */
static uint8_t mout[1024];
static int mlen;

static int mem_out(void *arg, const void *buf, int n)
{
	(void)arg;
	if (mlen + n > (int)sizeof(mout))
		return -1;
	memcpy(mout + mlen, buf, n);
	mlen += n;
	return n;
}

/* s (n bytes) found in the len bytes of b */
static int has(const uint8_t *b, int len, const char *s, int n)
{
	int i;

	for (i = 0; i + n <= len; i++)
		if (!memcmp(b + i, s, n))
			return 1;
	return 0;
}

/* the pixels of value c in a framebuffer */
static int count_px(const struct ux_fb *f, int c)
{
	int x, y, n = 0;

	for (y = 0; y < f->h; y++)
		for (x = 0; x < f->w; x++)
			n += ux_gfx_get(f, x, y) == c;
	return n;
}

/* 1 bit per pixel: layout, drawing, PNG, the terminal */
static void gfx1_checks(void)
{
	static uint8_t px[64 * 32 / 8];
	static int16_t stk[256];
	uint32_t pal[2];
	struct ux_fb f;
	struct ux_vt v;
	int x;

	if (ux_fb_size(128, 32, 1) != 512 || ux_fb_size(3, 3, 1) != 2)
		fails++, printf("FAIL fb_size 1 bpp\n");
	if (ux_fb_init(&f, px, 64, 32, 1, pal, NULL, NULL) != UX_OK)
		fails++, printf("FAIL fb_init 1 bpp\n");
	ux_fb_palette_default(&f);
	if (pal[0] != 0 || pal[1] != 0xffffff || ux_fb_rgb(&f, 0xff5555) != 1 || ux_fb_rgb(&f, 0x202020) != 0)
		fails++, printf("FAIL palette 1 bpp\n");
	memset(px, 0, sizeof(px));
	ux_gfx_pset(&f, 0, 0, 1);
	ux_gfx_pset(&f, 9, 0, 1);
	ux_gfx_pset(&f, 10, 0, 1);
	ux_gfx_pset(&f, 63, 1, 3);      /* masked to 1 */
	ux_gfx_pset(&f, 10, 0, 0);
	if (px[0] != 0x80 || px[1] != 0x40 || px[15] != 0x01 || ux_gfx_get(&f, 9, 0) != 1 ||
	    ux_gfx_get(&f, 10, 0) != 0 || ux_gfx_get(&f, 63, 1) != 1 || count_px(&f, 1) != 3)
		fails++, printf("FAIL pset 1 bpp %02x %02x %02x\n", px[0], px[1], px[15]);

	/* a color beyond the depth must not make the fill endless */
	memset(px, 0, sizeof(px));
	ux_gfx_box(&f, 2, 2, 20, 20, 1);
	if (ux_gfx_paint(&f, 10, 10, 3, 1, stk, 256) != UX_OK || count_px(&f, 1) != 19 * 19)
		fails++, printf("FAIL paint 1 bpp %d\n", count_px(&f, 1));
	ux_gfx_boxf(&f, 0, 0, 63, 31, 1);
	ux_gfx_box(&f, 2, 2, 20, 20, 0);
	if (ux_gfx_paint(&f, 10, 10, 0, 0, stk, 256) != UX_OK || count_px(&f, 0) != 19 * 19)
		fails++, printf("FAIL paint 1 bpp inverted %d\n", count_px(&f, 0));
	memset(px, 0, sizeof(px));
	ux_gfx_circle(&f, 40, 16, 10, 1);
	if (ux_gfx_get(&f, 50, 16) != 1 || ux_gfx_get(&f, 40, 6) != 1 || ux_gfx_get(&f, 40, 16) != 0)
		fails++, printf("FAIL circle 1 bpp\n");
	ux_gfx_line(&f, 0, 31, 63, 0, 1);
	if (ux_gfx_get(&f, 0, 31) != 1 || ux_gfx_get(&f, 63, 0) != 1)
		fails++, printf("FAIL line 1 bpp\n");
	/* 'A' of the 8x8 font on a byte boundary: its rows are the bytes */
	memset(px, 0, sizeof(px));
	x = ux_gfx_text(&f, 8, 8, "A", 1, 0, 8, 1, 1, 0);
	if (x != 16 || memcmp((uint8_t[]){ px[65], px[73], px[81] }, ux_font8x8 + 'A' * 8, 3))
		fails++, printf("FAIL text 1 bpp\n");

	/* PNG: 3x2 pixels 101 / 011 in one byte, 8 bits per pixel out */
	px[0] = 0xac;
	mlen = 0;
	if (ux_png_write(mem_out, NULL, px, 3, 2, 3, 1, pal) != UX_OK ||
	    !has(mout, mlen, "\0\1\0\1\0\0\1\1", 8) || !has(mout, mlen, "\0\0\0\xff\xff\xff", 6))
		fails++, printf("FAIL png 1 bpp\n");

	/* the terminal: 8x4 cells of 8x8, a cell row is a byte */
	memset(px, 0, sizeof(px));
	ux_vt_init(&v, &f, 8);
	ux_vt_write(&v, "\nAB", 3);
	ux_vt_cursor(&v, 1);
	if (v.cols != 8 || v.rows != 4 || px[64] != ux_font8x8['A' * 8] || px[64 + 7 * 8] != ux_font8x8['A' * 8 + 7] ||
	    ux_gfx_get(&f, 16, 15) != 1)
		fails++, printf("FAIL vt 1 bpp\n");
	ux_vt_write(&v, "\x1b[47;30mC", 9);
	if (px[64 + 2] != (uint8_t)~ux_font8x8['C' * 8])
		fails++, printf("FAIL vt 1 bpp inverse\n");
	/* a width which is not whole bytes: no terminal, nothing drawn */
	ux_fb_init(&f, px, 60, 32, 1, pal, NULL, NULL);
	memset(px, 0, sizeof(px));
	ux_vt_init(&v, &f, 8);
	ux_vt_write(&v, "hello", 5);
	ux_vt_cursor(&v, 1);
	if (count_px(&f, 1))
		fails++, printf("FAIL vt 1 bpp odd width\n");
}

/* the pixels of w x h at x,y compared to a picture ('#' lit) */
static int same(const struct ux_fb *f, int x, int y, const char *const *pic, int w, int h)
{
	int i, j, ok = 1;

	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			if (ux_gfx_get(f, x + i, y + j) != (pic[j][i] == '#'))
				ok = 0;
	if (!ok)
		for (j = 0; j < h; j++, putchar('\n'))
			for (i = 0; i < w; i++)
				putchar(ux_gfx_get(f, x + i, y + j) ? '#' : '.');
	return ok;
}

/* a button pressed at 0 and polled every 10 ms along a script of levels
 * (one per poll): the events by name, joined by spaces
 */
static void deb_run(const char *what, const char *levels, int repeat_ms, const char *want)
{
	struct ux_deb b;
	char got[256];
	unsigned long t = 1000;
	int n = 0, e;

	ux_deb_init(&b, 0);
	b.repeat_ms = repeat_ms;
	got[0] = 0;
	for (; *levels; levels++, t += 10) {
		e = ux_deb_poll(&b, *levels - '0', t);
		if (e != UX_DEB_NONE && n < 200)
			n += snprintf(got + n, sizeof(got) - n, "%s%s", n ? " " : "", ux_deb_name(e));
	}
	check(what, got, n, want);
}

/* the key/value store of the Unix platform, in a file of the test */
static int kv_count(void *arg, const char *key)
{
	(void)key;
	++*(int *)arg;
	return 0;
}

/* the names joined by spaces */
static int kv_cat(void *arg, const char *name)
{
	char *s = arg;

	if (*s)
		strcat(s, " ");
	strcat(s, name);
	return 0;
}

/* an echo request and the replies it accepts */
static void icmp_checks(void)
{
	uint8_t q[UX_ICMP_LEN], r[20 + UX_ICMP_LEN];
	uint32_t sum = 0;
	int i;

	ux_icmp_echo(q, 0x1234, 7);
	for (i = 0; i < UX_ICMP_LEN; i += 2)
		sum += q[i] << 8 | q[i + 1];
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	check("icmp sum", "", sum == 0xffff && q[0] == 8 ? 0 : -1, "");
	/* the reply: type 0, same id and seq, after an IPv4 header or not */
	memset(r, 0, 20);
	r[0] = 0x45;
	memcpy(r + 20, q, UX_ICMP_LEN);
	r[20] = 0;
	check("icmp reply", "", ux_icmp_reply(r, sizeof(r), 0x1234, 7) &&
	      ux_icmp_reply(r + 20, UX_ICMP_LEN, 0x1234, 7) &&
	      ux_icmp_reply(r + 20, UX_ICMP_LEN, -1, 7) ? 0 : -1, "");
	check("icmp other", "", !ux_icmp_reply(r, sizeof(r), 0x1234, 8) &&
	      !ux_icmp_reply(r, sizeof(r), 0x1235, 7) &&
	      !ux_icmp_reply(q, UX_ICMP_LEN, 0x1234, 7) ? 0 : -1, "");
}

static void kv_checks(void)
{
	char ns[64] = "";
	char b[16];
	int n = 0;

	setenv("ESPUX_KV", "/tmp/espux-kv-test", 1);
	unlink("/tmp/espux-kv-test");
	check("kv unset", b, ux_kv_get("a", "k", b, sizeof(b)) == UX_ENOENT ? -1 : 0, NULL);
	ux_kv_set("a", "k", "one");
	ux_kv_set("a", "kk", "two words");
	ux_kv_set("ab", "k", "other");
	ux_kv_set("a", "k", "1");
	check("kv get", b, ux_kv_get("a", "k", b, sizeof(b)) == UX_OK ? (int)strlen(b) : -1, "1");
	check("kv kk", b, ux_kv_get("a", "kk", b, sizeof(b)) == UX_OK ? (int)strlen(b) : -1, "two words");
	check("kv 2big", b, ux_kv_get("a", "kk", b, 4) == UX_E2BIG ? -1 : 0, NULL);
	check("kv ns", b, ux_kv_get("ab", "k", b, sizeof(b)) == UX_OK ? (int)strlen(b) : -1, "other");
	ux_kv_list("a", kv_count, &n);
	check("kv list", "", n == 2 ? 0 : -1, "");
	/* each namespace once, in the file's order */
	n = ux_kv_list(NULL, kv_cat, ns);
	check("kv list ns", ns, n == 2 ? (int)strlen(ns) : -1, "a ab");
	check("kv del", "", ux_kv_del("a", "k") == UX_OK && ux_kv_del("a", "k") == UX_ENOENT ? 0 : -1, "");
	check("kv del ns", "", ux_kv_del("a", NULL) == UX_OK &&
	      ux_kv_get("a", "kk", b, sizeof(b)) == UX_ENOENT &&
	      ux_kv_get("ab", "k", b, sizeof(b)) == UX_OK ? 0 : -1, "");
	unlink("/tmp/espux-kv-test");
}

static void deb_checks(void)
{
	char l[400];

	/* nothing pressed, nothing seen */
	deb_run("deb idle", "1111111111", 200, "");
	/* a tap seen by one poll counts: pressed at once, released after
	 * 30 ms up
	 */
	deb_run("deb tap", "1101111111", 200, "press release");
	/* 20 ms up: not released yet */
	deb_run("deb tap at", "1011", 200, "press");
	/* bounces at the press and the release: one press */
	deb_run("deb bouncy", "11010000000000100111111111", 200, "press release");
	/* up for 20 ms between two taps: one press; for 30 ms: two */
	deb_run("deb join", "1011011111", 200, "press release");
	deb_run("deb two", "10111011111", 200, "press release press release");
	/* 1 s held: long, then repeats every 200 ms, released: stop */
	memset(l, '0', 160);
	memcpy(l + 160, "11111111", 9);
	deb_run("deb long", l, 200, "press long repeat repeat repeat stop");
	/* no repeat */
	deb_run("deb norepeat", l, 0, "press long stop");
}

/* 7-segment characters: iot-alarm's doc/digits.txt pixel for pixel */
static void seg7_checks(void)
{
	static const char *const eight[25] = {
		"..########..", ".##########.", "############", "###......###",
		"###......###", "###......###", "###......###", "###......###",
		"###......###", "############", ".##########.", "############",
		"###......###", "###......###", "###......###", "###......###",
		"###......###", "###......###", "############", ".##########.",
		"..########..", "............", "..########..", ".##########.",
		"..########..",
	};
	static const char *const colon[25] = {
		"............", "............", "............", "....###.....",
		"...#####....", "...#####....", "...#####....", "....###.....",
		"............", "............", "............", "....###.....",
		"...#####....", "...#####....", "...#####....", "....###.....",
		"............", "............", "............", "............",
		"............", "............", "............", "............",
		"............",
	};
	static const char *const one[21] = {
		"............", "..........#.", ".........###", ".........###",
		".........###", ".........###", ".........###", ".........###",
		".........###", ".........###", "..........#.", ".........###",
		".........###", ".........###", ".........###", ".........###",
		".........###", ".........###", ".........###", "..........#.",
		"............",
	};
	static uint8_t px[128 * 32 / 8];
	uint32_t pal[2];
	struct ux_seg7_dim d;
	struct ux_fb f;
	int x;

	ux_fb_init(&f, px, 128, 32, 1, pal, NULL, NULL);
	ux_fb_palette_default(&f);
	ux_seg7_dim(0, &d);
	if (d.w != 12 || d.h != 21 || d.uh != 25 || d.adv != 13)
		fails++, printf("FAIL seg7 dim %d %d %d %d\n", d.w, d.h, d.uh, d.adv);
	ux_seg7_dim(UX_SEG7_SIZE(36, 12), &d);
	if (d.w != 48 || d.h != 84 || d.uh != 100 || d.adv != 52)
		fails++, printf("FAIL seg7 dim big %d %d %d %d\n", d.w, d.h, d.uh, d.adv);

	memset(px, 0, sizeof(px));
	x = ux_seg7_str(&f, 1, 2, "8:1\xc2\xb0", 0, 1, -1, 0);
	if (x != 1 + 4 * 13)
		fails++, printf("FAIL seg7 str advance %d\n", x);
	if (!same(&f, 1, 2, eight, 12, 25))
		fails++, printf("FAIL seg7 '8' underlined\n");
	if (!same(&f, 14, 2, colon, 12, 25))
		fails++, printf("FAIL seg7 ':'\n");
	if (!same(&f, 27, 2, one, 12, 21))
		fails++, printf("FAIL seg7 '1'\n");
	/* the degree sign is the upper square: segments 0, 1, 5, 6 */
	if (ux_gfx_get(&f, 40 + 5, 2) != 1 || ux_gfx_get(&f, 40 + 5, 2 + 12) != 0 ||
	    ux_gfx_get(&f, 40 + 5, 2 + 10) != 1 || ux_gfx_get(&f, 40, 2 + 15) != 0)
		fails++, printf("FAIL seg7 degree\n");
	/* a cell cleared to bg: the underline of '_' shows where '8' was */
	ux_seg7_char(&f, 1, 2, '_', 0, 1, 0, 0);
	if (count_px(&f, 1) == 0 || ux_gfx_get(&f, 1 + 5, 2) != 0 || ux_gfx_get(&f, 1 + 5, 2 + 20) != 1 ||
	    ux_gfx_get(&f, 1 + 5, 2 + 23) != 0)
		fails++, printf("FAIL seg7 bg\n");
	/* the hex letters of both cases alike, the dot at the bottom */
	if (ux_seg7_segs('b') != ux_seg7_segs('B') || ux_seg7_segs('E') != 0x79 || ux_seg7_segs('K') != 0)
		fails++, printf("FAIL seg7 segs\n");
	memset(px, 0, sizeof(px));
	ux_seg7_char(&f, 0, 0, '.', 0, 1, -1, 0);
	if (count_px(&f, 1) != 21 || ux_gfx_get(&f, 5, 20) != 1 || ux_gfx_get(&f, 5, 15) != 0)
		fails++, printf("FAIL seg7 '.'\n");
}

/* an SSD1306 on a mock I2C bus: its RAM, its addressing window */
static uint8_t oram[8][128], ocmd[64];
static int oaddr, onc, omax, ox0, ox1, op0, op1, ox, op, onxfer, odata;

static ux_err_t mock_xfer(int addr, const void *w, int wn, void *r, int rn)
{
	const uint8_t *b = w;
	int i, n;

	(void)r;
	oaddr = addr;
	onxfer++;
	if (wn > omax)
		omax = wn;
	if (rn || wn < 2)
		return UX_EINVAL;
	if (b[0] == 0x40) {
		/* horizontal addressing: across the window, then down */
		for (i = 1; i < wn; i++, odata++) {
			oram[op][ox] = b[i];
			if (++ox > ox1) {
				ox = ox0;
				if (++op > op1)
					op = op0;
			}
		}
		return UX_OK;
	}
	if (b[0] != 0x00)
		return UX_EIO;
	for (i = 1; i < wn; i += n) {
		n = 1;
		if (onc < (int)sizeof(ocmd))
			ocmd[onc++] = b[i];
		if (b[i] == 0x21 || b[i] == 0x22) {
			if (i + 2 >= wn)
				return UX_EIO;
			if (b[i] == 0x21)
				ox = ox0 = b[i + 1], ox1 = b[i + 2];
			else
				op = op0 = b[i + 1], op1 = b[i + 2];
			n = 3;
		} else if (b[i] == 0x20 || b[i] == 0x81 || b[i] == 0x8d || b[i] == 0xa8 ||
		           (b[i] >= 0xd3 && b[i] <= 0xdb)) {
			if (onc < (int)sizeof(ocmd) && i + 1 < wn)
				ocmd[onc++] = b[i + 1];
			n = 2;
		}
	}
	return UX_OK;
}

/* cmd followed by arg in the commands received (arg < 0: alone) */
static int got_cmd(int cmd, int arg)
{
	int i;

	for (i = 0; i < onc; i++)
		if (ocmd[i] == cmd && (arg < 0 || (i + 1 < onc && ocmd[i + 1] == arg)))
			return 1;
	return 0;
}

static void oled_checks(void)
{
	static uint8_t px[128 * 32 / 8];
	uint32_t pal[2];
	struct ux_oled_cfg cfg = { .w = 128, .h = 32, .xfer = mock_xfer };
	struct ux_oled o;
	struct ux_fb f;
	int x, p, k, ok;

	memset(oram, 0xa5, sizeof(oram));
	if (ux_oled_open(&o, &cfg) != UX_OK || oaddr != 0x3c || omax > 33 ||
	    !got_cmd(0xa8, 31) || !got_cmd(0xda, 0x02) || !got_cmd(0x8d, 0x14) || !got_cmd(0x20, 0x00) ||
	    !got_cmd(0xa1, -1) || !got_cmd(0xc8, -1) || ocmd[0] != 0xae || ocmd[onc - 1] != 0xaf)
		fails++, printf("FAIL oled open\n");
	for (ok = 1, p = 0; p < 8; p++)
		for (x = 0; x < 128; x++)
			ok &= !oram[p][x];
	if (!ok)
		fails++, printf("FAIL oled RAM not cleared\n");
	if (ux_oled_fb_init(&o, &f, px, pal) != UX_OK || f.bpp != 1 || f.w != 128 || f.h != 32)
		fails++, printf("FAIL oled fb_init\n");
	ux_fb_flush(&f);        /* nothing changed: nothing sent */
	onxfer = odata = 0;
	ux_fb_flush(&f);
	if (onxfer)
		fails++, printf("FAIL oled empty flush\n");

	/* "12:34" from x 30: the RAM must hold the framebuffer's columns */
	ux_seg7_str(&f, 30, 2, "12:34", 0, 1, -1, 2);
	ux_fb_flush(&f);
	for (ok = 1, p = 0; p < 4; p++)
		for (x = 0; x < 128; x++) {
			int v = 0;

			for (k = 0; k < 8; k++)
				v |= ux_gfx_get(&f, x, p * 8 + k) << k;
			ok &= oram[p][x] == v;
		}
	/* within the 5 characters (64 columns) on 4 pages */
	if (!ok || !odata || odata > 64 * 4 || o.err != UX_OK || omax > 33 || oram[4][0] != 0)
		fails++, printf("FAIL oled flush (%d bytes)\n", odata);
	/* a pixel at the bottom: one page, one column */
	odata = 0;
	ux_gfx_pset(&f, 127, 31, 1);
	ux_fb_flush(&f);
	if (odata != 1 || oram[3][127] != 0x80 || ox0 != 127 || op0 != 3)
		fails++, printf("FAIL oled pixel %d %02x\n", odata, oram[3][127]);

	/* 64x32 at column 32, rotated: the window moves */
	cfg.w = 64;
	cfg.col_ofs = 32;
	cfg.flip = 1;
	onc = 0;
	if (ux_oled_open(&o, &cfg) != UX_OK || !got_cmd(0xda, 0x12) || !got_cmd(0xa0, -1) || !got_cmd(0xc0, -1))
		fails++, printf("FAIL oled 64x32 open\n");
	ux_oled_fb_init(&o, &f, px, pal);
	ux_gfx_pset(&f, 0, 0, 1);
	ux_fb_flush(&f);
	if (oram[0][32] != 1 || ox0 != 32)
		fails++, printf("FAIL oled 64x32 column offset\n");
	onc = 0;
	if (ux_oled_contrast(&o, 100) != UX_OK || !got_cmd(0x81, 255) || ux_oled_power(&o, 0) != UX_OK ||
	    !got_cmd(0xae, -1) || ux_oled_contrast(&o, 101) != UX_EINVAL)
		fails++, printf("FAIL oled contrast/power\n");
	cfg.w = 104;           /* past column 127 at offset 32 */
	if (ux_oled_open(&o, &cfg) != UX_EINVAL)
		fails++, printf("FAIL oled bad size\n");
	/* a 0.42" panel: 72x40 centred, with the internal reference */
	cfg.w = 72, cfg.h = 40, cfg.col_ofs = 28, cfg.flip = 0, cfg.iref = 1;
	if (ux_oled_open(&o, &cfg) != UX_OK || !got_cmd(0xa8, 39) || !got_cmd(0xad, 0x30) ||
	    !got_cmd(0xda, 0x12))
		fails++, printf("FAIL oled 72x40\n");
	cfg.h = 36;
	if (ux_oled_open(&o, &cfg) != UX_EINVAL)
		fails++, printf("FAIL oled bad height\n");
	cfg.h = 32, cfg.iref = 0;
	/* no bus on Unix */
	cfg.w = 128, cfg.col_ofs = 0, cfg.xfer = NULL;
	if (ux_oled_open(&o, &cfg) != UX_ENOTSUP)
		fails++, printf("FAIL oled no bus\n");
}

/* a DS1307/DS3231 on a mock bus: its registers, a pointer set by writes */
static uint8_t rreg[64];
static int rptr;

static ux_err_t rtc_xfer(int addr, const void *w, int wn, void *r, int rn)
{
	const uint8_t *b = w;
	int i;

	if (addr != 0x68)
		return UX_EIO;
	if (wn) {
		rptr = b[0];
		for (i = 1; i < wn; i++)
			rreg[(rptr + i - 1) & 63] = b[i];
	}
	for (i = 0; i < rn; i++)
		((uint8_t *)r)[i] = rreg[(rptr + i) & 63];
	return UX_OK;
}

static ux_err_t rtc_none(int addr, const void *w, int wn, void *r, int rn)
{
	(void)addr, (void)w, (void)wn, (void)r, (void)rn;
	return UX_EIO;
}

/* the HD44780 behind a mock PCF8574: the instructions decoded from the
 * nibbles taken on E's falling edges, as "c28 c0c d48 d69" in hd_log
 */
static char hd_log[2048];
static int hd_len, hd_half, hd_hi, hd_prev, hd_last, hd_addr, hd_fail;

static ux_err_t hd_xfer(int addr, const void *w, int wn, void *r, int rn)
{
	const uint8_t *b = w;
	int i, rs;

	(void)r, (void)rn;
	hd_addr = addr;
	if (hd_fail)
		return UX_EIO;
	for (i = 0; i < wn; i++) {
		hd_last = b[i];
		if ((hd_prev & 0x04) && !(b[i] & 0x04)) {
			rs = b[i] & 1;
			if (!hd_half)
				hd_hi = b[i] >> 4;
			else if (hd_len < (int)sizeof(hd_log) - 8)
				hd_len += snprintf(hd_log + hd_len, sizeof(hd_log) - hd_len, "%s%c%02x",
				                   hd_len ? " " : "", rs ? 'd' : 'c', hd_hi << 4 | b[i] >> 4);
			hd_half ^= 1;
		}
		hd_prev = b[i];
	}
	return UX_OK;
}

static void hd_check(const char *what, ux_err_t e, const char *want)
{
	if (e || strcmp(hd_log, want))
		fails++, printf("FAIL hd44780 %s: %d \"%s\"\n", what, e, hd_log);
	hd_len = 0;
	hd_log[0] = 0;
}

static void test_hd44780(void)
{
	struct ux_hd_cfg c = { UX_HD_I2C, { 0 }, 0, 16, 2, NULL, hd_xfer }, r;
	static const uint8_t heart[8] = { 0, 10, 31, 31, 14, 4, 0, 0 };
	ux_err_t e;

	/* the three 0x3 and the 0x2 alone, then 0x28: decoded as pairs
	 * "33" "32" "28"
	 */
	e = ux_hd_open(&c);
	hd_check("open", e, "c33 c32 c28 c0c c06 c01");
	if (hd_addr != 0x27 || !(hd_last & 0x08))
		fails++, printf("FAIL hd44780 addr %x / backlight %x\n", hd_addr, hd_last);
	hd_check("print", ux_hd_print(3, 1, "Hi", 2), "cc3 d48 d69");
	hd_check("cut", ux_hd_print(14, 0, "abcd", 4), "c8e d61 d62");
	hd_check("beyond", ux_hd_print(16, 0, "x", 1), "");
	if (ux_hd_print(0, 2, "x", 1) != UX_EINVAL)
		fails++, printf("FAIL hd44780 line 2 of 2\n");
	hd_check("cursor", ux_hd_cursor(5, 0, 2), "c0d c85");
	hd_check("glyph", ux_hd_glyph(1, heart),
	         "c48 d00 d0a d1f d1f d0e d04 d00 d00 c80");
	hd_check("clear", ux_hd_clear(), "c01");
	e = ux_hd_backlight(0);
	if (e || (hd_last & 0x08))
		fails++, printf("FAIL hd44780 backlight off %d %x\n", e, hd_last);
	if (!ux_hd_info(&r) || r.cols != 16 || r.addr != 0x27 || strcmp(r.map, "01234567"))
		fails++, printf("FAIL hd44780 info\n");

	/* 20x4: lines 2 and 3 after 0 and 1; a PCF8574A, another map */
	c.cols = 20, c.rows = 4, c.addr = 0x3f;
	hd_check("open 20x4", ux_hd_open(&c), "c33 c32 c28 c0c c06 c01");
	hd_check("line 2", ux_hd_print(0, 2, "A", 1), "c94 d41");
	hd_check("line 3", ux_hd_print(1, 3, "B", 1), "cd5 d42");
	c.rows = 1, c.cols = 40;
	hd_check("open 40x1", ux_hd_open(&c), "c33 c32 c20 c0c c06 c01");

	/* errors */
	c.rows = 4;
	if (ux_hd_open(&c) != UX_EINVAL || ux_hd_info(NULL))
		fails++, printf("FAIL hd44780 40x4 accepted\n");
	c.rows = 3, c.cols = 16;
	if (ux_hd_open(&c) != UX_EINVAL)
		fails++, printf("FAIL hd44780 3 lines accepted\n");
	c.rows = 2, c.map = "0123456";
	if (ux_hd_open(&c) != UX_EINVAL)
		fails++, printf("FAIL hd44780 short map accepted\n");
	c.map = "00234567";
	if (ux_hd_open(&c) != UX_EINVAL)
		fails++, printf("FAIL hd44780 map twice the same bit\n");
	c.map = NULL, hd_fail = 1;
	if (ux_hd_open(&c) != UX_EIO || ux_hd_print(0, 0, "x", 1) != UX_EBUSY)
		fails++, printf("FAIL hd44780 no chip\n");
	hd_fail = 0, hd_len = 0, hd_log[0] = 0;
	c.bus = UX_HD_GPIO;
	if (ux_hd_open(&c) != UX_ENOTSUP)
		fails++, printf("FAIL hd44780 GPIO on Unix\n");
}

static void test_rtc(void)
{
	long long t = 0;
	/* 2026-11-30 23:59:58 UTC, a Monday */
	const long long t0 = 1796083198LL;
	static const uint8_t power_on[7] = { 0x80, 0, 0, 1, 1, 1, 0 };

	if (ux_rtc_write(rtc_xfer, t0) || rreg[0] != 0x58 || rreg[1] != 0x59 || rreg[2] != 0x23 ||
	    rreg[3] != 2 || rreg[4] != 0x30 || rreg[5] != 0x11 || rreg[6] != 0x26)
		fails++, printf("FAIL rtc write %02x %02x %02x %d %02x %02x %02x\n", rreg[0], rreg[1],
		                rreg[2], rreg[3], rreg[4], rreg[5], rreg[6]);
	if (ux_rtc_read(rtc_xfer, &t) || t != t0)
		fails++, printf("FAIL rtc read %lld\n", t);
	/* 12-hour mode: 11:59:58 PM */
	rreg[2] = 0x40 | 0x20 | 0x11;
	if (ux_rtc_read(rtc_xfer, &t) || t != t0)
		fails++, printf("FAIL rtc 12h %lld\n", t);
	rreg[2] = 0x40 | 0x12;          /* 12:59:58 AM */
	if (ux_rtc_read(rtc_xfer, &t) || t != t0 - 23 * 3600)
		fails++, printf("FAIL rtc 12am %lld\n", t);
	/* a leap day, then the chips' state at power on: not set */
	if (ux_rtc_write(rtc_xfer, 1709208000LL) || rreg[4] != 0x29 || rreg[5] != 0x02 ||
	    ux_rtc_read(rtc_xfer, &t) || t != 1709208000LL)
		fails++, printf("FAIL rtc leap day\n");
	memcpy(rreg, power_on, 7);
	if (ux_rtc_read(rtc_xfer, &t) != UX_ENOENT)
		fails++, printf("FAIL rtc halted\n");
	rreg[0] = 0;
	if (ux_rtc_read(rtc_xfer, &t) != UX_ENOENT)
		fails++, printf("FAIL rtc 2000\n");
	if (ux_rtc_write(rtc_xfer, 946684799LL) != UX_EINVAL || ux_rtc_write(rtc_xfer, 4102444800LL) != UX_EINVAL ||
	    ux_rtc_read(rtc_none, &t) != UX_EIO)
		fails++, printf("FAIL rtc errors\n");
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
	gfx1_checks();
	seg7_checks();
	deb_checks();
	kv_checks();
	icmp_checks();
	mqtt_checks();
	oled_checks();
	httpd_check("GET /pic.png?t=1 HTTP/1.1\r\nHost: x\r\n\r\n", 200, "Content-Type: image/png\r\nContent-Length: 5\r\n\r\nhello");
	httpd_check("GET /p%69c.png HTTP/1.0\r\n\r\n", 200, "\r\n\r\nhello");
	httpd_check("HEAD /pic.png HTTP/1.0\r\n\r\n", 200, "Content-Length: 5\r\n\r\n");
	httpd_check("GET /d HTTP/1.0\r\n\r\n", 200, "text/html");
	httpd_check("GET /none HTTP/1.0\r\n\r\n", 404, "404 Not Found");
	httpd_check("GET /d/../pic.png HTTP/1.0\r\n\r\n", 404, "Not found");
	httpd_check("POST /pic.png HTTP/1.0\r\n\r\n", 405, "405");
	httpd_check("GET /pic.png\r\n", 200, "hello");
	httpd_check("", -1, "");
	http_client_checks();
	hroot = "";
	httpd_check("GET /pic.png HTTP/1.0\r\n\r\n", 200, "hello");
	httpd_check("GET / HTTP/1.0\r\n\r\n", 200, "text/html");
	{
		struct ux_httpd h = { h_recv, h_send, NULL, NULL, NULL, NULL, "", NULL };
		char path[16], query[16];
		int hd, r;

		hreq = "GET /a%20b?x=1&y HTTP/1.1\r\nHost: z\r\n\r\n", hpos = 0, hlen = 0, hout[0] = 0;
		r = ux_httpd_request(&h, 0, path, sizeof(path), query, sizeof(query), &hd);
		if (r || strcmp(path, "/a b") || strcmp(query, "x=1&y") || hd || hlen) {
			printf("FAIL httpd request: %d '%s' '%s' %d '%s'\n", r, path, query, hd, hout);
			fails++;
		}
		hreq = "HEAD /x HTTP/1.0\r\n\r\n", hpos = 0;
		r = ux_httpd_request(&h, 0, path, sizeof(path), query, sizeof(query), &hd);
		if (r || strcmp(path, "/x") || *query || !hd) {
			printf("FAIL httpd request HEAD: %d '%s' '%s' %d\n", r, path, query, hd);
			fails++;
		}
		hreq = "GET /0123456789abcdef HTTP/1.0\r\n\r\n", hpos = 0;
		r = ux_httpd_request(&h, 0, path, sizeof(path), query, sizeof(query), &hd);
		if (r != 414 || !strstr(hout, "414")) {
			printf("FAIL httpd request long: %d '%s'\n", r, hout);
			fails++;
		}
		hlen = 0, hout[0] = 0;
		r = ux_httpd_head(&h, 0, 404, "text/html", -1);
		if (r || strncmp(hout, "HTTP/1.0 404 Not Found\r\n", 24) || strstr(hout, "Length") ||
		    !strstr(hout, "Content-Type: text/html\r\n\r\n")) {
			printf("FAIL httpd head: %d '%s'\n", r, hout);
			fails++;
		}
	}
	hpage = 1;
	httpd_check("GET /t?a=1&b=%20 HTTP/1.0\r\n\r\n", 200,
	            "Content-Type: application/json\r\nContent-Length: 26\r\n\r\n{\"p\":\"/t\",\"q\":\"a=1&b=%20\"}");
	httpd_check("GET /e HTTP/1.0\r\n\r\n", 500, "HTTP/1.0 500 Internal Server Error\r\n");
	httpd_check("HEAD /t HTTP/1.0\r\n\r\n", 200, "Content-Length: 17\r\n\r\n");
	httpd_check("GET /pic.png HTTP/1.0\r\n\r\n", 200, "hello");
	test_rtc();
	test_hd44780();
	printf(fails ? "%d FAILED\n" : "all OK\n", fails);
	return !!fails;
}
