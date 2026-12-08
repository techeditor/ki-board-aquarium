/**
 * @file aq_wifi_store.c
 * @brief Remembered Wi-Fi networks, see aq_wifi_store.h.
 *
 * Blob (little endian): 'A' 'Q' 'W' | version u8 | count u8 | next_seq u32 | count x { seq u32, ssid_len u8, pass_len u8,
 * ssid, pass } | crc32 u32 over everything before it.
 */

#include "aq_wifi_store.h"

#include <string.h>

#include "aq_save.h"

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;

    while (n--) {
        *v++ = 0;
    }
}

void aq_wifi_store_init(aq_wifi_store_t *s)
{
    memset(s, 0, sizeof(*s));
}

void aq_wifi_store_clear(aq_wifi_store_t *s)
{
    wipe(s, sizeof(*s));
}

int aq_wifi_store_find(const aq_wifi_store_t *s, const char *ssid)
{
    for (uint8_t i = 0; i < s->count; i++) {
        if (strcmp(s->rec[i].ssid, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

aq_wifi_result_t aq_wifi_store_touch(aq_wifi_store_t *s, const char *ssid, const char *pass, char *replaced)
{
    size_t sl = strlen(ssid), pl = strlen(pass);

    if (replaced != NULL) {
        replaced[0] = '\0';
    }
    if (sl == 0U || sl > AQ_WIFI_SSID_MAX || pl > AQ_WIFI_PASS_MAX) {
        return AQ_WIFI_INVALID;
    }
    aq_wifi_result_t res = AQ_WIFI_UPDATED;
    int              idx = aq_wifi_store_find(s, ssid);
    if (idx < 0) {
        if (s->count < AQ_WIFI_MAX) {
            idx = s->count++;
            res = AQ_WIFI_ADDED;
        } else {
            idx = 0;
            for (uint8_t i = 1; i < s->count; i++) {
                if (s->rec[i].seq < s->rec[idx].seq) {
                    idx = i;
                }
            }
            if (replaced != NULL) {
                memcpy(replaced, s->rec[idx].ssid, sizeof(s->rec[idx].ssid));
            }
            res = AQ_WIFI_REPLACED;
        }
        wipe(&s->rec[idx], sizeof(s->rec[idx]));
        memcpy(s->rec[idx].ssid, ssid, sl);
    }
    wipe(s->rec[idx].pass, sizeof(s->rec[idx].pass));
    memcpy(s->rec[idx].pass, pass, pl);
    s->rec[idx].seq = ++s->next_seq;
    return res;
}

int aq_wifi_store_is_newest(const aq_wifi_store_t *s, int idx)
{
    if (idx < 0 || idx >= s->count) {
        return 0;
    }
    for (uint8_t i = 0; i < s->count; i++) {
        if (s->rec[i].seq > s->rec[idx].seq) {
            return 0;
        }
    }
    return 1;
}

int aq_wifi_store_remove(aq_wifi_store_t *s, int idx)
{
    if (idx < 0 || idx >= s->count) {
        return -1;
    }
    for (uint8_t i = (uint8_t)idx; (uint8_t)(i + 1U) < s->count; i++) {
        s->rec[i] = s->rec[i + 1U];
    }
    wipe(&s->rec[s->count - 1U], sizeof(s->rec[0]));
    s->count--;
    return 0;
}

size_t aq_wifi_store_by_recency(const aq_wifi_store_t *s, uint8_t out[AQ_WIFI_MAX])
{
    for (uint8_t i = 0; i < s->count; i++) {
        out[i] = i;
    }
    for (uint8_t i = 1; i < s->count; i++) { /* insertion sort, descending seq */
        uint8_t v = out[i], j = i;
        while (j > 0U && s->rec[out[j - 1U]].seq < s->rec[v].seq) {
            out[j] = out[j - 1U];
            j--;
        }
        out[j] = v;
    }
    return s->count;
}

size_t aq_wifi_store_plan(const aq_wifi_store_t *s, const aq_wifi_seen_t *seen, size_t seen_n, uint8_t out[AQ_WIFI_MAX])
{
    uint8_t order[AQ_WIFI_MAX];
    int8_t  best[AQ_WIFI_MAX];
    size_t  n = 0, cnt = aq_wifi_store_by_recency(s, order); /* recency order first: the stable sort keeps it for equal RSSI */

    for (size_t i = 0; i < cnt; i++) {
        int found = 0;
        for (size_t k = 0; k < seen_n; k++) {
            if (strcmp(seen[k].ssid, s->rec[order[i]].ssid) == 0 && (!found || seen[k].rssi > best[n])) {
                best[n] = seen[k].rssi;
                found   = 1;
            }
        }
        if (found) {
            out[n++] = order[i];
        }
    }
    for (size_t i = 1; i < n; i++) { /* insertion sort, strongest first, stable */
        uint8_t v  = out[i];
        int8_t  vr = best[i];
        size_t  j  = i;
        while (j > 0 && best[j - 1] < vr) {
            out[j]  = out[j - 1];
            best[j] = best[j - 1];
            j--;
        }
        out[j]  = v;
        best[j] = vr;
    }
    return n;
}

size_t aq_wifi_store_hidden(const aq_wifi_store_t *s, const aq_wifi_seen_t *seen, size_t seen_n, uint8_t out[AQ_WIFI_MAX])
{
    uint8_t order[AQ_WIFI_MAX];
    size_t  n = 0, cnt = aq_wifi_store_by_recency(s, order);

    for (size_t i = 0; i < cnt; i++) {
        int found = 0;
        for (size_t k = 0; k < seen_n && !found; k++) {
            found = strcmp(seen[k].ssid, s->rec[order[i]].ssid) == 0;
        }
        if (!found) {
            out[n++] = order[i];
        }
    }
    return n;
}

/* ---------------------------------------------------------------- blob */

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

size_t aq_wifi_store_serialize(const aq_wifi_store_t *s, uint8_t *buf, size_t cap)
{
    size_t need = 9U + 4U;

    if (s->count > AQ_WIFI_MAX) {
        return 0;
    }
    for (uint8_t i = 0; i < s->count; i++) {
        need += 6U + strlen(s->rec[i].ssid) + strlen(s->rec[i].pass);
    }
    if (need > cap) {
        return 0;
    }
    size_t n = 0;
    buf[n++] = 'A';
    buf[n++] = 'Q';
    buf[n++] = 'W';
    buf[n++] = (uint8_t)AQ_WIFI_VERSION;
    buf[n++] = s->count;
    put_u32(&buf[n], s->next_seq);
    n += 4U;
    for (uint8_t i = 0; i < s->count; i++) {
        size_t sl = strlen(s->rec[i].ssid), pl = strlen(s->rec[i].pass);
        put_u32(&buf[n], s->rec[i].seq);
        n += 4U;
        buf[n++] = (uint8_t)sl;
        buf[n++] = (uint8_t)pl;
        memcpy(&buf[n], s->rec[i].ssid, sl);
        n += sl;
        memcpy(&buf[n], s->rec[i].pass, pl);
        n += pl;
    }
    put_u32(&buf[n], aq_crc32(buf, (uint32_t)n));
    return n + 4U;
}

int aq_wifi_store_parse(aq_wifi_store_t *s, const uint8_t *buf, size_t len)
{
    aq_wifi_store_init(s);
    if (buf == NULL || len < 13U || len > AQ_WIFI_BLOB_MAX || buf[0] != 'A' || buf[1] != 'Q' || buf[2] != 'W' ||
        buf[3] != (uint8_t)AQ_WIFI_VERSION || buf[4] > AQ_WIFI_MAX || get_u32(&buf[len - 4U]) != aq_crc32(buf, (uint32_t)(len - 4U))) {
        return -1;
    }
    aq_wifi_store_t t;
    aq_wifi_store_init(&t);
    t.count    = buf[4];
    t.next_seq = get_u32(&buf[5]);
    size_t pos = 9U, end = len - 4U;
    for (uint8_t i = 0; i < t.count; i++) {
        if (pos + 6U > end) {
            wipe(&t, sizeof(t));
            return -1;
        }
        size_t sl = buf[pos + 4U], pl = buf[pos + 5U];
        t.rec[i].seq = get_u32(&buf[pos]);
        pos += 6U;
        if (sl == 0U || sl > AQ_WIFI_SSID_MAX || pl > AQ_WIFI_PASS_MAX || pos + sl + pl > end || t.rec[i].seq > t.next_seq ||
            memchr(&buf[pos], '\0', sl) != NULL || memchr(&buf[pos + sl], '\0', pl) != NULL) {
            wipe(&t, sizeof(t));
            return -1;
        }
        memcpy(t.rec[i].ssid, &buf[pos], sl);
        memcpy(t.rec[i].pass, &buf[pos + sl], pl);
        pos += sl + pl;
        for (uint8_t j = 0; j < i; j++) {
            if (strcmp(t.rec[j].ssid, t.rec[i].ssid) == 0) { /* duplicate SSID */
                wipe(&t, sizeof(t));
                return -1;
            }
        }
    }
    if (pos != end) {
        wipe(&t, sizeof(t));
        return -1;
    }
    *s = t;
    wipe(&t, sizeof(t));
    return 0;
}

/* ---------------------------------------------------------------- persistence */

int aq_wifi_store_save(const aq_wifi_store_t *s, const aq_kv_ops_t *kv)
{
    uint8_t buf[AQ_WIFI_BLOB_MAX];
    int     rc;

    if (s->count == 0U) {
        rc = kv->del(AQ_WIFI_KEY);
    } else {
        size_t n = aq_wifi_store_serialize(s, buf, sizeof(buf));
        rc       = n == 0U ? -1 : kv->set(AQ_WIFI_KEY, buf, n);
    }
    wipe(buf, sizeof(buf));
    return rc;
}

void aq_wifi_store_load(aq_wifi_store_t *s, const aq_kv_ops_t *kv)
{
    uint8_t buf[AQ_WIFI_BLOB_MAX];
    size_t  n = 0;

    aq_wifi_store_init(s);
    if (kv->get(AQ_WIFI_KEY, buf, sizeof(buf), &n) == 0) {
        (void)aq_wifi_store_parse(s, buf, n); /* a bad blob leaves the list empty */
    }
    wipe(buf, sizeof(buf));
}
