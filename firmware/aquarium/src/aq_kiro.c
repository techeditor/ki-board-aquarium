/**
 * @file aq_kiro.c
 * @brief Kiro ghost easter egg, see aq_kiro.h.
 */

#include "aq_kiro.h"

#include <math.h>
#include <string.h>

#include "aq_kiro_assets.h"

#define FOLLOW_R   90.0F   /* fish within this distance feel the pull */
#define FOLLOW_ACC 55.0F   /* px/s^2 at the centre of the range: weak, a curious drift and no stampede */

static float rnd01(aq_kiro_t *k)
{
    k->rng = k->rng * 1664525U + 1013904223U;
    return (float)((k->rng >> 8) & 0xFFFFU) / 65536.0F;
}

void aq_kiro_init(aq_kiro_t *k, uint32_t seed)
{
    memset(k, 0, sizeof(*k));
    k->rng = seed | 1U;
}

int aq_kiro_start(aq_kiro_t *k, uint32_t now_ms)
{
    if (k->active) {
        return 0;
    }
    k->active        = 1;
    k->dir           = rnd01(k) < 0.5F ? 1 : -1;
    k->t             = 0.0F;
    k->dur           = 4.0F + 2.0F * rnd01(k);
    k->y0            = 50.0F + 120.0F * rnd01(k);
    k->amp           = 8.0F + 10.0F * rnd01(k);
    k->phase         = 6.2832F * rnd01(k);
    k->x             = k->dir > 0 ? -(float)AQ_KIRO_W : (float)AQ_W + (float)AQ_KIRO_W;
    k->y             = k->y0;
    k->last_start_ms = now_ms | 1U;
    return 1;
}

void aq_kiro_step(aq_kiro_t *k, aq_world_t *w, float dt)
{
    if (!k->active) {
        return;
    }
    k->t += dt;
    if (k->t >= k->dur) {
        k->active = 0;
        k->crossings++;
        return;
    }
    float p = k->t / k->dur, span = (float)AQ_W + 2.0F * (float)AQ_KIRO_W;
    k->x = k->dir > 0 ? -(float)AQ_KIRO_W + span * p : (float)AQ_W + (float)AQ_KIRO_W - span * p;
    k->y = k->y0 + k->amp * sinf(k->phase + 6.2832F * 0.55F * k->t);
    for (int i = 0; i < w->nfish; i++) {
        aq_fish_t *f = &w->fish[i];
        float      dx = k->x - f->x, dy = k->y - f->y, d2 = dx * dx + dy * dy;
        if (d2 < FOLLOW_R * FOLLOW_R && d2 > 64.0F) {
            float d = sqrtf(d2), g = FOLLOW_ACC * (1.0F - d / FOLLOW_R) * dt / d;
            f->vx += dx * g;
            f->vy += dy * g;
        }
    }
}

uint32_t aq_kiro_random_interval_ms(aq_kiro_t *k, int level)
{
    float lo = level <= 1 ? 120.0F : 60.0F;
    float hi = level <= 1 ? 240.0F : (level == 2 ? 120.0F : 90.0F);

    return (uint32_t)((lo + (hi - lo) * rnd01(k)) * 60000.0F);
}

int aq_kiro_hourly_ok(const aq_kiro_t *k, uint32_t now_ms)
{
    return k->last_limited_ms == 0U || now_ms - k->last_limited_ms >= AQ_KIRO_HOUR_MS;
}

void aq_kiro_mark_hourly(aq_kiro_t *k, uint32_t now_ms)
{
    k->last_limited_ms = now_ms | 1U;
}

static inline uint16_t sw(uint16_t c, int swap)
{
    return swap ? (uint16_t)((uint16_t)(c << 8) | (uint16_t)(c >> 8)) : c;
}

/* straight-alpha blend of one theme's frame; wgt = 0..256 overall weight */
static void blit(const aq_kiro_t *k, uint16_t *fb, int swap, int theme, int frame, int wgt)
{
    const uint16_t *col = aq_kiro_col[theme][frame];
    const uint8_t  *al  = aq_kiro_al[theme][frame];
    int             x0 = (int)k->x - AQ_KIRO_W / 2, y0 = (int)k->y - AQ_KIRO_H / 2;

    for (int j = 0; j < AQ_KIRO_H; j++) {
        int y = y0 + j;
        if ((unsigned)y >= (unsigned)AQ_H) {
            continue;
        }
        for (int i = 0; i < AQ_KIRO_W; i++) {
            int x = x0 + i;
            if ((unsigned)x >= (unsigned)AQ_W) {
                continue;
            }
            int sx = k->dir > 0 ? i : AQ_KIRO_W - 1 - i; /* the drawing faces right */
            int a  = (al[j * AQ_KIRO_W + sx] * wgt) >> 8; /* 0..255 */
            if (a <= 0) {
                continue;
            }
            uint16_t c = col[j * AQ_KIRO_W + sx], *p = &fb[y * AQ_W + x];
            uint16_t o = sw(*p, swap);
            int      or_ = (o >> 11) & 31, og = (o >> 5) & 63, ob = o & 31;
            int      nr = or_ + ((((c >> 11) & 31) - or_) * a >> 8), ng = og + ((((c >> 5) & 63) - og) * a >> 8),
                nb = ob + (((c & 31) - ob) * a >> 8);
            *p = sw((uint16_t)((nr << 11) | (ng << 5) | nb), swap);
        }
    }
}

void aq_kiro_draw(const aq_kiro_t *k, uint16_t *fb, int swap, float nightf, float time)
{
    if (!k->active) {
        return;
    }
    float fade = 1.0F, t = k->t, left = k->dur - k->t;
    if (t < 0.7F) {
        fade = t / 0.7F;
    }
    if (left < 0.7F) {
        fade = left / 0.7F < fade ? left / 0.7F : fade;
    }
    int w = (int)(fade * 235.0F); /* never fully opaque: it is a ghost */
    /* hem wave: AQ_KIRO_HEM phases over 0.9 s, a blink (same phase, so the hem does not jump) for 0.15 s every 2.4 s */
    int frame = (int)(time * ((float)AQ_KIRO_HEM / 0.9F)) % AQ_KIRO_HEM;
    if (fmodf(time, 2.4F) < 0.15F) {
        frame += AQ_KIRO_HEM;
    }
    int nfi = (int)(nightf * 256.0F);
    if (nfi < 255) {
        blit(k, fb, swap, 0, frame, w * (256 - nfi) >> 8);
    }
    if (nfi > 0) {
        blit(k, fb, swap, 1, frame, w * nfi >> 8);
    }
}
