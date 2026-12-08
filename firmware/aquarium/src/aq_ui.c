/**
 * @file aq_ui.c
 * @brief Interface layer, see aq_ui.h.
 */

#include "aq_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aq_crew_fx.h"
#include "aq_font12.h"
#include "aq_kiro_assets.h"
#include "aq_text.h"
#include "aq_world.h"

#define SW AQ_W
#define SH AQ_H

static int s_swap;

static inline uint16_t rgb(int r, int g, int b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint16_t cv(uint16_t c)
{
    return s_swap ? (uint16_t)((uint16_t)(c << 8) | (uint16_t)(c >> 8)) : c;
}

static void put(uint16_t *fb, int x, int y, uint16_t col)
{
    if ((unsigned)x < (unsigned)SW && (unsigned)y < (unsigned)SH) {
        fb[y * SW + x] = cv(col);
    }
}

/* blend a colour over the pixel, a = 0..255 */
static void mix(uint16_t *fb, int x, int y, int r, int g, int b, int a)
{
    if ((unsigned)x >= (unsigned)SW || (unsigned)y >= (unsigned)SH || a <= 0) {
        return;
    }
    uint16_t o = cv(fb[y * SW + x]);
    int      orr = ((o >> 11) & 31) << 3, og = ((o >> 5) & 63) << 2, ob = (o & 31) << 3;
    fb[y * SW + x] = cv(rgb((orr * (255 - a) + r * a) / 255, (og * (255 - a) + g * a) / 255, (ob * (255 - a) + b * a) / 255));
}

/* darken a rectangle to 1/2 (shift 1) or 1/4 (shift 2) and add a small tint: a see-through dark panel */
static void dim(uint16_t *fb, int x0, int y0, int w, int h, int shift, uint16_t tint)
{
    for (int y = y0; y < y0 + h; y++) {
        if ((unsigned)y >= (unsigned)SH) {
            continue;
        }
        for (int x = x0; x < x0 + w; x++) {
            if ((unsigned)x >= (unsigned)SW) {
                continue;
            }
            uint16_t o = cv(fb[y * SW + x]);
            o          = (uint16_t)(shift == 1 ? (o >> 1) & 0x7BEF : (o >> 2) & 0x39E7);
            fb[y * SW + x] = cv((uint16_t)(o + tint));
        }
    }
}

static void rect(uint16_t *fb, int x0, int y0, int w, int h, uint16_t col)
{
    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            put(fb, x, y, col);
        }
    }
}

static void frame(uint16_t *fb, int x0, int y0, int w, int h, uint16_t col)
{
    rect(fb, x0, y0, w, 1, col);
    rect(fb, x0, y0 + h - 1, w, 1, col);
    rect(fb, x0, y0, 1, h, col);
    rect(fb, x0 + w - 1, y0, 1, h, col);
}

/* ---------------------------------------------------------------- text (UTF-8, 12 px font) */

/* One UTF-8 character. A broken sequence consumes one byte and a 4-byte one (emoji) consumes all four; both come back as
 * a code point the font does not have, so they are drawn as the placeholder box. */
static uint32_t next_cp(const char **p)
{
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t       c = s[0];

    if (c < 0x80U) {
        *p += 1;
        return c;
    }
    if (c >= 0xC2U && c <= 0xDFU && (s[1] & 0xC0U) == 0x80U) {
        *p += 2;
        return ((c & 0x1FU) << 6) | (s[1] & 0x3FU);
    }
    if ((c & 0xF0U) == 0xE0U && (s[1] & 0xC0U) == 0x80U && (s[2] & 0xC0U) == 0x80U) {
        *p += 3;
        uint32_t cp = ((c & 0x0FU) << 12) | ((s[1] & 0x3FU) << 6) | (s[2] & 0x3FU);
        return cp == 0x2014U ? 0x2015U : cp; /* the em dash is the GB2312 horizontal bar in this font */
    }
    if (c >= 0xF0U && c <= 0xF4U && (s[1] & 0xC0U) == 0x80U && (s[2] & 0xC0U) == 0x80U && (s[3] & 0xC0U) == 0x80U) {
        *p += 4;
        return 0x10000U | ((c & 0x07U) << 18) | ((s[1] & 0x3FU) << 12) | ((s[2] & 0x3FU) << 6) | (s[3] & 0x3FU);
    }
    *p += 1;
    return 0xFFFDU;
}

static int text_w(const char *t, int scale)
{
    int w = 0;

    while (*t != '\0') {
        uint32_t cp = next_cp(&t);
        w += (cp < 0x80U ? 6 : 12) * scale;
    }
    return w;
}

static void text(uint16_t *fb, int x, int y, const char *t, uint16_t col, int scale)
{
    while (*t != '\0') {
        uint32_t cp = next_cp(&t);
        int      w  = 0;
        const uint8_t *g = aq_font12_find(cp, &w);
        int      adv = cp < 0x80U ? 6 : 12;
        for (int r = 0; r < 12; r++) {
            uint32_t bits;
            if (g != NULL) {
                bits = w == 6 ? (uint32_t)g[r] << 8 : ((uint32_t)g[2 * r] << 8) | g[2 * r + 1];
            } else if (r >= 1 && r <= 10) { /* no glyph: a hollow box (placeholder) */
                uint32_t row = (r == 1 || r == 10) ? ((1U << (adv - 2)) - 1U) << 1 : (1U << (adv - 2)) | 2U;
                bits         = row << (16 - adv);
            } else {
                bits = 0;
            }
            for (int c = 0; c < adv; c++) {
                if (bits & (0x8000U >> c)) {
                    for (int sy = 0; sy < scale; sy++) {
                        for (int sx = 0; sx < scale; sx++) {
                            put(fb, x + c * scale + sx, y + r * scale + sy, col);
                        }
                    }
                }
            }
        }
        x += adv * scale;
    }
}

static void text_shadow(uint16_t *fb, int x, int y, const char *t, uint16_t col, int scale)
{
    text(fb, x + 1, y + 1, t, rgb(0, 0, 0), scale);
    text(fb, x, y, t, col, scale);
}

void aq_ui_fit(const char *s, char *out, size_t n, int maxw)
{
    if (n == 0U) {
        return;
    }
    if (text_w(s, 1) <= maxw && strlen(s) < n) {
        memcpy(out, s, strlen(s) + 1U);
        return;
    }
    int         w = 0, budget = maxw - 3 * 6; /* room for "..." */
    const char *p = s;
    while (*p != '\0') {
        const char *q  = p;
        uint32_t    cp = next_cp(&q);
        int         cw = cp < 0x80U ? 6 : 12;
        if (w + cw > budget || (size_t)(q - s) + 4U > n) {
            break;
        }
        w += cw;
        p = q;
    }
    size_t len = (size_t)(p - s);
    memcpy(out, s, len);
    snprintf(out + len, n - len, "...");
}

/* ---------------------------------------------------------------- pieces */

void aq_ui_boot(uint16_t *fb, int swap, const char *version)
{
    char ver[48];

    s_swap = swap;
    dim(fb, 0, 0, SW, SH, 1, 0);
    dim(fb, 30, 78, 260, 84, 2, 0x0841);
    frame(fb, 30, 78, 260, 84, rgb(120, 220, 240));
    const char *title = aq_tr(AQT_BOOT_TITLE);
    text_shadow(fb, (SW - text_w(title, 2)) / 2, 96, title, rgb(255, 255, 255), 2);
    snprintf(ver, sizeof(ver), aq_tr(AQT_BOOT_VER), version);
    text_shadow(fb, (SW - text_w(ver, 1)) / 2, 134, ver, rgb(150, 230, 255), 1);
}

void aq_ui_install(uint16_t *fb, int swap, int percent, unsigned kbps, unsigned baud, int phase)
{
    char line[64];

    s_swap = swap;
    dim(fb, 0, 0, SW, SH, 1, 0);
    dim(fb, 30, 70, 260, 100, 2, 0x0841);
    frame(fb, 30, 70, 260, 100, rgb(120, 220, 240));
    const char *title = aq_tr(phase == 2 ? AQT_INST_DONE : (phase == 3 ? AQT_INST_FAIL : AQT_INST_TITLE));
    text_shadow(fb, (SW - text_w(title, 2)) / 2, 82, title, rgb(255, 255, 255), 2);
    percent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    frame(fb, 50, 118, 220, 14, rgb(150, 230, 255));
    rect(fb, 52, 120, 216 * percent / 100, 10, phase == 3 ? rgb(255, 90, 90) : rgb(80, 220, 160));
    snprintf(line, sizeof(line), aq_tr(AQT_INST_RATE), percent, kbps, baud);
    text_shadow(fb, (SW - text_w(line, 1)) / 2, 142, line, rgb(150, 230, 255), 1);
}

static void draw_clock(uint16_t *fb, const aq_ui_view_t *v)
{
    int w  = text_w(v->clock, 2);
    int ww = w + (v->ampm[0] != '\0' ? 14 : 0);
    int x  = 262 - ww, y = 17;

    if (!v->night) {
        text(fb, x + 1, y + 1, v->clock, rgb(10, 60, 90), 2);
        text(fb, x, y, v->clock, rgb(255, 255, 255), 2);
        if (v->ampm[0] != '\0') {
            text_shadow(fb, x + w + 2, y + 12, v->ampm, rgb(255, 255, 255), 1);
        }
    } else { /* neon: a violet glow around bright cyan strokes */
        static const int8_t o[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        for (int k = 0; k < 4; k++) {
            text(fb, x + o[k][0], y + o[k][1], v->clock, rgb(110, 30, 150), 2);
        }
        text(fb, x, y, v->clock, rgb(150, 255, 255), 2);
        if (v->ampm[0] != '\0') {
            text(fb, x + w + 2, y + 12, v->ampm, rgb(255, 120, 220), 1);
        }
    }
}

static const char *src_name(int s)
{
    return aq_tr(s == AQ_TIME_NET ? AQT_S_NET : (s == AQ_TIME_MANUAL ? AQT_S_MANUAL : AQT_S_NONE));
}

static const char *wifi_name(int w)
{
    static const uint8_t id[6] = {AQT_W_OFF, AQT_W_SYNCING, AQT_W_NOCRED, AQT_W_FAIL, AQT_W_OK, AQT_W_DISABLED};
    return aq_tr(id[w < 0 || w > 5 ? 0 : w]);
}

static const char *dn_name(int d)
{
    static const uint8_t id[4] = {AQT_D_AUTO, AQT_D_MANUAL, AQT_D_AUTO_NOTIME, AQT_D_AUTO_TEMP};
    return aq_tr(id[d < 0 || d > 3 ? 0 : d]);
}

#define PITCH 14

static void info_page(uint16_t *fb, const aq_ui_view_t *v)
{
    const aq_info_t *i = v->info;
    char             b[96];
    int              y = 40, rows;
    uint16_t         head = v->night ? rgb(255, 120, 230) : rgb(255, 230, 120), body = rgb(255, 255, 255);

    rows = v->info_page == 1 ? 13 : 6;
    dim(fb, 6, y - 3, SW - 12, rows * PITCH + 6, 2, 0x0841);
    frame(fb, 6, y - 3, SW - 12, rows * PITCH + 6, v->night ? rgb(140, 60, 200) : rgb(120, 200, 220));
#define HEAD(id) do { text(fb, 12, y, aq_tr(id), head, 1); y += PITCH; } while (0)
#define LINE(...) do { snprintf(b, sizeof(b), __VA_ARGS__); text(fb, 24, y, b, body, 1); y += PITCH; } while (0)
    if (v->info_page == 1) {
        HEAD(AQT_I_G_SYS);
        LINE(aq_tr(AQT_I_VER), i->version);
        LINE(aq_tr(AQT_I_FPS), (i->fps10 + 5U) / 10U);
        LINE(aq_tr(AQT_I_MEM), i->heap_kb, i->psram_kb / 1024U, (i->psram_kb % 1024U) * 10U / 1024U);
        HEAD(AQT_I_G_SND);
        LINE(aq_tr(AQT_I_MIC), i->rms, i->nf);
        LINE(aq_tr(AQT_I_CNT), i->claps, i->blows, i->whistles);
        LINE(aq_tr(AQT_I_CODE), i->code_ok, i->code_try);
        HEAD(AQT_I_G_PHONE);
        if (!i->phone_on) {
            LINE("%s", aq_tr(AQT_I_PHONE_OFF));
        } else if (i->rssi > -127) {
            LINE(aq_tr(AQT_I_RSSI), i->rssi, i->rssi_thr);
        } else {
            LINE(aq_tr(AQT_I_RSSI_NONE), i->rssi_thr);
        }
        LINE(aq_tr(AQT_I_PFEEDS), i->phone_feeds);
        HEAD(AQT_I_G_FISH);
        LINE(aq_tr(AQT_I_FISH), i->nfish, i->hunger_pct);
    } else {
        HEAD(AQT_I_G_TIME);
        LINE(aq_tr(AQT_I_TIME), i->time);
        LINE(aq_tr(AQT_I_SRC), src_name(i->src));
        LINE(aq_tr(AQT_I_SYNC), i->sync[0] != '\0' ? i->sync : aq_tr(AQT_S_NEVER));
        LINE(aq_tr(AQT_I_WIFI), wifi_name(i->wifi));
        LINE(aq_tr(AQT_I_DN), dn_name(i->dn));
    }
#undef HEAD
#undef LINE
}

/* level bar of the menu footer: x 8..8+BAR_W, log scale 10..~20000 */
#define BAR_W 56

static int bar_x(float rms)
{
    float p = (log10f(rms < 10.0F ? 10.0F : rms) - 1.0F) / 3.3F;

    p = p < 0.0F ? 0.0F : (p > 1.0F ? 1.0F : p);
    return 8 + (int)(p * (float)BAR_W);
}

/* small state lamp: a 15 x 13 block with a one-character label; returns the width */
static int lamp(uint16_t *fb, int x, int y, const char *t, int lit, uint16_t col)
{
    rect(fb, x, y, 15, 13, lit ? col : rgb(40, 44, 60));
    frame(fb, x, y, 15, 13, rgb(120, 130, 160));
    text(fb, x + (15 - text_w(t, 1)) / 2, y + 1, t, lit ? rgb(0, 0, 0) : rgb(170, 175, 190), 1);
    return 15;
}

/* Settings > Saved Wi-Fi: SSIDs only, never a password */
static void wifi_page(uint16_t *fb, const aq_ui_view_t *v)
{
    const aq_menu_t *m  = v->menu;
    char             b[96];
    uint16_t         hi = v->night ? rgb(255, 120, 230) : rgb(255, 230, 120);

    dim(fb, 0, 0, SW, SH, 2, 0x0841);
    snprintf(b, sizeof(b), "%s  %d/%d", aq_tr(AQT_M_WIFI), m->wifi_n, (int)AQ_WIFI_MAX);
    text(fb, 8, 3, b, hi, 1);
    rect(fb, 6, 17, SW - 12, 1, rgb(90, 110, 150));
    for (int i = 0; i < m->wifi_n; i++) {
        int y = 22 + i * 18, sel = i == m->wifi_sel;
        if (sel) {
            rect(fb, 4, y - 2, SW - 8, 17, m->wifi_arm ? rgb(110, 30, 30) : rgb(30, 60, 100));
        }
        snprintf(b, sizeof(b), "%d", i + 1);
        text(fb, 10, y, b, rgb(150, 190, 210), 1);
        text(fb, 30, y, m->wifi_ssid[i], sel ? rgb(255, 255, 255) : rgb(190, 200, 215), 1);
    }
    if (m->wifi_n == 0U) {
        text(fb, 10, 24, aq_tr(AQT_H_WIFI_NONE), rgb(190, 200, 215), 1);
    }
    aq_menu_hint(m, b, sizeof(b));
    text(fb, 8, 221, b, m->wifi_arm ? rgb(255, 160, 160) : rgb(150, 160, 175), 1);
    if (v->toast >= 0) {
        text(fb, 8, 204, aq_tr(v->toast), rgb(160, 235, 255), 1);
    }
}

/* Settings > Crew link: the six Kiro Crew sessions, one row each (colour block, fish name, state, session name cut with ...) */
static void crew_page(uint16_t *fb, const aq_ui_view_t *v)
{
    static const uint8_t k_stcol[AQ_CST_COUNT][3] = {{110, 120, 135}, {190, 200, 215}, {255, 220, 90}, {110, 240, 150},
                                                     {120, 220, 255}, {255, 190, 60},  {255, 110, 110}};
    uint16_t             hi = v->night ? rgb(255, 120, 230) : rgb(255, 230, 120);
    char                 b[AQ_CREW_TITLE_MAX * 4 + 8];

    dim(fb, 0, 0, SW, SH, 2, 0x0841);
    text(fb, 8, 3, aq_tr(AQT_M_CREW_PAGE), hi, 1);
    rect(fb, 6, 17, SW - 12, 1, rgb(90, 110, 150));
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        int y = 21 + i * 32, st = v->live != NULL ? v->live->crew_st[i] : AQ_CST_OFF; /* one 30 px row per slot */
        const uint8_t *sc = aq_crew_fx_slot_rgb(i);

        st = st < 0 || st >= AQ_CST_COUNT ? AQ_CST_OFF : st;
        rect(fb, 4, y, SW - 8, 30, rgb(24, 38, 66));
        if (st == AQ_CST_OFF) {
            frame(fb, 10, y + 10, 10, 10, rgb(sc[0], sc[1], sc[2]));
        } else {
            rect(fb, 10, y + 10, 10, 10, rgb(sc[0], sc[1], sc[2]));
        }
        text(fb, 26, y + 9, aq_tr(AQT_FISH_0 + i), st == AQ_CST_OFF ? rgb(150, 160, 175) : rgb(255, 255, 255), 1);
        const char *sn = aq_tr(AQT_CRS_OFF + st);
        text(fb, 128, y + 9, sn, rgb(k_stcol[st][0], k_stcol[st][1], k_stcol[st][2]), 1);
        if (st != AQ_CST_OFF && v->live != NULL) {
            aq_ui_fit(v->live->crew_title[i], b, sizeof(b), SW - 6 - 204);
            text(fb, 204, y + 9, b, rgb(190, 215, 235), 1);
        }
    }
    aq_menu_hint(v->menu, b, sizeof(b));
    text(fb, 8, 221, b, rgb(150, 160, 175), 1);
}

static void menu_page(uint16_t *fb, const aq_ui_view_t *v)
{
    if (v->menu->page == 1U) {
        wifi_page(fb, v);
        return;
    }
    if (v->menu->page == 2U) {
        crew_page(fb, v);
        return;
    }
    const aq_menu_t *m = v->menu;
    const aq_live_t *l = v->live;
    char             val[64], b[96];
    uint16_t         hi = v->night ? rgb(255, 120, 230) : rgb(255, 230, 120);

    dim(fb, 0, 0, SW, SH, 2, 0x0841);
    snprintf(b, sizeof(b), "%s  %d/%d", aq_menu_title(m), m->sel + 1, aq_menu_count(m));
    text(fb, 8, 3, b, hi, 1);
    aq_menu_hint(m, b, sizeof(b)); /* key help in the title bar, right-aligned (the clock sits below this row) */
    text(fb, 312 - text_w(b, 1), 3, b, rgb(150, 160, 175), 1);
    rect(fb, 6, 17, SW - 12, 1, rgb(90, 110, 150));
    for (int k = 0; k < AQM_VISIBLE && m->top + k < aq_menu_count(m); k++) {
        int         row = m->top + k, y = 20 + k * 15;
        const char *label;
        int         sel = row == m->sel;
        aq_menu_row(m, aq_menu_item(m, row), l, &label, val, sizeof(val));
        if (sel) {
            rect(fb, 4, y - 1, SW - 8, 15, m->editing ? rgb(70, 60, 10) : rgb(30, 60, 100));
        }
        text(fb, 8, y, label, sel ? rgb(255, 255, 255) : rgb(190, 200, 215), 1);
        if (sel && m->editing) {
            snprintf(b, sizeof(b), "< %s >", val);
            text(fb, 132, y, b, rgb(255, 235, 90), 1);
        } else {
            text(fb, 132, y, val, sel ? rgb(160, 235, 255) : rgb(150, 190, 210), 1);
        }
    }

    /* footer line 1 (y 204): thin level bar (log scale, noise floor tick, threshold line), numbers, three lamps,
     * then one slot that shows the whistle pitch / purity while a whistle is heard, else the phone RSSI (phone feeding on) */
    rect(fb, 6, 202, SW - 12, 1, rgb(90, 110, 150));
    rect(fb, 8, 205, BAR_W, 9, rgb(20, 24, 36));
    int xl = bar_x(l->rms), xf = bar_x(l->nf);
    rect(fb, 8, 206, xl - 8 > 0 ? xl - 8 : 0, 7, l->clap_lit || l->blow_lit || l->whis_lit ? rgb(255, 200, 60) : rgb(70, 200, 120));
    rect(fb, xf, 204, 1, 11, rgb(120, 160, 255));
    float thr = aq_menu_threshold(m, l);
    if (thr > 0.0F) {
        rect(fb, bar_x(thr), 203, 2, 13, m->editing ? rgb(255, 60, 60) : rgb(255, 150, 150));
    }
    frame(fb, 7, 204, BAR_W + 2, 11, rgb(110, 120, 150));
    /* fixed width fields (%4d %4d %3d, clamped; ASCII digits are all 6 px), so the lamps and the Hz slot never move */
    snprintf(b, sizeof(b), aq_tr(AQT_L_METER), l->rms > 9999.0F ? 9999 : (int)l->rms, l->nf > 9999.0F ? 9999 : (int)l->nf,
             l->hf > 1.0F ? 100 : (int)(l->hf * 100.0F));
    int x = 70;
    text(fb, x, 204, b, rgb(220, 225, 235), 1);
    x += text_w(b, 1) + 4;
    x += lamp(fb, x, 204, aq_tr(AQT_L_CLAP), l->clap_lit, rgb(255, 210, 80)) + 1;
    x += lamp(fb, x, 204, aq_tr(AQT_L_BLOW), l->blow_lit, rgb(110, 220, 255)) + 1;
    x += lamp(fb, x, 204, aq_tr(AQT_L_WHIS), l->whis_lit, rgb(255, 130, 230)) + 4;
    b[0] = '\0';
    if (l->whis_conf > 0.0F) {
        snprintf(val, sizeof(val), aq_tr(AQT_L_HZ), (int)l->whis_hz);
        snprintf(b, sizeof(b), "%s %d%%", val, (int)(l->whis_conf * 100.0F));
        if (x + text_w(b, 1) > SW - 4) {
            snprintf(b, sizeof(b), "%s", val); /* no room for the purity */
        }
        text(fb, x, 204, b, rgb(255, 170, 240), 1);
    } else if (m->s->phone_on && l->rssi > -127) {
        snprintf(b, sizeof(b), "%ddBm", l->rssi);
        text(fb, x, 204, b, rgb(150, 255, 170), 1);
    }
    /* footer line 2 (y 221): whistle code status (same numbers as the #KIROCODE line) */
    static const uint16_t k_code_col[5][3] = {{150, 160, 175}, {255, 235, 90}, {110, 240, 150}, {255, 150, 150}, {255, 190, 100}};
    int                   cs               = aq_menu_code_line(l, b, sizeof(b));
    text(fb, 8, 221, b, rgb((uint8_t)k_code_col[cs][0], (uint8_t)k_code_col[cs][1], (uint8_t)k_code_col[cs][2]), 1);
}

/* ---------------------------------------------------------------- Kiro Crew session labels (0.3.1) */

#define LABEL_TEXT_W 96 /* 0.3.3: a title wraps at this width (8 CJK or 16 ASCII characters per line), at most 2 lines */
#define LABEL_H1     14 /* one line */
#define LABEL_H2     28 /* two lines */

/* a small right-facing fish in the colour of the slot, 9 x 5 px */
static void mini_fish(uint16_t *fb, int x, int y, const uint8_t col[3], int a)
{
    for (int j = -2; j <= 2; j++) {
        for (int i = -4; i <= 4; i++) {
            float bx   = ((float)i - 1.0F) / 3.4F, by = (float)j / 2.4F;
            int   body = bx * bx + by * by <= 1.0F;
            int   tail = i <= -3 && (j < 0 ? -j : j) <= (i == -4 ? 2 : 1);
            if (body || tail) {
                mix(fb, x + 4 + i, y + 2 + j, col[0], col[1], col[2], a);
            }
        }
    }
    mix(fb, x + 7, y + 1, 255, 255, 255, a); /* eye */
}

void aq_ui_wrap(const char *s, char *l1, char *l2, size_t n, int maxw)
{
    l1[0] = '\0';
    l2[0] = '\0';
    if (n == 0U) {
        return;
    }
    if (text_w(s, 1) <= maxw && strlen(s) < n) {
        memcpy(l1, s, strlen(s) + 1U);
        return;
    }
    int         w = 0;
    const char *p = s, *sp = NULL; /* p = end of the longest prefix that fits, sp = its last space */
    while (*p != '\0') {
        const char *q  = p;
        uint32_t    cp = next_cp(&q);
        int         cw = cp < 0x80U ? 6 : 12;
        if (w + cw > maxw || (size_t)(q - s) + 1U > n) {
            break;
        }
        if (cp == ' ') {
            sp = p;
        }
        w += cw;
        p = q;
    }
    const char *rest = p;
    if (*p != ' ' && sp != NULL && sp > s) { /* English: break at the last space instead of inside a word */
        p    = sp;
        rest = sp;
    }
    memcpy(l1, s, (size_t)(p - s));
    l1[p - s] = '\0';
    while (*rest == ' ') {
        rest++;
    }
    aq_ui_fit(rest, l2, n, maxw); /* the second line is cut with "..." when the rest is still too long */
}

/* label geometry: the pill is centred on cx, its top is y (moved up so that it stays on the screen, but not above ymin) */
static void label_box(const char *l1, const char *l2, int ex, int cx, int y, int ymin, int box[4])
{
    int tw = text_w(l1, 1), tw2 = text_w(l2, 1), h = l2[0] != '\0' ? LABEL_H2 : LABEL_H1;

    tw    = tw2 > tw ? tw2 : tw;
    int w = 4 + 9 + 3 + tw + ex + 4, x = cx - w / 2;
    x     = x < 2 ? 2 : (x + w > SW - 2 ? SW - 2 - w : x);
    y     = y > SH - h - 2 ? SH - h - 2 : y;
    y     = y < ymin ? ymin : y;
    box[0] = x;
    box[1] = y;
    box[2] = w;
    box[3] = h;
}

int aq_ui_label_box(const char *title, int cx, int y, int ymin, int box[4])
{
    char l1[AQ_CREW_TITLE_MAX * 4 + 8], l2[AQ_CREW_TITLE_MAX * 4 + 8];

    if (title[0] == '\0') {
        return 0;
    }
    aq_ui_wrap(title, l1, l2, sizeof(l1), LABEL_TEXT_W);
    label_box(l1, l2, 0, cx, y, ymin, box);
    return 1;
}

/* a see-through dark pill centred on cx whose top is y; returns 0 when it would sit on one that is already there.
 * lines = 2 lets a long title use two lines (the ghost's label); the labels under the other fish stay one line. */
static int label(uint16_t *fb, int cx, int y, int ymin, int lines, int slot, const char *title, const char *tag, int alpha, int rects[][4],
                 int *nr)
{
    char l1[AQ_CREW_TITLE_MAX * 4 + 8], l2[AQ_CREW_TITLE_MAX * 4 + 8];
    int  box[4];

    if (title[0] == '\0') {
        return 0;
    }
    if (lines >= 2) {
        aq_ui_wrap(title, l1, l2, sizeof(l1), LABEL_TEXT_W);
    } else {
        aq_ui_fit(title, l1, sizeof(l1), LABEL_TEXT_W);
        l2[0] = '\0';
    }
    int tagw = tag[0] != '\0' ? text_w(tag, 1) + 4 : 0;
    label_box(l1, l2, tagw, cx, y, ymin, box);
    int x = box[0], w = box[2], h = box[3];
    y     = box[1];
    for (int i = 0; i < *nr; i++) {
        if (x < rects[i][0] + rects[i][2] && rects[i][0] < x + w && y < rects[i][1] + rects[i][3] && rects[i][1] < y + h) {
            return 0;
        }
    }
    memcpy(rects[*nr], box, sizeof(box));
    (*nr)++;
    dim(fb, x, y, w, h, 1, 0);
    int v = 255 * alpha / 255;
    mini_fish(fb, x + 4, y + 4, aq_crew_fx_slot_rgb(slot), alpha);
    text_shadow(fb, x + 4 + 9 + 3, y + 1, l1, rgb(v, v, v), 1);
    if (l2[0] != '\0') {
        text_shadow(fb, x + 4 + 9 + 3, y + 14, l2, rgb(v, v, v), 1);
    }
    if (tagw > 0) { /* "1/3": which of the sessions in the same group this is, top right of the label */
        text_shadow(fb, x + w - 4 - (tagw - 4), y + 1, tag, rgb(v, v * 220 / 255, v * 90 / 255), 1);
    }
    return 1;
}

void aq_ui_crew_labels(uint16_t *fb, int swap, const aq_crew_fx_t *fx, const aq_crew_t *c, const aq_world_t *w, uint32_t now_ms)
{
    int      rects[AQ_CREW_SLOTS][4], nr = 0, idx = 0, cnt = 0;
    uint32_t age = 0;

    if (!fx->active) {
        return;
    }
    s_swap = swap;
    /* the session the ghost is acting out: the one the crew module put on the label. All idle = no label at all. */
    int tslot = aq_crew_focus(c, now_ms, &idx, &cnt, &age);
    if (tslot >= 0) {
        char tag[24] = "";
        if (cnt > 1) {
            snprintf(tag, sizeof(tag), "%d/%d", idx, cnt);
        }
        int alpha = age >= 300U ? 255 : 80 + (int)(age * 175U / 300U); /* short fade-in when the label changes */
        (void)label(fb, (int)fx->gx, (int)fx->gy + AQ_KIRO_H / 2 + 1, (int)fx->gy - AQ_KIRO_H / 2, 2, tslot, c->s[tslot].title, tag, alpha, rects, &nr);
    }
    for (int i = 0; i < AQ_CREW_SLOTS; i++) { /* the others only while they want you: waiting or error, under their own fish */
        int st = aq_crew_slot_state(c, i, now_ms);
        if (i != tslot && (st == AQ_CST_WAITING || st == AQ_CST_ERROR)) {
            int x, y, ry;
            aq_crew_fx_fish_pos(w, i, &x, &y, &ry);
            (void)label(fb, x, y + ry + 4, 0, 1, i, c->s[i].title, "", 255, rects, &nr);
        }
    }
}

void aq_ui_draw(uint16_t *fb, const aq_ui_view_t *v)
{
    s_swap = v->swap;
    int menu_open = v->menu != NULL && v->menu->open;
    if (v->clock_show && !menu_open) { /* 0.2.5: the settings list uses the whole width, so no clock behind it */
        draw_clock(fb, v);
    }
    if (v->menu != NULL && v->menu->open) {
        menu_page(fb, v);
        return;
    }
    if (v->info_page != 0 && v->info != NULL) {
        info_page(fb, v);
    }
    if (v->toast >= 0) {
        const char *t = aq_tr(v->toast);
        text(fb, 5, SH - 17, t, rgb(0, 0, 0), 1);
        text(fb, 4, SH - 18, t, rgb(255, 255, 255), 1);
    }
}
