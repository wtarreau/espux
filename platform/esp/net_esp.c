/* SPDX-License-Identifier: MIT */
/*
 * espux - network setup: NVS, Wi-Fi station, QEMU's Ethernet, SNTP, on
 * ESP-IDF 5 and ESP8266_RTOS_SDK 3.4 (see espux_net.h).
 */
#ifdef ESP_PLATFORM
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <stdarg.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "sdkconfig.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "espux_net.h"
#if UX_ESP_IDF
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_heap_caps.h"
#if CONFIG_ETH_USE_OPENETH
#include "esp_eth.h"
#endif
#else
#include "tcpip_adapter.h"
#include "lwip/apps/sntp.h"
#include "esp_private/wifi.h"   /* esp_wifi_internal_set_log_level() */
#endif

#define GOT_IP  BIT0

static int nvs_done, net_done;
static EventGroupHandle_t ev;           /* GOT_IP */
static volatile int rejoin;             /* joins again after a loss */
static char ntp_name[64];               /* lwIP keeps the pointer */

ux_err_t ux_nvs_init(int erase)
{
	esp_err_t e;

	if (nvs_done)
		return UX_OK;
	e = nvs_flash_init();
	if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		if (!erase)
			return UX_EIO;
		nvs_flash_erase();
		e = nvs_flash_init();
	}
	if (e == ESP_ERR_NOT_FOUND)
		return UX_ENOENT;
	if (e != ESP_OK)
		return UX_EIO;
	nvs_done = 1;
	return UX_OK;
}

static void ntp_restart(void)
{
#if UX_ESP_IDF
	if (esp_sntp_enabled())
		sntp_restart();
#else
	if (sntp_enabled()) {
		sntp_stop();
		sntp_init();
	}
#endif
}

/* the address, the losses (joined again if wanted), and the clock asked
 * as soon as there is an address rather than at SNTP's next retry, up to
 * 15 seconds later
 */
static void net_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg, (void)data;
	if (base == IP_EVENT) {
		if (id == IP_EVENT_STA_GOT_IP
#if UX_ESP_IDF
		    || id == IP_EVENT_ETH_GOT_IP
#endif
		    ) {
			xEventGroupSetBits(ev, GOT_IP);
			ntp_restart();
		}
#if UX_ESP_IDF
		else if (id == IP_EVENT_STA_LOST_IP)
			xEventGroupClearBits(ev, GOT_IP);
#endif
	} else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
		xEventGroupClearBits(ev, GOT_IP);
		if (rejoin)
			esp_wifi_connect();
	}
}

ux_err_t ux_net_init(void)
{
	esp_err_t e;

	if (net_done)
		return UX_OK;
	if (!ev)
		ev = xEventGroupCreate();
	if (!ev)
		return UX_ENOMEM;
#if UX_ESP_IDF
	esp_netif_init();
#else
	tcpip_adapter_init();
#endif
	e = esp_event_loop_create_default();
	if (e != ESP_OK && e != ESP_ERR_INVALID_STATE)
		return e == ESP_ERR_NO_MEM ? UX_ENOMEM : UX_EIO;
	if (esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, net_event, NULL) != ESP_OK ||
	    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, net_event, NULL) != ESP_OK)
		return UX_ENOMEM;
	/* the application's network may be up already */
	if (ux_net_ip(0))
		xEventGroupSetBits(ev, GOT_IP);
	net_done = 1;
	return UX_OK;
}

#if !UX_ESP_IDF
static int wifi_init_done;      /* esp_wifi_init() was called here */
#endif

/* Wi-Fi's driver is initialized, by espux or by the application. On
 * the ESP8266, esp_wifi_get_mode() always succeeds, even before
 * esp_wifi_init(), so only espux's own initialization is known there
 */
static int wifi_inited(void)
{
#if UX_ESP_IDF
	wifi_mode_t m;

	return esp_wifi_get_mode(&m) == ESP_OK;
#else
	return wifi_init_done;
#endif
}

/* heap taken by Wi-Fi, measured on ESP32: 10 kB for lwIP and the event
 * loop, 25 kB (a 20 kB block among them) for esp_wifi_init(), 10 to 15 kB
 * for esp_wifi_start() and traffic
 */
#if CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP
#define WIFI_NEED   (30 * 1024)        /* esp_wifi_init() 18 kB inside */
#define WIFI_BLOCK  (12 * 1024)
#else
#define WIFI_NEED   (40 * 1024)
#define WIFI_BLOCK  (24 * 1024)
#endif
#define NET_NEED    (10 * 1024)

long ux_wifi_need(void)
{
	if (wifi_inited())
		return 0;
	return WIFI_NEED + (net_done ? 0 : NET_NEED);
}

#if !UX_ESP_IDF
/* The ESP8266 libraries print some INFO lines ("I (807790) wifi:state:
 * 0 -> 2 (b0)", "connected with...") with ets_printf() and no level at
 * all. The link wraps ets_printf (idf/espux/CMakeLists.txt): what starts
 * as those lines, in green, is dropped, the rest printed as by the SDK's
 * ets_printf(). In IRAM as that one may be: it may run with the flash
 * cache off.
 */
int ets_vprintf(const char *fmt, va_list ap);

int IRAM_ATTR __wrap_ets_printf(const char *fmt, ...)
{
	static const char info[] = "\033[0;32mI (";
	va_list ap;
	int ret, i;

#ifdef CONFIG_ETS_PRINTF_EXIT_WHEN_FLASH_RW
	extern uint8_t FlashIsOnGoing;

	if (FlashIsOnGoing)
		return -1;
#endif
	for (i = 0; info[i] && fmt[i] == info[i]; i++)
		;
	if (!info[i])
		return 0;
	va_start(ap, fmt);
	ret = ets_vprintf(fmt, ap);
	va_end(ap);
	return ret;
}
#endif

ux_err_t ux_wifi_start(void)
{
	wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
	ux_err_t r;
	esp_err_t e;

	if (!wifi_inited()) {
#if UX_ESP_IDF
		if (heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL) < (size_t)ux_wifi_need() ||
		    heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL) < WIFI_BLOCK)
			return UX_ENOMEM;
#endif
		/* failures are returned, not told on the console */
		esp_log_level_set("wifi", ESP_LOG_NONE);
		esp_log_level_set("wifi_init", ESP_LOG_NONE);
		esp_log_level_set("phy_init", ESP_LOG_NONE);
		r = ux_nvs_init(0);
		if (r == UX_OK)
			r = ux_net_init();
		if (r != UX_OK)
			return r;
#if UX_ESP_IDF
		{
			esp_netif_t *nif = esp_netif_create_default_wifi_sta();

			e = nif ? esp_wifi_init(&cfg) : ESP_ERR_NO_MEM;
			if (e != ESP_OK && nif)
				esp_netif_destroy_default_wifi(nif);
		}
#else
		e = esp_wifi_init(&cfg);
		if (e == ESP_OK) {
			wifi_init_done = 1;
			/* some of the libraries' messages are filtered by
			 * their own level, not by esp_log's tags: at INFO
			 * unless the SDK's "Wi-Fi debug log" sets it (the
			 * others, see __wrap_ets_printf() below)
			 */
#if !CONFIG_ESP8266_WIFI_DEBUG_LOG_ENABLE
			esp_wifi_internal_set_log_level(WIFI_LOG_ERROR);
#endif
		}
#endif
		if (e != ESP_OK)
			return e == ESP_ERR_NO_MEM ? UX_ENOMEM : UX_EIO;
		esp_wifi_set_mode(WIFI_MODE_STA);
	}
	e = esp_wifi_start();
	if (e != ESP_OK)
		return e == ESP_ERR_NO_MEM ? UX_ENOMEM : UX_EIO;
	return UX_OK;
}

ux_err_t ux_eth_qemu_start(void)
{
#if UX_ESP_IDF && CONFIG_ETH_USE_OPENETH
	static int started;
	esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
	eth_mac_config_t mcfg = ETH_MAC_DEFAULT_CONFIG();
	eth_phy_config_t pcfg = ETH_PHY_DEFAULT_CONFIG();
	esp_eth_handle_t eth;
	esp_eth_config_t ecfg;
	esp_netif_t *nif;
	ux_err_t r;

	if (started)
		return UX_OK;
	r = ux_net_init();
	if (r != UX_OK)
		return r;
	nif = esp_netif_new(&ncfg);
	if (!nif)
		return UX_ENOMEM;
	pcfg.autonego_timeout_ms = 100;
	ecfg = (esp_eth_config_t)ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mcfg),
	                                            esp_eth_phy_new_dp83848(&pcfg));
	if (esp_eth_driver_install(&ecfg, &eth) != ESP_OK)
		return UX_EIO;
	esp_netif_attach(nif, esp_eth_new_netif_glue(eth));
	esp_eth_start(eth);
	started = 1;
	return UX_OK;
#else
	return UX_ENOTSUP;
#endif
}

ux_err_t ux_wifi_join(const char *ssid, const char *key)
{
	wifi_config_t wc;
	wifi_mode_t m;
	esp_err_t e;
	ux_err_t r;
	int i;

	r = ux_net_init();
	if (r != UX_OK)
		return r;
	if (!wifi_inited() || esp_wifi_get_mode(&m) != ESP_OK)
		return UX_EBUSY;
	if (ssid) {
		if (!*ssid || strlen(ssid) >= sizeof(wc.sta.ssid) ||
		    (key && strlen(key) >= sizeof(wc.sta.password)))
			return UX_EINVAL;
		memset(&wc, 0, sizeof(wc));
		strcpy((char *)wc.sta.ssid, ssid);
		if (key)
			strcpy((char *)wc.sta.password, key);
	} else if (esp_wifi_get_config(WIFI_IF_STA, &wc) != ESP_OK || !wc.sta.ssid[0])
		return UX_ENOENT;
	/* an access point of the application stays up */
	if (m != WIFI_MODE_STA && m != WIFI_MODE_APSTA)
		esp_wifi_set_mode(m == WIFI_MODE_AP ? WIFI_MODE_APSTA : WIFI_MODE_STA);
	rejoin = 0;
	esp_wifi_disconnect();
	/* refused while joining: the application may be joining meanwhile */
	for (i = 0; (e = esp_wifi_set_config(WIFI_IF_STA, &wc)) != ESP_OK && i < 20; i++) {
		esp_wifi_disconnect();
		vTaskDelay(pdMS_TO_TICKS(100));
	}
	if (e != ESP_OK)
		return UX_EINVAL;
	xEventGroupClearBits(ev, GOT_IP);
	rejoin = 1;
	if (esp_wifi_connect() == ESP_ERR_WIFI_NOT_STARTED) {
		esp_wifi_start();
		esp_wifi_connect();
	}
	return UX_OK;
}

ux_err_t ux_wifi_leave(int forget)
{
	wifi_config_t wc;

	if (!wifi_inited())
		return UX_EBUSY;
	rejoin = 0;
	esp_wifi_disconnect();
	if (forget) {
		memset(&wc, 0, sizeof(wc));
		esp_wifi_set_config(WIFI_IF_STA, &wc);
	}
	if (ev)
		xEventGroupClearBits(ev, GOT_IP);
	return UX_OK;
}

ux_err_t ux_wifi_stop(void)
{
	ux_err_t r = ux_wifi_leave(0);

	if (r == UX_OK)
		esp_wifi_stop();
	return r;
}

ux_err_t ux_net_wait(long ms, ux_break_fn brk, void *arg)
{
	ux_err_t r = ux_net_init();

	if (r != UX_OK)
		return r;
	for (;;) {
		if (xEventGroupWaitBits(ev, GOT_IP, pdFALSE, pdTRUE, pdMS_TO_TICKS(ms >= 0 && ms < 100 ? ms : 100)) & GOT_IP)
			return UX_OK;
		if (brk && brk(arg))
			return UX_EINTR;
		if (ms >= 0) {
			ms -= 100;
			if (ms <= 0)
				return UX_ETIMEOUT;
		}
	}
}

uint32_t ux_net_ip(int sta)
{
#if UX_ESP_IDF
	static const char *const ifs[] = { "WIFI_STA_DEF", "ETH_DEF", "WIFI_AP_DEF" };
	esp_netif_ip_info_t ii;
	esp_netif_t *nif;
#else
	static const tcpip_adapter_if_t ifs[] = { TCPIP_ADAPTER_IF_STA, TCPIP_ADAPTER_IF_AP };
	tcpip_adapter_ip_info_t ii;
#endif
	unsigned i;

	for (i = 0; i < (sta ? 1 : sizeof(ifs) / sizeof(ifs[0])); i++) {
#if UX_ESP_IDF
		nif = esp_netif_get_handle_from_ifkey(ifs[i]);
		if (nif && esp_netif_get_ip_info(nif, &ii) == ESP_OK && ii.ip.addr)
			return ii.ip.addr;
#else
		if (tcpip_adapter_get_ip_info(ifs[i], &ii) == ESP_OK && ii.ip.addr)
			return ii.ip.addr;
#endif
	}
	return 0;
}

char *ux_ip_str(char *buf, uint32_t a)
{
	char *p = buf;
	int i, v;

	/* network order: the first byte is the lowest */
	for (i = 0; i < 4; i++, a >>= 8) {
		v = a & 255;
		if (v >= 100)
			*p++ = '0' + v / 100;
		if (v >= 10)
			*p++ = '0' + v / 10 % 10;
		*p++ = '0' + v % 10;
		*p++ = i < 3 ? '.' : 0;
	}
	return buf;
}

ux_err_t ux_wifi_info(struct ux_wifi_info *i)
{
	wifi_ap_record_t ap;
	wifi_config_t wc;

	memset(i, 0, sizeof(*i));
	if (!wifi_inited())
		return UX_EBUSY;
	if (esp_wifi_get_config(WIFI_IF_STA, &wc) == ESP_OK)
		memcpy(i->ssid, wc.sta.ssid, sizeof(i->ssid) - 1);
	i->on = rejoin;
	if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
		i->connected = 1;
		i->channel = ap.primary;
		i->rssi = ap.rssi;
	}
	return UX_OK;
}

int ux_wifi_scan(struct ux_wifi_ap *out, int max)
{
	static const char *const auth[] = {
		"open", "WEP", "WPA", "WPA2", "WPA/WPA2", "WPA2-ent", "WPA3", "WPA2/WPA3", "WAPI", "OWE"
	};
	wifi_ap_record_t *ap, t;
	uint16_t n = 0, i, j;
	esp_err_t e;

	e = esp_wifi_scan_start(NULL, true);
	if (e != ESP_OK)
		return e == ESP_ERR_WIFI_NOT_STARTED || e == ESP_ERR_WIFI_NOT_INIT ? UX_EBUSY : UX_EIO;
	esp_wifi_scan_get_ap_num(&n);
	if (n > 32)
		n = 32;
	ap = calloc(n ? n : 1, sizeof(*ap));
	if (!ap) {
		n = 0;
		esp_wifi_scan_get_ap_records(&n, NULL);     /* frees the list */
		return UX_ENOMEM;
	}
	esp_wifi_scan_get_ap_records(&n, ap);
	for (i = 1; i < n; i++)
		for (j = i; j > 0 && ap[j].rssi > ap[j - 1].rssi; j--)
			t = ap[j], ap[j] = ap[j - 1], ap[j - 1] = t;
	for (i = 0; i < n && i < max; i++) {
		memset(out[i].ssid, 0, sizeof(out[i].ssid));
		memcpy(out[i].ssid, ap[i].ssid, sizeof(out[i].ssid) - 1);
		out[i].rssi = ap[i].rssi;
		out[i].channel = ap[i].primary;
		out[i].auth = (unsigned)ap[i].authmode < sizeof(auth) / sizeof(auth[0]) ? auth[ap[i].authmode] : "?";
	}
	free(ap);
	return i;
}

ux_err_t ux_ntp_start(const char *server)
{
	if (!server || !*server || strlen(server) >= sizeof(ntp_name))
		return UX_EINVAL;
#if UX_ESP_IDF
	if (esp_sntp_enabled())
		esp_sntp_stop();
	strcpy(ntp_name, server);
	esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
	esp_sntp_setservername(0, ntp_name);
	esp_sntp_init();
#else
	if (sntp_enabled())
		sntp_stop();
	strcpy(ntp_name, server);
	sntp_setoperatingmode(SNTP_OPMODE_POLL);
	sntp_setservername(0, ntp_name);
	sntp_init();
#endif
	return UX_OK;
}

void ux_ntp_stop(void)
{
#if UX_ESP_IDF
	esp_sntp_stop();
#else
	sntp_stop();
#endif
}

ux_err_t ux_ntp_sync(long ms, ux_break_fn brk, void *arg)
{
	TickType_t t0 = xTaskGetTickCount();

	if (!ux_ntp_server() || !ux_net_ip(1))
		return UX_EBUSY;
	/* set again to COMPLETED by lwIP's SNTP when an answer comes */
	sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
	ntp_restart();
	while (sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED) {
		if (brk && brk(arg))
			return UX_EINTR;
		if (ms >= 0 && (long)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS) >= ms)
			return UX_ETIMEOUT;
		vTaskDelay(pdMS_TO_TICKS(100) ? pdMS_TO_TICKS(100) : 1);
	}
	return UX_OK;
}

const char *ux_ntp_server(void)
{
#if UX_ESP_IDF
	return esp_sntp_enabled() ? esp_sntp_getservername(0) : NULL;
#else
	return sntp_enabled() ? sntp_getservername(0) : NULL;
#endif
}

#define CLOCK_SET 1704067200LL          /* 2024-01-01 */

int ux_time_set(void)
{
	return (long long)time(NULL) >= CLOCK_SET;
}

ux_err_t ux_time_wait(long ms, ux_break_fn brk, void *arg)
{
	for (;;) {
		if (ux_time_set())
			return UX_OK;
		if (ms >= 0 && ms <= 0)
			return UX_ETIMEOUT;
		vTaskDelay(pdMS_TO_TICKS(100));
		if (brk && brk(arg))
			return UX_EINTR;
		if (ms > 0)
			ms = ms > 100 ? ms - 100 : 0;
	}
}
#endif
