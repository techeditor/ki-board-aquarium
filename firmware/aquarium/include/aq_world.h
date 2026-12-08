/**
 * @file aq_world.h
 * @brief The fish tank simulation: boids (separation, alignment, cohesion), walls, hunger, food, scare, bubbles.
 *
 * Pure C without SDK calls (tested on a PC). Screen space is 320 x 240 pixels, y grows downward. No large model:
 * the behaviour is the three boids rules plus a few state variables (hunger, scare/calm, call, flow).
 */

#ifndef AQ_WORLD_H
#define AQ_WORLD_H

#include <stdint.h>

#define AQ_W         320
#define AQ_H         240
#define AQ_SURFACE_Y 14 /* water surface */
#define AQ_SAND_Y    214 /* mean top of the sand */
#define AQ_MAX_FISH  7  /* 0.4.4: fixed: fish 0..5 are the six Crew session fish (slot = index), fish 6 is the free fish */
#define AQ_FREE_IDX  6
#define AQ_MAX_FOOD  24
#define AQ_MAX_BUB   24
#define AQ_NSPECIES  7

typedef struct {
    float   x, y, vx, vy;
    float   hunger;     /* 0 = full, 1 = very hungry */
    float   eat_flash;  /* seconds left of the "just ate" highlight */
    float   phase;      /* tail / bob phase */
    int8_t  dir;        /* +1 faces right, -1 faces left */
    uint8_t species;    /* = the fish index 0..6 */
    uint8_t front;      /* 1: swimming up to the glass (K1), drawn in front of the decor */
    /* set every step by aq_crew_fx_step for a session fish, 1 / 1 / 0 otherwise: */
    float   spd_k;      /* cruise speed factor */
    float   tail_k;     /* tail beat factor */
    float   ypull;      /* pull towards ytarget, 1/s^2 */
    float   ytarget;
} aq_fish_t;

typedef struct {
    float   x, y, vy, sway;
    float   rest;       /* seconds spent on the sand */
    uint8_t used;
} aq_food_t;

typedef struct {
    float   x, y, vy, wob;
    uint8_t r;          /* radius in pixels, 1..3 */
    uint8_t used;
} aq_bubble_t;

typedef struct {
    aq_fish_t   fish[AQ_MAX_FISH];
    aq_food_t   food[AQ_MAX_FOOD];
    aq_bubble_t bub[AQ_MAX_BUB];
    int         nfish;
    float       calm;       /* 0 right after a scare, back to 1 within about 8 s */
    float       call_t;     /* seconds left of "come to the front" */
    float       blow_t;     /* seconds of blow current left */
    float       flow_x;     /* current in px/s^2, signed */
    float       bub_timer;
    float       time;       /* simulated seconds */
    int         night;      /* target: 0 day, 1 night */
    float       nightf;     /* 0..1 smoothed */
    uint32_t    rng;
    uint32_t    eaten, scares, feeds;
    float       decor_boost; /* 1 normally, up to 3 for a moment after a blow or a scare: the decor animation plays faster */
} aq_world_t;

typedef struct {
    uint8_t  w, h;          /* the fish's body size in pixels (hit box) */
    float    speed;         /* maximum cruise speed in px/s */
} aq_species_t;

extern const aq_species_t aq_species[AQ_NSPECIES];

/** The seven fish (AQ_MAX_FISH). */
void aq_world_init(aq_world_t *w, uint32_t seed);
void aq_world_step(aq_world_t *w, float dt);
/** Drop n food grains around x (any x is clamped to the tank). */
void aq_world_feed(aq_world_t *w, float x, int n);
/** A handful from the top, spread over the width around x (phone feeding). */
void aq_world_feed_spread(aq_world_t *w, float x);
/** Sudden noise at (x, y): fish dash away, then slowly regroup. strength 0..4 (1 = normal clap). */
void aq_world_scare(aq_world_t *w, float x, float y, float strength);
/** K1: fish swim to the middle and to the front for a few seconds. */
void aq_world_call(aq_world_t *w);
/** Blow: bubbles from the bottom and a sideways current for sec seconds; level 0..4. */
void aq_world_blow(aq_world_t *w, float level, float sec);
float aq_world_avg_hunger(const aq_world_t *w);
int   aq_world_food_count(const aq_world_t *w);

#endif /* AQ_WORLD_H */
