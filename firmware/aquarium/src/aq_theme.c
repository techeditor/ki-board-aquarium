/**
 * @file aq_theme.c
 * @brief Theme pack loading and checking, see aq_theme.h.
 */

#include "aq_theme.h"

#include <string.h>

#include "aq_save.h"
#include "aq_themeflash.h"

/* section ids */
enum { SEC_BG_DAY = 1, SEC_BG_NIGHT, SEC_COL, SEC_ALPHA, SEC_FISH_TAB, SEC_ICON_TAB, SEC_DECOR_TAB, SEC_PARAMS, SEC_PREVIEW, SEC_MAX };

#define BG_BYTES      (320U * 240U * 2U)
#define FISH_TAB_N    (AQ_THEME_FISH * 2 * 2 * 3)
#define ICON_TAB_N    (2 * AQ_ASSET_ICONS)
#define DECOR_TAB_N   (AQ_DECOR_MAX * AQ_DECOR_FRAMES)
#define PARAMS_LEN    128U
#define PARAM_DECOR_N 18U
#define PARAM_DECOR0  20U
#define PARAM_DECOR_L 14U
/* format 3 (0.4.8): up to six decor records of 14 bytes from byte 20: 20 + 6 * 14 = 104 <= 128 */
typedef char aq_params_fit[(PARAM_DECOR0 + AQ_DECOR_MAX * PARAM_DECOR_L <= PARAMS_LEN) ? 1 : -1];
#define DIR_ENT       16U
#define MAX_SECTIONS  32U

typedef char sprite_is_8_bytes[sizeof(aq_sprite_t) == 8U ? 1 : -1];

static uint8_t *s_buf;
static uint32_t s_cap;
static aq_theme_t s_th;
static int s_active;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t rd16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static void copy_name(char *dst, const uint8_t *src)
{
    memcpy(dst, src, AQ_THEME_NAME);
    dst[AQ_THEME_NAME - 1U] = '\0';
}

int aq_theme_head(const uint8_t *h, aq_theme_head_t *out)
{
    if (rd32(h) != AQ_THEME_MAGIC) {
        return AQ_TH_E_MAGIC;
    }
    if (rd16(h + 4) != AQ_THEME_VERSION) {
        return AQ_TH_E_VERSION;
    }
    if (rd32(h + 252) != aq_crc32(h, 252U)) {
        return AQ_TH_E_HDRCRC;
    }
    uint32_t total = rd32(h + 8);
    if (total < AQ_THEME_HDR || total > AQ_THEME_MAX || (total & 3U) != 0U) {
        return AQ_TH_E_LEN;
    }
    if (out != NULL) {
        copy_name(out->name_zh, h + 32);
        copy_name(out->name_en, h + 64);
        out->total   = total;
        out->pack_id = rd32(h + 28);
    }
    return AQ_TH_OK;
}

/* every sprite of tab[first .. first + n) must have w, h > 0 and its pixels inside a plane of `pixels` entries */
static int sprites_ok(const aq_sprite_t *tab, int first, int n, uint32_t pixels)
{
    for (int i = first; i < first + n; i++) {
        const aq_sprite_t *s = &tab[i];
        if (s->w == 0U || s->h == 0U || (uint64_t)s->off + (uint64_t)s->w * s->h > pixels) {
            return 0;
        }
    }
    return 1;
}

int aq_theme_parse(const uint8_t *b, uint32_t len, aq_theme_t *out)
{
    aq_theme_head_t hd;
    uint32_t        soff[SEC_MAX], slen[SEC_MAX], scnt[SEC_MAX];

    if (len < AQ_THEME_HDR) {
        return AQ_TH_E_SHORT;
    }
    int e = aq_theme_head(b, &hd);
    if (e != AQ_TH_OK) {
        return e;
    }
    if (hd.total != len) {
        return AQ_TH_E_LEN;
    }
    uint32_t dir_off = rd32(b + 12), dir_n = rd16(b + 16);
    if (dir_off != AQ_THEME_HDR || dir_n < 1U || dir_n > MAX_SECTIONS || dir_off + dir_n * DIR_ENT > len) {
        return AQ_TH_E_DIR;
    }
    if (aq_crc32(b + AQ_THEME_HDR, len - AQ_THEME_HDR) != rd32(b + 24)) {
        return AQ_TH_E_DATACRC;
    }
    memset(soff, 0, sizeof(soff));
    memset(slen, 0, sizeof(slen));
    memset(scnt, 0, sizeof(scnt));
    uint32_t have = 0;
    for (uint32_t i = 0; i < dir_n; i++) {
        const uint8_t *d   = b + dir_off + i * DIR_ENT;
        uint32_t       id  = rd16(d), off = rd32(d + 4), ln = rd32(d + 8);
        if ((off & 3U) != 0U || off < dir_off + dir_n * DIR_ENT || off > len || ln > len - off) {
            return AQ_TH_E_SECTION;
        }
        if (id >= 1U && id < SEC_MAX) {
            soff[id] = off;
            slen[id] = ln;
            scnt[id] = rd32(d + 12);
            have |= 1U << id;
        }
    }
    for (uint32_t id = SEC_BG_DAY; id <= SEC_PARAMS; id++) {
        if (!(have & (1U << id))) {
            return AQ_TH_E_MISSING;
        }
    }
    if (slen[SEC_BG_DAY] != BG_BYTES || slen[SEC_BG_NIGHT] != BG_BYTES || slen[SEC_FISH_TAB] != FISH_TAB_N * 8U ||
        slen[SEC_ICON_TAB] != ICON_TAB_N * 8U || slen[SEC_DECOR_TAB] != DECOR_TAB_N * 8U || slen[SEC_PARAMS] != PARAMS_LEN) {
        return AQ_TH_E_SIZE;
    }
    uint32_t npx = scnt[SEC_COL];
    if (npx == 0U || slen[SEC_COL] != npx * 2U || slen[SEC_ALPHA] != npx || scnt[SEC_ALPHA] != npx) {
        return AQ_TH_E_SIZE;
    }
    const uint8_t *pm = b + soff[SEC_PARAMS];
    if (pm[PARAM_DECOR_N] > AQ_DECOR_MAX) {
        return AQ_TH_E_SIZE;
    }
    const aq_sprite_t *sp = (const aq_sprite_t *)(const void *)(b + soff[SEC_FISH_TAB]);
    const aq_sprite_t *ic = (const aq_sprite_t *)(const void *)(b + soff[SEC_ICON_TAB]);
    const aq_sprite_t *ds = (const aq_sprite_t *)(const void *)(b + soff[SEC_DECOR_TAB]);
    if (!sprites_ok(sp, 0, FISH_TAB_N, npx) || !sprites_ok(ic, 0, ICON_TAB_N, npx) ||
        !sprites_ok(ds, 0, (int)pm[PARAM_DECOR_N] * AQ_DECOR_FRAMES, npx)) {
        return AQ_TH_E_SPRITE;
    }
    aq_decor_t dc[AQ_DECOR_MAX];
    memset(dc, 0, sizeof(dc));
    for (int i = 0; i < (int)pm[PARAM_DECOR_N]; i++) {
        const uint8_t *q = pm + PARAM_DECOR0 + (uint32_t)i * PARAM_DECOR_L;
        dc[i].motion    = q[0];
        dc[i].layer     = q[1];
        dc[i].root      = q[2];
        dc[i].period_ms = (uint16_t)rd16(q + 4);
        dc[i].amp       = (uint16_t)rd16(q + 6);
        dc[i].phase1000 = (uint16_t)rd16(q + 8);
        dc[i].ax        = (int16_t)rd16(q + 10);
        dc[i].ay        = (int16_t)rd16(q + 12);
        if (dc[i].motion > AQ_DECOR_PULSE || dc[i].layer > AQ_DECOR_FRONT || dc[i].root > 1U || dc[i].period_ms < 500U) {
            return AQ_TH_E_SIZE;
        }
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->bg[0]  = (const uint16_t *)(const void *)(b + soff[SEC_BG_DAY]);
        out->bg[1]  = (const uint16_t *)(const void *)(b + soff[SEC_BG_NIGHT]);
        out->col    = (const uint16_t *)(const void *)(b + soff[SEC_COL]);
        out->al     = b + soff[SEC_ALPHA];
        out->sp     = sp;
        out->icon   = ic;
        out->dsp    = ds;
        out->ndecor = pm[PARAM_DECOR_N];
        memcpy(out->decor, dc, sizeof(dc));
        out->pixel = (uint8_t)((rd16(b + 6) & AQ_THEME_FLAG_PIXEL) != 0U);
        memcpy(out->crew, pm, 18);
        memcpy(out->name_zh, hd.name_zh, AQ_THEME_NAME);
        memcpy(out->name_en, hd.name_en, AQ_THEME_NAME);
        out->pack_id = hd.pack_id;
        out->total   = hd.total;
    }
    return AQ_TH_OK;
}

int aq_theme_init(void *(*alloc)(size_t))
{
    s_cap = AQ_THEME_MAX;
    s_buf = (uint8_t *)alloc(s_cap);
    if (s_buf == NULL) {
        return AQ_TH_E_MEM;
    }
    return aq_theme_use_builtin();
}

const aq_theme_t *aq_theme(void)
{
    return &s_th;
}

int aq_theme_active(void)
{
    return s_active;
}

int aq_theme_use_builtin(void)
{
    if (s_buf == NULL || aq_theme_builtin_len > s_cap) {
        return AQ_TH_E_MEM;
    }
    memcpy(s_buf, aq_theme_builtin, aq_theme_builtin_len);
    int e = aq_theme_parse(s_buf, aq_theme_builtin_len, &s_th);
    s_active = 0;
    return e;
}

int aq_theme_slot_head(int slot, aq_theme_read_fn rd, aq_theme_head_t *out)
{
    uint8_t  h[AQ_THEME_HDR];
    uint32_t a = aq_tf_slot_addr(slot);

    if (a == 0U || rd(a, h, AQ_THEME_HDR) != 0) {
        return AQ_TH_E_READ;
    }
    return aq_theme_head(h, out);
}

int aq_theme_use_slot(int slot, aq_theme_read_fn rd)
{
    aq_theme_head_t hd;
    uint32_t        a = aq_tf_slot_addr(slot);
    int             e = aq_theme_slot_head(slot, rd, &hd);

    if (e == AQ_TH_OK && s_buf != NULL) {
        for (uint32_t o = 0; o < hd.total && e == AQ_TH_OK; o += 4096U) { /* in pieces: one read of 1.4 MB would hold the flash lock */
            uint32_t n = hd.total - o < 4096U ? hd.total - o : 4096U;
            e = rd(a + o, s_buf + o, n) == 0 ? AQ_TH_OK : AQ_TH_E_READ;
        }
        if (e == AQ_TH_OK) {
            e = aq_theme_parse(s_buf, hd.total, &s_th);
        }
        if (e == AQ_TH_OK) {
            s_active = slot;
            return AQ_TH_OK;
        }
    }
    (void)aq_theme_use_builtin();
    return e;
}
