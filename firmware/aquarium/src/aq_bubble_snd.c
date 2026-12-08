/**
 * @file aq_bubble_snd.c
 * @brief Bubble burst synthesis and the detector gate, see aq_bubble_snd.h.
 */

#include "aq_bubble_snd.h"

#include <math.h>
#include <string.h>

#define TWO_PI 6.2831853071795864F

/* The 1 W amplifier shares the VCC_5V boost converter with the LEDs: keep the sound well below full scale.
 * Peak as a fraction of full scale for steps 1..5 (step 3, the default, is -15 dB; step 5 is -6 dB). */
static const float k_peak[AQ_BSND_LEVELS + 1] = {0.0F, 0.05F, 0.10F, 0.18F, 0.30F, 0.50F};

float aq_bsnd_level_peak(int level)
{
    return k_peak[level < 1 ? 1 : (level > AQ_BSND_LEVELS ? AQ_BSND_LEVELS : level)];
}

static float rnd01(aq_bsnd_t *b)
{
    uint32_t x = b->rng; /* xorshift32 */

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    b->rng = x;
    return (float)(x >> 8) / 16777216.0F;
}

static float uniform(aq_bsnd_t *b, float lo, float hi)
{
    return lo + (hi - lo) * rnd01(b);
}

/* the sample of one bubble at its own sample index i (the phase advances once per call, so call it for i = 0, 1, 2 ...) */
static float bub_sample(aq_bsnd_bub_t *u, uint32_t i)
{
    float t   = (float)i / (float)AQ_BSND_RATE;
    float f   = u->f0 * (1.0F + u->rise * t / u->dur);
    float att = t * 300.0F < 1.0F ? t * 300.0F : 1.0F; /* about 3 ms attack */

    u->ph += TWO_PI * f / (float)AQ_BSND_RATE; /* at most about 1200 rad over a bubble: float is precise enough */
    return u->amp * expf(-t * u->decay) * att * (sinf(u->ph) + 0.35F * sinf(2.0F * u->ph));
}

static float next_raw(aq_bsnd_t *b)
{
    float v = 0.0F;

    for (uint32_t k = 0; k < b->count; k++) {
        aq_bsnd_bub_t *u = &b->bub[k];
        if (b->pos >= u->start && b->pos - u->start < u->n) {
            v += bub_sample(u, b->pos - u->start);
        }
    }
    b->pos++;
    return v;
}

void aq_bsnd_start(aq_bsnd_t *b, uint32_t seed, float peak)
{
    memset(b, 0, sizeof(*b));
    b->rng = seed != 0U ? seed : 0x9E3779B9U;
    for (int i = 0; i < 4; i++) { /* the first outputs of xorshift of a small seed are poor */
        (void)rnd01(b);
    }
    b->count = 7U + (uint32_t)(rnd01(b) * 3.0F); /* 7, 8 or 9 */
    if (b->count > AQ_BSND_MAX) {
        b->count = AQ_BSND_MAX;
    }
    float    t   = 0.02F;
    uint32_t end = AQ_BSND_MIN_SAMPLES;

    for (uint32_t k = 0; k < b->count; k++) {
        aq_bsnd_bub_t *u    = &b->bub[k];
        float          f0   = uniform(b, 220.0F, 480.0F);
        float          size = (480.0F - f0) / 260.0F;

        u->f0    = f0;
        u->dur   = (0.05F + 0.10F * size) * 1.8F;
        u->rise  = uniform(b, 0.2F, 0.42F);
        u->decay = (18.0F + 30.0F * (1.0F - size)) / 1.8F;
        u->amp   = 0.25F + 0.2F * size;
        u->start = (uint32_t)(t * (float)AQ_BSND_RATE);
        u->n     = (uint32_t)(u->dur * (float)AQ_BSND_RATE);
        if (u->start + u->n > end) {
            end = u->start + u->n;
        }
        t += uniform(b, 0.11F, 0.22F);
    }
    b->total = end;

    float pk = 1e-6F; /* pass 1: the peak of the plain sum, with the same arithmetic as the playing pass */
    for (uint32_t i = 0; i < b->total; i++) {
        float a = fabsf(next_raw(b));
        pk      = a > pk ? a : pk;
    }
    b->scale = peak / pk;
    b->pos   = 0;
    for (uint32_t k = 0; k < b->count; k++) {
        b->bub[k].ph = 0.0F;
    }
}

uint32_t aq_bsnd_render(aq_bsnd_t *b, int16_t *out, uint32_t max)
{
    uint32_t n = 0;

    while (n < max && b->pos < b->total) {
        float v = next_raw(b) * b->scale * 32767.0F;
        out[n++] = (int16_t)(v > 32767.0F ? 32767.0F : (v < -32767.0F ? -32767.0F : v));
    }
    return n;
}

/* ---------------------------------------------------------------- test tone */

void aq_tone_start(aq_tone_t *t, float hz, uint32_t ms, float peak)
{
    t->hz   = hz < 50.0F ? 50.0F : (hz > 7000.0F ? 7000.0F : hz);
    ms      = ms < 10U ? 10U : (ms > 5000U ? 5000U : ms);
    t->n    = ms * (AQ_BSND_RATE / 1000U);
    t->pos  = 0;
    t->peak = peak;
    t->ph   = 0.0F;
}

uint32_t aq_tone_render(aq_tone_t *t, int16_t *out, uint32_t max)
{
    const uint32_t fade = AQ_BSND_RATE / 200U; /* 5 ms, no click */
    uint32_t       n    = 0;

    while (n < max && t->pos < t->n) {
        uint32_t left = t->n - 1U - t->pos;
        float    g    = 1.0F;
        if (t->pos < fade) {
            g = (float)t->pos / (float)fade;
        } else if (left < fade) {
            g = (float)left / (float)fade;
        }
        out[n++] = (int16_t)(t->peak * g * 32767.0F * sinf(t->ph));
        t->ph += TWO_PI * t->hz / (float)AQ_BSND_RATE;
        if (t->ph > TWO_PI) {
            t->ph -= TWO_PI;
        }
        t->pos++;
    }
    return n;
}

/* ---------------------------------------------------------------- gate */

void aq_gate_begin(aq_gate_t *g)
{
    g->ended   = 0;
    g->playing = 1;
}

void aq_gate_end(aq_gate_t *g, uint32_t now_ms)
{
    g->end_ms  = now_ms;
    g->ended   = 1;
    g->playing = 0;
}

int aq_gate_active(const aq_gate_t *g, uint32_t now_ms)
{
    if (g->playing) {
        return 1;
    }
    return g->ended && (uint32_t)(now_ms - g->end_ms) < AQ_GATE_TAIL_MS;
}

void aq_det_resume(aq_det_t *d, uint32_t now_ms)
{
    (void)now_ms;
    d->blowing      = 0;
    d->blow_since   = 0;
    d->blow_last_ok = 0;
    d->cool_until   = 0;
    d->prev_rms     = d->nf;
    d->sm           = d->nf;
    d->sm_hf        = 0.0F;
    d->sm_lf        = 0.0F;
    d->whis_run_ms  = 0;
    d->whis_miss    = 0;
    d->whis_armed   = 1;
    d->whis_conf    = 0.0F;
}

int aq_gate_frame(aq_gate_t *g, aq_det_t *d, const int16_t *x, uint32_t n, uint32_t now_ms)
{
    if (aq_gate_active(g, now_ms)) {
        g->was_gated = 1;
        return 0;
    }
    if (g->was_gated) {
        g->was_gated = 0;
        aq_det_resume(d, now_ms);
    }
    return aq_det_frame(d, x, n, now_ms);
}
