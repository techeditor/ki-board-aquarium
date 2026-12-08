/**
 * @file aq_input.c
 * @brief Key and EC11 scanning, see aq_input.h. Same pin setup and decoding as the keyboard repository's
 * firmware/bringup/input_scan (keys: internal pull-up, active low; EC11 A/B: floating input, external pull-ups).
 */
#include "aq_input.h"

#include <stdint.h>

#include "agentic_board_io.h"
#include "tal_api.h"
#include "tkl_gpio.h"

#define POLL_MS         2U
#define KEY_DEBOUNCE_MS 20U
#define ENC_DEBOUNCE_MS 2U
#define SUBSTEPS        4
#define QN              16U
#define LONG_MS         700U
#define KNOB            6 /* index of the EC11 switch in s_key */

typedef struct {
    TUYA_GPIO_NUM_E   pin;
    TUYA_GPIO_LEVEL_E stable, cand;
    uint32_t          since;
    uint8_t           ev;
    uint32_t          down_at;  /* knob switch only: when the press was seen */
    uint8_t           long_sent;
} key_t_;

static key_t_ s_key[7] = {
    {AK_KEY1_PIN, 0, 0, 0, AQ_EV_K1}, {AK_KEY2_PIN, 0, 0, 0, AQ_EV_K2}, {AK_KEY3_PIN, 0, 0, 0, AQ_EV_K3},
    {AK_KEY4_PIN, 0, 0, 0, AQ_EV_K4}, {AK_KEY5_PIN, 0, 0, 0, AQ_EV_K5}, {AK_KEY6_PIN, 0, 0, 0, AQ_EV_K6},
    {AK_EC11_SW_PIN, 0, 0, 0, AQ_EV_ENC_PRESS},
};
static TUYA_GPIO_LEVEL_E s_a, s_ca, s_b, s_cb;
static uint32_t          s_sa, s_sb;
static uint8_t           s_code;
static int               s_acc;
static volatile uint8_t  s_q[QN];
static volatile uint32_t s_head, s_tail; /* producer: scan thread (head), consumer: main thread (tail) */
static THREAD_HANDLE     s_thread;
static volatile int      s_ok;

/* index (prev<<2 | new): +1 one sub-step clockwise, -1 counter-clockwise, 0 none / illegal */
static const int8_t k_quad[16] = {0, -1, +1, 0, +1, 0, 0, -1, -1, 0, 0, +1, 0, +1, -1, 0};

static void push(uint8_t ev)
{
    uint32_t h = s_head;
    if (h - s_tail >= QN) {
        return; /* full: drop */
    }
    s_q[h % QN] = ev;
    s_head      = h + 1U;
}

static int phase(TUYA_GPIO_NUM_E pin, TUYA_GPIO_LEVEL_E *stable, TUYA_GPIO_LEVEL_E *cand, uint32_t *since, uint32_t now)
{
    TUYA_GPIO_LEVEL_E raw;
    if (tkl_gpio_read(pin, &raw) != OPRT_OK) {
        return 0;
    }
    if (raw != *cand) {
        *cand  = raw;
        *since = now;
        return 0;
    }
    if (raw == *stable || now - *since < ENC_DEBOUNCE_MS) {
        return 0;
    }
    *stable = raw;
    return 1;
}

static void scan_thread(void *arg)
{
    (void)arg;
    while (1) {
        uint32_t now = (uint32_t)tal_system_get_millisecond();
        for (int i = 0; i < 7; i++) {
            TUYA_GPIO_LEVEL_E raw;
            key_t_           *k = &s_key[i];
            if (tkl_gpio_read(k->pin, &raw) != OPRT_OK) {
                continue;
            }
            if (raw != k->cand) {
                k->cand  = raw;
                k->since = now;
            } else if (raw != k->stable && now - k->since >= KEY_DEBOUNCE_MS) {
                k->stable = raw;
                if (i == KNOB) { /* a short press counts on release, so that a long press can be told apart */
                    if (raw == TUYA_GPIO_LEVEL_LOW) {
                        k->down_at   = now;
                        k->long_sent = 0;
                    } else if (!k->long_sent) {
                        push(k->ev);
                    }
                } else if (raw == TUYA_GPIO_LEVEL_LOW) { /* pressed (active low); release is ignored */
                    push(k->ev);
                }
            }
            if (i == KNOB && k->stable == TUYA_GPIO_LEVEL_LOW && !k->long_sent && now - k->down_at >= LONG_MS) {
                k->long_sent = 1;
                push(AQ_EV_ENC_LONG);
            }
        }
        int ch = phase(AK_EC11_A_PIN, &s_a, &s_ca, &s_sa, now);
        ch |= phase(AK_EC11_B_PIN, &s_b, &s_cb, &s_sb, now);
        if (ch) {
            uint8_t code = (uint8_t)(((s_a == TUYA_GPIO_LEVEL_HIGH) << 1) | (s_b == TUYA_GPIO_LEVEL_HIGH));
            int8_t  d    = k_quad[(s_code << 2) | code];
            s_code       = code;
            s_acc += d;
            if (s_acc >= SUBSTEPS) {
                s_acc -= SUBSTEPS;
                push(AQ_EV_ENC_CW);
            } else if (s_acc <= -SUBSTEPS) {
                s_acc += SUBSTEPS;
                push(AQ_EV_ENC_CCW);
            }
        }
        tal_system_sleep(POLL_MS);
    }
}

static int pin_in(TUYA_GPIO_NUM_E pin, TUYA_GPIO_MODE_E mode, TUYA_GPIO_LEVEL_E *lv)
{
    TUYA_GPIO_BASE_CFG_T c = {.mode = mode, .direct = TUYA_GPIO_INPUT, .level = TUYA_GPIO_LEVEL_HIGH};
    if (tkl_gpio_init(pin, &c) != OPRT_OK) {
        return -1;
    }
    return tkl_gpio_read(pin, lv) == OPRT_OK ? 0 : -1;
}

int aq_input_init(void)
{
    uint32_t now = (uint32_t)tal_system_get_millisecond();

    for (int i = 0; i < 7; i++) {
        TUYA_GPIO_LEVEL_E lv;
        if (pin_in(s_key[i].pin, TUYA_GPIO_PULLUP, &lv) != 0) {
            return -1;
        }
        s_key[i].stable = s_key[i].cand = lv;
        s_key[i].since                  = now;
    }
    if (pin_in(AK_EC11_A_PIN, TUYA_GPIO_FLOATING, &s_a) != 0 || pin_in(AK_EC11_B_PIN, TUYA_GPIO_FLOATING, &s_b) != 0) {
        return -1;
    }
    s_ca = s_a;
    s_cb = s_b;
    s_sa = s_sb = now;
    s_code      = (uint8_t)(((s_a == TUYA_GPIO_LEVEL_HIGH) << 1) | (s_b == TUYA_GPIO_LEVEL_HIGH));
    THREAD_CFG_T cfg = {.stackDepth = 3072U, .priority = THREAD_PRIO_2, .thrdname = "aq_input"};
    if (tal_thread_create_and_start(&s_thread, NULL, NULL, scan_thread, NULL, &cfg) != OPRT_OK) {
        return -1;
    }
    s_ok = 1;
    return 0;
}

int aq_input_poll(void)
{
    uint32_t t = s_tail;
    if (!s_ok || t == s_head) {
        return AQ_EV_NONE;
    }
    int ev = s_q[t % QN];
    s_tail = t + 1U;
    return ev;
}

int aq_input_held(int ev)
{
    for (int i = 0; i < 7; i++) {
        if (s_key[i].ev == ev) {
            return s_ok && s_key[i].stable == TUYA_GPIO_LEVEL_LOW;
        }
    }
    return 0;
}
