/**
 * @file aq_crew_fx.c
 * @brief Kiro Crew interaction look, see aq_crew_fx.h.
 */

#include "aq_crew_fx.h"

#include <math.h>
#include <string.h>

#include "aq_kiro.h"
#include "aq_kiro_assets.h"
#include "aq_render.h"
#include "aq_theme.h"

#define PI2 6.2832F


/* 9 x 9 wrench icon, '#' = lit */
static const char *const k_wrench[9] = {"..####...", ".##..##..", ".##..#...", "..###....", "...##....", "....##...", ".....##..", "......##.", ".......#."};

void aq_crew_fx_init(aq_crew_fx_t *fx)
{
    memset(fx, 0, sizeof(*fx));
    fx->gx   = 160.0F;
    fx->gy   = 110.0F;
    fx->gdir = 1;
    fx->level = 1;
    fx->spd   = aq_crew_fx_speed_of(1);
}

float aq_crew_fx_speed_of(int level)
{
    static const float k[3] = {0.375F, 0.6F, 1.0F};
    return k[level < 0 ? 0 : (level > 2 ? 2 : level)];
}

void aq_crew_fx_set_speed(aq_crew_fx_t *fx, int level)
{
    fx->level = (uint8_t)(level < 0 ? 0 : (level > 2 ? 2 : level));
}

int aq_crew_fx_active(const aq_crew_fx_t *fx)
{
    return fx->active;
}

static float approach(float v, float to, float rate, float dt)
{
    float k = 1.0F - expf(-rate * dt);
    return v + (to - v) * k;
}

/* is the slot shown in the front (something is going on) */
static int busy(int st)
{
    return st == AQ_CST_RUNNING || st == AQ_CST_TOOL || st == AQ_CST_WAITING || st == AQ_CST_ERROR;
}

void aq_crew_fx_step(aq_crew_fx_t *fx, const aq_crew_t *c, uint32_t now_ms, aq_world_t *w, float dt)
{
    int top = c->enabled ? aq_crew_top(c, now_ms) : AQ_CST_OFF;

    if (top != AQ_CST_OFF && aq_crew_manual(c, now_ms)) { /* the knob picked a session: the ghost acts that one's state */
        top = aq_crew_slot_state(c, aq_crew_focus(c, now_ms, NULL, NULL, NULL), now_ms);
    }

    fx->active = (uint8_t)(top != AQ_CST_OFF);
    if (!fx->active) {
        fx->prev_top = AQ_CST_OFF;
        fx->top      = AQ_CST_OFF;
        for (int i = 0; i < w->nfish; i++) { /* not connected: all seven fish swim as plain fish */
            w->fish[i].spd_k = w->fish[i].tail_k = 1.0F;
            w->fish[i].ypull                     = 0.0F;
        }
        return;
    }
    /* 0.4.6: one step is at most 0.1 s (as aq_world_step), and the two clocks wrap every AQ_CREW_FX_WRAP_S. A float clock
     * that has grown large stops advancing (a 4.29e6 s step after a theme install, or about 12 days of uptime: the float
     * step there is bigger than a frame), and then the ghost stands still. */
    if (dt <= 0.0F) {
        dt = 0.0F;
    } else if (dt > 0.1F) {
        dt = 0.1F;
    }
    fx->t += dt;
    if (fx->t >= AQ_CREW_FX_WRAP_S) {
        fx->t = fmodf(fx->t, AQ_CREW_FX_WRAP_S);
    }
    {   /* a label under the ghost: slow down smoothly (about 0.3 s), then the label does not hop */
        int   fs  = aq_crew_focus(c, now_ms, NULL, NULL, NULL), lab = fs >= 0 && c->s[fs].title[0] != '\0';
        float to  = aq_crew_fx_speed_of(fx->level) * (lab ? AQ_CREW_FX_LABEL_SLOW : 1.0F);
        fx->spd   = approach(fx->spd, to, 3.0F, dt);
        fx->mt += dt * fx->spd;
        if (fx->mt >= AQ_CREW_FX_WRAP_S) {
            fx->mt = fmodf(fx->mt, AQ_CREW_FX_WRAP_S);
        }
    }
    if (top != fx->top) {
        fx->prev_top = fx->top;
        fx->top      = (uint8_t)top;
        fx->state_t  = 0.0F;
        fx->spin_t   = 0.0F;
        fx->fed_done = 0;
    }
    fx->state_t += dt;
    float tx = 160.0F + 60.0F * sinf(fx->mt * 0.3F), ty = 105.0F + 10.0F * sinf(fx->mt * 0.7F), rate = 1.2F;

    switch (top) {
    case AQ_CST_RUNNING:
        tx   = 160.0F + 110.0F * sinf(fx->mt * 0.8F);
        ty   = 110.0F + 20.0F * sinf(fx->mt * 2.1F);
        rate = 4.0F;
        break;
    case AQ_CST_TOOL:
        tx   = 160.0F;
        ty   = 112.0F + 5.0F * sinf(fx->t * 3.0F);
        rate = 3.0F;
        break;
    case AQ_CST_WAITING:
        tx   = 160.0F;
        ty   = 150.0F + 4.0F * sinf(fx->t * 6.0F);
        rate = 3.0F;
        break;
    case AQ_CST_ERROR:
        tx   = fx->gx + 2.0F * sinf(fx->t * 25.0F);
        ty   = fx->gy;
        rate = 8.0F;
        break;
    case AQ_CST_DONE:
        tx = 160.0F;
        ty = 100.0F - 14.0F * sinf(fminf(fx->state_t, 2.2F) / 2.2F * 3.1416F);
        fx->spin_t += dt;
        if (!fx->fed_done) { /* a handful of food from the top, once per celebration */
            fx->fed_done = 1;
            aq_world_feed_spread(w, 160.0F);
        }
        break;
    default: break;
    }
    float ox = fx->gx;
    fx->gx   = approach(fx->gx, tx, rate, dt);
    fx->gy   = approach(fx->gy, ty, rate, dt);
    if (top == AQ_CST_DONE) {
        fx->gdir = ((int)(fx->spin_t / 0.18F) & 1) ? -1 : 1; /* turning on the spot */
        if (fx->state_t > 2.2F) {
            fx->gdir = 1;
        }
    } else if (fx->gx - ox > 0.05F) {
        fx->gdir = 1;
    } else if (fx->gx - ox < -0.05F) {
        fx->gdir = -1;
    }

    /* the school: running = livelier, tool = they gather round the ghost */
    if (top == AQ_CST_RUNNING || top == AQ_CST_TOOL) {
        for (int i = 0; i < w->nfish; i++) {
            aq_fish_t *f = &w->fish[i];
            float      dx = fx->gx - f->x, dy = fx->gy - f->y, d2 = dx * dx + dy * dy;
            if (top == AQ_CST_TOOL && d2 > 400.0F) {
                float d = sqrtf(d2);
                f->vx += dx / d * 40.0F * dt;
                f->vy += dy / d * 40.0F * dt;
            } else if (top == AQ_CST_RUNNING) {
                f->vx += 30.0F * sinf(fx->t * 1.7F + (float)i * 2.3F) * dt;
                f->vy += 18.0F * sinf(fx->t * 2.3F + (float)i * 1.1F) * dt;
            }
        }
    }

    /* 0.4.4: the six session fish are the fish 0..5 of the tank (slot = index), they swim like the others and show the state of
     * their session by how they swim: a busy one swims faster, beats its tail twice as fast and keeps to the lower half, an idle one
     * is slower and keeps to the upper half; with several sessions in the top group the one on the label stays at the very bottom
     * and gets a halo. A slot that is not watched is a plain fish. The free fish (6) is never touched. */
    int fcnt = 0, fslot = aq_crew_focus(c, now_ms, NULL, &fcnt, NULL);
    for (int i = 0; i < AQ_CREW_SLOTS && i < w->nfish; i++) {
        aq_fish_t *f  = &w->fish[i];
        int        st = aq_crew_slot_state(c, i, now_ms);
        if (st == AQ_CST_OFF) {
            f->spd_k = f->tail_k = 1.0F;
            f->ypull             = 0.0F;
            continue;
        }
        int lead = fcnt > 1 && i == fslot;
        f->spd_k    = busy(st) ? 1.5F : 0.8F;
        f->tail_k   = busy(st) ? 2.0F : 1.0F;
        f->ypull    = lead ? 1.5F : 0.6F;
        f->ytarget  = lead ? 185.0F : (busy(st) ? 150.0F + 6.0F * (float)i : 70.0F + 6.0F * (float)i);
    }
}

/* ---------------------------------------------------------------- drawing */

static inline uint16_t sw16(uint16_t c, int swap)
{
    return swap ? (uint16_t)((uint16_t)(c << 8) | (uint16_t)(c >> 8)) : c;
}

static void blend(uint16_t *fb, int swap, int x, int y, const uint8_t rgb[3], int a)
{
    if ((unsigned)x >= (unsigned)AQ_W || (unsigned)y >= (unsigned)AQ_H || a <= 0) {
        return;
    }
    uint16_t o = sw16(fb[y * AQ_W + x], swap);
    int      r = ((o >> 11) & 31) << 3, g = ((o >> 5) & 63) << 2, b = (o & 31) << 3;
    r = (r * (255 - a) + rgb[0] * a) / 255;
    g = (g * (255 - a) + rgb[1] * a) / 255;
    b = (b * (255 - a) + rgb[2] * a) / 255;
    fb[y * AQ_W + x] = sw16((uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)), swap);
}

static void dot(uint16_t *fb, int swap, int x, int y, int r, const uint8_t col[3], int a)
{
    for (int j = -r; j <= r; j++) {
        for (int i = -r; i <= r; i++) {
            if (i * i + j * j <= r * r + r / 2) {
                blend(fb, swap, x + i, y + j, col, a);
            }
        }
    }
}

static void ring_pts(uint16_t *fb, int swap, int cx, int cy, int rx, int ry, float ph, int n, const uint8_t col[3])
{
    for (int k = 0; k < n; k++) {
        float a = ph + PI2 * (float)k / (float)n;
        dot(fb, swap, cx + (int)(cosf(a) * (float)rx), cy + (int)(sinf(a) * (float)ry), 2, col, 255);
    }
}

void aq_crew_fx_fish_pos(const aq_world_t *w, int i, int *x, int *y, int *ry)
{
    i   = i < 0 ? 0 : (i >= AQ_CREW_SLOTS ? AQ_CREW_SLOTS - 1 : i);
    *x  = (int)w->fish[i].x;
    *y  = (int)w->fish[i].y;
    *ry = AQ_CREW_FISH_RY;
}

const uint8_t *aq_crew_fx_slot_rgb(int i)
{
    return aq_theme()->crew[i < 0 || i >= AQ_CREW_SLOTS ? 0 : i];
}

static void bubble(uint16_t *fb, int swap, int x, int y, int r, int a)
{
    static const uint8_t c[3] = {200, 235, 255};
    for (int k = 0; k < 16; k++) {
        float an = PI2 * (float)k / 16.0F;
        blend(fb, swap, x + (int)(cosf(an) * (float)r), y + (int)(sinf(an) * (float)r), c, a);
    }
}

void aq_crew_fx_draw(const aq_crew_fx_t *fx, const aq_crew_t *c, const aq_world_t *w, uint32_t now_ms, uint16_t *fb, int swap, float nightf)
{
    if (!fx->active) {
        return;
    }
    static const uint8_t amber[3] = {255, 190, 60}, red[3] = {255, 70, 70}, white[3] = {255, 255, 255}, gold[3] = {255, 220, 90},
                         icon[3] = {120, 220, 255}, green[3] = {120, 240, 150};

    /* the session fish first (behind the ghost); the one on the label gets a halo when it shares the label with others */
    int fcnt = 0, fslot = aq_crew_focus(c, now_ms, NULL, &fcnt, NULL);
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        int st = aq_crew_slot_state(c, i, now_ms);
        if (st == AQ_CST_OFF) {
            continue;
        }
        int x, y, ry;
        aq_crew_fx_fish_pos(w, i, &x, &y, &ry);
        if (fcnt > 1 && i == fslot) { /* the fish on the label gets a halo in its slot colour */
            for (int j = -ry - 6; j <= ry + 6; j++) {
                for (int k = -AQ_CREW_FISH_RX - 6; k <= AQ_CREW_FISH_RX + 6; k++) {
                    float dx = (float)k / (float)(AQ_CREW_FISH_RX + 6), dy = (float)j / (float)(ry + 6);
                    float d2 = dx * dx + dy * dy;
                    if (d2 <= 1.0F) {
                        blend(fb, swap, x + k, y + j, aq_crew_fx_slot_rgb(i), (int)(70.0F * d2 * d2));
                    }
                }
            }
        }
        if (st == AQ_CST_WAITING) {
            dot(fb, swap, x, y - ry - 6, 2, amber, 255);
        } else if (st == AQ_CST_ERROR) {
            dot(fb, swap, x, y - ry - 6, 2, red, 255);
        }
    }

    /* the ghost: on a nap it is a little fainter */
    int nap = fx->top == AQ_CST_IDLE && fmodf(fx->t, 20.0F) > 16.0F;
    aq_kiro_t k;
    memset(&k, 0, sizeof(k));
    k.active = 1;
    k.dir    = fx->gdir;
    k.x      = fx->gx;
    k.y      = fx->gy;
    if (fx->top == AQ_CST_WAITING) { /* 0.3.1: waiting for you = the ghost sways left and right on the spot (about 1.2 Hz, +-5 px) */
        k.x += 5.0F * sinf(fx->t * 7.5F);
    }
    k.dur    = 100.0F;
    k.t      = nap ? 0.35F : 1.0F;
    aq_kiro_draw(&k, fb, swap, nightf, fx->t);

    int hx = (int)k.x, hy = (int)fx->gy - AQ_KIRO_H / 2; /* above the head (k.x includes the sway) */
    switch (fx->top) {
    case AQ_CST_IDLE:
        if (nap) { /* zZ */
            for (int z = 0; z < 2; z++) {
                float p = fmodf(fx->t * 0.8F + (float)z * 0.5F, 1.0F);
                int   zx = hx + 14 + (int)(p * 8.0F), zy = hy - (int)(p * 16.0F), s = 3 + z * 2;
                for (int i = 0; i < s; i++) {
                    blend(fb, swap, zx + i, zy, white, 220);
                    blend(fb, swap, zx + i, zy + s, white, 220);
                    blend(fb, swap, zx + s - i, zy + i, white, 220);
                }
            }
        }
        break;
    case AQ_CST_RUNNING:
        for (int b = 0; b < 4; b++) { /* bubbles rise from the ghost */
            float p = fmodf(fx->t * 0.7F + (float)b * 0.25F, 1.0F);
            bubble(fb, swap, (int)fx->gx - 14 * fx->gdir + (int)(6.0F * sinf(fx->t * 3.0F + (float)b)), (int)fx->gy - (int)(p * 70.0F), 2 + b % 2,
                   (int)(220.0F * (1.0F - p)));
        }
        break;
    case AQ_CST_TOOL:
        for (int j = 0; j < 9; j++) {
            for (int i = 0; i < 9; i++) {
                if (k_wrench[j][i] == '#') {
                    int sx = hx - 9 + i * 2, sy = hy - 22 + j * 2 + (int)(2.0F * sinf(fx->t * 4.0F));
                    dot(fb, swap, sx, sy, 1, icon, 255);
                }
            }
        }
        break;
    case AQ_CST_WAITING: { /* "!" in an amber bubble that hops up and down (0.3.1: no waving arm any more) */
        int by = hy - 12 - (int)(5.0F * fabsf(sinf(fx->t * 5.5F)));
        dot(fb, swap, hx, by, 8, amber, 255);
        for (int j = -5; j <= 1; j++) {
            blend(fb, swap, hx, by + j, red, 255);
        }
        blend(fb, swap, hx, by + 4, red, 255);
        break;
    }
    case AQ_CST_ERROR:
        ring_pts(fb, swap, hx, hy + 6, 16, 5, fx->t * 5.0F, 4, gold);
        break;
    case AQ_CST_DONE:
        for (int s = 0; s < 8; s++) { /* sparkles */
            float p = fmodf(fx->state_t * 0.9F + (float)s * 0.125F, 1.0F), a = PI2 * (float)s / 8.0F;
            if (fx->state_t < 3.0F) {
                dot(fb, swap, hx + (int)(cosf(a) * (14.0F + p * 40.0F)), (int)fx->gy + (int)(sinf(a) * (10.0F + p * 40.0F)), 1,
                    s % 2 ? gold : green, (int)(255.0F * (1.0F - p)));
            }
        }
        break;
    default: break;
    }
}

/* The colour of the ambient-light cue for a slot colour (0.4.1). The LCD colour is sRGB, the LED channels are linear light, so the
 * colour is decoded with gamma 2.2 and the strongest channel is set to `peak`: that keeps the hue (a plain scale of 8-bit values
 * washes orange to yellow and pink to white on the LED) and spreads the six default colours further apart. */
void aq_led_slot_rgb(const uint8_t srgb[3], float peak, float out[3])
{
    float lin[3], m = 0.0F;

    for (int k = 0; k < 3; k++) {
        lin[k] = powf((float)srgb[k] / 255.0F, AQ_LED_GAMMA);
        m      = lin[k] > m ? lin[k] : m;
    }
    for (int k = 0; k < 3; k++) {
        out[k] = m > 0.0F ? lin[k] / m * peak : 0.0F;
    }
}

/* Any slot with an error nobody acknowledged: red, flashing (3 Hz, on 60 %), whatever else is going on. Otherwise the slots that wait
 * for the user take turns, AQ_CREW_LED_SLOT_MS each in slot order, in the colour of the theme's slot; the light swells and fades once
 * in each turn (a single waiting slot keeps the old slow breathing). "Got it" makes a slot idle, so it drops out. */
float aq_crew_fx_led(const aq_crew_fx_t *fx, const aq_crew_t *c, uint32_t now_ms, float rgb[3])
{
    int wait[AQ_CREW_SLOTS], nw = 0;

    if (!fx->active) {
        return 0.0F;
    }
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        int st = aq_crew_slot_state(c, i, now_ms);
        if (st == AQ_CST_ERROR) {
            float on = fmodf((float)now_ms / 1000.0F * 3.0F, 1.0F) < 0.6F ? 1.0F : 0.2F;
            rgb[0]   = 70.0F; /* a fixed state colour, not the theme's */
            rgb[1]   = 0.0F;
            rgb[2]   = 0.0F;
            return 0.9F * on;
        }
        if (st == AQ_CST_WAITING) {
            wait[nw++] = i;
        }
    }
    if (nw == 0) {
        return 0.0F;
    }
    int slot = wait[(now_ms / AQ_CREW_LED_SLOT_MS) % (uint32_t)nw];
    aq_led_slot_rgb(aq_crew_fx_slot_rgb(slot), AQ_LED_CUE_PEAK, rgb);
    if (nw == 1) {
        return 0.45F + 0.4F * sinf(fx->t * 2.4F);
    }
    float p = (float)(now_ms % AQ_CREW_LED_SLOT_MS) / (float)AQ_CREW_LED_SLOT_MS;
    return 0.1F + 0.8F * sinf(3.1416F * p);
}
