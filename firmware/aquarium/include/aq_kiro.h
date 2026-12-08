/**
 * @file aq_kiro.h
 * @brief Easter egg: the Kiro ghost drifts in from the left or right edge at a random height, bobs on a sine, fades in
 *        and out and crosses the screen in 4-6 s; fish nearby follow it a little. One at a time. Pure C (PC tested).
 *        Sprites: aq_kiro_assets.c, made by tools/gen_kiro from assets/kiro/AWS_KIRO_Ghost_Outline.svg.
 */

#ifndef AQ_KIRO_GHOST_H
#define AQ_KIRO_GHOST_H

#include <stdint.h>

#include "aq_world.h"

typedef struct {
    uint8_t  active;
    int8_t   dir;          /* +1 moves right, -1 moves left */
    float    t, dur, y0, amp, phase;
    float    x, y;         /* centre, valid while active */
    uint32_t rng;
    uint32_t last_start_ms;
    uint32_t last_limited_ms; /* start of the last random or on-the-hour visit (|1), 0 = none: they share one visit per hour */
    uint32_t crossings;
} aq_kiro_t;

void aq_kiro_init(aq_kiro_t *k, uint32_t seed);
/** Start a crossing now. Returns 0 when one is already on its way. */
int aq_kiro_start(aq_kiro_t *k, uint32_t now_ms);
/** Move it and let nearby fish follow; call every frame. */
void aq_kiro_step(aq_kiro_t *k, aq_world_t *w, float dt);
/** Draw it over the tank (theme blends with nightf like the fish). frame count comes from the time. */
void aq_kiro_draw(const aq_kiro_t *k, uint16_t *fb, int swap, float nightf, float time);
/** Interval until the random trigger is next due, level 1..3: rare 120..240 min, medium 60..120, often 60..90. Never under
 *  60 min, so the random trigger alone cannot fire more than once an hour. */
uint32_t aq_kiro_random_interval_ms(aq_kiro_t *k, int level);
#define AQ_KIRO_HOUR_MS 3600000U
/** 1 when no random or on-the-hour visit has started in the last hour (the shared limit of those two triggers). */
int aq_kiro_hourly_ok(const aq_kiro_t *k, uint32_t now_ms);
/** Record that a random or on-the-hour visit started at now_ms. */
void aq_kiro_mark_hourly(aq_kiro_t *k, uint32_t now_ms);

#endif
