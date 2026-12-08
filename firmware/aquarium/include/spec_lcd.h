/**
 * @file spec_lcd.h
 * @brief Panel setup and double-buffered frame output (ST7789P3, 320x240 landscape).
 *
 * The panel driver sends a frame buffer by DMA from its own task after tdl_disp_dev_flush() returned, so
 * one frame buffer cannot be drawn into while it is on its way out. Two buffers alternate: spec_lcd_begin()
 * returns the one that is free, spec_lcd_present() hands it to the panel task.
 */

#ifndef SPEC_LCD_H
#define SPEC_LCD_H

#include <stdint.h>

#include "tuya_cloud_types.h"

/** Register and open the panel, allocate two frame buffers in PSRAM. Failure is not fatal for the stream. */
OPERATE_RET spec_lcd_init(void);

/** The free frame (320 x 240 RGB565), waiting up to 200 ms for the panel task. NULL without a panel. */
uint16_t *spec_lcd_begin(void);

/** Send the frame returned by spec_lcd_begin() to the panel (about 26 ms of SPI DMA, asynchronous). */
void spec_lcd_present(void);

/**
 * Stop frames and wait until the panel DMA is idle (up to 300 ms). Call before a flash erase / write (KV save), which
 * stalls the SPI DMA past the 100 ms the driver waits for it, then call spec_lcd_resume(). While held,
 * spec_lcd_begin() returns NULL and the screen keeps its last frame. Same fix as ki-board-audio-spectrum 0.6.5.
 */
void spec_lcd_hold(void);

/** Allow frames again after spec_lcd_hold(). */
void spec_lcd_resume(void);

/** 1 when the panel wants the two bytes of every pixel swapped. */
int spec_lcd_is_swap(void);

#endif /* SPEC_LCD_H */
