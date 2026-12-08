/**
 * @file aq_ble.c
 * @brief BLE passive scan for phone feeding, see aq_ble.h. Scan setup follows the RF probe (rf_probe BLE mode).
 */

#include "aq_ble.h"

#include <string.h>

#include "tal_api.h"
#include "tal_bluetooth.h"

aq_ble_cfg_t g_aq_ble_cfg;

static volatile uint8_t  s_ready, s_scan;
static volatile uint32_t s_reports, s_near, s_near_seq;
static volatile int8_t   s_win_max = -127; /* strongest RSSI since the last poll */
static uint32_t          s_seen_seq, s_chain_start, s_last_near, s_cool_until, s_max_ms;
static int               s_max_rssi = -127;
static uint8_t           s_dual_boot, s_dual_run;      /* dual-role experiment, see aq_ble.h */
static volatile uint8_t  s_adv, s_peer_conn;
static uint32_t          s_last_feed_ms;

/* BLE task: only the RSSI is read. peer_addr and the payload are not touched. */
static void ble_evt(TAL_BLE_EVT_PARAMS_T *ev)
{
    if (ev != NULL && ev->type == TAL_BLE_EVT_PERIPHERAL_CONNECT) {
        s_peer_conn = 1;
        return;
    }
    if (ev != NULL && ev->type == TAL_BLE_EVT_DISCONNECT) {
        s_peer_conn = 0;
        return;
    }
    if (ev == NULL || ev->type != TAL_BLE_EVT_ADV_REPORT) {
        return;
    }
    int rssi = ev->ble_event.adv_report.rssi;
    s_reports++;
    if (rssi > s_win_max) {
        s_win_max = (int8_t)rssi;
    }
    if (rssi >= g_aq_ble_cfg.rssi_thr) {
        s_near++;
        s_near_seq++;
    }
}

int aq_ble_start(void)
{
    if (!s_ready) {
        TAL_BLE_ROLE_E role = s_dual_boot ? (TAL_BLE_ROLE_E)(TAL_BLE_ROLE_CENTRAL | TAL_BLE_ROLE_PERIPERAL) : TAL_BLE_ROLE_CENTRAL;
        if (tal_ble_bt_init(role, ble_evt) != OPRT_OK) {
            return -1;
        }
        s_dual_run = s_dual_boot;
        s_ready    = 1;
    }
    if (s_scan) {
        return 0;
    }
    /* filter_dup = 0: every report counts, so a phone that advertises often gives a steady stream of RSSI values */
    TAL_BLE_SCAN_PARAMS_T sp = {.type = TAL_BLE_SCAN_TYPE_PASSIVE, .scan_interval = 32, .scan_window = 32,
                                .timeout = 0, .filter_dup = 0};
    if (tal_ble_scan_start(&sp) != OPRT_OK) {
        return -1;
    }
    s_scan = 1;
    return 0;
}

void aq_ble_stop(void)
{
    if (s_scan) {
        (void)tal_ble_scan_stop();
        s_scan = 0;
    }
}

int aq_ble_running(void)
{
    return s_scan;
}

int aq_ble_poll(uint32_t now_ms)
{
    /* time-shared scan: scan_ms of every period_ms */
    if (g_aq_ble_cfg.period_ms != 0U && s_ready) {
        uint32_t phase = now_ms % g_aq_ble_cfg.period_ms;
        if (phase < g_aq_ble_cfg.scan_ms && !s_scan) {
            (void)aq_ble_start();
        } else if (phase >= g_aq_ble_cfg.scan_ms && s_scan) {
            aq_ble_stop();
        }
    }
    int8_t wm = s_win_max;
    s_win_max = -127;
    if (wm > s_max_rssi || (int32_t)(now_ms - s_max_ms) > 1000) {
        s_max_rssi = wm;
        s_max_ms   = now_ms;
    }
    uint32_t seq = s_near_seq;
    if (seq == s_seen_seq) {
        return 0;
    }
    s_seen_seq = seq;
    if ((int32_t)(now_ms - s_last_near) > (int32_t)g_aq_ble_cfg.gap_ms) {
        s_chain_start = now_ms; /* a new run of near reports */
    }
    s_last_near = now_ms;
    if ((int32_t)(now_ms - s_chain_start) >= (int32_t)g_aq_ble_cfg.hold_ms && (int32_t)(now_ms - s_cool_until) >= 0) {
        s_last_feed_ms = now_ms - s_chain_start;
        s_cool_until  = now_ms + g_aq_ble_cfg.cool_ms;
        s_chain_start = now_ms;
        return 1;
    }
    return 0;
}

int aq_ble_max_rssi(void)
{
    return s_max_rssi;
}

uint32_t aq_ble_reports(void)
{
    return s_reports;
}

uint32_t aq_ble_near_reports(void)
{
    return s_near;
}

void aq_ble_set_dual_boot(int on)
{
    s_dual_boot = on ? 1U : 0U;
}

int aq_ble_dual_boot(void)
{
    return s_dual_boot;
}

int aq_ble_dual_running(void)
{
    return s_dual_run && s_ready;
}

int aq_ble_adv(int on)
{
    if (!aq_ble_dual_running()) {
        return -1;
    }
    if (!on) {
        s_adv = 0;
        return (int)tal_ble_advertising_stop();
    }
    if (s_adv) {
        return 0;
    }
    static uint8_t     adv_bytes[] = {2, 0x01, 0x06, 7, 0x09, 'K', 'i', 'A', 'q', 'u', 'a'}; /* flags + complete local name */
    TAL_BLE_DATA_T     adv         = {.len = sizeof(adv_bytes), .p_data = adv_bytes};
    TAL_BLE_DATA_T     rsp         = {.len = sizeof(adv_bytes), .p_data = adv_bytes};
    TAL_BLE_ADV_PARAMS_T ap        = {.adv_interval_min = 160, .adv_interval_max = 240, .adv_type = TAL_BLE_ADV_TYPE_CS_UNDIR}; /* 100..150 ms */
    int rt = (int)tal_ble_advertising_data_set(&adv, &rsp);
    if (rt != 0) {
        return rt;
    }
    rt = (int)tal_ble_advertising_start(&ap);
    s_adv = rt == 0 ? 1U : 0U;
    return rt;
}

int aq_ble_peripheral_state(void)
{
    return s_peer_conn ? 2 : (s_adv ? 1 : 0);
}

uint32_t aq_ble_last_feed_ms(void)
{
    return s_last_feed_ms;
}
