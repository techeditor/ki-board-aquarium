/**
 * @file aq_crew_fx.h
 * @brief Kiro Crew interaction, look (0.3.0): the Kiro ghost shows the state of the watched sessions, one small coloured
 *        fish per watched session, ambient light cues. Pure C (PC tested). Uses the Kiro ghost sprites (aq_kiro_draw)
 *        and only touches the tank (aq_world_t) while a Crew state is shown; with the feature off or disconnected
 *        aq_crew_fx_active() is 0 and nothing here runs or draws.
 *
 *  idle     the ghost drifts slowly and naps now and then (zZ), soft light
 *  running  swims back and forth, bubbles rise, the school is livelier
 *  tool     hovers with a small wrench over its head, the school gathers round it
 *  waiting  swims to the front and sways left and right on the spot (0.3.1, was a waving arm), a "!" amber bubble
 *           hops over its head, the ambient light blinks in the slot colour of the theme (0.4.1; red for an error)
 *  error    dizzy stars circle its head, the light flashes red for a moment
 *  done     spins in a celebration, a handful of food falls from the top
 */

#ifndef AQ_CREW_FX_H
#define AQ_CREW_FX_H

#include <stdint.h>

#include "aq_crew.h"
#include "aq_world.h"

typedef struct {
    uint8_t  active;      /* connected and at least one watched session */
    uint8_t  top;         /* AQ_CST_* shown by the ghost */
    uint8_t  prev_top;
    float    t;           /* seconds since init */
    float    state_t;     /* seconds in the current top state */
    float    gx, gy;
    int8_t   gdir;
    float    spin_t;
    uint8_t  fed_done;
    uint8_t  level;       /* 0.3.7: Kiro speed setting, 0 slow, 1 medium, 2 fast */
    float    spd;         /* speed factor now (follows level, and drops while a session label hangs under the ghost) */
    float    mt;          /* motion clock: advances by dt * spd, drives the drifting and swimming of the ghost */
} aq_crew_fx_t;

void aq_crew_fx_init(aq_crew_fx_t *fx);
/** 0.3.7: Kiro speed level 0 slow, 1 medium, 2 fast = x0.375, x0.6, x1.0 of the 0.3.6 speed; with a session label under the ghost
 *  the speed is halved again, so a two-line label can be read. Only the drifting / swimming is scaled, not the bobbing on the spot. */
void aq_crew_fx_set_speed(aq_crew_fx_t *fx, int level);
/** The speed factor of a level without the label slow-down. */
float aq_crew_fx_speed_of(int level);
#define AQ_CREW_FX_LABEL_SLOW 0.5F
#define AQ_CREW_FX_WRAP_S     3600.0F /* 0.4.6: the ghost's clocks (t, mt) wrap here, so their float steps stay fine */
/** Advance; may feed the tank (done) and nudge fish. Cheap no-op when the feature is not active. */
void aq_crew_fx_step(aq_crew_fx_t *fx, const aq_crew_t *c, uint32_t now_ms, aq_world_t *w, float dt);
/** 1 while the Crew look replaces the Kiro egg (connected, at least one watched session). */
int aq_crew_fx_active(const aq_crew_fx_t *fx);
/** Draw ghost, fish and cues over the tank. */
void aq_crew_fx_draw(const aq_crew_fx_t *fx, const aq_crew_t *c, const aq_world_t *w, uint32_t now_ms, uint16_t *fb, int swap, float nightf);
/** Where the session fish of slot i is now (centre x, y) and its body half height (it is fish i of the tank, 0.4.4); the session
 *  labels (aq_ui_crew_labels) hang below it. */
#define AQ_CREW_FISH_RX 22
#define AQ_CREW_FISH_RY 12
void aq_crew_fx_fish_pos(const aq_world_t *w, int i, int *x, int *y, int *ry);
/** Colour (r, g, b) of slot i (the same as its fish: orange, sky blue, lime, pink-violet). */
const uint8_t *aq_crew_fx_slot_rgb(int i);
#define AQ_CREW_LED_SLOT_MS 1000U /* 0.4.1: with several slots waiting, the light shows each slot's colour this long, in slot order */
#define AQ_LED_CUE_PEAK     60.0F /* strongest channel of the cue colour before the weight (the old amber was 60) */
#define AQ_LED_GAMMA        2.2F  /* sRGB slot colour -> linear LED light */
/** The cue colour of an sRGB slot colour in LED channel values: gamma decoded, strongest channel = peak. */
void aq_led_slot_rgb(const uint8_t srgb[3], float peak, float out[3]);
/** Light cue: colour rgb (0..255) and weight 0..1 to mix over the normal ambient light (0 = no cue). Error (any unacknowledged slot)
 *  is red and has priority; else the waiting slots take turns in their theme colour. */
float aq_crew_fx_led(const aq_crew_fx_t *fx, const aq_crew_t *c, uint32_t now_ms, float rgb[3]);

#endif
