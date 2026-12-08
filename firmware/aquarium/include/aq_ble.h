/**
 * @file aq_ble.h
 * @brief Phone feeding, plan A: a BLE passive scan; a very strong RSSI that lasts about a second means "a phone is held
 *        against the tank", and the main loop drops food from the top.
 *
 * Privacy: the scan callback reads the RSSI of an advertising report and nothing else. The peer address and the payload
 * are never read, shown, logged or stored, and nothing identifies one phone from another (plan A feeds for anyone).
 */

#ifndef AQ_BLE_H
#define AQ_BLE_H

#include <stdint.h>

typedef struct {
    int      rssi_thr;   /* dBm, a report at or above this counts as "near" (default -55) */
    uint32_t hold_ms;    /* the near reports must last this long (default 500) */
    uint32_t gap_ms;     /* ... with no gap longer than this between two near reports (default 1000) */
    uint32_t cool_ms;    /* no new feeding within this time (default 10000) */
    uint32_t scan_ms;    /* time-shared scan: scan this long ... (0 = scan all the time, default) */
    uint32_t period_ms;  /* ... in every period (default 0) */
} aq_ble_cfg_t;

extern aq_ble_cfg_t g_aq_ble_cfg;

void aq_ble_cfg_default(aq_ble_cfg_t *c);

/** Start the scan (initialises the BLE stack on the first call). Returns 0 on success. */
int  aq_ble_start(void);
/** Stop the scan; the stack stays initialised. */
void aq_ble_stop(void);
int  aq_ble_running(void);

/** Call from the main thread at least every 50 ms. Returns 1 once when a phone feeding should happen. */
int aq_ble_poll(uint32_t now_ms);

/* ---- 0.3.0 dual-role experiment (serial command BLEDUAL; default off, feeding is not affected when off) ----
 * The stack role is chosen when the BLE stack is first initialised (the SDK cannot de-init and re-init it safely: tal_ble_bt_deinit
 * frees the service tables but leaves the pointers set). So BLEDUAL on / off only sets a flag that the NEXT boot uses
 * (TAL_BLE_ROLE_CENTRAL | TAL_BLE_ROLE_PERIPERAL = the Tuya common GATT service is registered next to the passive scan);
 * advertising is then started and stopped at run time. */
void aq_ble_set_dual_boot(int on);
int  aq_ble_dual_boot(void);
/** 1 when the running stack was initialised with both roles. */
int  aq_ble_dual_running(void);
/** Start / stop connectable advertising (only with dual_running). Returns 0 on success, else the SDK error (or -1 = not dual). */
int  aq_ble_adv(int on);
/** 0 = not advertising, 1 = advertising, 2 = a central is connected to our GATT service. */
int  aq_ble_peripheral_state(void);
/** Time from the first near report of the last feeding to its trigger, ms (0 = none yet). */
uint32_t aq_ble_last_feed_ms(void);

/** Strongest RSSI seen in the last second (dBm, -127 when none) and counters, for STAT. */
int      aq_ble_max_rssi(void);
uint32_t aq_ble_reports(void);
uint32_t aq_ble_near_reports(void);

#endif /* AQ_BLE_H */
