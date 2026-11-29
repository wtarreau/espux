/* SPDX-License-Identifier: MIT */
/*
 * espux - ICMP echo packets, see espux_icmp.h.
 */
#include <string.h>
#include "espux_icmp.h"

/* the Internet checksum of len bytes */
static uint16_t csum(const uint8_t *p, int len)
{
	uint32_t s = 0;
	int i;

	for (i = 0; i + 1 < len; i += 2)
		s += p[i] << 8 | p[i + 1];
	if (len & 1)
		s += p[len - 1] << 8;
	while (s >> 16)
		s = (s & 0xffff) + (s >> 16);
	return ~s & 0xffff;
}

void ux_icmp_echo(uint8_t *buf, uint16_t id, uint16_t seq)
{
	uint16_t c;
	int i;

	memset(buf, 0, UX_ICMP_LEN);
	buf[0] = 8;                     /* echo request, code 0 */
	buf[4] = id >> 8;
	buf[5] = id;
	buf[6] = seq >> 8;
	buf[7] = seq;
	for (i = 8; i < UX_ICMP_LEN; i++)
		buf[i] = 'a' + i - 8;
	c = csum(buf, UX_ICMP_LEN);
	buf[2] = c >> 8;
	buf[3] = c;
}

int ux_icmp_reply(const uint8_t *buf, int len, int id, uint16_t seq)
{
	/* a raw socket gives the IPv4 header first */
	if (len >= 20 && buf[0] >> 4 == 4 && (buf[0] & 15) * 4 <= len) {
		len -= (buf[0] & 15) * 4;
		buf += (buf[0] & 15) * 4;
	}
	return len >= 8 && buf[0] == 0 && buf[1] == 0 &&
	       (id < 0 || (buf[4] << 8 | buf[5]) == id) && (buf[6] << 8 | buf[7]) == seq;
}
