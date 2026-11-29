/* SPDX-License-Identifier: MIT */
/*
 * espux - ICMP echo ("ping") packets, portable: the platforms send and
 * receive them on their own sockets (ux_ping() on lwIP, an ICMP socket on
 * Unix).
 */
#ifndef ESPUX_ICMP_H
#define ESPUX_ICMP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UX_ICMP_LEN 24          /* the request built: header and 16 bytes */

/* an echo request with id and seq into buf (UX_ICMP_LEN bytes) */
void ux_icmp_echo(uint8_t *buf, uint16_t id, uint16_t seq);

/* 1 if buf (len bytes, with or without its IPv4 header) is the reply to
 * the request seq, of id unless id is -1 (Linux's ICMP sockets put their
 * own)
 */
int ux_icmp_reply(const uint8_t *buf, int len, int id, uint16_t seq);

#ifdef __cplusplus
}
#endif

#endif
