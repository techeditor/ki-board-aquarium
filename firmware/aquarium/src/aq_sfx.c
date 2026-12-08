/**
 * @file aq_sfx.c
 * @brief Bubble sound and test tone playback through the shared audio device (aq_audio.c), see aq_sfx.h.
 */

#include "aq_sfx.h"

#include <string.h>

#include "aq_audio.h"
#include "tal_api.h"

#define PIECE      320U  /* samples per write: 20 ms */
#define AMP_ON_MS  30U   /* P39 high -> amplifier settled */
#define DRAIN_MS   150U  /* after the last write: the driver FIFO (40 ms) and the DAC play out */
#define SFX_STACK  (6U * 1024U)

aq_gate_t g_aq_gate;

enum { REQ_NONE, REQ_BUBBLE, REQ_TONE };

static THREAD_HANDLE     s_thread;
static volatile uint8_t  s_req;
static volatile uint8_t  s_busy;
static volatile int      s_level;
static volatile uint32_t s_seed, s_tone_ms;
static volatile float    s_tone_hz;
static volatile uint32_t s_played, s_failed;
static const char       *s_fail_step = "-";
static aq_bsnd_t         s_snd;
static aq_tone_t         s_tone;
static int16_t           s_buf[PIECE];

/* 0 = every block was accepted by the driver */
static int play(int kind)
{
    uint32_t n;
    uint32_t t0 = (uint32_t)tal_system_get_millisecond(), total;

    if (kind == REQ_TONE) {
        aq_tone_start(&s_tone, s_tone_hz, s_tone_ms, aq_bsnd_level_peak(s_level));
        total = s_tone.n;
    } else {
        aq_bsnd_start(&s_snd, s_seed, aq_bsnd_level_peak(s_level));
        total = s_snd.total;
    }
    aq_audio_amp(1);
    tal_system_sleep(AMP_ON_MS);
    int rt = 0;
    while ((n = kind == REQ_TONE ? aq_tone_render(&s_tone, s_buf, PIECE) : aq_bsnd_render(&s_snd, s_buf, PIECE)) > 0U) {
        if (n < PIECE) {
            memset(&s_buf[n], 0, (PIECE - n) * 2U);
        }
        OPERATE_RET pr = aq_audio_play(s_buf, PIECE);
        if (pr != OPRT_OK) {
            s_fail_step = pr == OPRT_RESOURCE_NOT_READY ? "not_open" : (pr == OPRT_TIMEOUT ? "play_timeout" : "play");
            rt          = -1;
            break;
        }
    }
    if (rt == 0) { /* wall time of the whole sound plus the drain, so the end is not cut by the amplifier */
        uint32_t want = AMP_ON_MS + total * 1000U / AQ_BSND_RATE + DRAIN_MS;
        while ((uint32_t)tal_system_get_millisecond() - t0 < want) {
            tal_system_sleep(10);
        }
    }
    aq_audio_amp(0);
    return rt;
}

static void sfx_thread(void *arg)
{
    (void)arg;
    for (;;) {
        if (s_req == REQ_NONE) {
            tal_system_sleep(10);
            continue;
        }
        aq_gate_begin(&g_aq_gate);
        int rt = play(s_req);
        aq_gate_end(&g_aq_gate, (uint32_t)tal_system_get_millisecond());
        if (rt == 0) {
            s_played++;
        } else {
            s_failed++;
        }
        s_req  = REQ_NONE;
        s_busy = 0;
    }
}

int aq_sfx_init(void)
{
    THREAD_CFG_T tc = {.stackDepth = SFX_STACK, .priority = THREAD_PRIO_2, .thrdname = "aq_sfx"};

    return tal_thread_create_and_start(&s_thread, NULL, NULL, sfx_thread, NULL, &tc) == OPRT_OK ? 0 : -1;
}

static int request(int kind, int level)
{
    if (s_thread == NULL || s_busy) {
        return 0;
    }
    s_busy  = 1;
    s_level = level;
    aq_gate_begin(&g_aq_gate); /* closed at once, not when the thread wakes up */
    s_req = (uint8_t)kind;
    return 1;
}

int aq_sfx_play(int level, uint32_t seed)
{
    if (s_thread == NULL || s_busy) {
        return 0;
    }
    s_seed = seed;
    return request(REQ_BUBBLE, level);
}

int aq_sfx_tone(float hz, uint32_t ms, int level)
{
    if (s_thread == NULL || s_busy) {
        return 0;
    }
    s_tone_hz = hz;
    s_tone_ms = ms;
    return request(REQ_TONE, level);
}

int aq_sfx_busy(void)
{
    return s_busy;
}

uint32_t aq_sfx_played(void)
{
    return s_played;
}

uint32_t aq_sfx_failed(void)
{
    return s_failed;
}

const char *aq_sfx_fail_step(void)
{
    return s_fail_step;
}
