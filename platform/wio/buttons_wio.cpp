/* SPDX-License-Identifier: MIT */
/*
 * espux - the Wio Terminal's buttons, see espux_buttons.h: the 5-way
 * switch and the three keys on top, all active low with pull-ups.
 */
#include <Arduino.h>
#include "espux_buttons.h"
#include "espux_hw.h"

static const struct { uint8_t btn, pin; } map_[] = {
	{ UX_BTN_UP, WIO_5S_UP }, { UX_BTN_DOWN, WIO_5S_DOWN },
	{ UX_BTN_LEFT, WIO_5S_LEFT }, { UX_BTN_RIGHT, WIO_5S_RIGHT },
	{ UX_BTN_PRESS, WIO_5S_PRESS },
	{ UX_BTN_A, WIO_KEY_A }, { UX_BTN_B, WIO_KEY_B }, { UX_BTN_C, WIO_KEY_C },
};
static int open_;

#define N (sizeof(map_) / sizeof(map_[0]))

ux_err_t ux_buttons_open(void)
{
	uint64_t mask = 0;
	unsigned i;

	for (i = 0; i < N; i++) {
		pinMode(map_[i].pin, INPUT_PULLUP);
		if (map_[i].pin < 64)
			mask |= 1ULL << map_[i].pin;
	}
	ux_pin_reserve(mask);
	open_ = 1;
	return UX_OK;
}

unsigned ux_buttons_read(void)
{
	unsigned b = 0, i;

	if (!open_)
		return 0;
	for (i = 0; i < N; i++)
		if (digitalRead(map_[i].pin) == LOW)
			b |= 1u << map_[i].btn;
	return b;
}
