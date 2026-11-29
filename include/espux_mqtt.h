/* SPDX-License-Identifier: MIT */
/*
 * espux - an MQTT 3.1.1 client (lib: plain C, no platform needed) which
 * only publishes, QoS 0 or 1, over the application's sockets. One
 * connection, kept open between publications so that a sensor does not
 * connect again for each value; nothing runs in the background: the
 * keepalive, if any, is up to the application (ux_mqtt_ping()).
 */
#ifndef ESPUX_MQTT_H
#define ESPUX_MQTT_H

#include <stdint.h>
#include "espux.h"

struct ux_mqtt {
	/* the application's: a connection to host:port (>= 0, < 0 if it
	 * failed), bytes received within ms (0 when closed, UX_ETIMEOUT
	 * when nothing came, < 0 on errors; ms 0 polls), bytes sent (all,
	 * or < 0 on errors), closing
	 */
	int (*connect)(void *arg, const char *host, int port);
	int (*recv)(void *arg, int s, void *buf, int len, int ms);
	int (*send)(void *arg, int s, const void *buf, int len);
	void (*close)(void *arg, int s);
	void *arg;
	int rc;                 /* the broker's refusal (CONNACK code), 0 */
	/* private */
	int s;                  /* < 0: not connected */
	uint16_t pid;
};

/* m set up (the application fills the callbacks and arg afterwards),
 * not connected
 */
void ux_mqtt_init(struct ux_mqtt *m);

/* connects to the broker and waits ms for its answer: id is the client
 * id (may be "" for one chosen by the broker), user and pass may be
 * NULL, keepalive in seconds (0: none, the broker never closes a silent
 * connection). A connection already there is closed first. UX_ENOENT
 * (no connection), UX_ETIMEOUT, UX_EIO (refused: m->rc, or not MQTT),
 * UX_E2BIG (a string over 65535 bytes)
 */
ux_err_t ux_mqtt_connect(struct ux_mqtt *m, const char *host, int port, const char *id,
                         const char *user, const char *pass, int keepalive, int ms);

/* 1 if connected, as far as can be seen without waiting: a connection
 * which the broker closed is closed here too and gives 0
 */
int ux_mqtt_alive(struct ux_mqtt *m);

/* publishes len bytes of msg on topic; qos 1 waits ms for the broker's
 * acknowledgement, qos 0 only sends. UX_EBUSY (not connected), UX_EIO
 * (lost: closed), UX_ETIMEOUT (no PUBACK: closed, the message may have
 * arrived or not), UX_EINVAL (qos not 0 or 1, empty topic)
 */
ux_err_t ux_mqtt_publish(struct ux_mqtt *m, const char *topic, const void *msg, long len,
                         int qos, int retain, int ms);

/* PINGREQ, waiting ms for PINGRESP: what keeps a connection with a
 * keepalive open, and checks it. UX_EBUSY, UX_EIO, UX_ETIMEOUT (closed)
 */
ux_err_t ux_mqtt_ping(struct ux_mqtt *m, int ms);

/* DISCONNECT, then closed; nothing if not connected */
void ux_mqtt_close(struct ux_mqtt *m);

#endif
