/* SPDX-License-Identifier: MIT */
/*
 * espux - network setup on the Wio Terminal, see espux_net.h: the
 * RTL8720DN's station through Seeed's rpcWiFi (the chip's firmware must
 * match the library, see README), the clock by SNTP over its UDP.
 *
 * rpcWiFi runs the sketch in a FreeRTOS task: the calls block that task
 * only.
 */
#include <Arduino.h>
#include <rpcWiFi.h>
#include <WiFiUdp.h>
#include <sys/time.h>
#include <string.h>
#include "espux_net.h"

#define NTP_EVERY_MS (3600UL * 1000)    /* asked again after an hour */
#define NTP_WAIT_MS  1500               /* for an answer */
#define CLOCK_SET    1704067200L        /* 2024-01-01: the clock was set */

static int started;                     /* the station */
static int rejoin;                      /* joined again after a loss */
static char ssid_saved[33], key_saved[65];

static char ntp_name[64];               /* "" when off */
static unsigned long ntp_last;          /* port_ms() of the last answer */
static int ntp_done;                    /* an answer came */

ux_err_t ux_nvs_init(int erase)
{
	(void)erase;
	return UX_OK;
}

ux_err_t ux_net_init(void)
{
	return UX_OK;
}

long ux_wifi_need(void)
{
	return 0;
}

ux_err_t ux_wifi_start(void)
{
	if (started)
		return UX_OK;
	if (!WiFi.mode(WIFI_STA))
		return UX_EIO;
	WiFi.disconnect();
	started = 1;
	return UX_OK;
}

ux_err_t ux_eth_qemu_start(void)
{
	return UX_ENOTSUP;
}

ux_err_t ux_wifi_join(const char *ssid, const char *key)
{
	if (!started)
		return UX_EBUSY;
	if (!ssid) {
		if (!*ssid_saved)
			return UX_ENOENT;
	} else {
		if (strlen(ssid) >= sizeof(ssid_saved) || (key && strlen(key) >= sizeof(key_saved)))
			return UX_EINVAL;
		strcpy(ssid_saved, ssid);
		strcpy(key_saved, key ? key : "");
	}
	rejoin = 1;
	WiFi.setAutoReconnect(true);
	WiFi.begin(ssid_saved, *key_saved ? key_saved : NULL);
	return UX_OK;
}

ux_err_t ux_wifi_leave(int forget)
{
	rejoin = 0;
	if (started) {
		WiFi.setAutoReconnect(false);
		WiFi.disconnect();
	}
	if (forget)
		*ssid_saved = *key_saved = 0;
	return UX_OK;
}

ux_err_t ux_wifi_stop(void)
{
	ux_wifi_leave(0);
	if (started) {
		WiFi.mode(WIFI_OFF);
		started = 0;
	}
	return UX_OK;
}

uint32_t ux_net_ip(int sta)
{
	(void)sta;
	if (!started || WiFi.status() != WL_CONNECTED)
		return 0;
	return (uint32_t)WiFi.localIP();
}

char *ux_ip_str(char *buf, uint32_t addr)
{
	const uint8_t *b = (const uint8_t *)&addr;

	snprintf(buf, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
	return buf;
}

/* ---- the clock ---- */

/* one SNTP exchange: the clock set from the answer; UX_ETIMEOUT */
static ux_err_t ntp_ask(void)
{
	WiFiUDP u;
	uint8_t pkt[48];
	unsigned long t0;
	uint32_t secs;
	struct timeval tv;
	int n;

	if (!*ntp_name || !ux_net_ip(1))
		return UX_EBUSY;
	if (!u.begin(12300))
		return UX_EIO;
	memset(pkt, 0, sizeof(pkt));
	pkt[0] = 0x1b;                  /* version 3, client */
	if (!u.beginPacket(ntp_name, 123) || u.write(pkt, sizeof(pkt)) != sizeof(pkt) ||
	    !u.endPacket()) {
		u.stop();
		return UX_EIO;
	}
	t0 = millis();
	for (;;) {
		n = u.parsePacket();
		if (n >= 48 && u.read(pkt, sizeof(pkt)) == 48)
			break;
		if (millis() - t0 > NTP_WAIT_MS) {
			u.stop();
			return UX_ETIMEOUT;
		}
		delay(20);
	}
	u.stop();
	/* the transmit time, seconds since 1900 */
	secs = (uint32_t)pkt[40] << 24 | (uint32_t)pkt[41] << 16 | (uint32_t)pkt[42] << 8 | pkt[43];
	if (!secs)
		return UX_EIO;
	tv.tv_sec = secs - 2208988800UL;
	tv.tv_usec = 0;
	settimeofday(&tv, NULL);
	ntp_last = millis();
	ntp_done = 1;
	return UX_OK;
}

/* asked if never answered, or an hour after the last answer */
static void ntp_due(void)
{
	if (*ntp_name && (!ntp_done || millis() - ntp_last >= NTP_EVERY_MS))
		ntp_ask();
}

ux_err_t ux_ntp_start(const char *server)
{
	if (!server || strlen(server) >= sizeof(ntp_name))
		return UX_EINVAL;
	strcpy(ntp_name, server);
	ntp_done = 0;
	if (ux_net_ip(1))
		ntp_ask();
	return UX_OK;
}

void ux_ntp_stop(void)
{
	*ntp_name = 0;
}

ux_err_t ux_ntp_sync(long ms, ux_break_fn brk, void *arg)
{
	unsigned long t0 = millis();

	if (!*ntp_name || !ux_net_ip(1))
		return UX_EBUSY;
	/* each exchange waits NTP_WAIT_MS for its answer */
	while (ntp_ask() != UX_OK) {
		if (brk && brk(arg))
			return UX_EINTR;
		if (ms >= 0 && (long)(millis() - t0) >= ms)
			return UX_ETIMEOUT;
		delay(200);
	}
	return UX_OK;
}

const char *ux_ntp_server(void)
{
	return *ntp_name ? ntp_name : NULL;
}

int ux_time_set(void)
{
	struct timeval tv;

	ntp_due();
	gettimeofday(&tv, NULL);
	return tv.tv_sec > CLOCK_SET;
}

ux_err_t ux_time_wait(long ms, ux_break_fn brk, void *arg)
{
	unsigned long t0 = millis();

	while (!ux_time_set()) {
		if (brk && brk(arg))
			return UX_EINTR;
		if (ms >= 0 && (long)(millis() - t0) >= ms)
			return UX_ETIMEOUT;
		delay(200);
	}
	return UX_OK;
}

/* ---- the station's state ---- */

ux_err_t ux_net_wait(long ms, ux_break_fn brk, void *arg)
{
	unsigned long t0 = millis();

	while (!ux_net_ip(1)) {
		if (brk && brk(arg))
			return UX_EINTR;
		if (ms >= 0 && (long)(millis() - t0) >= ms)
			return UX_ETIMEOUT;
		delay(50);
	}
	ntp_due();
	return UX_OK;
}

ux_err_t ux_wifi_info(struct ux_wifi_info *i)
{
	if (!started)
		return UX_EBUSY;
	memset(i, 0, sizeof(*i));
	strcpy(i->ssid, ssid_saved);
	i->on = rejoin;
	i->connected = WiFi.status() == WL_CONNECTED;
	if (i->connected) {
		i->channel = WiFi.channel();
		i->rssi = WiFi.RSSI();
	}
	return UX_OK;
}

static const char *auth_name(int a)
{
	switch (a) {
	case WIFI_AUTH_OPEN:            return "open";
	case WIFI_AUTH_WEP:             return "WEP";
	case WIFI_AUTH_WPA_PSK:         return "WPA";
	case WIFI_AUTH_WPA2_PSK:        return "WPA2";
	case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
	case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-EAP";
	default:                        return "?";
	}
}

int ux_wifi_scan(struct ux_wifi_ap *ap, int max)
{
	int n, i, j, k = 0;

	if (!started)
		return UX_EBUSY;
	n = WiFi.scanNetworks();
	if (n < 0)
		return UX_EIO;
	for (i = 0; i < n; i++) {
		struct ux_wifi_ap a;
		String s = WiFi.SSID(i);

		memset(&a, 0, sizeof(a));
		strncpy(a.ssid, s.c_str(), sizeof(a.ssid) - 1);
		a.rssi = WiFi.RSSI(i);
		a.channel = WiFi.channel(i);
		a.auth = auth_name(WiFi.encryptionType(i));
		/* strongest first, the weakest dropped beyond max */
		for (j = k; j > 0 && ap[j - 1].rssi < a.rssi; j--)
			if (j < max)
				ap[j] = ap[j - 1];
		if (j < max) {
			ap[j] = a;
			if (k < max)
				k++;
		}
	}
	WiFi.scanDelete();
	return k;
}
