/**
 * @file aq_wifi_cmd.h
 * @brief The serial text of the Wi-Fi commands (0.4.2), pure C so it is tested on a PC.
 *
 * SSIDs and passwords travel as hex of their bytes (any UTF-8, spaces, quotes, commas; "-" = empty), so no character can
 * break the line. Commands (docs/crew-link-protocol.md, section "Wi-Fi commands"):
 *   WIFIJOIN <ssid hex> [<password hex>|-]   join, remember after got_ip, sync the clock
 *   WIFISCAN                                 scan once (2.4 GHz); the list comes back as #WSCAN lines
 *   WIFI                                     the state, one #WSTAT line
 *   WIFILIST | WIFIDEL <n> | WIFIFORGET | WIFIOFF
 * The password is never part of any answer.
 */

#ifndef AQ_WIFI_CMD_H
#define AQ_WIFI_CMD_H

#include <stddef.h>
#include <stdint.h>

#define AQ_WSCAN_MAX 24U /* shortcut: the 24 strongest networks are reported, raise it for crowded places */

/** Why the last attempt failed (the `reason` field of #WSTAT). */
enum { AQ_WR_NONE, AQ_WR_PASSWORD, AQ_WR_NOT_FOUND, AQ_WR_TIMEOUT, AQ_WR_NTP };
/** What the worker is doing (the `phase` field of #WSTAT). */
enum { AQ_WP_IDLE, AQ_WP_SCAN, AQ_WP_JOIN, AQ_WP_NTP };

typedef struct {
    char    ssid[33];
    int8_t  rssi;
    uint8_t channel;
    uint8_t secure; /* 0 = open */
} aq_wscan_ap_t;

typedef struct {
    aq_wscan_ap_t ap[AQ_WSCAN_MAX];
    uint8_t       n;
} aq_wscan_t;

/** Hex of n bytes into out (2n+1 bytes, ends with 0). Returns 2n. */
size_t aq_hex_encode(const uint8_t *in, size_t n, char *out, size_t cap);
/** Decode hex (either case, even length) into at most cap bytes. Returns the byte count, or -1 on a bad digit, an odd length or no room. */
int aq_hex_decode(const char *hex, uint8_t *out, size_t cap);

/**
 * Parse the arguments of WIFIJOIN: "<ssid hex> [<password hex>|-]". The result is NUL terminated; an SSID of 1..32 bytes
 * and a password of 0..63 bytes without a 0 byte are accepted. Returns 0, or -1.
 */
int aq_wifi_join_parse(const char *args, char ssid[33], char pass[64]);

/** Add a scan result: a hidden (empty) SSID is skipped, the same SSID keeps its strongest entry, the list stays sorted strongest first. */
void aq_wscan_add(aq_wscan_t *s, const char *ssid, size_t ssid_len, int rssi, int channel, int secure);

#endif
