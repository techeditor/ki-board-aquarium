/**
 * @file spec_lcd.c
 * @brief Panel setup and double-buffered frame output of the spectrum screen.
 *
 * Panel setup follows the Ki-board bring-up program lcd_st7789 (same
 * T280C7-C12-26 / ST7789P3 panel, landscape MADCTL 0xA0, inversion on).
 */

#include "spec_lcd.h"

#include <string.h>

#include "agentic_board_io.h"
#include "tal_api.h"
#include "tdd_disp_st7789.h"
#include "tdd_display_spi.h"
#include "tkl_gpio.h"
#include "tdl_display_manage.h"

#define DISPLAY_NAME "spec_lcd"
#define DISP_W       320U
#define DISP_H       240U
#define FRAME_BYTES  (DISP_W * DISP_H * 2U)
#define FB_COUNT     2U /* the panel task reads a frame from PSRAM while the next one is drawn */

static TDL_DISP_HANDLE_T      s_display = NULL;
static TDL_DISP_DEV_INFO_T    s_info;
static TDL_DISP_FRAME_BUFF_T *s_frame[FB_COUNT];
static volatile uint8_t       s_busy[FB_COUNT]; /* 1 from present until the panel task is done with the frame */
static uint32_t               s_next, s_cur;
static volatile uint8_t       s_hold; /* 1 while spec_lcd_begin() refuses frames (flash erase/write in progress) */
#define HOLD_WAIT_MS 300U             /* more than the 100 ms the panel driver waits for one DMA */

static void frame_done(TDL_DISP_FRAME_BUFF_T *fb);

/* Hand-aligned command table (count, delay, cmd, data...). Same values as the
 * Ki-board bring-up program lcd_st7789. */
// clang-format off
static const uint8_t s_st7789_init_seq[] = {
    1,    100, ST7789_SWRESET,
    1,    50,  ST7789_SLPOUT,
    2,    10,  ST7789_COLMOD,    0x55,
    2,    0,   ST7789_VCMOFSET,  0x1a,
    6,    0,   ST7789_PORCTRL,   0x0c, 0x0c, 0x00, 0x33, 0x33,
    1,    0,   ST7789_INVON,
    2,    0,   ST7789_GCTRL,     0x56,
    2,    0,   ST7789_VCOMS,     0x18,
    2,    0,   ST7789_LCMCTRL,   0x2c,
    2,    0,   ST7789_VDVVRHEN,  0x01,
    2,    0,   ST7789_VRHS,      0x1f,
    2,    0,   ST7789_VDVSET,    0x20,
    2,    0,   ST7789_FRCTR2,    0x0f,
    3,    0,   ST7789_PWCTRL1,   0xa6, 0xa1,
    2,    0,   ST7789_PWCTRL2,   0x03,
    2,    0,   ST7789_MADCTL,    0xA0,
    15,   0,   ST7789_PVGAMCTRL, 0xd0, 0x0d, 0x14, 0x0b, 0x0b, 0x07, 0x3a, 0x44, 0x50, 0x08, 0x13, 0x13, 0x2d,
    0x32,
    15,   0,   ST7789_NVGAMCTRL, 0xd0, 0x0d, 0x14, 0x0b, 0x0b, 0x07, 0x3a, 0x44, 0x50, 0x08, 0x13, 0x13, 0x2d,
    0x32,
    1,    0,   ST7789_SPI2EN,
    1,    10,  ST7789_INVON,
    0  /* 0.4.8: no DISPON here: the GRAM is random after power-up, spec_lcd_init() writes it black first */
};
// clang-format on

/* 0.4.8: the backlight is ours, not the panel driver's (tdl_disp_dev_open() switched it on at
 * CONFIG_DISPLAY_DEFAULT_BRIGHTNESS right after the init sequence, i.e. over the random GRAM, and it stayed on during the
 * theme load until the boot screen). Off from the first line of spec_lcd_init(), on after the first frame has been sent. */
static uint8_t s_bl_on;

static void backlight(int on)
{
    tkl_gpio_write(AK_LCD_BACKLIGHT_PIN, on ? AK_LCD_CONTROL_ACTIVE
                                            : (AK_LCD_CONTROL_ACTIVE == TUYA_GPIO_LEVEL_HIGH ? TUYA_GPIO_LEVEL_LOW : TUYA_GPIO_LEVEL_HIGH));
    s_bl_on = (uint8_t)(on ? 1 : 0);
}

/* wait until the panel task is done with frame i (at most ms); 0 = done */
static int wait_sent(uint32_t i, uint32_t ms)
{
    for (uint32_t waited = 0; s_busy[i] != 0U; waited++) {
        if (waited >= ms) {
            return -1;
        }
        tal_system_sleep(1);
    }
    return 0;
}

OPERATE_RET spec_lcd_init(void)
{
    OPERATE_RET           rt;
    DISP_SPI_DEVICE_CFG_T config;
    TUYA_GPIO_BASE_CFG_T  bl = {TUYA_GPIO_PUSH_PULL, TUYA_GPIO_OUTPUT,
                                AK_LCD_CONTROL_ACTIVE == TUYA_GPIO_LEVEL_HIGH ? TUYA_GPIO_LEVEL_LOW : TUYA_GPIO_LEVEL_HIGH};

    TUYA_CALL_ERR_RETURN(tkl_gpio_init(AK_LCD_BACKLIGHT_PIN, &bl)); /* dark until the first frame is on the panel */
    s_bl_on = 0;
    memset(&config, 0, sizeof(config));
    config.width                = DISP_W;
    config.height               = DISP_H;
    config.pixel_fmt            = TUYA_PIXEL_FMT_RGB565;
    config.rotation             = TUYA_DISPLAY_ROTATION_0; /* orientation is done by MADCTL */
    config.port                 = AK_LCD_SPI_PORT;
    config.spi_clk              = AK_LCD_SPI_CLOCK_HZ;
    config.cs_pin               = AK_LCD_SPI_CS_PIN;
    config.dc_pin               = AK_LCD_DC_PIN;
    config.rst_pin              = AK_LCD_RST_PIN;
    config.bl.type              = TUYA_DISP_BL_TP_NONE; /* backlight(): see above */
    /* v0.3 panel VDD is wired to 3V3: no LCD power pin */
    config.power.pin          = TUYA_GPIO_NUM_MAX;
    config.power.active_level = TUYA_GPIO_LEVEL_LOW;

    tdd_disp_spi_st7789_set_init_seq(s_st7789_init_seq);
    TUYA_CALL_ERR_RETURN(tdd_disp_spi_st7789_register(DISPLAY_NAME, &config));

    s_display = tdl_disp_find_dev(DISPLAY_NAME);
    if (s_display == NULL) {
        return OPRT_NOT_FOUND;
    }
    TUYA_CALL_ERR_RETURN(tdl_disp_dev_get_info(s_display, &s_info));
    TUYA_CALL_ERR_RETURN(tdl_disp_dev_open(s_display)); /* init sequence: awake, display still off */

    for (uint32_t i = 0; i < FB_COUNT; i++) {
        s_frame[i] = tdl_disp_create_frame_buff(DISP_FB_TP_PSRAM, FRAME_BYTES);
        if (s_frame[i] == NULL) {
            return OPRT_MALLOC_FAILED;
        }
        s_frame[i]->x_start  = 0;
        s_frame[i]->y_start  = 0;
        s_frame[i]->fmt      = TUYA_PIXEL_FMT_RGB565;
        s_frame[i]->width    = DISP_W;
        s_frame[i]->height   = DISP_H;
        s_frame[i]->free_cb  = frame_done; /* the panel task calls it when the frame has left the SPI */
        s_frame[i]->free_arg = (void *)&s_busy[i];
    }

    /* the whole GRAM black, then DISPON (sent on the SPI the panel task uses; it is idle once the frame is sent) */
    memset(s_frame[0]->frame, 0, FRAME_BYTES);
    s_busy[0] = 1;
    TUYA_CALL_ERR_RETURN(tdl_disp_dev_flush(s_display, s_frame[0]));
    if (wait_sent(0, HOLD_WAIT_MS) != 0) {
        return OPRT_TIMEOUT;
    }
    DISP_SPI_BASE_CFG_T io;
    memset(&io, 0, sizeof(io));
    io.port   = AK_LCD_SPI_PORT;
    io.cs_pin = AK_LCD_SPI_CS_PIN;
    io.dc_pin = AK_LCD_DC_PIN;
    TUYA_CALL_ERR_RETURN(tdd_disp_spi_send_cmd(&io, ST7789_DISPON));
    tal_system_sleep(10);
    return OPRT_OK;
}

static void frame_done(TDL_DISP_FRAME_BUFF_T *fb)
{
    *(volatile uint8_t *)fb->free_arg = 0;
}

uint16_t *spec_lcd_begin(void)
{
    if (s_display == NULL || s_frame[0] == NULL || s_frame[1] == NULL || s_hold) {
        return NULL;
    }
    uint32_t idx = s_next;
    for (uint32_t waited = 0; s_busy[idx] != 0U; waited++) {
        if (waited > 200U) {
            return NULL; /* the panel task is stuck: skip this frame instead of drawing into a frame on its way out */
        }
        tal_system_sleep(1);
    }
    s_cur = idx;
    return (uint16_t *)s_frame[idx]->frame;
}

void spec_lcd_present(void)
{
    uint32_t idx = s_cur;

    s_busy[idx] = 1;
    if (tdl_disp_dev_flush(s_display, s_frame[idx]) != OPRT_OK) {
        s_busy[idx] = 0;
        return;
    }
    s_next = (idx + 1U) % FB_COUNT;
    if (!s_bl_on && wait_sent(idx, HOLD_WAIT_MS) == 0) { /* the first frame is on the panel: now the light */
        backlight(1);
    }
}

/* Frames are drawn and presented only by the main thread, which is also the only caller of hold(): no frame can be
 * half drawn here, so waiting for the DMA of the presented frames is enough. */
void spec_lcd_hold(void)
{
    s_hold = 1;
    for (uint32_t waited = 0; (s_busy[0] != 0U || s_busy[1] != 0U) && waited < HOLD_WAIT_MS; waited++) {
        tal_system_sleep(1);
    }
}

void spec_lcd_resume(void)
{
    s_hold = 0;
}

int spec_lcd_is_swap(void)
{
    return s_info.is_swap ? 1 : 0;
}
