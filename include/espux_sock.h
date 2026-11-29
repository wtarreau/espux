/* SPDX-License-Identifier: MIT */
/*
 * espux - TCP and UDP over lwIP's sockets (IPv4), the same on ESP-IDF,
 * ESP8266_RTOS_SDK and the Wio Terminal (whose lwIP runs on the
 * RTL8720DN, behind Seeed's rpcUnified). The calls block the calling
 * task only. lwIP must be up (ux_net_init(), or the application's own
 * network setup) before the first one: on ESP-IDF a socket call without
 * it asserts.
 *
 * Sockets are lwIP's descriptors (>= 0); the calls which fail return
 * espux's codes: UX_ETIMEOUT when nothing came in time, UX_ENOENT for a
 * host which does not resolve or a connection refused, UX_EIO otherwise.
 */
#ifndef ESPUX_SOCK_H
#define ESPUX_SOCK_H

#include <stdint.h>
#include "espux.h"

#if defined(ESP_PLATFORM) || defined(UX_WIO)

#ifdef __cplusplus
extern "C" {
#endif

/* the IPv4 address of host (dotted, "localhost" or a name, through the
 * DNS) in network order into *addr
 */
ux_err_t ux_resolve(const char *host, uint32_t *addr);

/* one ICMP echo to host: *us the time to its reply; UX_ETIMEOUT after ms
 * or if it cannot be reached, UX_ENOENT if host does not resolve,
 * UX_ENOTSUP on the Wio
 */
ux_err_t ux_ping(const char *host, long ms, long *us);

/* a connected socket to host:port */
int ux_tcp_connect(const char *host, int port);

/* a socket listening on port (all addresses, 2 pending connections) */
int ux_tcp_listen(int port);

/* the next connection on lsock, waiting ms at most (< 0: forever); the
 * peer as "a.b.c.d:port" into peer if not NULL
 */
int ux_tcp_accept(int lsock, int ms, char *peer, int peerlen);

/* a UDP socket bound to port (0: any) */
int ux_udp_open(int port);

/* sends all of buf: len, or the bytes sent before an error (UX_EIO if
 * none)
 */
int ux_sock_send(int s, const void *buf, int len);

/* the bytes received, waiting ms at most (< 0: forever, 0: polls): their
 * number, 0 once the peer closed, UX_ETIMEOUT, UX_EIO
 */
int ux_sock_recv(int s, void *buf, int len, int ms);

/* a datagram to host:port: the bytes sent or a code */
int ux_udp_sendto(int s, const char *host, int port, const void *buf, int len);

/* a datagram, waiting ms at most; the sender's address ("a.b.c.d") into
 * from and its port into *fport
 */
int ux_udp_recvfrom(int s, void *buf, int len, int ms, char *from, int fromlen, int *fport);

void ux_sock_close(int s);

#ifdef __cplusplus
}
#endif

#endif
#endif
