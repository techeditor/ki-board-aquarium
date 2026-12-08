/**
 * @file aq_leds.h
 * @brief The 7 WS2812 LEDs (SPI1) with the chain power switch P18, brightness capped low.
 *
 * Power sequence as in the keyboard firmware (ak_led_power): the switch goes high, 10 ms later the first frame may be
 * sent; after an all-dark frame the switch drops, and it stays low for at least 200 ms before it rises again.
 */

#ifndef AQ_LEDS_H
#define AQ_LEDS_H

#include <stdint.h>

#include "tuya_cloud_types.h"

#define AQ_LEDS_COUNT 7U
#define AQ_LED_MAX    40U /* per channel: 7 LEDs at this level stay well under 100 mA */

OPERATE_RET aq_leds_init(void);
int         aq_leds_available(void);
/** Show 7 RGB triples (r, g, b order), the strongest channel capped at AQ_LED_MAX (the others scale with it, so the hue is kept). An all-zero frame powers the chain down. */
void aq_leds_show(const uint8_t rgb[AQ_LEDS_COUNT][3]);

#endif /* AQ_LEDS_H */
