/**
 * @file aq_render.c
 * @brief Draws the tank, see aq_render.h. Backgrounds and sprites come from the theme pack in PSRAM (aq_theme.c); each
 *        frame copies the background and blends the moving things on top.
 */

#include "aq_render.h"

#include <math.h>
#include <string.h>

#include "aq_theme.h"

#define SW AQ_W
#define SH AQ_H
#define NPIX (SW * SH)

static float     s_sin[256];
static int       s_sw; /* byte swap of the frame being drawn */

static float isin(float rad)
{
    return s_sin[(int)(rad * 40.7437F + 8192.0F) & 255];
}

static float icos(float rad)
{
    return isin(rad + 1.5707963F);
}

static inline uint16_t pack(int r, int g, int b)
{
    r = r < 0 ? 0 : (r > 255 ? 255 : r);
    g = g < 0 ? 0 : (g > 255 ? 255 : g);
    b = b < 0 ? 0 : (b > 255 ? 255 : b);
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint16_t cv(uint16_t c)
{
    return s_sw ? (uint16_t)((uint16_t)(c << 8) | (uint16_t)(c >> 8)) : c;
}

static inline int in_screen(int x, int y)
{
    return (unsigned)x < (unsigned)SW && (unsigned)y < (unsigned)SH;
}

/* replace-blend: a5 = 0..32 weight of the new colour (r, g, b in 0..255) */
static void mixpx(uint16_t *fb, int x, int y, int r, int g, int b, int a5)
{
    if (!in_screen(x, y) || a5 <= 0) {
        return;
    }
    uint16_t *p = &fb[y * SW + x];
    uint16_t  o = cv(*p);
    int       or_ = (o >> 11) & 31, og = (o >> 5) & 63, ob = o & 31;
    int       nr = (or_ * (32 - a5) + (r >> 3) * a5) >> 5, ng = (og * (32 - a5) + (g >> 2) * a5) >> 5,
        nb = (ob * (32 - a5) + (b >> 3) * a5) >> 5;
    *p = cv((uint16_t)((nr << 11) | (ng << 5) | nb));
}

/* additive blend: r, g, b in 0..255 already scaled by the intensity */
static void addpx(uint16_t *fb, int x, int y, int r, int g, int b)
{
    if (!in_screen(x, y)) {
        return;
    }
    uint16_t *p = &fb[y * SW + x];
    uint16_t  o = cv(*p);
    int       nr = ((o >> 11) & 31) + (r >> 3), ng = ((o >> 5) & 63) + (g >> 2), nb = (o & 31) + (b >> 3);
    nr = nr > 31 ? 31 : nr;
    ng = ng > 63 ? 63 : ng;
    nb = nb > 31 ? 31 : nb;
    *p = cv((uint16_t)((nr << 11) | (ng << 5) | nb));
}

/* ------------------------------------------------------------------ assets */

static void copy_bg(uint16_t *dst, const uint16_t *src)
{
    if (!s_sw) {
        memcpy(dst, src, (size_t)NPIX * 2U);
        return;
    }
    const uint32_t *s = (const uint32_t *)(const void *)src;
    uint32_t       *d = (uint32_t *)(void *)dst;
    for (int i = 0; i < NPIX / 2; i++) {
        uint32_t w = s[i];
        d[i]       = ((w & 0x00FF00FFU) << 8) | ((w >> 8) & 0x00FF00FFU);
    }
}

/* background = day * (32 - k) / 32 + night * k / 32, two pixels per 32-bit word */
static void mix_bg(uint16_t *dst, const uint16_t *a, const uint16_t *b, int k)
{
    const uint32_t M = 0x07E0F81FU;
    for (int i = 0; i < NPIX; i++) {
        uint32_t x = (uint32_t)a[i], y = (uint32_t)b[i];
        x = (x | (x << 16)) & M;
        y = (y | (y << 16)) & M;
        uint32_t r = ((x * (uint32_t)(32 - k) + y * (uint32_t)k) >> 5) & M;
        dst[i]     = cv((uint16_t)(r | (r >> 16)));
    }
}

int aq_render_init(void *(*alloc)(size_t))
{
    for (int i = 0; i < 256; i++) {
        s_sin[i] = sinf((float)i * 6.2831853F / 256.0F);
    }
    return aq_theme_init(alloc);
}

/* ------------------------------------------------------------------ sprites */

/* gain 256 = as drawn; smaller fades the sprite out, larger brightens it */
static void blit(uint16_t *fb, const uint16_t *colbase, const uint8_t *albase, const aq_sprite_t *sp, int cx, int cy, int flip, int gain)
{
    const uint16_t *col = colbase + sp->off;
    const uint8_t  *al  = albase + sp->off;
    int             w = sp->w, h = sp->h;
    int             x0 = cx + (flip ? -(sp->ox + w) : sp->ox), y0 = cy + sp->oy;

    if (gain <= 0) {
        return;
    }
    for (int j = 0; j < h; j++) {
        int y = y0 + j;
        if ((unsigned)y >= (unsigned)SH) {
            continue;
        }
        for (int i = 0; i < w; i++) {
            int x = x0 + i;
            if ((unsigned)x >= (unsigned)SW) {
                continue;
            }
            int      sx = flip ? w - 1 - i : i;
            uint16_t c  = col[j * w + sx];
            int      a  = al[j * w + sx];
            if ((c | (uint16_t)a) == 0U) {
                continue;
            }
            int a5 = (a * gain + 1023) >> 11;
            a5     = a5 > 32 ? 32 : a5;
            int cr = (c >> 11) & 31, cg = (c >> 5) & 63, cb = c & 31;
            if (gain != 256) {
                cr = cr * gain >> 8;
                cg = cg * gain >> 8;
                cb = cb * gain >> 8;
            }
            uint16_t *p = &fb[y * SW + x];
            if (a5 >= 32) {
                *p = cv((uint16_t)(((cr > 31 ? 31 : cr) << 11) | ((cg > 63 ? 63 : cg) << 5) | (cb > 31 ? 31 : cb)));
                continue;
            }
            uint16_t o  = cv(*p);
            int      nr = (((o >> 11) & 31) * (32 - a5) >> 5) + cr, ng = (((o >> 5) & 63) * (32 - a5) >> 5) + cg,
                nb = ((o & 31) * (32 - a5) >> 5) + cb;
            nr = nr > 31 ? 31 : nr;
            ng = ng > 63 ? 63 : ng;
            nb = nb > 31 ? 31 : nb;
            *p = cv((uint16_t)((nr << 11) | (ng << 5) | nb));
        }
    }
}

/* ------------------------------------------------------------------ fish and decor (0.4.4) */

/* the seven fish: 0..5 are the Crew session fish (the same sprite by day and by night, then it is drawn once), 6 is the free fish.
 * front_pass 0: the fish swimming normally, 1: the ones called to the glass (K1), drawn in front of the front decor. */
static void draw_fish(uint16_t *fb, const aq_world_t *w, int front_pass, float nf)
{
    const aq_theme_t *th  = aq_theme();
    int               nfi = (int)(nf * 256.0F);

    for (int i = 0; i < w->nfish && i < AQ_THEME_FISH; i++) {
        const aq_fish_t *f = &w->fish[i];
        if ((f->front != 0U) != (front_pass != 0)) {
            continue;
        }
        int   frame = isin(f->phase * 2.0F) > 0.0F ? 1 : 0;
        float t     = f->vy / (fabsf(f->vx) + 12.0F);
        int   tilt  = t < -0.25F ? 0 : (t > 0.25F ? 2 : 1);
        int   gain  = 256;
        if (f->eat_flash > 0.0F) {
            gain = 330;
        }
        float hung = f->hunger > 0.7F ? (f->hunger - 0.7F) / 0.3F : 0.0F; /* hungry fish look paler */
        gain -= (int)(hung * 50.0F);
        int                cx = (int)f->x, cy = (int)f->y, flip = f->dir < 0;
        const aq_sprite_t *sd = AQ_SP(th, i, 0, frame, tilt), *sn = AQ_SP(th, i, 1, frame, tilt);
        if (sd->off == sn->off) {
            blit(fb, th->col, th->al, sd, cx, cy, flip, gain);
            continue;
        }
        if (nfi < 255) {
            blit(fb, th->col, th->al, sd, cx, cy, flip, gain * (256 - nfi) >> 8);
        }
        if (nfi > 0) {
            blit(fb, th->col, th->al, sn, cx, cy, flip, gain * nfi >> 8);
        }
    }
}

/* decor animation clock: the position in the 8 frames of every decor, advanced by the world's time (faster after a blow or scare) */
static float s_dpos[AQ_DECOR_MAX];
static float s_dtime = -1.0F;

static void step_decor(const aq_world_t *w, const aq_view_t *v)
{
    const aq_theme_t *th = aq_theme();
    float             dt = w->time - s_dtime;

    if (s_dtime < 0.0F || dt < 0.0F || dt > 1.0F) {
        dt = 0.0F;
    }
    s_dtime = w->time;
    for (int i = 0; i < th->ndecor; i++) {
        float per = (float)th->decor[i].period_ms / 1000.0F;
        if (!v->decor_still) {
            s_dpos[i] += dt * w->decor_boost * (float)AQ_DECOR_FRAMES / per;
            s_dpos[i] = fmodf(s_dpos[i], (float)AQ_DECOR_FRAMES);
        }
    }
}

static void draw_decor(uint16_t *fb, const aq_view_t *v, int layer, float nf)
{
    const aq_theme_t *th   = aq_theme();
    int               gain = 256 - (int)(nf * 100.0F); /* the same picture by night, a little dimmer */

    for (int i = 0; i < th->ndecor; i++) {
        const aq_decor_t *d = &th->decor[i];
        if (d->layer != layer) {
            continue;
        }
        int fr = v->decor_still ? 0 : ((int)(s_dpos[i] + (float)d->phase1000 * 0.001F * (float)AQ_DECOR_FRAMES)) & (AQ_DECOR_FRAMES - 1);
        blit(fb, th->col, th->al, AQ_DSP(th, i, fr), d->ax, d->ay, 0, gain);
    }
}

/** The theme's decor frame shown for decor i (tests, screenshots). */
int aq_render_decor_frame(int i)
{
    const aq_theme_t *th = aq_theme();
    return i < 0 || i >= th->ndecor ? -1 : ((int)(s_dpos[i] + (float)th->decor[i].phase1000 * 0.001F * (float)AQ_DECOR_FRAMES)) & (AQ_DECOR_FRAMES - 1);
}

/* ------------------------------------------------------------------ small things */

static void draw_bubbles(uint16_t *fb, const aq_world_t *w, int night)
{
    for (int i = 0; i < AQ_MAX_BUB; i++) {
        const aq_bubble_t *b = &w->bub[i];
        if (!b->used) {
            continue;
        }
        int r = b->r, x = (int)b->x, y = (int)b->y;
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                float d2 = (float)(dx * dx + dy * dy);
                float lo = ((float)r - 0.8F) * ((float)r - 0.8F), hi = ((float)r + 0.4F) * ((float)r + 0.4F);
                if (r == 1) {
                    lo = 0.0F;
                    hi = 2.0F;
                }
                if (d2 >= lo && d2 <= hi) {
                    if (night) {
                        addpx(fb, x + dx, y + dy, 90, 150, 200);
                    } else {
                        mixpx(fb, x + dx, y + dy, 255, 255, 255, 24);
                    }
                }
            }
        }
        if (!night && r >= 2) {
            mixpx(fb, x - r / 2, y - r / 2, 255, 255, 255, 32);
        }
    }
}

static void draw_food(uint16_t *fb, const aq_world_t *w, int night)
{
    for (int i = 0; i < AQ_MAX_FOOD; i++) {
        const aq_food_t *f = &w->food[i];
        if (!f->used) {
            continue;
        }
        int x = (int)f->x, y = (int)f->y;
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (night) {
                    mixpx(fb, x + dx, y + dy, 255, 226, 70, 32);
                } else if (dx * dx + dy * dy <= 2) {
                    mixpx(fb, x + dx, y + dy, 196, 128, 70, 32);
                }
            }
        }
        if (night) {
            addpx(fb, x - 2, y, 40, 34, 8);
            addpx(fb, x + 2, y, 40, 34, 8);
            addpx(fb, x, y - 2, 40, 34, 8);
            addpx(fb, x, y + 2, 40, 34, 8);
        }
    }
}

/* ellipse outline, points about 1 px apart, 2 px thick; mode 0 mix (a = 0..32), mode 1 additive (a = 0..256) */
static void ring(uint16_t *fb, int cx, int cy, float rx, float ry, int mode, int r, int g, int b, int a)
{
    float m = rx > ry ? rx : ry;
    int   n = (int)(6.2832F * m * 0.8F) + 8;

    for (int i = 0; i < n; i++) {
        float ang = (float)i * 6.2831853F / (float)n;
        int   x = cx + (int)(rx * icos(ang) + 0.5F), y = cy + (int)(ry * isin(ang) + 0.5F);
        if (mode == 0) {
            mixpx(fb, x, y, r, g, b, a);
            mixpx(fb, x + 1, y, r, g, b, a);
        } else {
            addpx(fb, x, y, r * a >> 8, g * a >> 8, b * a >> 8);
            addpx(fb, x + 1, y, r * a >> 8, g * a >> 8, b * a >> 8);
        }
    }
}

static void draw_feed_mark(uint16_t *fb, float fx, float time, int night)
{
    int x = (int)fx;

    if (!night) { /* soft light cone from the surface and ripples on the water */
        for (int y = AQ_SURFACE_Y; y < 150; y++) {
            int half = 5 + (y - AQ_SURFACE_Y) * 23 / (150 - AQ_SURFACE_Y);
            for (int xx = x - half; xx <= x + half; xx++) {
                mixpx(fb, xx, y, 255, 250, 220, 3);
            }
        }
        for (int k = 0; k < 3; k++) {
            float ph = time * 0.9F + (float)k / 3.0F;
            ph -= floorf(ph);
            ring(fb, x, AQ_SURFACE_Y, 4.0F + 16.0F * ph, (4.0F + 16.0F * ph) * 0.22F, 0, 255, 255, 255,
                 (int)(26.0F * (1.0F - ph)));
        }
    } else { /* dashed beam, ripples and two target brackets */
        int off = (int)(time * 14.0F) & 7;
        for (int y = AQ_SURFACE_Y + 2; y < 150; y++) {
            if (((y + off) & 7) < 4) {
                int fade = 200 - (y - AQ_SURFACE_Y) * 150 / 136;
                addpx(fb, x, y, 20 * fade >> 8, 130 * fade >> 8, 160 * fade >> 8);
            }
        }
        for (int k = 0; k < 3; k++) {
            float ph = time * 0.9F + (float)k / 3.0F;
            ph -= floorf(ph);
            ring(fb, x, AQ_SURFACE_Y, 4.0F + 16.0F * ph, (4.0F + 16.0F * ph) * 0.25F, 1, 0, 200, 255,
                 (int)(200.0F * (1.0F - ph)));
        }
        for (int s = -1; s <= 1; s += 2) {
            for (int y = 2; y <= 8; y++) {
                addpx(fb, x + 8 * s, y, 170, 150, 40);
            }
            for (int k = 1; k <= 3; k++) {
                addpx(fb, x + 8 * s - k * s, 2, 170, 150, 40);
                addpx(fb, x + 8 * s - k * s, 8, 170, 150, 40);
            }
        }
    }
}

/* clap: three rings spread out from the noise and fade; the neon glow is kept low */
static void draw_scare_ring(uint16_t *fb, float x, float y, float age, int night)
{
    float amp = 1.0F - age / 1.2F;

    if (amp <= 0.0F) {
        return;
    }
    for (int k = 0; k < 3; k++) {
        float r = 6.0F + age * 70.0F + (float)k * 13.0F;
        if (night) {
            ring(fb, (int)x, (int)y, r, r, 1, 255, 46, 190, (int)((k == 0 ? 90.0F : 60.0F) * amp));
        } else {
            ring(fb, (int)x, (int)y, r, r, 0, 255, 255, 255, (int)((k == 0 ? 28.0F : 18.0F) * amp));
        }
    }
}

void aq_render_frame(uint16_t *fb, const aq_world_t *w, const aq_view_t *v)
{
    const aq_theme_t *th = aq_theme();
    float nf    = w->nightf;
    int   night = nf >= 0.5F;

    s_sw = v->swap;
    if (nf <= 0.01F) {
        copy_bg(fb, th->bg[0]);
    } else if (nf >= 0.99F) {
        copy_bg(fb, th->bg[1]);
    } else {
        mix_bg(fb, th->bg[0], th->bg[1], (int)(nf * 32.0F + 0.5F));
    }
    step_decor(w, v);
    draw_decor(fb, v, AQ_DECOR_BACK, nf);
    draw_bubbles(fb, w, night);
    draw_fish(fb, w, 0, nf);
    draw_food(fb, w, night);
    draw_decor(fb, v, AQ_DECOR_FRONT, nf);
    draw_fish(fb, w, 1, nf);
    if (v->feed_mark >= 0.0F) {
        draw_feed_mark(fb, v->feed_mark, v->time, night);
    }
    if (v->ring_age > 0.0F) {
        draw_scare_ring(fb, v->ring_x, v->ring_y, v->ring_age, night);
    }
    /* the four small icons at the top left (mic, phone, save, music): dim, bright for a moment when something happens */
    for (int i = 0; i < AQ_ASSET_ICONS; i++) {
        float lit = v->icon[i] < 0.0F ? 0.0F : (v->icon[i] > 1.0F ? 1.0F : v->icon[i]);
        int   g   = 70 + (int)(186.0F * lit);
        int   nfi = (int)(nf * 256.0F);
        if (nfi < 255) {
            blit(fb, th->col, th->al, &th->icon[i], 14 + i * 20, 24, 0, g * (256 - nfi) >> 8);
        }
        if (nfi > 0) {
            blit(fb, th->col, th->al, &th->icon[AQ_ASSET_ICONS + i], 14 + i * 20, 24, 0, g * nfi >> 8);
        }
    }
}
