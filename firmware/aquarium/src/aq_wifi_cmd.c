/**
 * @file aq_wifi_cmd.c
 * @brief See aq_wifi_cmd.h.
 */

#include "aq_wifi_cmd.h"

#include <string.h>

static int nib(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

size_t aq_hex_encode(const uint8_t *in, size_t n, char *out, size_t cap)
{
    static const char d[] = "0123456789abcdef";

    if (cap < 2U * n + 1U) {
        if (cap > 0U) {
            out[0] = '\0';
        }
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        out[2U * i]      = d[in[i] >> 4];
        out[2U * i + 1U] = d[in[i] & 15U];
    }
    out[2U * n] = '\0';
    return 2U * n;
}

int aq_hex_decode(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = strlen(hex);

    if (n % 2U != 0U || n / 2U > cap) {
        return -1;
    }
    for (size_t i = 0; i < n / 2U; i++) {
        int h = nib(hex[2U * i]), l = nib(hex[2U * i + 1U]);
        if (h < 0 || l < 0) {
            return -1;
        }
        out[i] = (uint8_t)(h << 4 | l);
    }
    return (int)(n / 2U);
}

int aq_wifi_join_parse(const char *args, char ssid[33], char pass[64])
{
    char     a[2U * 32U + 1U], b[2U * 63U + 1U];
    uint8_t  raw[64];
    size_t   i = 0, j = 0;

    memset(ssid, 0, 33);
    memset(pass, 0, 64);
    while (*args == ' ') {
        args++;
    }
    while (*args != '\0' && *args != ' ' && i < sizeof(a) - 1U) {
        a[i++] = *args++;
    }
    a[i] = '\0';
    if (*args != '\0' && *args != ' ') {
        return -1; /* SSID longer than 32 bytes */
    }
    while (*args == ' ') {
        args++;
    }
    while (*args != '\0' && *args != ' ' && j < sizeof(b) - 1U) {
        b[j++] = *args++;
    }
    b[j] = '\0';
    if (*args != '\0') {
        return -1; /* a password longer than 63 bytes, or extra words */
    }
    int n = aq_hex_decode(a, raw, 32);
    if (n < 1 || memchr(raw, 0, (size_t)n) != NULL) {
        return -1;
    }
    memcpy(ssid, raw, (size_t)n);
    if (j > 0U && !(j == 1U && b[0] == '-')) {
        int m = aq_hex_decode(b, raw, 63);
        if (m < 0 || memchr(raw, 0, (size_t)m) != NULL) {
            memset(ssid, 0, 33);
            return -1;
        }
        memcpy(pass, raw, (size_t)m);
    }
    memset(raw, 0, sizeof(raw));
    memset(b, 0, sizeof(b));
    return 0;
}

void aq_wscan_add(aq_wscan_t *s, const char *ssid, size_t ssid_len, int rssi, int channel, int secure)
{
    aq_wscan_ap_t ap;

    if (ssid_len == 0U || ssid_len > 32U || ssid[0] == '\0') {
        return;
    }
    memset(&ap, 0, sizeof(ap));
    memcpy(ap.ssid, ssid, ssid_len);
    ap.rssi    = (int8_t)(rssi < -127 ? -127 : (rssi > 0 ? 0 : rssi));
    ap.channel = (uint8_t)channel;
    ap.secure  = (uint8_t)(secure != 0);
    for (uint8_t i = 0; i < s->n; i++) {
        if (strcmp(s->ap[i].ssid, ap.ssid) == 0) {
            if (ap.rssi <= s->ap[i].rssi) {
                return;
            }
            for (uint8_t k = i; k + 1U < s->n; k++) { /* drop the weaker one, insert again below */
                s->ap[k] = s->ap[k + 1U];
            }
            s->n--;
            break;
        }
    }
    uint8_t pos = 0;
    while (pos < s->n && s->ap[pos].rssi >= ap.rssi) {
        pos++;
    }
    if (pos >= AQ_WSCAN_MAX) {
        return;
    }
    uint8_t last = s->n < AQ_WSCAN_MAX ? s->n : (uint8_t)(AQ_WSCAN_MAX - 1U);
    for (uint8_t k = last; k > pos; k--) {
        s->ap[k] = s->ap[k - 1U];
    }
    s->ap[pos] = ap;
    if (s->n < AQ_WSCAN_MAX) {
        s->n++;
    }
}
