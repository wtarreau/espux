/* SPDX-License-Identifier: MIT */
/*
 * espux - the board's buttons, read as a bit mask (ESP-IDF only). What
 * they do (keys typed, repeat...) is up to the application. The boards
 * known: the ODROID-GO (menuconfig) and the Wio Terminal (its 5-way
 * switch gives the cross and PRESS, its top keys A, B and C from the
 * right).
 */
#ifndef ESPUX_BUTTONS_H
#define ESPUX_BUTTONS_H

#include "espux.h"

#if UX_ESP_IDF || UX_WIO
#ifdef __cplusplus
extern "C" {
#endif
enum ux_button {
	UX_BTN_UP, UX_BTN_DOWN, UX_BTN_LEFT, UX_BTN_RIGHT,
	UX_BTN_A, UX_BTN_B, UX_BTN_SELECT, UX_BTN_START,
	UX_BTN_MENU, UX_BTN_VOLUME,
	UX_BTN_C, UX_BTN_PRESS,         /* the Wio's */
	UX_BTN_NUM
};

/* sets up the buttons of the board chosen in menuconfig ("espux board")
 * and reserves their pins; UX_ENOTSUP when it has none. On the
 * ODROID-GO, the cross is read on ADC1 (GPIO34 and 35, through
 * ux_adc_unit()), the others on GPIO32, 33, 27, 39, 13 and 0.
 */
ux_err_t ux_buttons_open(void);

/* bit n (enum ux_button) set while button n is down; 0 if not open */
unsigned ux_buttons_read(void);
#ifdef __cplusplus
}
#endif
#endif
#endif
