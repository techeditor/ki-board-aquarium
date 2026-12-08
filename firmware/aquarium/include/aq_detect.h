/**
 * @file aq_detect.h
 * @brief Clap, blow and whistle detector on 16-bit mono microphone frames (no SDK dependencies, tested on a PC).
 *
 * Per frame (20 ms, 320 samples at 16 kHz) it computes the RMS level, the high-frequency ratio hf = mean(diff^2) /
 * mean(x^2) (about 2 for white noise, below 0.1 for a hum or a blow) and the low-frequency ratio lf (energy below
 * about 400 Hz / total energy, one-pole filter). Whistle frames also get a Goertzel scan of 800-4000 Hz. Only these
 * few numbers are kept; no audio is stored.
 *
 * Clap: the level jumps (>= ratio x noise floor, >= min RMS, >= 2.5 x the previous frame), hf >= clap_hf, and the
 * frame is not a pure tone; then a refractory time.
 * Blow (0.2.2): a smoothed level >= max(blow_min, 3 x noise floor) that is low-frequency dominated (lf >= blow_lf (0.4) or
 * hf <= blow_hf_max, or the ADC clips), held for blow_ms; it ends when the level drops below 60% of the start
 * threshold. The noise floor is frozen while a blow may be starting or running, so a long blow is not learned as noise.
 * Whistle (0.2.2): in a 50 Hz-resolution Goertzel scan (bins 800-4000 Hz) the three bins around the peak hold >=
 * whis_ratio of the band energy, the band holds >= 30% of the frame energy, the level is >= whis_min and >= 2.5 x the
 * noise floor, and the pitch stays within 120 Hz of its running mean; this must last whis_ms. One event per whistle (re-armed
 * when the tone stops); the feeding cooldown is applied by the main loop so two whistles 1 s apart are both seen.
 * shortcut: speech with a long steady vowel at low level can still pass the blow test (lf-dominated); upgrade to a
 * noise-vs-harmonic test when field data shows it.
 */

#ifndef AQ_DETECT_H
#define AQ_DETECT_H

#include <stdint.h>

/* Whistle code (0.2.4): two whistles whose pitch differs by >= AQ_CODE_PITCH (either direction), the second event at most
 * AQ_CODE_GAP_MS after the first tone ENDED, or one tone that glides >= AQ_CODE_SLIDE and lasts >= AQ_CODE_SLIDE_MS. */
#define AQ_CODE_PITCH    0.15F
#define AQ_CODE_GAP_MS   3000U
#define AQ_CODE_SLIDE    0.30F
#define AQ_CODE_SLIDE_MS 250U
#define AQ_CODE_RING     4U
enum { AQ_CODE_R_OK, AQ_CODE_R_GAP, AQ_CODE_R_PITCH };

typedef struct {
    float    hz1, hz2;   /* two-tone: end pitch of the first, pitch of the second; glide: start and end pitch */
    uint32_t gap_ms;     /* two-tone: second event minus end of the first; glide: tone length */
    uint8_t  kind;       /* 1 = two whistles, 2 = one glide */
    uint8_t  reason;     /* AQ_CODE_R_* */
} aq_code_rec_t;

typedef struct {
    float    clap_ratio;  /* level must be >= noise floor x this (default 5) */
    float    clap_min;    /* and >= this RMS in ADC counts (default 800) */
    float    clap_hf;     /* hf ratio must be >= this (default 0.5) */
    uint32_t clap_cool_ms; /* refractory time after a clap (default 500) */
    float    blow_min;    /* smoothed RMS needed for a blow (default 250) */
    float    blow_hf_max; /* alternative to blow_lf: smoothed hf ratio below this (default 0.45) */
    uint32_t blow_ms;     /* the blow condition must hold this long (default 200) */
    float    blow_lf;     /* smoothed low-frequency energy share that marks a blow (default 0.4, not saved) */
    uint8_t  whis_on;     /* whistle detection on (default 1) */
    float    whis_min;    /* whistle RMS needed (default 200) */
    float    whis_ratio;  /* peak share of the 800-4000 Hz energy needed (default 0.55) */
    uint32_t whis_ms;     /* how long the steady tone must last (default 200) */
    uint32_t whis_cool_ms; /* cooldown between two whistle FEEDINGS (kept here, applied by the main loop; default 5000) */
} aq_det_cfg_t;

typedef struct {
    aq_det_cfg_t cfg;
    /* state (written by the capture thread, read by the main thread) */
    float             nf;       /* noise floor (RMS) */
    float             prev_rms; /* previous frame */
    float             sm, sm_hf, sm_lf; /* smoothed RMS / hf / lf */
    float             last_rms, last_hf, last_lf, last_intensity;
    float             lp;       /* low-pass filter state */
    float             whis_conf; /* peak share of the band energy of the last scanned frame, 0..1 (0 = not scanned) */
    float             whis_hz;   /* peak pitch of that frame */
    float             whis_ref;  /* running pitch of the tone being tracked */
    float             whis_fired_hz; /* pitch at the last whistle feeding */
    uint32_t          cool_until, blow_since, blow_last_ok, whis_run_ms;
    uint8_t           whis_miss, whis_armed;
    volatile uint8_t  blowing;
    volatile uint32_t claps, blows, whistles; /* event counters: the main thread compares them with its own copy */
    uint32_t          frames;
    /* whistle code (0.2.4) */
    float             whis_track, whis_sm, whis_start_hz, whis_prev_hz, whis_end_hz; /* last-frame pitch, smoothed pitch, glide start, end pitch of the previous whistle, end pitch of the last tone */
    uint32_t          whis_prev_end_ms, whis_end_ms; /* when the previous whistle ended (detector re-armed) / when the last tone ended */
    uint8_t           whis_nfr, whis_prev_set, whis_is_code;
    uint32_t          whis_lost_ms, whis_lost_at; /* last tone that ended before whis_ms: its length / when */
    aq_code_rec_t     code_ring[AQ_CODE_RING]; /* judgements; the main thread reads code_ring[i % AQ_CODE_RING] for i < code_n */
    volatile uint32_t code_n;
} aq_det_t;

void aq_det_cfg_default(aq_det_cfg_t *c);
void aq_det_init(aq_det_t *d);

/** Process one frame of n samples taken at time now_ms. Returns 1 when this frame was a clap.
 *  The whistle scan assumes n == 320 (16 kHz); other lengths skip it. */
int aq_det_frame(aq_det_t *d, const int16_t *x, uint32_t n, uint32_t now_ms);

/** Sensitivity levels 1..10 (10 = most sensitive) <-> thresholds, used by the menu. */
void aq_det_set_clap_level(aq_det_cfg_t *c, int level);
void aq_det_set_blow_level(aq_det_cfg_t *c, int level);
void aq_det_set_whis_level(aq_det_cfg_t *c, int level);
int  aq_det_clap_level(const aq_det_cfg_t *c);
int  aq_det_blow_level(const aq_det_cfg_t *c);
int  aq_det_whis_level(const aq_det_cfg_t *c);

#endif /* AQ_DETECT_H */
