/**
 * @file aq_nettime.c
 * @brief Wi-Fi station + SNTP, see aq_nettime.h. The Wi-Fi list (8 networks, LRU, see aq_wifi_store.h) lives in tal_kv on
 *        the UF partition 0x7ED000-0x7FD000 with the LCD held around each write; passwords are never printed.
 */

#include "aq_nettime.h"

#include <stdio.h>
#include <string.h>

#include "aq_save.h"
#include "aq_wifi_cmd.h"
#include "aq_wifi_store.h"
#include "spec_lcd.h"
#include "tal_api.h"
#include "tal_kv.h"
#include "tal_network.h"
#include "tal_wifi.h"

#define BOOT_DELAY_MS 8000U
#define PERIOD_MS     (6U * 3600U * 1000U)
#define RETRY_MS      (15U * 60U * 1000U)
#define NTP_UNIX_DIFF 2208988800U
#define MIN_VALID_UTC 1704067200U /* 2024-01-01: anything earlier is a bad answer */

typedef struct {
    char ssid[33];
    char pwd[64];
} wifi_cred_t;

static volatile int      s_state = AQ_WIFI_OFF;
static volatile uint8_t  s_busy, s_have_new;
static volatile uint32_t s_new_utc, s_syncs, s_fails;
static wifi_cred_t       s_pend;
static uint8_t           s_pend_valid;
static uint32_t          s_next_try;
static uint8_t           s_tried, s_wifi_ready, s_force;
static THREAD_HANDLE     s_thread;
static volatile uint8_t  s_phase, s_reason, s_job, s_scan_ready; /* s_job: 0 sync, 1 scan only */
static aq_wscan_t        s_scan;
static char              s_last_ssid[33]; /* the network of the last attempt (an SSID, never a password) */

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;

    while (n--) {
        *v++ = 0;
    }
}

static void wifi_event(WF_EVENT_E event, void *arg)
{
    (void)event;
    (void)arg;
}

static int wifi_up(void)
{
    if (!s_wifi_ready) {
        if (tal_wifi_init(wifi_event) != OPRT_OK || tal_wifi_set_work_mode(WWM_STATION) != OPRT_OK) {
            return -1;
        }
        s_wifi_ready = 1;
    }
    return 0;
}

static WF_STATION_STAT_E sta(void)
{
    WF_STATION_STAT_E st = WSS_IDLE;

    (void)tal_wifi_station_get_status(&st);
    return st;
}

/* up to polls x 0.5 s for a final state */
static WF_STATION_STAT_E wait_final(int polls)
{
    WF_STATION_STAT_E st = WSS_IDLE;

    for (int i = 0; i < polls; i++) {
        tal_system_sleep(500);
        st = sta();
        if (st == WSS_GOT_IP || st == WSS_PASSWD_WRONG || st == WSS_NO_AP_FOUND || st == WSS_CONN_FAIL || st == WSS_DHCP_FAIL) {
            break;
        }
    }
    return st;
}

/* ---- Wi-Fi list (aq_wifi_store.c) in tal_kv; the LCD is held around every write (the flash erase stalls its SPI DMA) */

static aq_wifi_store_t s_store;

static int kv_get(const char *key, uint8_t *buf, size_t cap, size_t *len)
{
    uint8_t *v = NULL;
    size_t   n = 0;

    if (tal_kv_get(key, &v, &n) != OPRT_OK || v == NULL) {
        return -1;
    }
    memcpy(buf, v, n < cap ? n : cap);
    *len = n;
    wipe(v, n);
    tal_kv_free(v);
    return 0;
}

static int kv_set(const char *key, const uint8_t *buf, size_t len)
{
    spec_lcd_hold();
    int rt = tal_kv_set(key, buf, len);
    spec_lcd_resume();
    return rt;
}

static int kv_del(const char *key)
{
    spec_lcd_hold();
    int rt = tal_kv_del(key);
    spec_lcd_resume();
    return rt;
}

static const aq_kv_ops_t k_kv = {kv_get, kv_set, kv_del};

static void save_store(void)
{
    if (aq_wifi_store_save(&s_store, &k_kv) != 0) {
        PR_ERR("wifi list save failed"); /* the list stays in RAM; the next change tries again */
    }
}

/* got an IP with this network: record it, or refresh its recency (no flash write when it already is the newest) */
static void remember(const char *ssid, const char *pwd)
{
    int idx = aq_wifi_store_find(&s_store, ssid);

    if (idx >= 0 && aq_wifi_store_is_newest(&s_store, idx) && strcmp(s_store.rec[idx].pass, pwd) == 0) {
        return;
    }
    if (aq_wifi_store_touch(&s_store, ssid, pwd, NULL) != AQ_WIFI_INVALID) {
        save_store();
    }
}

/* One SNTP exchange; 0 = *utc set. */
static int sntp_query(const char *host, uint32_t *utc)
{
    TUYA_IP_ADDR_T ip = 0;
    uint8_t        pkt[48];
    int            rc = -1;

    if (tal_net_gethostbyname(host, &ip) != OPRT_OK || ip == 0) {
        return -1;
    }
    int fd = tal_net_socket_create(PROTOCOL_UDP);
    if (fd < 0) {
        return -1;
    }
    (void)tal_net_set_timeout(fd, 3000, TRANS_RECV);
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x1B; /* LI 0, version 3, mode 3 (client) */
    if (tal_net_send_to(fd, pkt, sizeof(pkt), ip, 123) > 0) {
        TUYA_IP_ADDR_T from = 0;
        uint16_t       port = 0;
        int            n    = tal_net_recvfrom(fd, pkt, sizeof(pkt), &from, &port);
        if (n >= 48 && (pkt[0] & 7U) == 4U && pkt[1] != 0U) { /* server mode, stratum not 0 (kiss-o'-death) */
            uint32_t ntp = ((uint32_t)pkt[40] << 24) | ((uint32_t)pkt[41] << 16) | ((uint32_t)pkt[42] << 8) | pkt[43];
            if (ntp > NTP_UNIX_DIFF && ntp - NTP_UNIX_DIFF >= MIN_VALID_UTC) {
                *utc = ntp - NTP_UNIX_DIFF;
                rc   = 0;
            }
        }
    }
    (void)tal_net_close(fd);
    return rc;
}

/* Join one network (the first connect after a reset can fail once, so allow `tries`). 1 = got an IP. */
static int join(const wifi_cred_t *c, int tries, int polls)
{
    WF_STATION_STAT_E st = WSS_IDLE;

    memcpy(s_last_ssid, c->ssid, sizeof(s_last_ssid) - 1U);
    s_phase = AQ_WP_JOIN;
    for (int n = 1; n <= tries; n++) {
        tal_system_sleep(n == 1 ? 1000U : 2000U * (uint32_t)(n - 1));
        int rt = tal_wifi_station_connect((int8_t *)c->ssid, (int8_t *)c->pwd);
        st     = rt == OPRT_OK ? wait_final(polls) : WSS_CONN_FAIL;
        if (st == WSS_GOT_IP || st == WSS_PASSWD_WRONG || st == WSS_NO_AP_FOUND) {
            break;
        }
        (void)tal_wifi_station_disconnect();
    }
    s_reason = st == WSS_GOT_IP ? AQ_WR_NONE : (st == WSS_PASSWD_WRONG ? AQ_WR_PASSWORD : (st == WSS_NO_AP_FOUND ? AQ_WR_NOT_FOUND : AQ_WR_TIMEOUT));
    PR_NOTICE("wifi try '%s': %s (status %d)", c->ssid, st == WSS_GOT_IP ? "got ip" : "failed", (int)st);
    return st == WSS_GOT_IP;
}

/* 1 = time received into s_new_utc */
static int sntp_sync(void)
{
    static const char *const k_hosts[] = {"ntp.aliyun.com", "pool.ntp.org", "time.cloudflare.com"};

    s_phase = AQ_WP_NTP;

    for (int h = 0; h < 3; h++) {
        for (int t = 0; t < 2; t++) {
            uint32_t utc = 0;
            if (sntp_query(k_hosts[h], &utc) == 0) {
                s_new_utc  = utc;
                s_have_new = 1;
                return 1;
            }
        }
    }
    s_reason = AQ_WR_NTP;
    return 0;
}

#define SEEN_MAX 32U
static aq_wifi_seen_t s_seen[SEEN_MAX]; /* shortcut: only the first 32 scan results are used, raise it for crowded places */

static size_t scan_seen(void)
{
    AP_IF_S *aps = NULL;
    uint32_t num = 0;
    size_t   n   = 0;

    if (tal_wifi_all_ap_scan(&aps, &num) == OPRT_OK && aps != NULL) {
        for (uint32_t i = 0; i < num && n < SEEN_MAX; i++) {
            size_t len = aps[i].s_len;
            if (len == 0U || len > AQ_WIFI_SSID_MAX) {
                continue;
            }
            memset(&s_seen[n], 0, sizeof(s_seen[n]));
            memcpy(s_seen[n].ssid, aps[i].ssid, len);
            s_seen[n].rssi = aps[i].rssi;
            n++;
        }
        (void)tal_wifi_release_ap(aps);
    }
    return n;
}

/* best RSSI of an SSID in the last scan (for the log only) */
static int aq_wifi_best_rssi(const char *ssid, size_t seen_n)
{
    int best = -127;

    for (size_t k = 0; k < seen_n && k < SEEN_MAX; k++) {
        if (strcmp(s_seen[k].ssid, ssid) == 0 && s_seen[k].rssi > best) {
            best = s_seen[k].rssi;
        }
    }
    return best;
}

static void worker(void *arg)
{
    (void)arg;
    wifi_cred_t c  = {0};
    int         ok = 0;

    s_reason = AQ_WR_NONE;
    if (s_job == 1U) { /* WIFISCAN: only a scan, the clock and the state of the last sync stay as they are */
        s_phase = AQ_WP_SCAN;
        memset(&s_scan, 0, sizeof(s_scan));
        if (wifi_up() == 0) {
            AP_IF_S *aps = NULL;
            uint32_t num = 0;
            if (tal_wifi_all_ap_scan(&aps, &num) == OPRT_OK && aps != NULL) {
                for (uint32_t i = 0; i < num; i++) {
                    aq_wscan_add(&s_scan, (const char *)aps[i].ssid, aps[i].s_len, aps[i].rssi, aps[i].channel, aps[i].security != WAAM_OPEN);
                }
                (void)tal_wifi_release_ap(aps);
            }
        }
        s_scan_ready = 1;
        goto done;
    }
    s_phase = AQ_WP_JOIN;
    s_state = AQ_WIFI_SYNCING;
    if (!s_pend_valid && s_store.count == 0U) {
        s_state = AQ_WIFI_NOCRED;
        goto done;
    }
    if (wifi_up() != 0) {
        s_state = AQ_WIFI_FAIL;
        goto done;
    }
    if (s_pend_valid) { /* the WIFI command: this network only; it is remembered after got_ip */
        c = s_pend;
        wipe(&s_pend, sizeof(s_pend));
        s_pend_valid = 0;
        if (join(&c, 3, 40)) {
            remember(c.ssid, c.pwd);
            ok = sntp_sync();
        }
        (void)tal_wifi_station_disconnect();
    } else {
        /* scan, then try the stored networks that were seen, strongest signal first (equal: most recently used first);
         * then the stored ones the scan did not list (hidden SSIDs) by name, most recently used first, 10 s each */
        uint8_t plan[AQ_WIFI_MAX], hid[AQ_WIFI_MAX];
        size_t  ns = scan_seen();
        size_t  n  = aq_wifi_store_plan(&s_store, s_seen, ns, plan);
        size_t  nh = aq_wifi_store_hidden(&s_store, s_seen, ns, hid);
        PR_NOTICE("wifi scan: %u APs, %u stored seen (by RSSI), %u hidden fallback", (unsigned)ns, (unsigned)n, (unsigned)nh);
        for (size_t i = 0; i < n; i++) {
            PR_NOTICE("wifi order %u: '%s' %d dBm", (unsigned)(i + 1U), s_store.rec[plan[i]].ssid, (int)aq_wifi_best_rssi(s_store.rec[plan[i]].ssid, ns));
        }
        for (size_t i = 0; i < nh; i++) {
            PR_NOTICE("wifi order %u: '%s' hidden", (unsigned)(n + i + 1U), s_store.rec[hid[i]].ssid);
        }
        for (size_t i = 0; i < n + nh && !ok; i++) {
            int hidden = i >= n;
            int idx    = hidden ? hid[i - n] : plan[i];
            memset(&c, 0, sizeof(c));
            memcpy(c.ssid, s_store.rec[idx].ssid, sizeof(c.ssid) - 1U);
            memcpy(c.pwd, s_store.rec[idx].pass, sizeof(c.pwd) - 1U);
            if (hidden ? join(&c, 1, 20) : join(&c, i == 0U ? 3 : 1, 40)) {
                remember(c.ssid, c.pwd);
                ok = sntp_sync();
            }
            (void)tal_wifi_station_disconnect(); /* the radio is only needed for the exchange */
        }
    }
    s_state = ok ? AQ_WIFI_OK : AQ_WIFI_FAIL;
    if (ok) {
        s_syncs++;
    } else {
        s_fails++;
    }
done:
    wipe(&c, sizeof(c));
    s_phase = AQ_WP_IDLE;
    s_busy  = 0;
    tal_thread_delete(s_thread);
    s_thread = NULL;
}

static int start(uint8_t job)
{
    if (s_busy) {
        return -1;
    }
    s_busy = 1;
    s_job  = job;
    THREAD_CFG_T tc = {.stackDepth = 6U * 1024U, .priority = THREAD_PRIO_3, .thrdname = "aq_ntp"};
    if (tal_thread_create_and_start(&s_thread, NULL, NULL, worker, NULL, &tc) != OPRT_OK) {
        s_busy  = 0;
        s_state = AQ_WIFI_FAIL;
        return -1;
    }
    return 0;
}

void aq_nettime_init(void)
{
    if (aq_save_init() == 0) {
        aq_wifi_store_load(&s_store, &k_kv);
    }
}

void aq_nettime_tick(uint32_t now_ms, int enabled)
{
    if (s_busy) {
        return;
    }
    if (!enabled && !s_force) {
        s_state = AQ_WIFI_DISABLED;
        return;
    }
    if (s_state == AQ_WIFI_DISABLED) {
        s_state = AQ_WIFI_OFF;
    }
    if (s_force || (!s_tried && now_ms >= BOOT_DELAY_MS) || (s_tried && (int32_t)(now_ms - s_next_try) >= 0)) {
        s_force = 0;
        s_tried = 1;
        if (start(0) == 0) {
            s_next_try = now_ms + PERIOD_MS; /* corrected below when the try ends badly */
        }
    }
    if (!s_busy && s_tried && (s_state == AQ_WIFI_FAIL || s_state == AQ_WIFI_NOCRED) && (int32_t)(s_next_try - now_ms) > (int32_t)RETRY_MS) {
        s_next_try = now_ms + (s_state == AQ_WIFI_FAIL ? RETRY_MS : PERIOD_MS);
    }
}

int aq_nettime_take(uint32_t *utc)
{
    if (!s_have_new) {
        return 0;
    }
    *utc       = s_new_utc;
    s_have_new = 0;
    return 1;
}

int aq_nettime_state(void)
{
    return s_state;
}

int aq_nettime_busy(void)
{
    return s_busy;
}

int aq_nettime_connect_new(const char *ssid, const char *pwd)
{
    if (s_busy || strlen(ssid) > 32U || (pwd != NULL && strlen(pwd) > 63U)) {
        return -1;
    }
    memset(&s_pend, 0, sizeof(s_pend));
    memcpy(s_pend.ssid, ssid, strlen(ssid));
    if (pwd != NULL) {
        memcpy(s_pend.pwd, pwd, strlen(pwd));
    }
    s_pend_valid = 1;
    s_force      = 1;
    return 0;
}

int aq_nettime_has_saved(void)
{
    return s_store.count > 0U;
}

int aq_nettime_count(void)
{
    return s_store.count;
}

int aq_nettime_ssid(int i, char *out, size_t n)
{
    uint8_t order[AQ_WIFI_MAX];
    size_t  cnt = aq_wifi_store_by_recency(&s_store, order);

    if (i < 0 || (size_t)i >= cnt || n == 0U) {
        return -1;
    }
    snprintf(out, n, "%s", s_store.rec[order[i]].ssid);
    return 0;
}

int aq_nettime_delete(int i)
{
    uint8_t order[AQ_WIFI_MAX];
    size_t  cnt = aq_wifi_store_by_recency(&s_store, order);

    if (s_busy) { /* the worker thread reads the list while it connects */
        return -2;
    }
    if (i < 0 || (size_t)i >= cnt || aq_wifi_store_remove(&s_store, order[i]) != 0) {
        return -1;
    }
    return aq_wifi_store_save(&s_store, &k_kv);
}

int aq_nettime_forget(void)
{
    if (s_busy) {
        return -2;
    }
    aq_wifi_store_clear(&s_store);
    return aq_wifi_store_save(&s_store, &k_kv);
}

void aq_nettime_disconnect(void)
{
    if (s_wifi_ready) {
        (void)tal_wifi_station_disconnect();
    }
}

void aq_nettime_sync_now(void)
{
    s_force = 1;
}

uint32_t aq_nettime_syncs(void)
{
    return s_syncs;
}

uint32_t aq_nettime_fails(void)
{
    return s_fails;
}

int aq_nettime_scan_start(void)
{
    if (s_busy || s_force) { /* a join or a sync is about to start */
        return -1;
    }
    s_scan_ready = 0;
    return start(1);
}

const aq_wscan_t *aq_nettime_scan_take(void)
{
    if (!s_scan_ready || s_busy) {
        return NULL;
    }
    s_scan_ready = 0;
    return &s_scan;
}

int aq_nettime_is_saved(const char *ssid)
{
    return aq_wifi_store_find(&s_store, ssid) >= 0;
}

int aq_nettime_phase(void)
{
    return s_phase;
}

int aq_nettime_reason(void)
{
    return s_reason;
}

const char *aq_nettime_last_ssid(void)
{
    return s_last_ssid;
}

int aq_nettime_link(int *rssi, char *ip, size_t ip_n)
{
    WF_STATION_STAT_E st = WSS_IDLE;
    NW_IP_S           nw;
    int8_t            r = 0;

    *rssi = 0;
    ip[0] = '\0';
    if (!s_wifi_ready || tal_wifi_station_get_status(&st) != OPRT_OK || st != WSS_GOT_IP) {
        return 0;
    }
    if (tal_wifi_station_get_conn_ap_rssi(&r) == OPRT_OK) {
        *rssi = r;
    }
    memset(&nw, 0, sizeof(nw));
    if (tal_wifi_get_ip(WF_STATION, &nw) == OPRT_OK) {
        snprintf(ip, ip_n, "%s", nw.nwipstr);
    }
    return 1;
}
