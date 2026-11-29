/* SPDX-License-Identifier: MIT */
/*
 * espux - lwIP sockets, see espux_sock.h. One file for the three
 * platforms: the Wio's rpcUnified has lwIP's select() under its own name
 * and neither getaddrinfo() nor inet_aton(), so names go through
 * gethostbyname() and dotted addresses are parsed here.
 */
#include <string.h>
#include <errno.h>
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "espux_sock.h"
#include "espux_icmp.h"
#ifndef UX_WIO
#include "esp_timer.h"
#endif

#ifdef UX_WIO
#define sel lwip_select
#else
#define sel select
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* 1 if readable, 0 on timeout, < 0 on error */
static int wait_fd(int fd, int ms)
{
	struct timeval tv;
	fd_set rd;

	FD_ZERO(&rd);
	FD_SET(fd, &rd);
	tv.tv_sec = ms / 1000;
	tv.tv_usec = ms % 1000 * 1000;
	return sel(fd + 1, &rd, NULL, NULL, ms < 0 ? NULL : &tv);
}

/* a dotted address into *a (network order); 0 if s is not one */
static int dotted(const char *s, uint32_t *a)
{
	unsigned char b[4];
	int i, v;

	for (i = 0; i < 4; i++) {
		if (*s < '0' || *s > '9')
			return 0;
		for (v = 0; *s >= '0' && *s <= '9'; s++)
			if ((v = v * 10 + *s - '0') > 255)
				return 0;
		b[i] = v;
		if (i < 3 && *s++ != '.')
			return 0;
	}
	if (*s)
		return 0;
	memcpy(a, b, 4);
	return 1;
}

ux_err_t ux_resolve(const char *host, uint32_t *addr)
{
	struct hostent *he;

	if (!strcmp(host, "localhost"))
		host = "127.0.0.1";
	if (dotted(host, addr))
		return UX_OK;
	/* lwIP's gethostbyname() is reentrant enough: it serializes the
	 * requests in its own task and copies the answer
	 */
	he = gethostbyname(host);
	if (!he || !he->h_addr_list[0])
		return UX_ENOENT;
	memcpy(addr, he->h_addr_list[0], 4);
	return UX_OK;
}

#ifdef UX_WIO
ux_err_t ux_ping(const char *host, long ms, long *us)
{
	(void)host; (void)ms;
	*us = 0;
	return UX_ENOTSUP;
}
#else
ux_err_t ux_ping(const char *host, long ms, long *us)
{
	static uint16_t seq;
	struct sockaddr_in sa;
	uint8_t pkt[UX_ICMP_LEN], buf[64];
	int64_t t0, now;
	ux_err_t e;
	int s, n;

	*us = 0;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	if ((e = ux_resolve(host, (uint32_t *)&sa.sin_addr.s_addr)) != UX_OK)
		return e;
	s = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
	if (s < 0)
		return UX_EIO;
	ux_icmp_echo(pkt, 0x5578, ++seq);
	t0 = esp_timer_get_time();
	/* a send refused (no route...): no reply either */
	if (sendto(s, pkt, sizeof(pkt), 0, (struct sockaddr *)&sa, sizeof(sa)) != sizeof(pkt)) {
		close(s);
		return UX_ETIMEOUT;
	}
	/* other ICMP packets may come first: until ours or the time is out */
	e = UX_ETIMEOUT;
	for (;;) {
		now = esp_timer_get_time();
		if (now - t0 >= (int64_t)ms * 1000 ||
		    wait_fd(s, (int)(ms - (now - t0) / 1000)) <= 0)
			break;
		n = recv(s, buf, sizeof(buf), 0);
		if (n > 0 && ux_icmp_reply(buf, n, 0x5578, seq)) {
			*us = esp_timer_get_time() - t0;
			e = UX_OK;
			break;
		}
	}
	close(s);
	return e;
}
#endif

static ux_err_t sock_addr(const char *host, int port, struct sockaddr_in *sa)
{
	memset(sa, 0, sizeof(*sa));
	sa->sin_family = AF_INET;
	sa->sin_port = htons(port);
	return ux_resolve(host, (uint32_t *)&sa->sin_addr.s_addr);
}

static void fmt_addr(const struct sockaddr_in *sa, char *buf, int len, int port)
{
	const unsigned char *b = (const unsigned char *)&sa->sin_addr.s_addr;
	char t[24], *o = t;
	unsigned v[5];
	int i, n = port ? 5 : 4;

	for (i = 0; i < 4; i++)
		v[i] = b[i];
	v[4] = ntohs(sa->sin_port);
	/* no snprintf: it pulls stdio in on some libcs */
	for (i = 0; i < n; i++) {
		char d[6];
		int k = 0;

		if (i)
			*o++ = i == 4 ? ':' : '.';
		do
			d[k++] = '0' + v[i] % 10;
		while (v[i] /= 10);
		while (k)
			*o++ = d[--k];
	}
	*o = 0;
	if (len > 0) {
		strncpy(buf, t, len - 1);
		buf[len - 1] = 0;
	}
}

int ux_tcp_connect(const char *host, int port)
{
	struct sockaddr_in sa;
	int s;

	if (sock_addr(host, port, &sa))
		return UX_ENOENT;
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0)
		return UX_EIO;
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa))) {
		close(s);
		return UX_ENOENT;
	}
	return s;
}

static int bind_any(int s, int port)
{
	struct sockaddr_in sa;
	int one = 1;

	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	return bind(s, (struct sockaddr *)&sa, sizeof(sa));
}

int ux_tcp_listen(int port)
{
	int s = socket(AF_INET, SOCK_STREAM, 0);

	if (s < 0)
		return UX_EIO;
	if (bind_any(s, port) || listen(s, 2)) {
		close(s);
		return UX_EIO;
	}
	return s;
}

int ux_tcp_accept(int lsock, int ms, char *peer, int peerlen)
{
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);
	int s, r = wait_fd(lsock, ms);

	if (r == 0)
		return UX_ETIMEOUT;
	if (r < 0)
		return UX_EIO;
	s = accept(lsock, (struct sockaddr *)&sa, &sl);
	if (s < 0)
		return UX_EIO;
	if (peer)
		fmt_addr(&sa, peer, peerlen, 1);
	return s;
}

int ux_udp_open(int port)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);

	if (s < 0)
		return UX_EIO;
	if (port && bind_any(s, port)) {
		close(s);
		return UX_EIO;
	}
	return s;
}

int ux_sock_send(int s, const void *buf, int len)
{
	const char *p = buf;
	int done = 0, n;

	while (done < len) {
		n = send(s, p + done, len - done, MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return done ? done : UX_EIO;
		done += n;
	}
	return done;
}

int ux_sock_recv(int s, void *buf, int len, int ms)
{
	int r = wait_fd(s, ms);

	if (r == 0)
		return UX_ETIMEOUT;
	if (r < 0)
		return UX_EIO;
	r = recv(s, buf, len, 0);
	return r < 0 ? UX_EIO : r;
}

int ux_udp_sendto(int s, const char *host, int port, const void *buf, int len)
{
	struct sockaddr_in sa;
	int r;

	if (sock_addr(host, port, &sa))
		return UX_ENOENT;
	r = sendto(s, buf, len, 0, (struct sockaddr *)&sa, sizeof(sa));
	return r < 0 ? UX_EIO : r;
}

int ux_udp_recvfrom(int s, void *buf, int len, int ms, char *from, int fromlen, int *fport)
{
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);
	int r = wait_fd(s, ms);

	if (r == 0)
		return UX_ETIMEOUT;
	if (r < 0)
		return UX_EIO;
	r = recvfrom(s, buf, len, 0, (struct sockaddr *)&sa, &sl);
	if (r < 0)
		return UX_EIO;
	if (from)
		fmt_addr(&sa, from, fromlen, 0);
	if (fport)
		*fport = ntohs(sa.sin_port);
	return r;
}

void ux_sock_close(int s)
{
	close(s);
}
