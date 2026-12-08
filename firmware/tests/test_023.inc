/* Tests and screenshots of the 0.2.3 parts (included by test_host.c): the Wi-Fi list store (8 networks, LRU, CRC blob, the old
 * single "aq_wifi" key is ignored), the Saved Wi-Fi menu page, the shared hourly limit of the Kiro random / on-the-hour triggers. */

#include "aq_wifi_store.h"

/* a RAM key-value table standing in for tal_kv */
typedef struct {
    char    key[16];
    uint8_t val[AQ_WIFI_BLOB_MAX];
    size_t  len;
    int     used;
} fkv_t;
static fkv_t s_fkv[4];

static fkv_t *fkv_find(const char *key)
{
    for (int i = 0; i < 4; i++) {
        if (s_fkv[i].used && strcmp(s_fkv[i].key, key) == 0) {
            return &s_fkv[i];
        }
    }
    return NULL;
}

static int fkv_get(const char *key, uint8_t *buf, size_t cap, size_t *len)
{
    fkv_t *e = fkv_find(key);
    if (e == NULL) {
        return -1;
    }
    memcpy(buf, e->val, e->len < cap ? e->len : cap);
    *len = e->len;
    return 0;
}

static int fkv_set(const char *key, const uint8_t *buf, size_t len)
{
    fkv_t *e = fkv_find(key);
    for (int i = 0; e == NULL && i < 4; i++) {
        e = s_fkv[i].used ? NULL : &s_fkv[i];
    }
    if (e == NULL || len > sizeof(e->val)) {
        return -1;
    }
    snprintf(e->key, sizeof(e->key), "%s", key);
    memcpy(e->val, buf, len);
    e->len  = len;
    e->used = 1;
    return 0;
}

static int fkv_del(const char *key)
{
    fkv_t *e = fkv_find(key);
    if (e != NULL) {
        memset(e, 0, sizeof(*e));
    }
    return 0;
}

static const aq_kv_ops_t k_fkv = {fkv_get, fkv_set, fkv_del};

static void test_wifi_store(void)
{
    aq_wifi_store_t s, t;
    char            gone[AQ_WIFI_SSID_MAX + 1U], nm[16];
    uint8_t         buf[AQ_WIFI_BLOB_MAX], order[AQ_WIFI_MAX];

    /* add, update, LRU replacement when full */
    aq_wifi_store_init(&s);
    CHECK(aq_wifi_store_touch(&s, "", "x", NULL) == AQ_WIFI_INVALID);
    CHECK(aq_wifi_store_touch(&s, "0123456789012345678901234567890123", "x", NULL) == AQ_WIFI_INVALID); /* 34 chars */
    for (int i = 0; i < 8; i++) {
        snprintf(nm, sizeof(nm), "net%d", i);
        CHECK(aq_wifi_store_touch(&s, nm, "pw", gone) == AQ_WIFI_ADDED);
    }
    CHECK(s.count == 8 && aq_wifi_store_is_newest(&s, 7) && !aq_wifi_store_is_newest(&s, 0));
    CHECK(aq_wifi_store_touch(&s, "net0", "newpw", gone) == AQ_WIFI_UPDATED); /* net0 becomes the most recent */
    CHECK(strcmp(s.rec[0].pass, "newpw") == 0 && aq_wifi_store_is_newest(&s, 0) && s.count == 8);
    CHECK(aq_wifi_store_touch(&s, "extra", "pw", gone) == AQ_WIFI_REPLACED); /* full: the smallest seq (net1) goes */
    CHECK(strcmp(gone, "net1") == 0 && aq_wifi_store_find(&s, "net1") < 0 && aq_wifi_store_find(&s, "extra") >= 0 && s.count == 8);
    CHECK(aq_wifi_store_by_recency(&s, order) == 8 && strcmp(s.rec[order[0]].ssid, "extra") == 0 &&
          strcmp(s.rec[order[1]].ssid, "net0") == 0 && strcmp(s.rec[order[7]].ssid, "net2") == 0);

    /* reconnect plan: only networks that the scan saw, most recently used first */
    aq_wifi_seen_t seen[3];
    memset(seen, 0, sizeof(seen));
    snprintf(seen[0].ssid, sizeof(seen[0].ssid), "net5");
    snprintf(seen[1].ssid, sizeof(seen[1].ssid), "stranger");
    snprintf(seen[2].ssid, sizeof(seen[2].ssid), "net0");
    seen[0].rssi = -60; seen[2].rssi = -60; /* equal signal: the more recently connected net0 goes first */
    CHECK(aq_wifi_store_plan(&s, seen, 3, order) == 2 && strcmp(s.rec[order[0]].ssid, "net0") == 0 &&
          strcmp(s.rec[order[1]].ssid, "net5") == 0);
    seen[0].rssi = -50; seen[2].rssi = -70; /* stronger first, whatever the recency */
    CHECK(aq_wifi_store_plan(&s, seen, 3, order) == 2 && strcmp(s.rec[order[0]].ssid, "net5") == 0 &&
          strcmp(s.rec[order[1]].ssid, "net0") == 0);
    {
        aq_wifi_seen_t dup[3];
        memset(dup, 0, sizeof(dup));
        snprintf(dup[0].ssid, sizeof(dup[0].ssid), "net5"); dup[0].rssi = -90;
        snprintf(dup[1].ssid, sizeof(dup[1].ssid), "net0"); dup[1].rssi = -60;
        snprintf(dup[2].ssid, sizeof(dup[2].ssid), "net5"); dup[2].rssi = -40; /* second AP of net5: the best one counts */
        CHECK(aq_wifi_store_plan(&s, dup, 3, order) == 2 && strcmp(s.rec[order[0]].ssid, "net5") == 0);
    }
    CHECK(aq_wifi_store_plan(&s, seen, 0, order) == 0);
    /* hidden fallback: the stored networks the scan did not list, most recently used first */
    CHECK(aq_wifi_store_hidden(&s, seen, 3, order) == 6 && strcmp(s.rec[order[0]].ssid, "extra") == 0 &&
          aq_wifi_store_find(&s, "net0") >= 0);
    for (size_t i = 0; i < 6; i++) {
        CHECK(strcmp(s.rec[order[i]].ssid, "net0") != 0 && strcmp(s.rec[order[i]].ssid, "net5") != 0);
    }
    CHECK(aq_wifi_store_hidden(&s, seen, 0, order) == 8 && strcmp(s.rec[order[0]].ssid, "extra") == 0);

    /* blob round trip, and every kind of damage gives an empty list */
    size_t n = aq_wifi_store_serialize(&s, buf, sizeof(buf));
    CHECK(n > 0 && n <= AQ_WIFI_BLOB_MAX && aq_wifi_store_serialize(&s, buf, 10) == 0);
    CHECK(aq_wifi_store_parse(&t, buf, n) == 0 && t.count == 8 && t.next_seq == s.next_seq && memcmp(t.rec, s.rec, sizeof(s.rec)) == 0);
    uint8_t bad[AQ_WIFI_BLOB_MAX];
    for (size_t i = 0; i < n; i++) { /* one flipped byte anywhere: magic, version, count, a field or the CRC itself */
        memcpy(bad, buf, n);
        bad[i] ^= 0x40U;
        CHECK(aq_wifi_store_parse(&t, bad, n) == -1 && t.count == 0);
    }
    CHECK(aq_wifi_store_parse(&t, buf, n - 1) == -1 && t.count == 0); /* truncated */
    CHECK(aq_wifi_store_parse(&t, buf, 0) == -1 && aq_wifi_store_parse(&t, NULL, 20) == -1);
    memcpy(bad, buf, n); /* a newer blob version with a valid CRC is also refused */
    bad[3] = 2;
    uint32_t crc = aq_crc32(bad, (uint32_t)(n - 4));
    bad[n - 4] = (uint8_t)crc; bad[n - 3] = (uint8_t)(crc >> 8); bad[n - 2] = (uint8_t)(crc >> 16); bad[n - 1] = (uint8_t)(crc >> 24);
    CHECK(aq_wifi_store_parse(&t, bad, n) == -1 && t.count == 0);

    /* delete one: the rest keep their order; delete all */
    CHECK(aq_wifi_store_remove(&s, 99) == -1 && aq_wifi_store_remove(&s, aq_wifi_store_find(&s, "net3")) == 0 && s.count == 7 &&
          aq_wifi_store_find(&s, "net3") < 0 && aq_wifi_store_find(&s, "net7") >= 0);
    aq_wifi_store_clear(&s);
    CHECK(s.count == 0 && s.rec[0].ssid[0] == '\0');

    /* persistence: save, load; an empty list deletes the key */
    memset(s_fkv, 0, sizeof(s_fkv));
    aq_wifi_store_init(&s);
    aq_wifi_store_touch(&s, "home", "homepw", NULL);
    aq_wifi_store_touch(&s, "office", "officepw", NULL);
    CHECK(aq_wifi_store_save(&s, &k_fkv) == 0 && fkv_find(AQ_WIFI_KEY) != NULL);
    aq_wifi_store_load(&t, &k_fkv);
    CHECK(t.count == 2 && strcmp(t.rec[1].pass, "officepw") == 0);
    aq_wifi_store_clear(&s);
    CHECK(aq_wifi_store_save(&s, &k_fkv) == 0 && fkv_find(AQ_WIFI_KEY) == NULL);

    /* a damaged stored blob loads as an empty list */
    memset(s_fkv, 0, sizeof(s_fkv));
    aq_wifi_store_init(&s);
    aq_wifi_store_touch(&s, "home", "homepw", NULL);
    aq_wifi_store_save(&s, &k_fkv);
    fkv_find(AQ_WIFI_KEY)->val[12] ^= 1U;
    aq_wifi_store_load(&t, &k_fkv);
    CHECK(t.count == 0);

    /* the 0.2.2 single key is no longer read: it is ignored and the list stays empty */
    memset(s_fkv, 0, sizeof(s_fkv));
    uint8_t junk[97] = {'o', 'l', 'd'};
    fkv_set("aq_wifi", junk, sizeof(junk));
    aq_wifi_store_load(&t, &k_fkv);
    CHECK(t.count == 0 && fkv_find(AQ_WIFI_KEY) == NULL);
}

static void test_wifi_menu(void)
{
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_menu_t     m;
    const char   *label;
    char          val[64], ssids[3][AQ_WIFI_SSID_MAX + 1U] = {"home", "office", "phone"};

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_open(&m);
    aq_menu_set_wifi(&m, 3, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids);
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        aq_menu_row(&m, AQM_WIFI, NULL, &label, val, sizeof(val));
        CHECK(label[0] != '\0' && strcmp(val, "3/8") == 0);
        aq_menu_hint(&m, val, sizeof(val));
        CHECK(val[0] != '\0');
    }
    g_aq_lang = AQ_LANG_ZH;
    aq_menu_goto(&m, AQM_WIFI);
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* opens the page, does not go into edit mode */
    CHECK(m.page == 1 && !m.editing && m.wifi_sel == 0);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_CW); /* wraps */
    CHECK(m.wifi_sel == 0);
    aq_menu_event(&m, AQ_EV_ENC_CCW);
    CHECK(m.wifi_sel == 2);
    aq_menu_event(&m, AQ_EV_K6); /* first K6 only arms */
    CHECK(m.wifi_arm == 1 && m.req_wifi_del == -1 && m.open);
    aq_menu_event(&m, AQ_EV_ENC_CW); /* turning cancels */
    CHECK(m.wifi_arm == 0 && m.req_wifi_del == -1);
    aq_menu_event(&m, AQ_EV_K6);
    aq_menu_event(&m, AQ_EV_K6); /* second K6 deletes the selected one */
    CHECK(m.req_wifi_del == 0 && m.wifi_arm == 0 && m.open && m.page == 1);
    m.req_wifi_del = -1;
    aq_menu_set_wifi(&m, 2, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids); /* the main loop deleted it: cursor stays inside */
    CHECK(m.wifi_n == 2 && m.wifi_sel < 2);
    aq_menu_event(&m, AQ_EV_K6);
    CHECK(m.wifi_arm == 1);
    snprintf(ssids[0], sizeof(ssids[0]), "other"); /* the list changes under the cursor: the half-done delete is cancelled */
    aq_menu_set_wifi(&m, 2, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids);
    CHECK(m.wifi_arm == 0);
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* press = back to the settings list */
    CHECK(m.page == 0 && m.open);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(m.page == 1);
    aq_menu_event(&m, AQ_EV_ENC_LONG); /* long press leaves the menu, and it reopens on the list */
    CHECK(!m.open && m.page == 0);
    aq_menu_open(&m);
    CHECK(m.page == 0);
    /* empty list: K6 goes back instead of deleting */
    aq_menu_set_wifi(&m, 0, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids);
    aq_menu_goto(&m, AQM_WIFI);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_K6);
    CHECK(m.page == 0 && m.req_wifi_del == -1 && m.open);
}

static void test_kiro_hourly(void)
{
    aq_kiro_t k;

    aq_kiro_init(&k, 5);
    CHECK(aq_kiro_hourly_ok(&k, 1000U));
    aq_kiro_mark_hourly(&k, 10001U); /* stored |1, so use an odd time */
    CHECK(!aq_kiro_hourly_ok(&k, 10001U + 3599999U) && aq_kiro_hourly_ok(&k, 10001U + 3600000U));
    aq_kiro_mark_hourly(&k, 0xFFFFF000U); /* wraps with the 49-day millisecond clock */
    CHECK(!aq_kiro_hourly_ok(&k, 0xFFFFF000U + 3000000U) && aq_kiro_hourly_ok(&k, 0xFFFFF000U + 3600001U));
    /* a day of the random trigger alone (rare / medium / often): the gaps are never under an hour */
    for (int lvl = 1; lvl <= 3; lvl++) {
        uint32_t t = 0, last = 0;
        int      starts = 0;
        aq_kiro_init(&k, (uint32_t)(40 + lvl));
        uint32_t next = aq_kiro_random_interval_ms(&k, lvl);
        for (; t < 7U * 86400U * 1000U; t += 1000U) {
            if (t >= next) {
                next = t + aq_kiro_random_interval_ms(&k, lvl);
                if (aq_kiro_hourly_ok(&k, t)) {
                    CHECK(starts == 0 || t - last >= AQ_KIRO_HOUR_MS);
                    aq_kiro_mark_hourly(&k, t);
                    last = t;
                    starts++;
                }
            }
        }
        CHECK(starts >= (lvl == 1 ? 25 : 60) && starts <= 168);
    }
    /* the on-the-hour visit sets the shared limit: a random one right after it is refused for an hour */
    aq_kiro_init(&k, 9);
    aq_kiro_mark_hourly(&k, 7200000U);
    CHECK(!aq_kiro_hourly_ok(&k, 7200000U + 600000U));
}

static void shots_023(const char *dir)
{
    static uint16_t fb[AQ_W * AQ_H];
    aq_world_t      w;
    aq_view_t       v  = {0};
    aq_ui_view_t    uv = {0};
    aq_menu_t       m;
    aq_settings_t   s;
    aq_det_cfg_t    det;
    aq_ble_cfg_t    ble;
    aq_live_t       live = {0};
    char            nm[64];
    char            ssids[8][AQ_WIFI_SSID_MAX + 1U] = {"Home-5G", "Office WiFi", "Phone hotspot", "Cafe", "Lab-2.4G", "Guest", "Parents", "Cyber Fish"};

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_world_init(&w, 3);
    step_n(&w, 20 * 8);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    uv.toast    = -1;
    uv.live     = &live;
    live.rssi   = -127;
    for (int lang = 0; lang < 2; lang++) {
        const char *suf = lang ? "_en" : "_zh";
        g_aq_lang       = (uint8_t)lang;
        aq_menu_open(&m);
        aq_menu_set_wifi(&m, 5, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids);
        aq_menu_goto(&m, AQM_WIFI);
        uv.menu = &m;
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv); /* the settings list with the new row */
        snprintf(nm, sizeof(nm), "menu_wifi_row%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_event(&m, AQ_EV_ENC_PRESS); /* the page */
        aq_menu_event(&m, AQ_EV_ENC_CW);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_wifi_page%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_event(&m, AQ_EV_K6); /* K6 once: the row turns red and asks for a second press */
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_wifi_arm%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_event(&m, AQ_EV_ENC_CW);
        aq_menu_set_wifi(&m, 8, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids); /* a full list of 8 */
        aq_menu_event(&m, AQ_EV_ENC_CW);
        aq_menu_event(&m, AQ_EV_ENC_CW);
        aq_menu_event(&m, AQ_EV_ENC_CW);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_wifi_full%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_set_wifi(&m, 0, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids); /* nothing saved */
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_wifi_empty%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_close(&m);
        uv.menu = NULL;
    }
    g_aq_lang = AQ_LANG_ZH;
}
