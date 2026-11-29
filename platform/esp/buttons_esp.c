/* SPDX-License-Identifier: MIT */
/*
 * espux - the board's buttons, see espux_buttons.h.
 */
#include "espux_buttons.h"

#if UX_ESP_IDF
#include "driver/gpio.h"
#include "espux_hw.h"

#if CONFIG_UX_BUTTONS_ODROID_GO
#include "esp_adc/adc_oneshot.h"

/* the buttons on GPIOs, all active low; the cross is on the ADC */
static const int8_t pins[UX_BTN_NUM] = { -1, -1, -1, -1, 32, 33, 27, 39, 13, 0, -1, -1 };

static adc_oneshot_unit_handle_t adc;

ux_err_t ux_buttons_open(void)
{
	adc_oneshot_chan_cfg_t chan = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
	uint64_t mask = 1ULL << 34 | 1ULL << 35;
	int i;

	if (adc)
		return UX_OK;
	for (i = 0; i < UX_BTN_NUM; i++) {
		if (pins[i] < 0)
			continue;
		gpio_reset_pin(pins[i]);
		gpio_set_direction(pins[i], GPIO_MODE_INPUT);
		/* GPIO39 has no pull-up, the board has one */
		gpio_set_pull_mode(pins[i], pins[i] < 34 ? GPIO_PULLUP_ONLY : GPIO_FLOATING);
		mask |= 1ULL << pins[i];
	}
	/* the unit is shared with ux_adc() */
	if (ux_adc_unit(ADC_UNIT_1, &adc) != UX_OK ||
	    adc_oneshot_config_channel(adc, ADC_CHANNEL_6, &chan) != ESP_OK ||   /* GPIO34 */
	    adc_oneshot_config_channel(adc, ADC_CHANNEL_7, &chan) != ESP_OK) {   /* GPIO35 */
		adc = NULL;
		return UX_EBUSY;
	}
	ux_pin_reserve(mask);
	return UX_OK;
}

unsigned ux_buttons_read(void)
{
	unsigned b = 0;
	int i, x = 0, y = 0;

	if (!adc)
		return 0;
	/* the cross divides the voltage: high for left/up, mid for right/down */
	if (adc_oneshot_read(adc, ADC_CHANNEL_6, &x) == ESP_OK) {
		if (x > 2048 + 1024)
			b |= 1 << UX_BTN_LEFT;
		else if (x > 1024)
			b |= 1 << UX_BTN_RIGHT;
	}
	if (adc_oneshot_read(adc, ADC_CHANNEL_7, &y) == ESP_OK) {
		if (y > 2048 + 1024)
			b |= 1 << UX_BTN_UP;
		else if (y > 1024)
			b |= 1 << UX_BTN_DOWN;
	}
	for (i = 0; i < UX_BTN_NUM; i++)
		if (pins[i] >= 0 && !gpio_get_level(pins[i]))
			b |= 1 << i;
	return b;
}
#else
ux_err_t ux_buttons_open(void)
{
	return UX_ENOTSUP;
}

unsigned ux_buttons_read(void)
{
	return 0;
}
#endif
#endif
