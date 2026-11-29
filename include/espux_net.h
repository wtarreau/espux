/* SPDX-License-Identifier: MIT */
/*
 * espux - network setup: NVS, the Wi-Fi station (or QEMU's Ethernet for
 * tests), its address, and the clock set by SNTP. The sockets are lwIP's
 * own, used directly. The calls also work on a network the application
 * set up itself (e32shell embedded in another firmware): they act on
 * the Wi-Fi driver and the default event loop, whoever started them.
 *
 * On the Wio Terminal (platform/wio/net_wio.cpp) the radio is the
 * RTL8720DN's, driven by Seeed's rpcWiFi, whose sockets are lwIP's API
 * too. There is no NVS: the network joined is remembered until reset,
 * and no SNTP task: the clock is asked when an address comes (in
 * ux_net_wait()), by ux_time_wait(), and again after an hour at these
 * calls; it is the C library's (settimeofday()).
 */
#ifndef ESPUX_NET_H
#define ESPUX_NET_H

#include <stdint.h>
#include "espux.h"

#if defined(ESP_PLATFORM) || defined(UX_WIO)
#define UX_HAVE_NET 1

#ifdef __cplusplus
extern "C" {
#endif

/* NVS, where Wi-Fi keeps its settings and the network joined, and the
 * Bluetooth keyboard its pairing. When it is full or holds a newer
 * format, erase (the application owns the partition) erases it, else
 * UX_EIO leaves it as it is (on the ODROID-GO it may be the launcher's).
 * UX_ENOENT without "nvs" partition.
 */
ux_err_t ux_nvs_init(int erase);

/* the network stack and the default event loop, once (kept if the
 * application created them); UX_ENOMEM
 */
ux_err_t ux_net_init(void);

/* the internal RAM which ux_wifi_start() needs, in bytes, 0 once started:
 * about 50 kB (30 kB with PSRAM taking Wi-Fi's buffers), 24 kB of them
 * in one block. A failure halfway would not give everything back.
 */
long ux_wifi_need(void);

/* the station, initialized unless the application did it, and started;
 * nothing is joined yet. UX_ENOMEM when the memory is missing (checked
 * first), UX_ENOENT without NVS, UX_EIO.
 */
ux_err_t ux_wifi_start(void);

/* QEMU's emulated Ethernet (open_eth) instead of Wi-Fi, for tests: its
 * address comes by DHCP like the station's. UX_ENOTSUP unless the
 * configuration has CONFIG_ETH_USE_OPENETH.
 */
ux_err_t ux_eth_qemu_start(void);

/* joins ssid with key (NULL or "": open network), saved by the driver
 * for the next boots, or the saved network when ssid is NULL (UX_ENOENT
 * if none). Returns at once: ux_net_wait() waits for the address. The
 * network is joined again after a loss, until ux_wifi_leave(). An access
 * point of the application stays up. UX_EBUSY if Wi-Fi is not
 * initialized, UX_EINVAL for a too long name or key.
 */
ux_err_t ux_wifi_join(const char *ssid, const char *key);

/* leaves the network, and forgets it if forget (no join at the next
 * boots); ux_wifi_stop() also stops the radio
 */
ux_err_t ux_wifi_leave(int forget);
ux_err_t ux_wifi_stop(void);

/* waits up to ms (forever if < 0) for an address on the station or the
 * Ethernet: UX_OK, UX_ETIMEOUT (still trying), UX_EINTR on a break
 */
ux_err_t ux_net_wait(long ms, ux_break_fn brk, void *arg);

/* the station's address (sta), or the first interface's which has one
 * (station, Ethernet, access point), in network order; 0 without
 */
uint32_t ux_net_ip(int sta);

/* an address as text, in at least 16 bytes; returns buf */
char *ux_ip_str(char *buf, uint32_t addr);

struct ux_wifi_info {
	char ssid[33];          /* the network to join, "" none */
	int on;                 /* joined again after a loss */
	int connected;          /* associated, then: */
	int channel, rssi;      /* dBm */
};

/* the station's state; UX_EBUSY if Wi-Fi is not initialized */
ux_err_t ux_wifi_info(struct ux_wifi_info *i);

struct ux_wifi_ap {
	char ssid[33];
	int rssi, channel;
	const char *auth;       /* "open", "WEP", "WPA2", "WPA2/WPA3"... */
};

/* the networks around, strongest first, at most max in ap (blocks for
 * about 2 s): their number, or UX_EBUSY if the station is not started,
 * UX_EIO, UX_ENOMEM
 */
int ux_wifi_scan(struct ux_wifi_ap *ap, int max);

/* the clock from server (copied), asked again at each new address and
 * every hour; replaces the previous one. The time zone (TZ) is the
 * application's.
 */
ux_err_t ux_ntp_start(const char *server);
void ux_ntp_stop(void);

/* asks the time server again now, rather than at its next period, and
 * waits up to ms (< 0: forever) for its answer to set the clock (brk,
 * when not NULL, polled meanwhile): UX_EBUSY (SNTP off, no address),
 * UX_ETIMEOUT, UX_EINTR
 */
ux_err_t ux_ntp_sync(long ms, ux_break_fn brk, void *arg);

/* the server, NULL when off */
const char *ux_ntp_server(void);

/* 1 once the clock is set (by SNTP or otherwise: after 2024) */
int ux_time_set(void);

/* waits up to ms for the clock: UX_OK, UX_ETIMEOUT, UX_EINTR */
ux_err_t ux_time_wait(long ms, ux_break_fn brk, void *arg);

#ifdef __cplusplus
}
#endif
#endif

#endif
