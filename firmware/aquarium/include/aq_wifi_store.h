/**
 * @file aq_wifi_store.h
 * @brief Remembered Wi-Fi networks (ported from the Ki-board keyboard FR-15): up to 8 networks, LRU by a sequence number,
 *        a versioned + CRC-32 blob, and the reconnect order.
 *        Pure C with no SDK calls (the key-value store comes in through aq_kv_ops_t), so it is tested on a PC.
 *
 * Rules:
 *  - A network is recorded (or its seq refreshed) only after it got an IP address.
 *  - A new SSID in a full list replaces the record with the smallest seq (least recently connected).
 *  - A blob that fails any check (magic, version, length, CRC, field range) is treated as an empty list.
 *  - Nothing here formats a password for a log; callers print SSIDs only.
 */

#ifndef AQ_WIFI_STORE_H
#define AQ_WIFI_STORE_H

#include <stddef.h>
#include <stdint.h>

#define AQ_WIFI_MAX       8U
#define AQ_WIFI_SSID_MAX  32U
#define AQ_WIFI_PASS_MAX  63U /* the WIFI command allows 63 characters */
#define AQ_WIFI_VERSION   1U
#define AQ_WIFI_BLOB_MAX  (9U + AQ_WIFI_MAX * (6U + AQ_WIFI_SSID_MAX + AQ_WIFI_PASS_MAX) + 4U)
#define AQ_WIFI_KEY       "aq_wifis"

typedef struct {
    char     ssid[AQ_WIFI_SSID_MAX + 1U];
    char     pass[AQ_WIFI_PASS_MAX + 1U];
    uint32_t seq; /* last successful connection; larger = more recent */
} aq_wifi_rec_t;

typedef struct {
    aq_wifi_rec_t rec[AQ_WIFI_MAX];
    uint8_t       count;
    uint32_t      next_seq;
} aq_wifi_store_t;

typedef enum { AQ_WIFI_INVALID = 0, AQ_WIFI_ADDED, AQ_WIFI_UPDATED, AQ_WIFI_REPLACED } aq_wifi_result_t;

void aq_wifi_store_init(aq_wifi_store_t *s);
/** Index of the SSID, or -1. */
int aq_wifi_store_find(const aq_wifi_store_t *s, const char *ssid);
/** Got an IP with this network: add it, or refresh its password and seq. When the list is full and the SSID is new, the
 *  smallest seq is replaced; *replaced (33 bytes, may be NULL) receives its SSID. */
aq_wifi_result_t aq_wifi_store_touch(aq_wifi_store_t *s, const char *ssid, const char *pass, char *replaced);
/** 1 when record idx has the largest seq (touching it again would change nothing but the number). */
int aq_wifi_store_is_newest(const aq_wifi_store_t *s, int idx);
/** Delete record idx (0 = ok, -1 = no such record). The records after it move up. */
int aq_wifi_store_remove(aq_wifi_store_t *s, int idx);
void aq_wifi_store_clear(aq_wifi_store_t *s);
/** Record indices, most recently connected first. Returns the count. */
size_t aq_wifi_store_by_recency(const aq_wifi_store_t *s, uint8_t out[AQ_WIFI_MAX]);

/** One access point seen by a scan. */
typedef struct {
    char   ssid[AQ_WIFI_SSID_MAX + 1U];
    int8_t rssi; /* dBm */
} aq_wifi_seen_t;
/** The stored networks that the scan saw, strongest signal first (the best RSSI when an SSID shows up several times);
 *  equal RSSI: most recently connected first (same rule as the keyboard FR-15). Returns the count. */
size_t aq_wifi_store_plan(const aq_wifi_store_t *s, const aq_wifi_seen_t *seen, size_t seen_n, uint8_t out[AQ_WIFI_MAX]);
/** The stored networks that the scan did NOT list (hidden SSIDs), most recently connected first: tried by name only
 *  after every listed network failed. Returns the count. */
size_t aq_wifi_store_hidden(const aq_wifi_store_t *s, const aq_wifi_seen_t *seen, size_t seen_n, uint8_t out[AQ_WIFI_MAX]);

/** Serialize (AQ_WIFI_BLOB_MAX bytes are enough). Returns the length, 0 when cap is too small. */
size_t aq_wifi_store_serialize(const aq_wifi_store_t *s, uint8_t *buf, size_t cap);
/** Parse a blob. 0 = ok; any failure leaves *s empty and returns -1. */
int aq_wifi_store_parse(aq_wifi_store_t *s, const uint8_t *buf, size_t len);

/** Key-value access supplied by the caller (tal_kv on the board, a RAM table in the tests). get returns 0 when the key
 *  exists and copies at most cap bytes, *len = the stored length. */
typedef struct {
    int (*get)(const char *key, uint8_t *buf, size_t cap, size_t *len);
    int (*set)(const char *key, const uint8_t *buf, size_t len);
    int (*del)(const char *key);
} aq_kv_ops_t;

/** Read the list from kv. A missing or bad blob counts as empty. */
void aq_wifi_store_load(aq_wifi_store_t *s, const aq_kv_ops_t *kv);
/** Write the list (an empty list deletes the key). 0 = ok. */
int aq_wifi_store_save(const aq_wifi_store_t *s, const aq_kv_ops_t *kv);

#endif
