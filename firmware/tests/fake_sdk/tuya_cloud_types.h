/* Host stand-in for the parts of the TuyaOpen SDK that spec_lcd.c uses (firmware/tests/test_lcd.c only).
 * The real types are in TuyaOpen tools/porting/adapter/utilities/include/tuya_cloud_types.h and
 * src/peripherals/display; only the fields spec_lcd.c touches are here, with the same names. */
#ifndef FAKE_TUYA_CLOUD_TYPES_H
#define FAKE_TUYA_CLOUD_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int OPERATE_RET;
#define OPRT_OK            0
#define OPRT_COM_ERROR     (-0x0001)
#define OPRT_NOT_FOUND     (-0x000C)
#define OPRT_TIMEOUT       (-0x0014)
#define OPRT_MALLOC_FAILED (-0x0016)
#define TUYA_CALL_ERR_RETURN(func) \
    do {                           \
        rt = (func);               \
        if (OPRT_OK != (rt)) {     \
            return (rt);           \
        }                          \
    } while (0)

typedef enum {
    TUYA_GPIO_NUM_4 = 4, TUYA_GPIO_NUM_6 = 6, TUYA_GPIO_NUM_7 = 7, TUYA_GPIO_NUM_8 = 8, TUYA_GPIO_NUM_14 = 14, TUYA_GPIO_NUM_15 = 15,
    TUYA_GPIO_NUM_16 = 16, TUYA_GPIO_NUM_17 = 17, TUYA_GPIO_NUM_18 = 18, TUYA_GPIO_NUM_20 = 20, TUYA_GPIO_NUM_21 = 21,
    TUYA_GPIO_NUM_22 = 22, TUYA_GPIO_NUM_23 = 23, TUYA_GPIO_NUM_24 = 24, TUYA_GPIO_NUM_25 = 25, TUYA_GPIO_NUM_26 = 26,
    TUYA_GPIO_NUM_27 = 27, TUYA_GPIO_NUM_32 = 32, TUYA_GPIO_NUM_MAX = 64
} TUYA_GPIO_NUM_E;
typedef enum { TUYA_IO_PIN_10 = 10, TUYA_IO_PIN_11 = 11 } TUYA_PIN_NAME_E;
typedef enum { TUYA_GPIO_LEVEL_LOW = 0, TUYA_GPIO_LEVEL_HIGH } TUYA_GPIO_LEVEL_E;
typedef enum { TUYA_GPIO_PULLUP = 0, TUYA_GPIO_PULLDOWN, TUYA_GPIO_HIGH_IMPEDANCE, TUYA_GPIO_FLOATING, TUYA_GPIO_PUSH_PULL } TUYA_GPIO_MODE_E;
typedef enum { TUYA_GPIO_INPUT = 0, TUYA_GPIO_OUTPUT } TUYA_GPIO_DRCT_E;
typedef struct {
    TUYA_GPIO_MODE_E  mode;
    TUYA_GPIO_DRCT_E  direct;
    TUYA_GPIO_LEVEL_E level;
} TUYA_GPIO_BASE_CFG_T;
typedef enum { TUYA_SPI_NUM_0 = 0, TUYA_SPI_NUM_1 } TUYA_SPI_NUM_E;
typedef enum { TUYA_UART_NUM_0 = 0 } TUYA_UART_NUM_E;
typedef enum { TUYA_PIXEL_FMT_RGB565 = 0 } TUYA_DISPLAY_PIXEL_FMT_E;
typedef enum { TUYA_DISPLAY_ROTATION_0 = 0 } TUYA_DISPLAY_ROTATION_E;
typedef enum { TUYA_DISP_BL_TP_NONE = 0, TUYA_DISP_BL_TP_GPIO, TUYA_DISP_BL_TP_PWM, TUYA_DISP_BL_TP_CUSTOM } TUYA_DISPLAY_BL_TYPE_E;
typedef struct {
    TUYA_GPIO_NUM_E   pin;
    TUYA_GPIO_LEVEL_E active_level;
} TUYA_DISPLAY_IO_CTRL_T;
typedef struct {
    TUYA_DISPLAY_BL_TYPE_E type;
    TUYA_DISPLAY_IO_CTRL_T gpio;
} TUYA_DISPLAY_BL_CTRL_T;

/* display */
typedef struct {
    uint16_t                 width, height;
    uint8_t                  x_offset, y_offset;
    TUYA_DISPLAY_PIXEL_FMT_E pixel_fmt;
    TUYA_DISPLAY_ROTATION_E  rotation;
    TUYA_GPIO_NUM_E          cs_pin, dc_pin, rst_pin;
    TUYA_SPI_NUM_E           port;
    uint32_t                 spi_clk;
    TUYA_DISPLAY_BL_CTRL_T   bl;
    TUYA_DISPLAY_IO_CTRL_T   power;
} DISP_SPI_DEVICE_CFG_T;
typedef struct {
    uint16_t                 width, height;
    TUYA_DISPLAY_PIXEL_FMT_E pixel_fmt;
    TUYA_GPIO_NUM_E          cs_pin, dc_pin, rst_pin;
    TUYA_SPI_NUM_E           port;
    uint32_t                 spi_clk;
    uint8_t                  cmd_caset, cmd_raset, cmd_ramwr, x_offset, y_offset;
} DISP_SPI_BASE_CFG_T;
typedef enum { DISP_FB_TP_SRAM = 0, DISP_FB_TP_PSRAM } DISP_FB_RAM_TP_E;
typedef struct TDL_DISP_FRAME_BUFF_T TDL_DISP_FRAME_BUFF_T;
typedef void (*FRAME_BUFF_FREE_CB)(TDL_DISP_FRAME_BUFF_T *frame_buff);
struct TDL_DISP_FRAME_BUFF_T {
    DISP_FB_RAM_TP_E         type;
    TUYA_DISPLAY_PIXEL_FMT_E fmt;
    uint16_t                 x_start, y_start, width, height;
    FRAME_BUFF_FREE_CB       free_cb;
    void                    *free_arg;
    uint32_t                 len;
    uint8_t                 *frame;
};
typedef struct {
    uint16_t width, height;
    bool     is_swap;
} TDL_DISP_DEV_INFO_T;
typedef void *TDL_DISP_HANDLE_T;

#define ST7789_SWRESET   0x01
#define ST7789_SLPOUT    0x11
#define ST7789_INVON     0x21
#define ST7789_DISPOFF   0x28
#define ST7789_DISPON    0x29
#define ST7789_CASET     0x2A
#define ST7789_RASET     0x2B
#define ST7789_RAMWR     0x2C
#define ST7789_MADCTL    0x36
#define ST7789_COLMOD    0x3A
#define ST7789_PORCTRL   0xB2
#define ST7789_GCTRL     0xB7
#define ST7789_VCOMS     0xBB
#define ST7789_LCMCTRL   0xC0
#define ST7789_VDVVRHEN  0xC2
#define ST7789_VRHS      0xC3
#define ST7789_VDVSET    0xC4
#define ST7789_VCMOFSET  0xC5
#define ST7789_FRCTR2    0xC6
#define ST7789_PWCTRL1   0xD0
#define ST7789_PVGAMCTRL 0xE0
#define ST7789_NVGAMCTRL 0xE1
#define ST7789_SPI2EN    0xE7
#define ST7789_PWCTRL2   0xE8

OPERATE_RET tkl_gpio_init(TUYA_GPIO_NUM_E pin, const TUYA_GPIO_BASE_CFG_T *cfg);
OPERATE_RET tkl_gpio_write(TUYA_GPIO_NUM_E pin, TUYA_GPIO_LEVEL_E level);
void        tal_system_sleep(uint32_t ms);
OPERATE_RET tdd_disp_spi_st7789_set_init_seq(const uint8_t *init_seq);
OPERATE_RET tdd_disp_spi_st7789_register(char *name, DISP_SPI_DEVICE_CFG_T *dev_cfg);
OPERATE_RET tdd_disp_spi_send_cmd(DISP_SPI_BASE_CFG_T *p_cfg, uint8_t cmd);
TDL_DISP_HANDLE_T      tdl_disp_find_dev(char *name);
OPERATE_RET            tdl_disp_dev_get_info(TDL_DISP_HANDLE_T h, TDL_DISP_DEV_INFO_T *info);
OPERATE_RET            tdl_disp_dev_open(TDL_DISP_HANDLE_T h);
OPERATE_RET            tdl_disp_set_brightness(TDL_DISP_HANDLE_T h, uint8_t b);
TDL_DISP_FRAME_BUFF_T *tdl_disp_create_frame_buff(DISP_FB_RAM_TP_E type, uint32_t len);
OPERATE_RET            tdl_disp_dev_flush(TDL_DISP_HANDLE_T h, TDL_DISP_FRAME_BUFF_T *fb);

#endif
