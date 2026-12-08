/**
 * @file aq_world.c
 * @brief The fish tank simulation, see aq_world.h.
 */

#include "aq_world.h"

#include <math.h>
#include <string.h>

/* w, h, cruise speed (px/s): six session fish of 44 px (slot = index) and the free fish of 60 px, a little slower */
const aq_species_t aq_species[AQ_NSPECIES] = {
    {44, 24, 46.0F}, {44, 24, 44.0F}, {45, 24, 48.0F}, {45, 24, 42.0F}, {46, 24, 47.0F}, {46, 24, 45.0F}, {60, 32, 34.0F},
};
/* the boids align and gather only with fish of the same w, so the six session fish swim as three pairs (slots 0+1, 2+3, 4+5)
 * spread over the tank instead of one ball of six; the free fish is alone */

static float frand(aq_world_t *w)
{
    w->rng ^= w->rng << 13;
    w->rng ^= w->rng >> 17;
    w->rng ^= w->rng << 5;
    return (float)(w->rng & 0xFFFFFFU) / 16777216.0F;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void place_fish(aq_world_t *w, aq_fish_t *f, int idx)
{
    memset(f, 0, sizeof(*f));
    f->species = (uint8_t)idx;
    f->spd_k   = 1.0F;
    f->tail_k  = 1.0F;
    f->x       = 30.0F + frand(w) * 260.0F;
    f->y       = 40.0F + frand(w) * 150.0F;
    f->dir     = frand(w) < 0.5F ? -1 : 1;
    f->vx      = (float)f->dir * aq_species[f->species].speed * (0.5F + 0.5F * frand(w));
    f->vy      = (frand(w) - 0.5F) * 10.0F;
    f->hunger  = 0.1F + 0.2F * frand(w);
    f->phase   = frand(w) * 6.28F;
}

void aq_world_init(aq_world_t *w, uint32_t seed)
{
    memset(w, 0, sizeof(*w));
    w->rng         = seed != 0U ? seed : 0x2545F491U;
    w->calm        = 1.0F;
    w->decor_boost = 1.0F;
    for (int i = 0; i < AQ_MAX_FISH; i++) {
        place_fish(w, &w->fish[i], i);
    }
    w->nfish = AQ_MAX_FISH;
}

void aq_world_feed(aq_world_t *w, float x, int n)
{
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < AQ_MAX_FOOD; i++) {
            aq_food_t *f = &w->food[i];
            if (!f->used) {
                f->used = 1;
                f->x    = clampf(x + (frand(w) - 0.5F) * 24.0F, 4.0F, AQ_W - 4.0F);
                f->y    = (float)AQ_SURFACE_Y + 2.0F - frand(w) * 10.0F;
                f->vy   = 12.0F + frand(w) * 8.0F;
                f->sway = frand(w) * 6.28F;
                f->rest = 0;
                break;
            }
        }
    }
    w->feeds++;
}

void aq_world_feed_spread(aq_world_t *w, float x)
{
    for (int k = 0; k < 4; k++) {
        aq_world_feed(w, x + ((float)k - 1.5F) * 22.0F, 2);
    }
    w->feeds -= 3U; /* one hand-full is one feeding */
}

void aq_world_scare(aq_world_t *w, float x, float y, float strength)
{
    strength = clampf(strength, 0.3F, 4.0F);
    for (int i = 0; i < w->nfish; i++) {
        aq_fish_t *f = &w->fish[i];
        float      dx = f->x - x + (frand(w) - 0.5F) * 60.0F;
        float      dy = f->y - y + (frand(w) - 0.5F) * 60.0F;
        float      d  = sqrtf(dx * dx + dy * dy) + 1.0F;
        float      s  = aq_species[f->species].speed * (1.6F + 0.45F * strength);
        f->vx         = dx / d * s;
        f->vy         = dy / d * s;
        f->front      = 0;
    }
    w->calm       = 0.0F;
    w->call_t     = 0.0F;
    w->decor_boost = 3.0F;
    w->scares++;
}

void aq_world_call(aq_world_t *w)
{
    w->call_t = 5.0F;
}

void aq_world_blow(aq_world_t *w, float level, float sec)
{
    if (w->blow_t <= 0.0F) {
        w->flow_x = (frand(w) < 0.5F ? -1.0F : 1.0F) * (25.0F + 12.0F * clampf(level, 0.0F, 4.0F));
    }
    w->blow_t = sec;
}

float aq_world_avg_hunger(const aq_world_t *w)
{
    float s = 0;
    for (int i = 0; i < w->nfish; i++) {
        s += w->fish[i].hunger;
    }
    return w->nfish > 0 ? s / (float)w->nfish : 0.0F;
}

int aq_world_food_count(const aq_world_t *w)
{
    int n = 0;
    for (int i = 0; i < AQ_MAX_FOOD; i++) {
        n += w->food[i].used ? 1 : 0;
    }
    return n;
}

static void spawn_bubble(aq_world_t *w, float x, float y)
{
    for (int i = 0; i < AQ_MAX_BUB; i++) {
        aq_bubble_t *b = &w->bub[i];
        if (!b->used) {
            b->used = 1;
            b->r    = (uint8_t)(1 + (int)(frand(w) * 2.99F));
            b->x    = x;
            b->y    = y;
            b->vy   = -(16.0F + 7.0F * (float)b->r + frand(w) * 8.0F);
            b->wob  = frand(w) * 6.28F;
            return;
        }
    }
}

static void step_food(aq_world_t *w, float dt)
{
    for (int i = 0; i < AQ_MAX_FOOD; i++) {
        aq_food_t *f = &w->food[i];
        if (!f->used) {
            continue;
        }
        if (f->y < (float)AQ_SAND_Y + 4.0F) {
            f->y += f->vy * dt;
            f->x += sinf(w->time * 2.0F + f->sway) * 6.0F * dt + (w->blow_t > 0.0F ? w->flow_x * 0.3F * dt : 0.0F);
            f->x = clampf(f->x, 2.0F, AQ_W - 3.0F);
        } else {
            f->rest += dt;
            if (f->rest > 8.0F) {
                f->used = 0;
            }
        }
    }
}

static void step_fish(aq_world_t *w, float dt)
{
    int   n     = w->nfish;
    float boost = 1.0F + 1.6F * (1.0F - w->calm);

    for (int i = 0; i < n; i++) {
        aq_fish_t          *f  = &w->fish[i];
        const aq_species_t *sp = &aq_species[f->species];
        float sepx = 0, sepy = 0, avx = 0, avy = 0, cx = 0, cy = 0;
        int   cnt = 0;

        for (int j = 0; j < n; j++) {
            if (j == i) {
                continue;
            }
            const aq_fish_t *o = &w->fish[j];
            float dx = o->x - f->x, dy = o->y - f->y;
            float d2 = dx * dx + dy * dy;
            if (d2 < 70.0F * 70.0F) {
                /* 0.2.0: align and gather only with fish of the same size class, so the tank holds a few
                 * small schools spread over its width instead of one flock */
                if (aq_species[o->species].w == sp->w) {
                    cnt++;
                    avx += o->vx;
                    avy += o->vy;
                    cx += o->x;
                    cy += o->y;
                }
                if (d2 < 22.0F * 22.0F) {
                    float d = sqrtf(d2) + 0.5F;
                    sepx -= dx / d * (22.0F - d);
                    sepy -= dy / d * (22.0F - d);
                }
            }
        }
        float ax = sepx * 9.0F * (1.0F + (1.0F - w->calm)), ay = sepy * 9.0F * (1.0F + (1.0F - w->calm));
        float cohw = 0.5F * w->calm;
        if (cnt > 0) {
            ax += (avx / (float)cnt - f->vx) * 1.4F * w->calm;
            ay += (avy / (float)cnt - f->vy) * 1.4F * w->calm;
            ax += (cx / (float)cnt - f->x) * cohw;
            ay += (cy / (float)cnt - f->y) * cohw;
        }

        /* hungry: go for the nearest grain of food */
        if (f->hunger > 0.3F) {
            float best = 180.0F * 180.0F, bx = 0, by = 0;
            int   found = 0;
            for (int k = 0; k < AQ_MAX_FOOD; k++) {
                const aq_food_t *fd = &w->food[k];
                if (!fd->used || fd->y >= (float)AQ_SAND_Y) {
                    continue;
                }
                float dx = fd->x - f->x, dy = fd->y - f->y, d2 = dx * dx + dy * dy;
                if (d2 < best) {
                    best  = d2;
                    bx    = dx;
                    by    = dy;
                    found = 1;
                }
            }
            if (found) {
                float d = sqrtf(best) + 1.0F;
                float s = 70.0F + 160.0F * f->hunger;
                ax += bx / d * s;
                ay += by / d * s;
            }
        }

        if (w->call_t > 0.0F) {
            float tx = 160.0F + ((float)i - (float)(n - 1) * 0.5F) * 34.0F;
            ax += (tx - f->x) * 2.2F;
            ay += (125.0F - f->y) * 2.2F;
            f->front = w->call_t > 0.4F;
        } else {
            f->front = 0;
        }

        /* walls: turn back before the edge */
        float mx = 30.0F, top = (float)AQ_SURFACE_Y + 16.0F, bot = (float)AQ_SAND_Y - 14.0F;
        if (f->x < mx) {
            ax += (mx - f->x) * 8.0F;
        }
        if (f->x > AQ_W - mx) {
            ax -= (f->x - (AQ_W - mx)) * 8.0F;
        }
        if (f->y < top) {
            ay += (top - f->y) * 8.0F;
        }
        if (f->y > bot) {
            ay -= (f->y - bot) * 8.0F;
        }

        if (f->ypull > 0.0F) { /* Crew state: a session fish prefers a depth (aq_crew_fx_step) */
            ay += (f->ytarget - f->y) * f->ypull;
        }

        /* a little wander so the school does not freeze into a line */
        ax += (frand(w) - 0.5F) * 30.0F;
        ay += (frand(w) - 0.5F) * 22.0F + sinf(w->time * 0.7F + f->phase) * 4.0F;
        if (w->blow_t > 0.0F) {
            ax += w->flow_x;
        }

        f->vx += ax * dt;
        f->vy += ay * dt;

        float maxv = sp->speed * f->spd_k * boost * (1.0F - 0.25F * f->hunger);
        float v    = sqrtf(f->vx * f->vx + f->vy * f->vy);
        if (v > maxv) {
            f->vx *= maxv / v;
            f->vy *= maxv / v;
        } else if (v < sp->speed * 0.3F && v > 0.01F) {
            f->vx *= sp->speed * 0.3F / v;
            f->vy *= sp->speed * 0.3F / v;
        } else if (v <= 0.01F) {
            f->vx = (float)f->dir * sp->speed * 0.3F;
        }
        f->x += f->vx * dt;
        f->y += f->vy * dt;
        f->x = clampf(f->x, 8.0F, AQ_W - 8.0F);
        f->y = clampf(f->y, (float)AQ_SURFACE_Y + 6.0F, (float)AQ_SAND_Y - 4.0F);
        if (f->vx > 6.0F) {
            f->dir = 1;
        } else if (f->vx < -6.0F) {
            f->dir = -1;
        }
        f->phase += dt * (3.0F + v * 0.08F) * f->tail_k;
        f->hunger = clampf(f->hunger + dt / 1200.0F, 0.0F, 1.0F);
        if (f->eat_flash > 0.0F) {
            f->eat_flash -= dt;
        }

        /* eat: the mouth is at the front of the sprite */
        if (f->hunger > 0.15F) {
            float hx = f->x + (float)f->dir * (float)sp->w * 0.4F, hy = f->y;
            for (int k = 0; k < AQ_MAX_FOOD; k++) {
                aq_food_t *fd = &w->food[k];
                if (!fd->used) {
                    continue;
                }
                float dx = fd->x - hx, dy = fd->y - hy;
                if (dx * dx + dy * dy < 9.0F * 9.0F) {
                    fd->used = 0;
                    f->hunger = clampf(f->hunger - 0.5F, 0.0F, 1.0F);
                    f->eat_flash = 0.6F;
                    w->eaten++;
                    break;
                }
            }
        }
    }
}

void aq_world_step(aq_world_t *w, float dt)
{
    if (dt <= 0.0F) {
        return;
    }
    if (dt > 0.1F) {
        dt = 0.1F;
    }
    w->time += dt;
    w->calm = clampf(w->calm + dt / 8.0F, 0.0F, 1.0F);
    if (w->call_t > 0.0F) {
        w->call_t -= dt;
    }
    if (w->blow_t > 0.0F) {
        w->blow_t -= dt;
        if (w->blow_t <= 0.0F) {
            w->flow_x = 0.0F;
        }
    }
    /* decor animation speed: faster while it is blown and for a moment after a scare */
    w->decor_boost = w->decor_boost > 1.0F ? clampf(w->decor_boost - dt * 1.3F, 1.0F, 3.0F) : 1.0F;
    if (w->blow_t > 0.0F && w->decor_boost < 2.0F) {
        w->decor_boost = 2.0F;
    }
    float target = w->night ? 1.0F : 0.0F;
    if (w->nightf < target) {
        w->nightf = clampf(w->nightf + dt * 0.8F, 0.0F, 1.0F);
    } else if (w->nightf > target) {
        w->nightf = clampf(w->nightf - dt * 0.8F, 0.0F, 1.0F);
    }

    step_fish(w, dt);
    step_food(w, dt);

    /* bubbles: a few from the sand, many while blowing */
    w->bub_timer -= dt;
    if (w->bub_timer <= 0.0F) {
        w->bub_timer = 0.7F + frand(w) * 0.8F;
        spawn_bubble(w, 20.0F + frand(w) * 280.0F, (float)AQ_SAND_Y - 4.0F);
    }
    if (w->blow_t > 0.0F && frand(w) < dt * 28.0F) {
        spawn_bubble(w, 10.0F + frand(w) * 300.0F, 190.0F + frand(w) * 30.0F);
    }
    for (int i = 0; i < AQ_MAX_BUB; i++) {
        aq_bubble_t *b = &w->bub[i];
        if (!b->used) {
            continue;
        }
        b->y += b->vy * dt;
        b->x += sinf(w->time * 3.0F + b->wob) * 7.0F * dt + (w->blow_t > 0.0F ? w->flow_x * 0.5F * dt : 0.0F);
        if (b->y < (float)AQ_SURFACE_Y + 2.0F || b->x < 0.0F || b->x > AQ_W) {
            b->used = 0;
        }
    }
}
