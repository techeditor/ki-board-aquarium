/**
 * @file aq_menu.c
 * @brief Configuration menu, see aq_menu.h.
 */

#include "aq_menu.h"

#include <stdio.h>
#include <string.h>

#include "aq_input.h"
#include "aq_text.h"

static int clampi(int v, int lo, int hi);

void aq_settings_default(aq_settings_t *s)
{
    s->sound_on   = 1;
    s->sfx_on     = 1;
    s->sfx_vol    = AQ_SFX_VOL_DEF;
    s->phone_on   = 1;
    s->led_on     = 1;
    s->led_bright = 6;
    s->dn_auto    = 1;
    s->clock_show = 1;
    s->clock_12h  = 0;
    s->net_sync   = 1;
    s->bar_page   = 0;
    s->egg_rand   = 2;
    s->egg_whis   = 1;
    s->egg_keys   = 1;
    s->egg_hour   = 0;
    s->egg_fed    = 1;
    s->weed_on    = 1;
    s->crew_on    = 0;
    s->kiro_spd   = AQ_KSPD_MID;
    s->tz_min     = 480;
    s->dawn_min   = 7 * 60;
    s->dusk_min   = 19 * 60;
}

void aq_menu_set_themes(aq_menu_t *m, const char (*zh)[32], const char (*en)[32])
{
    memcpy(m->theme_zh, zh, sizeof(m->theme_zh));
    memcpy(m->theme_en, en, sizeof(m->theme_en));
}

void aq_menu_init(aq_menu_t *m, aq_settings_t *s, aq_det_cfg_t *det, aq_ble_cfg_t *ble)
{
    memset(m, 0, sizeof(*m));
    m->s         = s;
    m->det       = det;
    m->ble       = ble;
    m->req_night = -1;
    m->req_wifi_del = -1;
    m->req_theme = -1;
}

void aq_menu_open(aq_menu_t *m)
{
    m->open    = 1;
    m->editing = 0;
    m->page    = 0;
    m->wifi_arm = 0;
    m->grp     = AQM_GRP_ROOT;
}

void aq_menu_close(aq_menu_t *m)
{
    if (m->grp != AQM_GRP_ROOT) { /* the next open starts on the first level, on the group that was open */
        m->sel = m->root_sel;
        m->top = m->root_top;
        m->grp = AQM_GRP_ROOT;
    }
    m->open    = 0;
    m->editing = 0;
    m->page    = 0;
    m->wifi_arm = 0;
}

void aq_menu_set_wifi(aq_menu_t *m, int n, const char (*ssid)[AQ_WIFI_SSID_MAX + 1U])
{
    n = clampi(n, 0, (int)AQ_WIFI_MAX);
    if (n != m->wifi_n || (n > 0 && m->wifi_sel < n && strcmp(m->wifi_ssid[m->wifi_sel], ssid[m->wifi_sel]) != 0)) {
        m->wifi_arm = 0; /* the list changed under the cursor: a half-done delete is cancelled */
    }
    m->wifi_n = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        snprintf(m->wifi_ssid[i], sizeof(m->wifi_ssid[i]), "%s", ssid[i]);
    }
    if (m->wifi_sel >= n) {
        m->wifi_sel = (uint8_t)(n > 0 ? n - 1 : 0);
    }
}

void aq_menu_set_now(aq_menu_t *m, int valid, const aq_tm_t *tm)
{
    m->now_valid = valid ? 1U : 0U;
    if (tm != NULL) {
        m->now_tm = *tm;
    }
}

void aq_fmt_hm(char *out, size_t n, int minutes)
{
    snprintf(out, n, "%02d:%02d", minutes / 60 % 24, minutes % 60);
}

void aq_fmt_tz(char *out, size_t n, int tz_min)
{
    int a = tz_min < 0 ? -tz_min : tz_min;

    if (a % 60 != 0) {
        snprintf(out, n, "UTC%c%d:%02d", tz_min < 0 ? '-' : '+', a / 60, a % 60);
    } else {
        snprintf(out, n, "UTC%c%d", tz_min < 0 ? '-' : '+', a / 60);
    }
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ---------------------------------------------------------------- the two-level list (0.3.7) */

/* first level: the usual adjustments, then the group entries, then "Back to main screen" */
static const uint8_t k_root[] = {AQM_SOUND, AQM_PHONE_ON, AQM_LED_B, AQM_CREW, AQM_KIRO_SPD, AQM_CREW_ST, AQM_G_SOUND, AQM_G_PHONE,
                                 AQM_G_DISP, AQM_G_TIME, AQM_G_EGG, AQM_G_SYS, AQM_BACK};
static const uint8_t k_sound[] = {AQM_SFX, AQM_SFX_VOL, AQM_CLAP, AQM_BLOW, AQM_WHIS_ON, AQM_WHIS, AQM_UP};
static const uint8_t k_phone[] = {AQM_PH_THR, AQM_PH_HOLD, AQM_PH_GAP, AQM_PH_COOL, AQM_UP};
static const uint8_t k_disp[]  = {AQM_THEME, AQM_LED, AQM_WEED, AQM_CLOCK, AQM_FMT, AQM_UP};
static const uint8_t k_time[]  = {AQM_DN_MODE, AQM_DN, AQM_DAWN, AQM_DUSK, AQM_TZ, AQM_SETT, AQM_NET, AQM_WIFI, AQM_UP};
static const uint8_t k_egg[]   = {AQM_EGG_RAND, AQM_EGG_WHIS, AQM_EGG_KEYS, AQM_EGG_HOUR, AQM_EGG_FED, AQM_UP};
static const uint8_t k_sys[]   = {AQM_LANG, AQM_RESET, AQM_UP};

static const struct {
    const uint8_t *rows;
    uint8_t        n;
} k_list[AQM_NGROUPS + 1] = {
    {k_root, sizeof(k_root)},   {k_sound, sizeof(k_sound)}, {k_phone, sizeof(k_phone)}, {k_disp, sizeof(k_disp)},
    {k_time, sizeof(k_time)},   {k_egg, sizeof(k_egg)},     {k_sys, sizeof(k_sys)},
};

int aq_menu_count(const aq_menu_t *m)
{
    return k_list[m->grp].n;
}

int aq_menu_item(const aq_menu_t *m, int row)
{
    return k_list[m->grp].rows[clampi(row, 0, (int)k_list[m->grp].n - 1)];
}

int aq_menu_sel_item(const aq_menu_t *m)
{
    return aq_menu_item(m, m->sel);
}

const char *aq_menu_title(const aq_menu_t *m)
{
    static const uint8_t id[AQM_NGROUPS + 1] = {AQT_M_TITLE, AQT_M_G_SOUND, AQT_M_G_PHONE, AQT_M_G_DISP, AQT_M_G_TIME, AQT_M_G_EGG, AQT_M_G_SYS};
    return aq_tr(id[m->grp]);
}

static void set_cursor(aq_menu_t *m, int row)
{
    int n = aq_menu_count(m);

    m->sel = (int8_t)row;
    m->top = (int8_t)clampi(row - AQM_VISIBLE + 1, 0, n > AQM_VISIBLE ? n - AQM_VISIBLE : 0);
}

int aq_menu_goto(aq_menu_t *m, int item)
{
    for (int g = 0; g <= AQM_NGROUPS; g++) {
        for (int r = 0; r < k_list[g].n; r++) {
            if (k_list[g].rows[r] == item) {
                m->grp = AQM_GRP_ROOT;
                if (g != AQM_GRP_ROOT) { /* enter the group through its entry, so that Back returns to it */
                    for (int e = 0; e < k_list[AQM_GRP_ROOT].n; e++) {
                        if (k_list[AQM_GRP_ROOT].rows[e] == AQM_G_SOUND + g - 1) {
                            set_cursor(m, e);
                        }
                    }
                    m->root_sel = m->sel;
                    m->root_top = m->top;
                    m->grp      = (uint8_t)g;
                }
                set_cursor(m, r);
                return 1;
            }
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- rows */

static const uint8_t k_label[AQM_COUNT] = {
    [AQM_LANG] = AQT_M_LANG,         [AQM_SOUND] = AQT_M_SOUND,     [AQM_CLAP] = AQT_M_CLAP,       [AQM_BLOW] = AQT_M_BLOW,
    [AQM_WHIS_ON] = AQT_M_WHIS_ON,   [AQM_WHIS] = AQT_M_WHIS,       [AQM_PHONE_ON] = AQT_M_PHONE_ON, [AQM_PH_THR] = AQT_M_PH_THR,
    [AQM_PH_HOLD] = AQT_M_PH_HOLD,   [AQM_PH_GAP] = AQT_M_PH_GAP,   [AQM_PH_COOL] = AQT_M_PH_COOL, [AQM_LED] = AQT_M_LED,
    [AQM_LED_B] = AQT_M_LED_B, [AQM_WEED] = AQT_M_WEED,       [AQM_DN_MODE] = AQT_M_DN_MODE, [AQM_DN] = AQT_M_DN,           [AQM_DAWN] = AQT_M_DAWN,
    [AQM_DUSK] = AQT_M_DUSK,         [AQM_CLOCK] = AQT_M_CLOCK,     [AQM_FMT] = AQT_M_FMT,         [AQM_TZ] = AQT_M_TZ,
    [AQM_NET] = AQT_M_NET,           [AQM_WIFI] = AQT_M_WIFI,           [AQM_SETT] = AQT_M_SETT,       [AQM_RESET] = AQT_M_RESET, [AQM_BACK] = AQT_M_BACK,
    [AQM_EGG_RAND] = AQT_M_EGG_RAND, [AQM_EGG_WHIS] = AQT_M_EGG_WHIS, [AQM_EGG_KEYS] = AQT_M_EGG_KEYS,
    [AQM_EGG_HOUR] = AQT_M_EGG_HOUR, [AQM_EGG_FED] = AQT_M_EGG_FED, [AQM_CREW] = AQT_M_CREW, [AQM_CREW_ST] = AQT_M_CREW_ST,
    [AQM_KIRO_SPD] = AQT_M_KIRO_SPD, [AQM_THEME] = AQT_M_THEME, [AQM_SFX] = AQT_M_SFX, [AQM_SFX_VOL] = AQT_M_SFX_VOL, [AQM_G_SOUND] = AQT_M_G_SOUND, [AQM_G_PHONE] = AQT_M_G_PHONE, [AQM_G_DISP] = AQT_M_G_DISP,
    [AQM_G_TIME] = AQT_M_G_TIME,     [AQM_G_EGG] = AQT_M_G_EGG,     [AQM_G_SYS] = AQT_M_G_SYS,     [AQM_UP] = AQT_M_UP,
};

static const char *onoff(int v)
{
    return aq_tr(v ? AQT_V_ON : AQT_V_OFF);
}

void aq_menu_row(const aq_menu_t *m, int idx, const aq_live_t *live, const char **label, char *val, size_t n)
{
    const aq_settings_t *s = m->s;
    const aq_det_cfg_t  *d = m->det;
    const aq_ble_cfg_t  *b = m->ble;

    *label = aq_tr(k_label[idx]);
    val[0] = '\0';
    switch (idx) {
    case AQM_LANG: snprintf(val, n, "%s", aq_tr(g_aq_lang == AQ_LANG_EN ? AQT_V_LANG_EN : AQT_V_LANG_ZH)); break;
    case AQM_SOUND: snprintf(val, n, "%s", onoff(s->sound_on)); break;
    case AQM_SFX: snprintf(val, n, "%s", onoff(s->sfx_on)); break;
    case AQM_SFX_VOL: snprintf(val, n, aq_tr(AQT_V_LEVEL5), s->sfx_vol); break;
    case AQM_CLAP:
        snprintf(val, n, aq_tr(AQT_V_CLAP_RAW), aq_det_clap_level(d), (int)d->clap_min, (int)d->clap_ratio,
                 (int)(d->clap_ratio * 10.0F + 0.5F) % 10);
        break;
    case AQM_BLOW: snprintf(val, n, aq_tr(AQT_V_BLOW_RAW), aq_det_blow_level(d), (int)d->blow_min); break;
    case AQM_WHIS_ON: snprintf(val, n, "%s", onoff(d->whis_on)); break;
    case AQM_WHIS:
        snprintf(val, n, aq_tr(AQT_V_WHIS_RAW), aq_det_whis_level(d), (int)d->whis_min, (int)(d->whis_ratio * 100.0F + 0.5F));
        break;
    case AQM_PHONE_ON: snprintf(val, n, "%s", onoff(s->phone_on)); break;
    case AQM_PH_THR:
        if (live != NULL && live->rssi > -127) {
            snprintf(val, n, aq_tr(AQT_V_DBM_LIVE), b->rssi_thr, live->rssi);
        } else {
            snprintf(val, n, aq_tr(AQT_V_DBM_NONE), b->rssi_thr);
        }
        break;
    case AQM_PH_HOLD: snprintf(val, n, aq_tr(AQT_V_MS), (int)b->hold_ms); break;
    case AQM_PH_GAP: snprintf(val, n, aq_tr(AQT_V_MS), (int)b->gap_ms); break;
    case AQM_PH_COOL: snprintf(val, n, aq_tr(AQT_V_SEC), (int)(b->cool_ms / 1000U)); break;
    case AQM_LED: snprintf(val, n, "%s", onoff(s->led_on)); break;
    case AQM_LED_B: snprintf(val, n, aq_tr(AQT_V_LEVEL), s->led_bright); break;
    case AQM_WEED: snprintf(val, n, "%s", onoff(s->weed_on)); break;
    case AQM_THEME: {
        int t = s->theme > 2U ? 0 : s->theme;
        const char *nm = g_aq_lang == AQ_LANG_EN ? m->theme_en[t] : m->theme_zh[t];
        snprintf(val, n, "%s", nm[0] != '\0' ? nm : "-");
        break;
    }
    case AQM_DN_MODE: snprintf(val, n, "%s", aq_tr(s->dn_auto ? AQT_V_AUTO : AQT_V_MANUAL)); break;
    case AQM_DN: snprintf(val, n, "%s", aq_tr(m->night_now ? AQT_V_NIGHT : AQT_V_DAY)); break;
    case AQM_DAWN: aq_fmt_hm(val, n, s->dawn_min); break;
    case AQM_DUSK: aq_fmt_hm(val, n, s->dusk_min); break;
    case AQM_CLOCK: snprintf(val, n, "%s", onoff(s->clock_show)); break;
    case AQM_FMT: snprintf(val, n, "%s", aq_tr(s->clock_12h ? AQT_V_H12 : AQT_V_H24)); break;
    case AQM_TZ: aq_fmt_tz(val, n, s->tz_min); break;
    case AQM_NET: snprintf(val, n, "%s", onoff(s->net_sync)); break;
    case AQM_WIFI: snprintf(val, n, aq_tr(AQT_V_WIFI_N), m->wifi_n, (int)AQ_WIFI_MAX); break;
    case AQM_SETT: {
        int            ed = m->editing && idx == aq_menu_sel_item(m);
        const aq_tm_t *t  = ed ? &m->edit_tm : &m->now_tm;
        if (ed) {
            snprintf(val, n, "%04d-%02d-%02d %02d:%02d", t->year, t->mon, t->day, t->hour, t->min);
        } else if (m->now_valid) {
            snprintf(val, n, "%04d-%02d-%02d %02d:%02d", t->year, t->mon, t->day, t->hour, t->min);
        } else {
            snprintf(val, n, "%s", aq_tr(AQT_V_NOTIME));
        }
        break;
    }
    case AQM_EGG_RAND:
        snprintf(val, n, "%s", aq_tr(s->egg_rand == 0 ? AQT_V_OFF : (s->egg_rand == 1 ? AQT_V_FEW : (s->egg_rand == 2 ? AQT_V_MID : AQT_V_MANY))));
        break;
    case AQM_EGG_WHIS: snprintf(val, n, "%s", onoff(s->egg_whis)); break;
    case AQM_EGG_KEYS: snprintf(val, n, "%s", onoff(s->egg_keys)); break;
    case AQM_EGG_HOUR: snprintf(val, n, "%s", onoff(s->egg_hour)); break;
    case AQM_EGG_FED: snprintf(val, n, "%s", onoff(s->egg_fed)); break;
    case AQM_CREW: snprintf(val, n, "%s", onoff(s->crew_on)); break;
    case AQM_CREW_ST: {
        int cc = live != NULL ? live->crew_conn : AQ_CC_OFF;
        if (cc == AQ_CC_OK) {
            snprintf(val, n, aq_tr(AQT_V_CREW_OK), live->crew_n);
        } else {
            snprintf(val, n, "%s", aq_tr(cc == AQ_CC_WAIT ? AQT_V_CREW_WAIT : (cc == AQ_CC_LOST ? AQT_V_CREW_LOST : AQT_V_OFF)));
        }
        break;
    }
    case AQM_KIRO_SPD:
        snprintf(val, n, "%s", aq_tr(s->kiro_spd == AQ_KSPD_SLOW ? AQT_V_SLOW : (s->kiro_spd == AQ_KSPD_FAST ? AQT_V_FAST : AQT_V_MID)));
        break;
    case AQM_G_SOUND: case AQM_G_PHONE: case AQM_G_DISP: case AQM_G_TIME: case AQM_G_EGG: case AQM_G_SYS: snprintf(val, n, ">"); break;
    case AQM_RESET: snprintf(val, n, "%s", m->editing && idx == aq_menu_sel_item(m) ? aq_tr(AQT_V_CONFIRM) : ""); break;
    default: break;
    }
}

/* ms -> tenths of a second, rounded (the screen shows seconds with one decimal; serial lines keep raw ms) */
static int tenths(int ms)
{
    return (ms < 0 ? 0 : ms + 50) / 100;
}

int aq_menu_code_line(const aq_live_t *l, char *out, size_t n)
{
    static const uint8_t why[6] = {AQT_C_R_OK, AQT_C_R_GAP, AQT_C_R_PITCH, AQT_C_R_OFF, AQT_C_R_SOUND, AQT_C_R_ACTIVE};

    if (l->code_state == AQ_CS_WAIT) {
        snprintf(out, n, aq_tr(AQT_C_WAIT), l->code_wait_hz, l->code_wait_ms / 1000, (l->code_wait_ms % 1000) / 100);
        return 1;
    }
    if (l->code_state == AQ_CS_TONE || l->code_state == AQ_CS_SHORT) {
        snprintf(out, n, aq_tr(l->code_state == AQ_CS_TONE ? AQT_C_TONE : AQT_C_SHORT), tenths(l->code_run_ms) / 10, tenths(l->code_run_ms) % 10, tenths(l->code_need_ms) / 10,
                 tenths(l->code_need_ms) % 10);
        return 4;
    }
    if (l->code_state != AQ_CS_RESULT) {
        snprintf(out, n, "%s", aq_tr(AQT_C_HINT));
        return 0;
    }
    char gap[12]; /* a gap beyond the code window has no useful number: show ">3s" */
    if (l->code_gap_ms > (int)AQ_CODE_GAP_MS) {
        snprintf(gap, sizeof(gap), ">%ds", (int)(AQ_CODE_GAP_MS / 1000U));
    } else {
        snprintf(gap, sizeof(gap), "%d.%ds", tenths(l->code_gap_ms) / 10, tenths(l->code_gap_ms) % 10);
    }
    int lo  = l->code_hz1 < l->code_hz2 ? l->code_hz1 : l->code_hz2;
    int pct = lo > 0 ? (l->code_hz2 - l->code_hz1) * 100 / lo : 0;
    if (l->code_ok) {
        snprintf(out, n, aq_tr(AQT_C_OK), l->code_hz1, l->code_hz2, pct, gap);
        return 2;
    }
    snprintf(out, n, aq_tr(AQT_C_NO), l->code_hz1, l->code_hz2, pct, gap,
             aq_tr(why[l->code_reason < 0 || l->code_reason > 5 ? AQ_CV_PITCH : l->code_reason]));
    return 3;
}

void aq_menu_hint(const aq_menu_t *m, char *out, size_t n)
{
    if (m->page == 2U) {
        snprintf(out, n, "%s", aq_tr(AQT_H_CREW));
    } else if (m->page == 1U) {
        snprintf(out, n, "%s", aq_tr(m->wifi_n == 0U ? AQT_H_WIFI_NONE : (m->wifi_arm ? AQT_H_WIFI_ARM : AQT_H_WIFI)));
    } else if (m->editing && aq_menu_sel_item(m) == AQM_SETT) {
        static const uint8_t fid[5] = {AQT_F_YEAR, AQT_F_MONTH, AQT_F_DAY, AQT_F_HOUR, AQT_F_MIN};
        const aq_tm_t       *t      = &m->edit_tm;
        int                  v[5]   = {t->year, t->mon, t->day, t->hour, t->min};
        snprintf(out, n, aq_tr(AQT_V_SET_FIELD), aq_tr(fid[m->field]), v[m->field]);
    } else {
        snprintf(out, n, "%s", aq_tr(m->editing ? AQT_M_HINT_EDIT : AQT_M_HINT_NAV));
    }
}

float aq_menu_threshold(const aq_menu_t *m, const aq_live_t *live)
{
    float nf = live != NULL ? live->nf : 0.0F;

    switch (aq_menu_sel_item(m)) {
    case AQM_CLAP: {
        float f = nf * m->det->clap_ratio;
        return f > m->det->clap_min ? f : m->det->clap_min;
    }
    case AQM_BLOW: {
        float f = 3.0F * nf;
        return f > m->det->blow_min ? f : m->det->blow_min;
    }
    case AQM_WHIS: return m->det->whis_min;
    default: return 0.0F;
    }
}

/* ---------------------------------------------------------------- editing */

static void restore_defaults(aq_menu_t *m)
{
    aq_settings_t keep = *m->s;

    aq_settings_default(m->s);
    m->s->bar_page = keep.bar_page;
    aq_det_cfg_default(m->det);
    aq_ble_cfg_default(m->ble);
    m->req_defaults = 1;
}

/* dir = +1 / -1 */
static void adjust(aq_menu_t *m, int dir)
{
    aq_settings_t *s = m->s;
    aq_det_cfg_t  *d = m->det;
    aq_ble_cfg_t  *b = m->ble;

    switch (aq_menu_sel_item(m)) {
    case AQM_LANG: g_aq_lang = g_aq_lang == AQ_LANG_EN ? AQ_LANG_ZH : AQ_LANG_EN; break;
    case AQM_SOUND: s->sound_on = !s->sound_on; break;
    case AQM_SFX:
        s->sfx_on = !s->sfx_on;
        m->req_sfx_test = s->sfx_on; /* switching on lets you hear it */
        break;
    case AQM_SFX_VOL:
        s->sfx_vol = (uint8_t)clampi(s->sfx_vol + dir, 1, AQ_SFX_VOL_MAX);
        m->req_sfx_test = 1;
        break;
    case AQM_CLAP: aq_det_set_clap_level(d, aq_det_clap_level(d) + dir); break;
    case AQM_BLOW: aq_det_set_blow_level(d, aq_det_blow_level(d) + dir); break;
    case AQM_WHIS_ON: d->whis_on = !d->whis_on; break;
    case AQM_WHIS: aq_det_set_whis_level(d, aq_det_whis_level(d) + dir); break;
    case AQM_PHONE_ON: s->phone_on = !s->phone_on; break;
    case AQM_PH_THR: b->rssi_thr = clampi(b->rssi_thr + dir, -100, -20); break;
    case AQM_PH_HOLD: b->hold_ms = (uint32_t)clampi((int)b->hold_ms + dir * 100, 200, 5000); break;
    case AQM_PH_GAP: b->gap_ms = (uint32_t)clampi((int)b->gap_ms + dir * 100, 100, 3000); break;
    case AQM_PH_COOL: b->cool_ms = (uint32_t)clampi((int)(b->cool_ms / 1000U) + dir, 1, 120) * 1000U; break;
    case AQM_LED: s->led_on = !s->led_on; break;
    case AQM_LED_B: s->led_bright = (uint8_t)clampi(s->led_bright + dir, 1, 10); break;
    case AQM_WEED: s->weed_on = !s->weed_on; break;
    case AQM_THEME: { /* the next theme that exists in the turning direction; the main loop loads it */
        int t = s->theme > 2U ? 0 : s->theme;
        for (int k = 0; k < 3; k++) {
            t = (t + (dir >= 0 ? 1 : 2)) % 3;
            if (t == 0 || m->theme_en[t][0] != '\0') {
                break;
            }
        }
        m->req_theme = (int8_t)t;
        break;
    }
    case AQM_DN_MODE: s->dn_auto = !s->dn_auto; break;
    case AQM_DN: m->req_night = m->night_now ? 0 : 1; break;
    case AQM_DAWN: s->dawn_min = (uint16_t)((s->dawn_min + 1440 + dir * 15) % 1440); break;
    case AQM_DUSK: s->dusk_min = (uint16_t)((s->dusk_min + 1440 + dir * 15) % 1440); break;
    case AQM_CLOCK: s->clock_show = !s->clock_show; break;
    case AQM_FMT: s->clock_12h = !s->clock_12h; break;
    case AQM_TZ: s->tz_min = (int16_t)clampi(s->tz_min + dir * 30, -720, 840); break;
    case AQM_NET: s->net_sync = !s->net_sync; break;
    case AQM_EGG_RAND: s->egg_rand = (uint8_t)clampi(s->egg_rand + dir, 0, 3); break;
    case AQM_EGG_WHIS: s->egg_whis = !s->egg_whis; break;
    case AQM_EGG_KEYS: s->egg_keys = !s->egg_keys; break;
    case AQM_EGG_HOUR: s->egg_hour = !s->egg_hour; break;
    case AQM_EGG_FED: s->egg_fed = !s->egg_fed; break;
    case AQM_CREW: s->crew_on = !s->crew_on; break;
    case AQM_KIRO_SPD: s->kiro_spd = (uint8_t)clampi(s->kiro_spd + dir, 0, AQ_KSPD_COUNT - 1); break;
    case AQM_SETT: {
        aq_tm_t *t = &m->edit_tm;
        switch (m->field) {
        case 0: t->year = clampi(t->year + dir, 2024, 2099); break;
        case 1: t->mon = (t->mon - 1 + 12 + dir) % 12 + 1; break;
        case 2: t->day = clampi(t->day + dir, 1, aq_clock_days_in_month(t->year, t->mon)); break;
        case 3: t->hour = (t->hour + 24 + dir) % 24; break;
        default: t->min = (t->min + 60 + dir) % 60; break;
        }
        t->day = clampi(t->day, 1, aq_clock_days_in_month(t->year, t->mon));
        return; /* nothing is saved until the last field is confirmed */
    }
    default: return;
    }
    m->changed = 1;
}

static void press(aq_menu_t *m)
{
    int item = aq_menu_sel_item(m);

    if (!m->editing && item >= AQM_G_SOUND && item <= AQM_G_SYS) { /* 0.3.7: enter a group, remember the first-level cursor */
        m->root_sel = m->sel;
        m->root_top = m->top;
        m->grp      = (uint8_t)(item - AQM_G_SOUND + 1);
        m->sel      = 0;
        m->top      = 0;
        return;
    }
    if (!m->editing && item == AQM_UP) { /* back to the first level, the cursor on the group just left */
        m->grp = AQM_GRP_ROOT;
        m->sel = m->root_sel;
        m->top = m->root_top;
        return;
    }
    if (!m->editing && item == AQM_WIFI) {
        m->page     = 1;
        m->wifi_sel = 0;
        m->wifi_arm = 0;
        return;
    }
    if (!m->editing && item == AQM_CREW_ST) {
        m->page = 2; /* 0.3.1: the Kiro Crew sessions page */
        return;
    }
    if (!m->editing && item == AQM_BACK) {
        aq_menu_close(m); /* 0.3.2: the same call as the long press */
        return;
    }
    if (!m->editing) {
        m->editing = 1;
        if (item == AQM_SETT) {
            if (m->now_valid) {
                m->edit_tm = m->now_tm;
            } else {
                m->edit_tm = (aq_tm_t){2026, 1, 1, 12, 0, 0, 4};
            }
            m->field = 0;
        }
        return;
    }
    if (item == AQM_SETT) {
        if (m->field < 4U) {
            m->field++;
            return;
        }
        const aq_tm_t *t = &m->edit_tm;
        m->settime_utc   = aq_clock_from_civil(t->year, t->mon, t->day, t->hour, t->min, m->s->tz_min);
        m->req_settime   = 1;
    } else if (item == AQM_RESET) {
        restore_defaults(m);
        m->changed = 1;
    }
    m->editing = 0;
}

int aq_menu_event(aq_menu_t *m, int ev)
{
    if (!m->open) {
        return 0;
    }
    if (m->page == 1U) { /* Saved Wi-Fi: turn = select, K6 twice = delete, press = back, long press = leave the menu */
        switch (ev) {
        case AQ_EV_ENC_LONG: aq_menu_close(m); break;
        case AQ_EV_ENC_PRESS: m->page = 0; m->wifi_arm = 0; break;
        case AQ_EV_ENC_CW:
        case AQ_EV_ENC_CCW:
            if (m->wifi_n > 0U) {
                m->wifi_sel = (uint8_t)((m->wifi_sel + m->wifi_n + (ev == AQ_EV_ENC_CW ? 1 : -1)) % m->wifi_n);
            }
            m->wifi_arm = 0;
            break;
        case AQ_EV_K6:
            if (m->wifi_n == 0U) {
                m->page = 0;
            } else if (!m->wifi_arm) {
                m->wifi_arm = 1;
            } else {
                m->wifi_arm     = 0;
                m->req_wifi_del = (int8_t)m->wifi_sel;
            }
            break;
        default: break;
        }
        return 1;
    }
    if (m->page == 2U) { /* Kiro Crew sessions: read only; press or K6 = back, long press = leave the menu */
        if (ev == AQ_EV_ENC_LONG) {
            aq_menu_close(m);
        } else if (ev == AQ_EV_ENC_PRESS || ev == AQ_EV_K6) {
            m->page = 0;
        }
        return 1;
    }
    switch (ev) {
    case AQ_EV_K6:
    case AQ_EV_ENC_LONG: aq_menu_close(m); return 1;
    case AQ_EV_ENC_PRESS: press(m); return 1;
    case AQ_EV_ENC_CW:
    case AQ_EV_ENC_CCW: {
        int dir = ev == AQ_EV_ENC_CW ? 1 : -1;
        if (m->editing && aq_menu_sel_item(m) == AQM_RESET) {
            m->editing = 0; /* turning away cancels the confirmation */
        } else if (m->editing) {
            adjust(m, dir);
        } else {
            int n  = aq_menu_count(m);
            m->sel = (int8_t)((m->sel + n + dir) % n);
            if (m->sel < m->top) {
                m->top = m->sel;
            }
            if (m->sel >= m->top + AQM_VISIBLE) {
                m->top = (int8_t)(m->sel - AQM_VISIBLE + 1);
            }
            if (m->sel == 0 && dir > 0) {
                m->top = 0;
            }
            if (m->sel == n - 1 && dir < 0) {
                m->top = (int8_t)(n > AQM_VISIBLE ? n - AQM_VISIBLE : 0);
            }
        }
        return 1;
    }
    default: return 1; /* the other keys are ignored while the menu is open */
    }
}
