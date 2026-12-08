/**
 * @file aq_ble_cfg.c
 * @brief Phone feeding defaults (no SDK calls, so the PC tests can use them), see aq_ble.h.
 */

#include "aq_ble.h"

void aq_ble_cfg_default(aq_ble_cfg_t *c)
{
    c->rssi_thr  = -55;
    c->hold_ms   = 500U;
    c->gap_ms    = 1000U;
    c->cool_ms   = 10000U;
    c->scan_ms   = 0U;
    c->period_ms = 0U;
}
