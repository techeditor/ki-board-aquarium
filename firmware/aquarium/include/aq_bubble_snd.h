/**
 * @file aq_bubble_snd.h
 * @brief The "glug" sound of a blow, synthesised sample by sample (no SDK dependencies, tested on a PC), and the gate
 *        that keeps the clap / blow / whistle detector deaf while the board plays it.
 *
 * Sound (the user's choice "F2", reference generator tests/bubble_ref.py,
 * bubbles_F2_slower): a burst of 7..9 bubbles (F2 has 8). Bubble = sine + 0.35 x its second harmonic, the pitch glides up
 * by a factor (1 + rise) over the bubble, 3 ms attack, exponential decay. Small (high) bubbles are shorter and quieter.
 *   pitch f0      220..480 Hz (uniform), size = (480 - f0) / 260
 *   length        (0.05 + 0.10 x size) x 1.8 s
 *   rise          0.2..0.42, decay (18 + 30 x (1 - size)) / 1.8 per second, amplitude 0.25 + 0.2 x size
 *   gap           0.11..0.22 s between starts, the first bubble starts at 0.02 s
 * The burst is at least 1.9 s long and is scaled so its peak is the requested level (the reference uses 0.8).
 * Nothing is stored: the samples are made in 20 ms pieces while the speaker plays them.
 *
 * Gate: while the sound plays (and AQ_GATE_TAIL_MS after it) the detector does not see the microphone frames, so the
 * board cannot trigger itself. When the gate opens again the detector's running state is reset.
 */

#ifndef AQ_BUBBLE_SND_H
#define AQ_BUBBLE_SND_H

#include <stdint.h>

#include "aq_detect.h"

#define AQ_BSND_RATE   16000U
#define AQ_BSND_MAX    9U      /* most bubbles in a burst */
#define AQ_BSND_MIN_SAMPLES 30400U /* shortest burst: 1.9 s, the reference buffer length */
#define AQ_BSND_LEVELS 5       /* volume steps 1..5 */
#define AQ_GATE_TAIL_MS 150U

typedef struct {
    uint32_t start, n; /* first sample and length in samples */
    float    f0, rise, dur, decay, amp;
    float    ph;       /* running phase, radians */
} aq_bsnd_bub_t;

typedef struct {
    aq_bsnd_bub_t bub[AQ_BSND_MAX];
    uint32_t      count, total, pos; /* bubbles, length in samples, next sample to make */
    float         scale;             /* amplitude factor that brings the burst peak to the wanted level */
    uint32_t      rng;
} aq_bsnd_t;

/** Peak of the played sound (fraction of full scale) for volume step 1..5; deliberately low (see aq_bubble_snd.c). */
float aq_bsnd_level_peak(int level);
/** Plan a burst from seed and find its peak; the next aq_bsnd_render() call starts at the first sample.
 *  peak = wanted peak as a fraction of full scale (0.8 = the reference). */
void aq_bsnd_start(aq_bsnd_t *b, uint32_t seed, float peak);
/** Make up to max samples; returns how many (0 = the burst is over). */
uint32_t aq_bsnd_render(aq_bsnd_t *b, int16_t *out, uint32_t max);

/* ---------------------------------------------------------------- test tone (TONE command) */

typedef struct {
    uint32_t n, pos; /* length and next sample */
    float    hz, peak, ph;
} aq_tone_t;

/** A sine of hz (50..7000) for ms (10..5000) at peak (fraction of full scale), with 5 ms fades at both ends. */
void     aq_tone_start(aq_tone_t *t, float hz, uint32_t ms, float peak);
uint32_t aq_tone_render(aq_tone_t *t, int16_t *out, uint32_t max);

/* ---------------------------------------------------------------- gate */

typedef struct {
    volatile uint8_t  playing;
    volatile uint32_t end_ms;     /* when the sound ended (valid while playing == 0 and ended != 0) */
    volatile uint8_t  ended;
    uint8_t           was_gated;  /* capture thread only */
} aq_gate_t;

void aq_gate_begin(aq_gate_t *g);
void aq_gate_end(aq_gate_t *g, uint32_t now_ms);
/** 1 while the sound plays and for AQ_GATE_TAIL_MS after it. */
int aq_gate_active(const aq_gate_t *g, uint32_t now_ms);
/** Reset the transient state of the detector (called when the gate opens); the noise floor is kept. */
void aq_det_resume(aq_det_t *d, uint32_t now_ms);
/** Capture-thread entry: pass the frame to the detector unless the gate is closed. Returns 1 when it was a clap. */
int aq_gate_frame(aq_gate_t *g, aq_det_t *d, const int16_t *x, uint32_t n, uint32_t now_ms);

#endif /* AQ_BUBBLE_SND_H */
