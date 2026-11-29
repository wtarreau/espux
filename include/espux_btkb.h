/* SPDX-License-Identifier: MIT */
/*
 * espux - a Bluetooth Classic keyboard (the ESP32 only: the other chips
 * only have BLE). ux_btkb_pair() pairs with the nearest keyboard in
 * pairing mode; afterwards it reconnects by itself, at startup or when a
 * key is pressed on it. Its key presses become the bytes a terminal
 * would send (VT100 arrows and function keys, UTF-8 characters) with the
 * US or French layout. Other reports (e.g. a touchpad) are ignored.
 *
 * Needs, in menuconfig, "Component config / Bluetooth": Bluetooth on,
 * controller mode BR/EDR only, Bluedroid with Classic Bluetooth and the
 * HID host. The pairing is kept in the "nvs" partition.
 */
#ifndef ESPUX_BTKB_H
#define ESPUX_BTKB_H

#include "espux.h"

#if UX_ESP_IDF && CONFIG_BT_CLASSIC_ENABLED && CONFIG_BT_HID_HOST_ENABLED
#define UX_HAVE_BTKB 1

enum ux_kb_layout { UX_KB_US, UX_KB_FR };

/* starts Bluetooth in the background (it takes a moment) under the
 * device name given, and reconnects the keyboard paired if any
 */
ux_err_t ux_btkb_start(const char *name, enum ux_kb_layout layout);

/* changes the layout, or tells it */
void ux_btkb_layout(enum ux_kb_layout layout);
enum ux_kb_layout ux_btkb_get_layout(void);

/* the next byte typed, <0 if none; a key held repeats */
int ux_btkb_key(void);

/* 1 when a keyboard is connected */
int ux_btkb_connected(void);

/* 1 while Bluetooth holds its memory (until ux_btkb_unload()) */
int ux_btkb_loaded(void);

/* what ux_btkb_pair() reports while it works */
enum ux_btkb_event {
	UX_BTKB_FOUND,           /* info: the keyboard's name, maybe "" */
	UX_BTKB_TYPE,            /* info: digits to type then Enter on it */
};
typedef void (*ux_btkb_cb)(void *arg, enum ux_btkb_event ev, const char *info);

/* looks for keyboards in pairing mode for about 10 s, forgets the one
 * paired, and pairs with the nearest: UX_OK when it is connected,
 * UX_ENOENT if none was found, UX_EIO if pairing failed, UX_ETIMEOUT if
 * it did not connect, UX_EBUSY if Bluetooth is not running, UX_EINTR on
 * a break
 */
ux_err_t ux_btkb_pair(ux_btkb_cb cb, void *arg, ux_break_fn brk, void *brk_arg);

/* forgets the keyboard paired, disconnecting it */
void ux_btkb_forget(void);

/* stops the whole stack and frees its memory, the controller's static
 * part too (several tens of kB): it cannot start again before a reset.
 * *freed gets the internal RAM freed in bytes.
 */
ux_err_t ux_btkb_unload(long *freed);
#endif

#endif
