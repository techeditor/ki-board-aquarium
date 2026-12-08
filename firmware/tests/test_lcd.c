/* 0.4.8: start-up order of the panel (spec_lcd.c) against a fake TuyaOpen display stack (fake_sdk/).
 * After power-up the ST7789 GRAM holds random data: the panel may only be visible (display on AND backlight on) once the
 * whole GRAM has been written. The fake runs the init sequence at tdl_disp_dev_open() and, like the real
 * tdl_disp_dev_open(), switches a GPIO backlight on at CONFIG_DISPLAY_DEFAULT_BRIGHTNESS (100) right after it.
 *   firmware/tests/run.sh builds and runs it (gcc only). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agentic_board_io.h"
#include "spec_lcd.h"
#include "tuya_cloud_types.h"

#define W 320U
#define H 240U

static int s_fail;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
            s_fail++;                                                    \
        }                                                                \
    } while (0)

static const uint8_t      *s_seq;
static DISP_SPI_DEVICE_CFG_T s_cfg;
static int                 s_disp_on, s_bl, s_gram_full, s_gram_black, s_visible_garbage, s_flushes, s_bl_on_at_flush = -1;
static int                 s_dispon_at_flush = -1, s_dev;
static char                s_log[512];

static void ev(const char *e)
{
    if (strlen(s_log) + strlen(e) + 2 < sizeof(s_log)) {
        strcat(s_log, e);
        strcat(s_log, " ");
    }
    if (s_disp_on && s_bl && !s_gram_full) {
        s_visible_garbage++;
    }
}

static void cmd(uint8_t c)
{
    if (c == ST7789_DISPON) {
        s_disp_on = 1;
        if (s_dispon_at_flush < 0) {
            s_dispon_at_flush = s_flushes;
        }
        ev("DISPON");
    } else if (c == ST7789_DISPOFF) {
        s_disp_on = 0;
        ev("DISPOFF");
    } else if (c == ST7789_SWRESET) {
        s_disp_on = 0;
        ev("SWRESET");
    }
}

OPERATE_RET tkl_gpio_init(TUYA_GPIO_NUM_E pin, const TUYA_GPIO_BASE_CFG_T *cfg)
{
    if (pin == AK_LCD_BACKLIGHT_PIN) {
        s_bl = cfg->level == AK_LCD_CONTROL_ACTIVE;
        ev(s_bl ? "BL_INIT_ON" : "BL_INIT_OFF");
    }
    return OPRT_OK;
}

OPERATE_RET tkl_gpio_write(TUYA_GPIO_NUM_E pin, TUYA_GPIO_LEVEL_E level)
{
    if (pin == AK_LCD_BACKLIGHT_PIN) {
        s_bl = level == AK_LCD_CONTROL_ACTIVE;
        ev(s_bl ? "BL_ON" : "BL_OFF");
        if (s_bl && s_bl_on_at_flush < 0) {
            s_bl_on_at_flush = s_flushes;
        }
    }
    return OPRT_OK;
}

void tal_system_sleep(uint32_t ms)
{
    (void)ms;
}

OPERATE_RET tdd_disp_spi_st7789_set_init_seq(const uint8_t *init_seq)
{
    s_seq = init_seq;
    return OPRT_OK;
}

OPERATE_RET tdd_disp_spi_st7789_register(char *name, DISP_SPI_DEVICE_CFG_T *dev_cfg)
{
    (void)name;
    s_cfg = *dev_cfg;
    s_dev = 1;
    return OPRT_OK;
}

OPERATE_RET tdd_disp_spi_send_cmd(DISP_SPI_BASE_CFG_T *p_cfg, uint8_t c)
{
    CHECK(p_cfg->port == AK_LCD_SPI_PORT && p_cfg->dc_pin == AK_LCD_DC_PIN && p_cfg->cs_pin == AK_LCD_SPI_CS_PIN);
    cmd(c);
    return OPRT_OK;
}

TDL_DISP_HANDLE_T tdl_disp_find_dev(char *name)
{
    (void)name;
    return s_dev ? (TDL_DISP_HANDLE_T)&s_dev : NULL;
}

OPERATE_RET tdl_disp_dev_get_info(TDL_DISP_HANDLE_T h, TDL_DISP_DEV_INFO_T *info)
{
    (void)h;
    memset(info, 0, sizeof(*info));
    info->width  = (uint16_t)W;
    info->height = (uint16_t)H;
    return OPRT_OK;
}

OPERATE_RET tdl_disp_set_brightness(TDL_DISP_HANDLE_T h, uint8_t b)
{
    (void)h;
    if (s_cfg.bl.type == TUYA_DISP_BL_TP_GPIO) {
        (void)tkl_gpio_write(s_cfg.bl.gpio.pin, b ? s_cfg.bl.gpio.active_level
                                                  : (s_cfg.bl.gpio.active_level == TUYA_GPIO_LEVEL_HIGH ? TUYA_GPIO_LEVEL_LOW : TUYA_GPIO_LEVEL_HIGH));
    }
    return OPRT_OK;
}

/* as tdl_display_manage.c: the init sequence (count, delay, cmd, data...), then the backlight at the default brightness */
OPERATE_RET tdl_disp_dev_open(TDL_DISP_HANDLE_T h)
{
    s_gram_full = s_gram_black = 0; /* power-up: random GRAM */
    for (const uint8_t *p = s_seq; p != NULL && p[0] != 0U; p += 2U + p[0]) {
        cmd(p[2]);
    }
    if (s_cfg.bl.type == TUYA_DISP_BL_TP_GPIO) {
        TUYA_GPIO_BASE_CFG_T c = {TUYA_GPIO_PUSH_PULL, TUYA_GPIO_OUTPUT,
                                  s_cfg.bl.gpio.active_level == TUYA_GPIO_LEVEL_HIGH ? TUYA_GPIO_LEVEL_LOW : TUYA_GPIO_LEVEL_HIGH};
        (void)tkl_gpio_init(s_cfg.bl.gpio.pin, &c);
        (void)tdl_disp_set_brightness(h, 100);
    }
    return OPRT_OK;
}

TDL_DISP_FRAME_BUFF_T *tdl_disp_create_frame_buff(DISP_FB_RAM_TP_E type, uint32_t len)
{
    TDL_DISP_FRAME_BUFF_T *fb = (TDL_DISP_FRAME_BUFF_T *)calloc(1, sizeof(*fb));
    fb->type  = type;
    fb->len   = len;
    fb->frame = (uint8_t *)malloc(len);
    memset(fb->frame, 0xA5, len); /* PSRAM is not cleared either */
    return fb;
}

/* the panel task: CASET/RASET/RAMWR of the frame, then free_cb (here at once) */
OPERATE_RET tdl_disp_dev_flush(TDL_DISP_HANDLE_T h, TDL_DISP_FRAME_BUFF_T *fb)
{
    (void)h;
    if (fb->x_start == 0U && fb->y_start == 0U && fb->width == W && fb->height == H && fb->len == W * H * 2U) {
        int black = 1;
        for (uint32_t i = 0; i < fb->len; i++) {
            black &= fb->frame[i] == 0U;
        }
        s_gram_full  = 1;
        s_gram_black = s_gram_black || (s_flushes == 0 && black);
    }
    s_flushes++;
    ev("RAMWR");
    if (fb->free_cb != NULL) {
        fb->free_cb(fb);
    }
    return OPRT_OK;
}

int main(void)
{
    CHECK(spec_lcd_init() == OPRT_OK);
    /* the order: GRAM written in full before the display is switched on, the light only after a real frame */
    CHECK(s_dispon_at_flush >= 1);           /* DISPON after the first full RAMWR */
    CHECK(s_gram_black);                     /* ... which was black */
    CHECK(!s_bl);                            /* dark after init: the theme load and the first render come next */
    CHECK(s_visible_garbage == 0);
    uint16_t *fb = spec_lcd_begin();
    CHECK(fb != NULL);
    if (fb != NULL) {
        for (uint32_t i = 0; i < W * H; i++) {
            fb[i] = 0x1234; /* the boot screen */
        }
        spec_lcd_present();
    }
    CHECK(s_bl && s_bl_on_at_flush == 2);    /* the light comes on once the boot screen (2nd RAMWR) is on the panel */
    fb = spec_lcd_begin();
    if (fb != NULL) {
        spec_lcd_present();
    }
    CHECK(s_bl && s_visible_garbage == 0);
    printf("%s\n", s_log);
    printf(s_fail ? "lcd start-up: FAILED %d\n" : "lcd start-up order ok (GRAM black -> DISPON -> first frame -> backlight)\n", s_fail);
    return s_fail ? 1 : 0;
}
