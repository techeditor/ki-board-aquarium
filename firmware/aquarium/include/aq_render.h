/**
 * @file aq_render.h
 * @brief Draws the tank into a 320 x 240 RGB565 frame. Two themes share the fish positions and behaviour: day = flat
 *        illustration, night = cyber neon (world->nightf blends them, so K3 gives a fade). Backgrounds and sprites are
 *        from the theme pack in PSRAM (aq_theme.h); a frame copies the
 *        background, draws the decor behind the fish (animated, 8 frames from the theme, 0.4.4), then blends the seven fish, bubbles, food, the decor in front, feeding mark, scare rings, four small status icons (text, clock and panels are drawn by aq_ui.c).
 *
 * Pure C without SDK calls (the PC test renders a frame to a PPM file). Only the frame buffer is written, never read:
 * the frame buffer lives in PSRAM and reads are slow.
 */

#ifndef AQ_RENDER_H
#define AQ_RENDER_H

#include <stddef.h>
#include <stdint.h>

#include "aq_world.h"

typedef struct {
    int         swap;       /* 1: the panel wants the two bytes of every pixel swapped */
    float       feed_mark;  /* x of the feeding marker, <0 hides it */
    float       time;       /* seconds, drives the feeding ripples */
    float       ring_x, ring_y; /* centre of the scare rings */
    float       ring_age;   /* seconds since the noise; <= 0 or > 1.2 hides the rings */
    float       icon[4];    /* 0..1 how bright the mic, phone, save and music icons are (0 = dim) */
    int         decor_still; /* 1: the decor shows its first frame (menu switch "decor animation" off) */
} aq_view_t;

/** Build the sprites. alloc gets the byte count and returns memory (PSRAM on the board). Returns 0 on success. */
int aq_render_init(void *(*alloc)(size_t));

/** The frame (0..7) the decor i shows now, -1 when the theme has no such decor (tests, screenshots). */
int aq_render_decor_frame(int i);

/** Draw one whole frame. */
void aq_render_frame(uint16_t *fb, const aq_world_t *w, const aq_view_t *v);

#endif /* AQ_RENDER_H */
