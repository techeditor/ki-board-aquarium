/* 0.4.2: the Wi-Fi command text (aq_wifi_cmd.c): hex SSID and password, WIFIJOIN arguments, the scan list. */

#include "aq_wifi_cmd.h"

static void t42_hex(void)
{
    char    h[64];
    uint8_t b[16];

    CHECK(aq_hex_encode((const uint8_t *)"Ab \xE4\xB8\xAD", 6, h, sizeof(h)) == 12 && strcmp(h, "416220e4b8ad") == 0);
    CHECK(aq_hex_encode((const uint8_t *)"abc", 3, h, 6) == 0 && h[0] == '\0'); /* no room */
    CHECK(aq_hex_decode("416220E4B8ad", b, sizeof(b)) == 6 && memcmp(b, "Ab \xE4\xB8\xAD", 6) == 0);
    CHECK(aq_hex_decode("", b, sizeof(b)) == 0);
    CHECK(aq_hex_decode("4", b, sizeof(b)) == -1 && aq_hex_decode("4g", b, sizeof(b)) == -1 && aq_hex_decode("4142", b, 1) == -1);
}

/* the Companion's encoding of one string, for the cases below */
static void t42_enc(const char *s, char *out, size_t cap)
{
    (void)aq_hex_encode((const uint8_t *)s, strlen(s), out, cap);
}

static void t42_join(void)
{
    char ssid[33], pass[64], a[300], h1[80], h2[140];

    /* a Chinese SSID with a space, a password with spaces, quotes, commas and a semicolon */
    t42_enc("我的 Wi-Fi", h1, sizeof(h1));
    t42_enc("p w,\"d\\;'  x", h2, sizeof(h2));
    snprintf(a, sizeof(a), " %s %s", h1, h2);
    CHECK(aq_wifi_join_parse(a, ssid, pass) == 0);
    CHECK(strcmp(ssid, "我的 Wi-Fi") == 0 && strcmp(pass, "p w,\"d\\;'  x") == 0);
    /* an open network: no password, or "-" */
    snprintf(a, sizeof(a), "%s", h1);
    CHECK(aq_wifi_join_parse(a, ssid, pass) == 0 && pass[0] == '\0' && strcmp(ssid, "我的 Wi-Fi") == 0);
    snprintf(a, sizeof(a), "%s -", h1);
    CHECK(aq_wifi_join_parse(a, ssid, pass) == 0 && pass[0] == '\0');
    /* the longest SSID (32 bytes) and password (63 bytes) */
    char l1[80], l2[140], s32[33], p63[64];
    memset(s32, 'S', 32);
    s32[32] = '\0';
    memset(p63, 'p', 63);
    p63[63] = '\0';
    t42_enc(s32, l1, sizeof(l1));
    t42_enc(p63, l2, sizeof(l2));
    snprintf(a, sizeof(a), "%s %s", l1, l2);
    CHECK(aq_wifi_join_parse(a, ssid, pass) == 0 && strcmp(ssid, s32) == 0 && strcmp(pass, p63) == 0);
    /* refused: no SSID, a 33 byte SSID, a 64 byte password, odd or bad hex, a 0 byte, extra words */
    CHECK(aq_wifi_join_parse("", ssid, pass) == -1 && aq_wifi_join_parse("  ", ssid, pass) == -1);
    t42_enc("012345678901234567890123456789012", l1, sizeof(l1));
    CHECK(aq_wifi_join_parse(l1, ssid, pass) == -1);
    snprintf(a, sizeof(a), "41 %s70", l2);
    CHECK(aq_wifi_join_parse(a, ssid, pass) == -1 && ssid[0] == '\0' && pass[0] == '\0');
    CHECK(aq_wifi_join_parse("414", ssid, pass) == -1 && aq_wifi_join_parse("41 4z", ssid, pass) == -1);
    CHECK(aq_wifi_join_parse("4100 41", ssid, pass) == -1 && aq_wifi_join_parse("41 4100", ssid, pass) == -1);
    CHECK(aq_wifi_join_parse("41 4242 4343", ssid, pass) == -1);
    CHECK(aq_wifi_join_parse("41 4z", ssid, pass) == -1 && ssid[0] == '\0' && pass[0] == '\0');
}

static void t42_scan(void)
{
    aq_wscan_t s;

    memset(&s, 0, sizeof(s));
    aq_wscan_add(&s, "home", 4, -70, 6, 1);
    aq_wscan_add(&s, "cafe", 4, -50, 1, 0);
    aq_wscan_add(&s, "", 0, -30, 3, 1);        /* hidden: skipped */
    aq_wscan_add(&s, "home", 4, -60, 11, 1);   /* the same SSID, stronger: replaces */
    aq_wscan_add(&s, "home", 4, -80, 2, 1);    /* weaker: ignored */
    aq_wscan_add(&s, "\xE4\xB8\xAD", 3, -65, 4, 1);
    CHECK(s.n == 3 && strcmp(s.ap[0].ssid, "cafe") == 0 && s.ap[0].secure == 0 && s.ap[0].channel == 1);
    CHECK(strcmp(s.ap[1].ssid, "home") == 0 && s.ap[1].rssi == -60 && s.ap[1].channel == 11 && s.ap[1].secure == 1);
    CHECK(strcmp(s.ap[2].ssid, "\xE4\xB8\xAD") == 0 && s.ap[2].rssi == -65);
    /* a full list keeps the strongest */
    memset(&s, 0, sizeof(s));
    for (int i = 0; i < 40; i++) {
        char nm[8];
        snprintf(nm, sizeof(nm), "n%d", i);
        aq_wscan_add(&s, nm, strlen(nm), -90 + i, 1 + i % 13, 1);
    }
    CHECK(s.n == AQ_WSCAN_MAX && s.ap[0].rssi == -51 && s.ap[AQ_WSCAN_MAX - 1U].rssi == -74);
    for (int i = 1; i < s.n; i++) {
        CHECK(s.ap[i - 1].rssi >= s.ap[i].rssi);
    }
    aq_wscan_add(&s, "toolong0123456789012345678901234567890", 37, -1, 1, 1); /* 37 bytes: not an SSID */
    CHECK(s.ap[0].rssi == -51);
}

static void test_042(void)
{
    t42_hex();
    t42_join();
    t42_scan();
}
