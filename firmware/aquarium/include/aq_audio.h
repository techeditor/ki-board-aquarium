/**
 * @file aq_audio.h
 * @brief The board's one audio device ("audio_codec", TuyaOpen tdd_audio / tdl_audio): microphone frames for the
 *        clap / blow / whistle detector and the speaker for the bubble sound, opened once in full duplex.
 *
 * 0.4.9: the SDK usage that is known to play on this board: tdd_audio_register with AEC off,
 * 16 kHz 16 bit mono, amplifier enable P39 given to the SDK (spk_pin_polarity LOW = the level that MUTES the amplifier,
 * so P39 high = amplifier on), tdl_audio_open with the microphone callback, tdl_audio_play for 20 ms blocks.
 * The microphone frames are analysed in the SDK's read task and dropped: no audio is recorded, stored or sent anywhere.
 */

#ifndef AQ_AUDIO_H
#define AQ_AUDIO_H

#include <stdint.h>

#include "aq_detect.h"
#include "tuya_cloud_types.h"

/** Shared detector; its cfg may be changed by the main thread at any time (plain floats, no lock needed). */
extern aq_det_t g_aq_det;

/** Register (first call only) and open the device. OPRT_OK when microphone frames flow. */
OPERATE_RET aq_audio_start(void);
void        aq_audio_stop(void);
/** Frames delivered since start (the main thread watches this to restart the device after a flash write). */
uint32_t aq_audio_frames(void);

/** Play n_samples of 16 kHz 16-bit mono PCM; blocks while the driver FIFO (40 ms) is full. Returns the driver's result. */
OPERATE_RET aq_audio_play(const int16_t *pcm, uint32_t n_samples);
/** Amplifier enable P39: 1 = on (high), 0 = off (low). */
void aq_audio_amp(int on);

/** What SFXDIAG and STAT print. */
typedef struct {
    int      rt_register, rt_find, rt_open, rt_volume; /* OPRT_* of each step, 1 = not tried yet */
    int      opened;
    int      hw_volume;   /* tkl_ao_get_vol, -1 = not readable */
    int      p39;         /* P39 read back, -1 = not readable */
    uint32_t blocks, blocks_ok; /* tdl_audio_play calls / those that returned OPRT_OK */
    int      last_rt;     /* result of the last tdl_audio_play */
    int      last_peak;   /* peak |sample| of the last block written */
} aq_audio_diag_t;

void aq_audio_diag(aq_audio_diag_t *d);

#endif /* AQ_AUDIO_H */
