/**
 * @file aq_save.c
 * @brief Two-slot checksummed save in the KV store, see aq_save.h.
 */

#include "aq_save.h"

#include <stddef.h>
#include <string.h>

#ifndef AQ_HOST
#include "tal_api.h"
#include "tal_kv.h"
#endif

uint32_t aq_crc32_cont(uint32_t prev, const void *data, uint32_t len)
{
    static uint32_t tab[256];
    static uint8_t  ready;
    const uint8_t  *p = (const uint8_t *)data;
    uint32_t        c = ~prev;

    if (!ready) { /* the table is built on first use; both threads that use it get the same values, so no lock */
        for (uint32_t i = 0; i < 256U; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) {
                v = (v >> 1) ^ (0xEDB88320U & (0U - (v & 1U)));
            }
            tab[i] = v;
        }
        ready = 1;
    }
    for (uint32_t i = 0; i < len; i++) {
        c = (c >> 8) ^ tab[(c ^ p[i]) & 0xFFU];
    }
    return ~c;
}

uint32_t aq_crc32(const void *data, uint32_t len)
{
    return aq_crc32_cont(0, data, len);
}

void aq_save_seal(aq_save_t *s)
{
    s->magic = AQ_SAVE_MAGIC;
    s->crc   = aq_crc32(s, (uint32_t)offsetof(aq_save_t, crc));
}

int aq_save_valid(const aq_save_t *s)
{
    return s->magic == AQ_SAVE_MAGIC && s->crc == aq_crc32(s, (uint32_t)offsetof(aq_save_t, crc));
}

int aq_save_newer(const aq_save_t *a, const aq_save_t *b)
{
    return (int32_t)(a->seq - b->seq) > 0;
}

#ifndef AQ_HOST

#define KEY_A "aq_sa"
#define KEY_B "aq_sb"
#define KEY_SFX "aq_sx"

static int      s_ok;
static uint32_t s_count;

int aq_save_init(void)
{
    if (!s_ok) {
        s_ok = tal_kv_init(&(tal_kv_cfg_t){.seed = "kiboardaquarium1", .key = "kiboardaquariumk"}) == OPRT_OK;
    }
    return s_ok ? 0 : -1;
}

/* 0 = *out holds a valid slot */
static int read_slot(const char *key, aq_save_t *out)
{
    uint8_t *v = NULL;
    size_t   n = 0;
    int      ok = 0;

    if (tal_kv_get(key, &v, &n) != OPRT_OK || v == NULL) {
        return -1;
    }
    if (n == sizeof(*out)) { /* any other size (an older layout) counts as no save: defaults */
        memcpy(out, v, sizeof(*out));
        ok = aq_save_valid(out);
    }
    tal_kv_free(v);
    return ok ? 0 : -1;
}

int aq_save_load(aq_save_t *out)
{
    aq_save_t a, b;
    int       va = s_ok && read_slot(KEY_A, &a) == 0, vb = s_ok && read_slot(KEY_B, &b) == 0;

    if (va && vb) {
        *out = aq_save_newer(&a, &b) ? a : b;
        return 0;
    }
    if (va || vb) {
        *out = va ? a : b;
        return 0;
    }
    return -1;
}

int aq_save_store(aq_save_t *s, void (*hold)(void), void (*resume)(void))
{
    aq_save_t a, b;
    int       va, vb;

    if (!s_ok) {
        return -1;
    }
    va = read_slot(KEY_A, &a) == 0;
    vb = read_slot(KEY_B, &b) == 0;
    /* write into the slot that is not the newest valid one */
    const char *key = KEY_A;
    uint32_t    seq = 1;
    if (va && vb) {
        key = aq_save_newer(&a, &b) ? KEY_B : KEY_A;
        seq = (aq_save_newer(&a, &b) ? a.seq : b.seq) + 1U;
    } else if (va) {
        key = KEY_B;
        seq = a.seq + 1U;
    } else if (vb) {
        key = KEY_A;
        seq = b.seq + 1U;
    }
    s->seq = seq;
    aq_save_seal(s);
    if (hold != NULL) {
        hold();
    }
    int rt = tal_kv_set(key, (const uint8_t *)s, sizeof(*s));
    if (resume != NULL) {
        resume();
    }
    if (rt == OPRT_OK) {
        s_count++;
    }
    return rt == OPRT_OK ? 0 : rt;
}

int aq_save_erase(void (*hold)(void), void (*resume)(void))
{
    int rt = 0;

    if (!s_ok) {
        return -1;
    }
    if (hold != NULL) {
        hold();
    }
    rt |= tal_kv_del(KEY_A);
    rt |= tal_kv_del(KEY_B);
    rt |= tal_kv_del(KEY_SFX);
    if (resume != NULL) {
        resume();
    }
    return rt;
}

#define KEY_THEME "aq_th"

int aq_save_theme_load(void)
{
    uint8_t *v = NULL;
    size_t   n = 0;
    int      slot = 0;

    if (!s_ok || tal_kv_get(KEY_THEME, &v, &n) != OPRT_OK || v == NULL) {
        return 0;
    }
    if (n == 1U && v[0] <= 2U) {
        slot = v[0];
    }
    tal_kv_free(v);
    return slot;
}

int aq_save_theme_store(int slot, void (*hold)(void), void (*resume)(void))
{
    uint8_t b = (uint8_t)slot;

    if (!s_ok) {
        return -1;
    }
    if (hold != NULL) {
        hold();
    }
    int rt = tal_kv_set(KEY_THEME, &b, 1);
    if (resume != NULL) {
        resume();
    }
    return rt == OPRT_OK ? 0 : rt;
}

int aq_save_sfx_load(uint8_t *on, uint8_t *vol)
{
    uint8_t *v = NULL;
    size_t   n = 0;
    int      rt = -1;

    if (!s_ok || tal_kv_get(KEY_SFX, &v, &n) != OPRT_OK || v == NULL) {
        return -1;
    }
    if (n == 2U && v[0] <= 1U && v[1] >= 1U && v[1] <= 5U) {
        *on  = v[0];
        *vol = v[1];
        rt   = 0;
    }
    tal_kv_free(v);
    return rt;
}

int aq_save_sfx_store(uint8_t on, uint8_t vol, void (*hold)(void), void (*resume)(void))
{
    uint8_t b[2] = {on ? 1U : 0U, vol};

    if (!s_ok) {
        return -1;
    }
    if (hold != NULL) {
        hold();
    }
    int rt = tal_kv_set(KEY_SFX, b, sizeof(b));
    if (resume != NULL) {
        resume();
    }
    return rt == OPRT_OK ? 0 : rt;
}

uint32_t aq_save_count(void)
{
    return s_count;
}

#endif /* AQ_HOST */
