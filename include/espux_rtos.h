/* SPDX-License-Identifier: MIT */
/*
 * espux - FreeRTOS's tasks, semaphores, queues and timers, wherever its
 * headers are: ESP-IDF and ESP8266_RTOS_SDK have them under freertos/,
 * Seeed's core for the Wio Terminal at the top (its
 * Seeed_Arduino_FreeRTOS library, also used by the Wi-Fi's rpcUnified).
 */
#ifndef ESPUX_RTOS_H
#define ESPUX_RTOS_H

#include "espux.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/timers.h"
#elif defined(UX_WIO) || defined(UX_RP2040)
#include <FreeRTOS.h>
#include <task.h>
#include <semphr.h>
#include <queue.h>
#include <timers.h>
#endif

/* the stack size of xTaskCreate() from bytes: ESP-IDF counts bytes,
 * the original FreeRTOS (the Wio's) words
 */
#ifdef ESP_PLATFORM
#define UX_STACK(bytes) (bytes)
#else
#define UX_STACK(bytes) (((bytes) + sizeof(StackType_t) - 1) / sizeof(StackType_t))
#endif

#endif
