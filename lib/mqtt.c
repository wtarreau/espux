/* SPDX-License-Identifier: MIT */
/*
 * espux - an MQTT 3.1.1 client which publishes, see espux_mqtt.h.
 */
#include <string.h>
#include "espux_mqtt.h"

#define CONNECT    0x10
#define CONNACK    0x20
#define PUBLISH    0x30
#define PUBACK     0x40
#define PINGREQ    0xc0
#define PINGRESP   0xd0
#define DISCONNECT 0xe0

void ux_mqtt_init(struct ux_mqtt *m)
{
	memset(m, 0, sizeof(*m));
	m->s = -1;
}

static void drop(struct ux_mqtt *m)
{
	if (m->s >= 0)
		m->close(m->arg, m->s);
	m->s = -1;
}

/* the fixed header: type, remaining length (1 to 4 bytes); its size */
static int fixed(uint8_t *b, int type, unsigned long len)
{
	int n = 0;

	b[n++] = type;
	do {
		b[n] = len & 0x7f;
		len >>= 7;
		if (len)
			b[n] |= 0x80;
		n++;
	} while (len);
	return n;
}

static int send_all(struct ux_mqtt *m, const void *buf, long len)
{
	return m->send(m->arg, m->s, buf, len) == len ? 0 : -1;
}

/* exactly len bytes within ms: 0, UX_ETIMEOUT, UX_EIO if closed */
static int get(struct ux_mqtt *m, uint8_t *buf, int len, int ms)
{
	int r;

	while (len > 0) {
		r = m->recv(m->arg, m->s, buf, len, ms);
		if (r == UX_ETIMEOUT)
			return r;
		if (r <= 0)
			return UX_EIO;
		buf += r;
		len -= r;
	}
	return 0;
}

/* the next packet: its type, its first 4 bytes of body (the rest
 * skipped) in b, its length in *len; < 0 as get(). ms is for it to
 * start (0 polls), the rest has 1 s more at most between bytes.
 */
static int packet(struct ux_mqtt *m, uint8_t *b, long *len, int ms)
{
	uint8_t t, c, skip[16];
	long n = 0, k;
	int r, i, sh = 0;

	if ((r = get(m, &t, 1, ms)))
		return r;
	if (ms < 1000)
		ms = 1000;
	for (i = 0; i < 4; i++, sh += 7) {
		if ((r = get(m, &c, 1, ms)))
			return r == UX_ETIMEOUT ? UX_EIO : r;
		n |= (long)(c & 0x7f) << sh;
		if (!(c & 0x80))
			break;
	}
	if (i == 4)
		return UX_EIO;
	*len = n;
	k = n < 4 ? n : 4;
	if (k && get(m, b, k, ms))
		return UX_EIO;
	for (n -= k; n > 0; n -= k) {
		k = n < (long)sizeof(skip) ? n : (long)sizeof(skip);
		if (get(m, skip, k, ms))
			return UX_EIO;
	}
	return t;
}

/* waits ms for a packet of type want (the others skipped), whose first
 * bytes go to b: 0, else closed and UX_ETIMEOUT or UX_EIO
 */
static ux_err_t await(struct ux_mqtt *m, int want, uint8_t *b, int ms)
{
	long len;
	int t;

	for (;;) {
		t = packet(m, b, &len, ms);
		if (t < 0) {
			drop(m);
			return t;
		}
		if ((t & 0xf0) == want)
			return 0;
	}
}

ux_err_t ux_mqtt_connect(struct ux_mqtt *m, const char *host, int port, const char *id,
                         const char *user, const char *pass, int keepalive, int ms)
{
	uint8_t hdr[16], b[4];
	int il = strlen(id), ul = user ? strlen(user) : 0, pl = pass ? strlen(pass) : 0;
	unsigned long len;
	ux_err_t e;
	int n;

	ux_mqtt_close(m);
	m->rc = 0;
	if (il > 65535 || ul > 65535 || pl > 65535)
		return UX_E2BIG;
	m->s = m->connect(m->arg, host, port);
	if (m->s < 0) {
		m->s = -1;
		return UX_ENOENT;
	}
	/* variable header (10), then the strings of the payload */
	len = 10 + 2 + il + (user ? 2 + ul : 0) + (pass ? 2 + pl : 0);
	n = fixed(hdr, CONNECT, len);
	memcpy(hdr + n, "\0\4MQTT\4", 7);
	n += 7;
	/* clean session, user name, password */
	hdr[n++] = 0x02 | (user ? 0x80 : 0) | (pass ? 0x40 : 0);
	hdr[n++] = keepalive >> 8;
	hdr[n++] = keepalive;
	b[0] = il >> 8;
	b[1] = il;
	if (send_all(m, hdr, n) || send_all(m, b, 2) || send_all(m, id, il))
		goto lost;
	if (user) {
		b[0] = ul >> 8, b[1] = ul;
		if (send_all(m, b, 2) || send_all(m, user, ul))
			goto lost;
	}
	if (pass) {
		b[0] = pl >> 8, b[1] = pl;
		if (send_all(m, b, 2) || send_all(m, pass, pl))
			goto lost;
	}
	e = await(m, CONNACK, b, ms);
	if (e)
		return e;
	if (b[1]) {
		m->rc = b[1];
		drop(m);
		return UX_EIO;
	}
	return UX_OK;
lost:
	drop(m);
	return UX_EIO;
}

int ux_mqtt_alive(struct ux_mqtt *m)
{
	uint8_t b[4];
	long len;
	int t;

	if (m->s < 0)
		return 0;
	/* what may come unasked: a late PUBACK or PINGRESP, else a close */
	while ((t = packet(m, b, &len, 0)) >= 0)
		;
	if (t != UX_ETIMEOUT)
		drop(m);
	return m->s >= 0;
}

ux_err_t ux_mqtt_publish(struct ux_mqtt *m, const char *topic, const void *msg, long len,
                         int qos, int retain, int ms)
{
	uint8_t hdr[8], b[4];
	int tl = strlen(topic), n;
	uint16_t pid = 0;

	if (m->s < 0)
		return UX_EBUSY;
	if ((qos != 0 && qos != 1) || !tl || tl > 65535 || len < 0)
		return UX_EINVAL;
	n = fixed(hdr, PUBLISH | qos << 1 | !!retain, 2 + tl + (qos ? 2 : 0) + len);
	hdr[n++] = tl >> 8;
	hdr[n++] = tl;
	if (send_all(m, hdr, n) || send_all(m, topic, tl))
		goto lost;
	if (qos) {
		pid = ++m->pid ? m->pid : ++m->pid;
		b[0] = pid >> 8;
		b[1] = pid;
		if (send_all(m, b, 2))
			goto lost;
	}
	if (len && send_all(m, msg, len))
		goto lost;
	if (!qos)
		return UX_OK;
	/* the PUBACK of this one; older ones, late, are skipped */
	for (;;) {
		ux_err_t e = await(m, PUBACK, b, ms);

		if (e)
			return e;
		if (b[0] == pid >> 8 && b[1] == (pid & 0xff))
			return UX_OK;
	}
lost:
	drop(m);
	return UX_EIO;
}

ux_err_t ux_mqtt_ping(struct ux_mqtt *m, int ms)
{
	uint8_t b[4] = { PINGREQ, 0 };

	if (m->s < 0)
		return UX_EBUSY;
	if (send_all(m, b, 2)) {
		drop(m);
		return UX_EIO;
	}
	return await(m, PINGRESP, b, ms);
}

void ux_mqtt_close(struct ux_mqtt *m)
{
	uint8_t b[2] = { DISCONNECT, 0 };

	if (m->s < 0)
		return;
	send_all(m, b, 2);
	drop(m);
}
