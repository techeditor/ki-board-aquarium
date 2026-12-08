/**
 * @file aq_nettime.h
 * @brief Network time: scan, join the most recently used saved Wi-Fi that is in range (up to 8 are remembered, see
 *        aq_wifi_store.h; the next one is tried when one fails), ask an NTP server (own 48-byte SNTP client over a UDP
 *        socket), then disconnect again. Nothing is sent to the Tuya cloud. A worker thread does the blocking part so the
 *        tank keeps its frame rate; it runs at boot (after 8 s) and every 6 hours, and when a new Wi-Fi is given with WIFI.
 *
 * The saved SSIDs and passwords sit in the KV store; treat them as readable by anyone who holds the board and a flash
 * reader. They are never printed or drawn: only SSIDs leave this module.
 */

#ifndef AQ_NETTIME_H
#define AQ_NETTIME_H

#include <stddef.h>
#include <stdint.h>

#include "aq_ui.h"
#include "aq_wifi_cmd.h"

/** Start the KV store and read the saved Wi-Fi list. */
void aq_nettime_init(void);
/** Call every frame. enabled = the "network time sync" setting. */
void aq_nettime_tick(uint32_t now_ms, int enabled);
/** 1 once per new time; *utc = UTC seconds since 1970. */
int aq_nettime_take(uint32_t *utc);
/** AQ_WIFI_* for the information page. */
int aq_nettime_state(void);
/** 1 while the worker thread uses the radio (the main loop pauses BLE scanning meanwhile). */
int aq_nettime_busy(void);
/** Join this Wi-Fi now; on got_ip it is saved. The strings are copied and the caller should wipe its copy. 0 = started. */
int aq_nettime_connect_new(const char *ssid, const char *pwd);
int aq_nettime_has_saved(void);
/** Number of saved networks (0..8). Index 0 is the most recently connected one in aq_nettime_ssid / aq_nettime_delete. */
int aq_nettime_count(void);
/** SSID (never the password) of saved network i, most recently connected first. 0 = ok. */
int aq_nettime_ssid(int i, char *out, size_t n);
/** Delete saved network i (same order). 0 = ok, -1 = no such entry, -2 = busy (a sync is running), else the KV error. */
int aq_nettime_delete(int i);
/** Delete all saved networks. 0 = ok, -2 = busy, else the KV error. */
int aq_nettime_forget(void);
void aq_nettime_disconnect(void);
/** Scan once on the worker thread (the WIFISCAN command; the main loop pauses BLE meanwhile). 0 = started, -1 = busy. */
int aq_nettime_scan_start(void);
/** The finished scan (strongest first), once; NULL while there is none. */
const aq_wscan_t *aq_nettime_scan_take(void);
/** 1 when this SSID is in the saved list. */
int aq_nettime_is_saved(const char *ssid);
/** AQ_WP_*: what the worker does now. */
int aq_nettime_phase(void);
/** AQ_WR_*: why the last join / sync failed (AQ_WR_NONE after a success). */
int aq_nettime_reason(void);
/** The SSID of the last attempt ("" before the first). */
const char *aq_nettime_last_ssid(void);
/** 1 while the radio holds an IP address; then *rssi (dBm) and ip (dotted text) are filled. The board only stays connected for the clock exchange. */
int aq_nettime_link(int *rssi, char *ip, size_t ip_n);
/** Start a sync at once (the TIME SYNC command). */
void aq_nettime_sync_now(void);
/** Counters for STAT. */
uint32_t aq_nettime_syncs(void);
uint32_t aq_nettime_fails(void);

#endif
