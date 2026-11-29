/* SPDX-License-Identifier: MIT */
/*
 * espux - a debounced push button, see espux_debounce.h.
 */
#include "espux_debounce.h"

void ux_deb_init(struct ux_deb *b, int active)
{
	b->active = !!active;
	b->stable_ms = 30;
	b->long_ms = 1000;
	b->repeat_ms = 200;
	b->raw = !b->active;
	b->down = 0;
	b->held = 0;
	b->t_raw = 0;
	b->t_next = 0;
}

enum ux_deb_event ux_deb_poll(struct ux_deb *b, int level, unsigned long now)
{
	b->raw = !!level;
	if (b->raw == b->active) {
		/* pressed: at once, however briefly; bounces only delay the
		 * release
		 */
		b->t_raw = now;
		if (!b->down) {
			b->down = 1;
			b->held = 0;
			b->t_next = now + b->long_ms;
			return UX_DEB_PRESS;
		}
	} else if (b->down && now - b->t_raw >= b->stable_ms) {
		/* released for stable_ms */
		b->down = 0;
		return b->held ? UX_DEB_STOP : UX_DEB_RELEASE;
	}
	/* the clock may wrap: compared as a signed difference */
	if (b->down && (long)(now - b->t_next) >= 0) {
		if (!b->held) {
			b->held = 1;
			b->t_next = now + b->repeat_ms;
			return UX_DEB_LONG;
		}
		if (b->repeat_ms) {
			b->t_next += b->repeat_ms;
			/* late polls give one REPEAT, not a burst */
			if ((long)(now - b->t_next) >= 0)
				b->t_next = now + b->repeat_ms;
			return UX_DEB_REPEAT;
		}
	}
	return UX_DEB_NONE;
}

const char *ux_deb_name(enum ux_deb_event e)
{
	static const char *const names[] = { "none", "press", "release", "long", "repeat", "stop" };

	return (unsigned)e < sizeof(names) / sizeof(names[0]) ? names[e] : "none";
}
