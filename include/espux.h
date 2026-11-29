/* SPDX-License-Identifier: MIT */
/*
 * espux - what all its parts share: the platform and the error codes.
 *
 * The headers do not depend on a build system: on ESP-IDF and
 * ESP8266_RTOS_SDK, ESP_PLATFORM is defined and sdkconfig.h tells the
 * chip; on the Wio Terminal (Seeed's Arduino core, SEEED_WIO_TERMINAL)
 * the network is its RTL8720DN's (platform/wio/); elsewhere (a Unix
 * build of the application), the parts which make sense there are plain
 * C.
 */
#ifndef ESPUX_H
#define ESPUX_H

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP8266
#define UX_ESP8266 1        /* ESP8266_RTOS_SDK 3.4 */
#else
#define UX_ESP_IDF 1        /* ESP-IDF 5.x: ESP32, S2, S3, C3, C6... */
#endif
#elif defined(SEEED_WIO_TERMINAL)
#define UX_WIO 1            /* Wio Terminal: SAMD51 + RTL8720DN (rpcWiFi) */
#endif

/* the result of the calls which may fail: 0 or a negative code */
typedef int ux_err_t;

#define UX_OK         0
#define UX_EINVAL    -1     /* bad argument, reserved pin */
#define UX_EBUSY     -2     /* resource not set up, busy or exhausted */
#define UX_ENOTSUP   -3     /* not on this platform */
#define UX_ETIMEOUT  -4     /* no answer at all */
#define UX_EIO       -5     /* wrong or no answer on a bus */
#define UX_ENOMEM    -6     /* out of memory */
#define UX_ENOENT    -7     /* no such partition, device or file */
#define UX_EINTR     -8     /* stopped by the break function */
#define UX_E2BIG     -9     /* result too long for the buffer given */

/* polled by the calls which wait, with its argument (a shell's context):
 * non-zero stops them (^C typed). NULL: none.
 */
typedef int (*ux_break_fn)(void *arg);

#endif
