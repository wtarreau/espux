/* SPDX-License-Identifier: MIT */
/*
 * espux - a debounced push button, as events: pressed, released after a
 * short press, held long, repeating while held, and released after a
 * long press ("stop" rather than "release", so that a release always
 * means a short press). Portable: no task, no timer, no pin access. The
 * application calls ux_deb_poll() often enough (every 10 ms or so) with
 * the pin's level and the time, from its own loop or timer.
 *
 * A press is seen at the first poll finding the button down, however
 * short: bounces and quick taps all count, since the contacts only
 * bounce once pressed. The release needs the button up for 30 ms at
 * least, so that bounces do not make a second press. "long" comes 1 s
 * after the press, then "repeat" every 200 ms until the release. A tap
 * shorter than the polls can still fall between two: ux_pin_latch()
 * catches it, see espux_hw.h.
 */
#ifndef ESPUX_DEBOUNCE_H
#define ESPUX_DEBOUNCE_H

#ifdef __cplusplus
extern "C" {
#endif

enum ux_deb_event {
	UX_DEB_NONE,            /* nothing new */
	UX_DEB_PRESS,           /* just pressed */
	UX_DEB_RELEASE,         /* released after a short press */
	UX_DEB_LONG,            /* held for long_ms */
	UX_DEB_REPEAT,          /* still held, every repeat_ms after LONG */
	UX_DEB_STOP,            /* released after LONG */
};

struct ux_deb {
	/* settings, from ux_deb_init(), which may be changed afterwards */
	int active;             /* the level when pressed (0: to ground) */
	unsigned stable_ms;     /* released that long to count (30) */
	unsigned long_ms;       /* from the press to LONG (1000) */
	unsigned repeat_ms;     /* between REPEATs, 0: none (200) */

	/* state */
	int raw;                /* the last level read */
	int down;               /* the debounced state: 1 pressed */
	int held;               /* LONG was sent */
	unsigned long t_raw;    /* when last seen pressed */
	unsigned long t_next;   /* when the next LONG or REPEAT is due */
};

/* b released, pressed at level active, with the default timings */
void ux_deb_init(struct ux_deb *b, int active);

/* the event caused by the pin being at level at now (milliseconds of a
 * clock which may wrap); one event per call, the others at the next
 */
enum ux_deb_event ux_deb_poll(struct ux_deb *b, int level, unsigned long now);

/* the name of an event: "none", "press", "release", "long", "repeat",
 * "stop"
 */
const char *ux_deb_name(enum ux_deb_event e);

#ifdef __cplusplus
}
#endif

#endif
