/**
 * @file aq_sfx.h
 * @brief Plays the bubble sound (aq_bubble_snd.c) and the TONE test tone on the board speaker through the shared audio
 *        device (aq_audio.c: the on-chip DAC and the 1 W amplifier, enable P39 high = on). Nothing is stored.
 *
 * One playback thread. aq_sfx_play() / aq_sfx_tone() only set a request and return at once. From the request until
 * 150 ms after the sound the detector is gated (g_aq_gate, see aq_bubble_snd.h). P39 is high only while a sound plays
 * (no idle hiss, no idle current).
 */

#ifndef AQ_SFX_H
#define AQ_SFX_H

#include <stdint.h>

#include "aq_bubble_snd.h"

/** The gate that aq_audio.c applies to the microphone frames. */
extern aq_gate_t g_aq_gate;

/** Start the playback thread. 0 on success. */
int aq_sfx_init(void);
/** Ask for one burst with volume step 1..AQ_BSND_LEVELS. Returns 0 when it is refused (busy, not started). */
int aq_sfx_play(int level, uint32_t seed);
/** Ask for a sine of hz for ms at volume step level. Returns 0 when refused. */
int aq_sfx_tone(float hz, uint32_t ms, int level);
/** 1 while a request is waiting or a sound plays. */
int aq_sfx_busy(void);
/** Sounds whose every block the driver accepted / sounds that failed, and the step of the last failure ("-" = none). */
uint32_t    aq_sfx_played(void);
uint32_t    aq_sfx_failed(void);
const char *aq_sfx_fail_step(void);

#endif /* AQ_SFX_H */
