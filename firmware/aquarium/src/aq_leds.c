/**
 * @file aq_leds.c
 * @brief WS2812 chain, see aq_leds.h. Driver use follows the keyboard firmware (ak_leds.c, Apache-2.0).
 */

#include "aq_leds.h"

#include <string.h>

#include "agentic_board_io.h"
#include "tal_api.h"
#include "tdd_pixel_ws2812.h"
#include "tdd_pixel_type.h"
#include "tdl_pixel_color_manage.h"
#include "tdl_pixel_dev_manage.h"
#include "tkl_gpio.h"

#define DEVICE_NAME  "aq_ws2812"
#define RESOLUTION   255U
#define SETTLE_MS    10U
#define OFF_HOLD_MS  200U

static PIXEL_HANDLE_T s_pixels;
static int            s_ok, s_pin_ok, s_powered;
static uint32_t       s_off_since;

static void pin_set(int on)
{
    if (s_pin_ok) {
        (void)tkl_gpio_write(AK_LED_PWR_EN_PIN, on ? TUYA_GPIO_LEVEL_HIGH : TUYA_GPIO_LEVEL_LOW);
    }
}

OPERATE_RET aq_leds_init(void)
{
    OPERATE_RET rt;
    TUYA_GPIO_BASE_CFG_T pwr = {.mode = TUYA_GPIO_PUSH_PULL, .direct = TUYA_GPIO_OUTPUT, .level = TUYA_GPIO_LEVEL_LOW};

    s_pin_ok = tkl_gpio_init(AK_LED_PWR_EN_PIN, &pwr) == OPRT_OK;
    pin_set(0);
    s_off_since = (uint32_t)tal_system_get_millisecond() - OFF_HOLD_MS;

    PIXEL_DRIVER_CONFIG_T drv = {.port = AK_WS2812_SPI_PORT, .line_seq = GRB_ORDER};
    TUYA_CALL_ERR_RETURN(tdd_ws2812_driver_register(DEVICE_NAME, &drv));
    TUYA_CALL_ERR_RETURN(tdl_pixel_dev_find(DEVICE_NAME, &s_pixels));
    PIXEL_DEV_CONFIG_T dev = {.pixel_num = AQ_LEDS_COUNT, .pixel_resolution = RESOLUTION};
    TUYA_CALL_ERR_RETURN(tdl_pixel_dev_open(s_pixels, &dev));
    s_ok = 1;
    return OPRT_OK;
}

int aq_leds_available(void)
{
    return s_ok;
}

void aq_leds_show(const uint8_t rgb[AQ_LEDS_COUNT][3])
{
    PIXEL_COLOR_T c[AQ_LEDS_COUNT];
    int           lit = 0;

    if (!s_ok) {
        return;
    }
    memset(c, 0, sizeof(c));
    for (uint32_t i = 0; i < AQ_LEDS_COUNT; i++) {
        /* over the cap: scale all three channels together, so the hue stays (a per-channel clip turns orange yellow) */
        uint32_t m = rgb[i][0] > rgb[i][1] ? rgb[i][0] : rgb[i][1];
        m          = m > rgb[i][2] ? m : rgb[i][2];
        uint32_t k = m > AQ_LED_MAX ? AQ_LED_MAX : m;
        c[i].red   = m == 0U ? 0U : (uint8_t)((uint32_t)rgb[i][0] * k / m);
        c[i].green = m == 0U ? 0U : (uint8_t)((uint32_t)rgb[i][1] * k / m);
        c[i].blue  = m == 0U ? 0U : (uint8_t)((uint32_t)rgb[i][2] * k / m);
        lit |= (c[i].red | c[i].green | c[i].blue) != 0U;
    }
    uint32_t now = (uint32_t)tal_system_get_millisecond();
    if (!lit && !s_powered) {
        return; /* already dark and off */
    }
    if (lit && !s_powered) {
        if (now - s_off_since < OFF_HOLD_MS) {
            return; /* the switch is still turning off: try again at the next call */
        }
        pin_set(1);
        s_powered = 1;
        tal_system_sleep(SETTLE_MS);
    }
    for (uint32_t i = 0; i < AQ_LEDS_COUNT; i++) {
        (void)tdl_pixel_set_single_color(s_pixels, i, 1U, &c[i]);
    }
    (void)tdl_pixel_dev_refresh(s_pixels);
    if (!lit) {
        tal_system_sleep(2); /* the dark frame has left the SPI before the switch drops */
        pin_set(0);
        s_powered   = 0;
        s_off_since = (uint32_t)tal_system_get_millisecond();
    }
}
