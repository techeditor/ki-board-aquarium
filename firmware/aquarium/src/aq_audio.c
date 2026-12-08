/**
 * @file aq_audio.c
 * @brief The audio device, see aq_audio.h. Same SDK usage as the one verified to
 *        play on this board, plus the microphone callback that feeds the detector.
 *
 * 0.4.6-0.4.8 opened two private Beken pipelines instead ([onboard mic] -> [raw reader] and [raw writer] ->
 * [onboard speaker] with pa_on_level = 0). That drove P39 LOW while a burst played, which is the level the SDK uses to
 * MUTE the amplifier (tkl_audio.c: board_spk_gpio_polarity "喇叭静音时候电平", written by tkl_ai_stop), so nothing was
 * heard although every write was accepted.
 */

#include "aq_audio.h"

#include <string.h>

#include "aq_sfx.h"
#include "tal_api.h"
#include "tdd_audio.h"
#include "tdl_audio_manage.h"
#include "tkl_audio.h"
#include "tkl_gpio.h"

#define CODEC_NAME     "audio_codec"
#define FRAME_SAMPLES  320U          /* 20 ms at 16 kHz */
#define SPK_PIN        TUYA_GPIO_NUM_39
#define HW_VOLUME      80U           /* tdl volume 0..100 (the tdd_audio default; the loudness steps are in the samples) */
#define FIRST_FRAME_MS 1500U

aq_det_t g_aq_det;

static TDL_AUDIO_HANDLE_T s_dev;
static volatile uint8_t   s_open;
static volatile uint32_t  s_frames;
static int16_t            s_buf[FRAME_SAMPLES];
static uint32_t           s_have;   /* samples in s_buf */
static aq_audio_diag_t    s_diag = {1, 1, 1, 1, 0, -1, -1, 0, 0, 1, 0};

/* SDK read task: frames of any length, cut into 20 ms detector frames */
static void mic_cb(TDL_AUDIO_FRAME_FORMAT_E type, TDL_AUDIO_STATUS_E status, uint8_t *data, uint32_t len)
{
    (void)status;
    if (type != TDL_AUDIO_FRAME_FORMAT_PCM || data == NULL || !s_open) {
        return;
    }
    uint32_t n = len / 2U;
    const uint8_t *p = data;

    while (n > 0U) {
        uint32_t k = FRAME_SAMPLES - s_have;
        k          = k < n ? k : n;
        memcpy(&s_buf[s_have], p, k * 2U); /* data may be unaligned */
        s_have += k;
        p += k * 2U;
        n -= k;
        if (s_have == FRAME_SAMPLES) {
            s_have = 0;
            s_frames++;
            /* deaf while the board plays its own sound (and 150 ms after it) */
            (void)aq_gate_frame(&g_aq_gate, &g_aq_det, s_buf, FRAME_SAMPLES, (uint32_t)tal_system_get_millisecond());
        }
    }
}

void aq_audio_amp(int on)
{
    (void)tkl_gpio_write(SPK_PIN, on ? TUYA_GPIO_LEVEL_HIGH : TUYA_GPIO_LEVEL_LOW);
}

void aq_audio_stop(void)
{
    if (s_open) {
        s_open = 0;
        (void)tdl_audio_close(s_dev);
        s_diag.opened = 0;
        tal_system_sleep(40);
    }
}

uint32_t aq_audio_frames(void)
{
    return s_frames;
}

OPERATE_RET aq_audio_start(void)
{
    aq_audio_stop();
    s_frames = 0;
    s_have   = 0;
    if (s_dev == NULL) { /* register once: a second tdd_audio_register would add a second "audio_codec" node */
        TDD_AUDIO_T5AI_T cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.aec_enable       = 0;
        cfg.ai_chn           = TKL_AI_0;
        cfg.sample_rate      = TKL_AUDIO_SAMPLE_16K;
        cfg.data_bits        = TKL_AUDIO_DATABITS_16;
        cfg.channel          = TKL_AUDIO_CHANNEL_MONO;
        cfg.spk_sample_rate  = TKL_AUDIO_SAMPLE_16K;
        cfg.spk_pin          = SPK_PIN;
        cfg.spk_pin_polarity = TUYA_GPIO_LEVEL_LOW; /* mute level */
        s_diag.rt_register   = tdd_audio_register(CODEC_NAME, cfg);
        if (s_diag.rt_register != OPRT_OK) {
            return s_diag.rt_register;
        }
        s_diag.rt_find = tdl_audio_find(CODEC_NAME, &s_dev);
        if (s_diag.rt_find != OPRT_OK) {
            s_dev = NULL;
            return s_diag.rt_find;
        }
    }
    s_open         = 1; /* before open: the first frames may arrive inside tdl_audio_open */
    s_diag.rt_open = tdl_audio_open(s_dev, mic_cb);
    if (s_diag.rt_open != OPRT_OK) {
        s_open = 0;
        return s_diag.rt_open;
    }
    s_diag.opened    = 1;
    s_diag.rt_volume = tdl_audio_volume_set(s_dev, HW_VOLUME);
    if (!aq_sfx_busy()) {
        aq_audio_amp(0); /* the SDK leaves P39 high (on) after open; off until a sound plays */
    }
    for (uint32_t waited = 0; waited < FIRST_FRAME_MS && s_frames == 0; waited += 10U) {
        tal_system_sleep(10);
    }
    return s_frames != 0U ? OPRT_OK : OPRT_COM_ERROR;
}

OPERATE_RET aq_audio_play(const int16_t *pcm, uint32_t n_samples)
{
    int pk = 0;

    for (uint32_t i = 0; i < n_samples; i++) {
        int a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        pk    = a > pk ? a : pk;
    }
    s_diag.last_peak = pk;
    s_diag.blocks++;
    if (!s_open) {
        s_diag.last_rt = OPRT_RESOURCE_NOT_READY;
        return OPRT_RESOURCE_NOT_READY;
    }
    s_diag.last_rt = tdl_audio_play(s_dev, (uint8_t *)pcm, n_samples * 2U);
    if (s_diag.last_rt == OPRT_OK) {
        s_diag.blocks_ok++;
    }
    return s_diag.last_rt;
}

void aq_audio_diag(aq_audio_diag_t *d)
{
    TUYA_GPIO_LEVEL_E lv  = TUYA_GPIO_LEVEL_LOW;
    int32_t           vol = -1;

    s_diag.p39       = tkl_gpio_read(SPK_PIN, &lv) == OPRT_OK ? (int)lv : -1;
    s_diag.hw_volume = s_open && tkl_ao_get_vol(TKL_AUDIO_TYPE_BOARD, 0, NULL, &vol) == OPRT_OK ? (int)vol : -1;
    *d               = s_diag;
}
