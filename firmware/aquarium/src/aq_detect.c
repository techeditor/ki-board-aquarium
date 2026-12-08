/**
 * @file aq_detect.c
 * @brief Clap, blow and whistle detector, see aq_detect.h.
 */

#include "aq_detect.h"

#include <math.h>
#include <string.h>

#define WB_K0     15 /* Goertzel bins 15..81 (50 Hz each); the band is 16..80 = 800..4000 Hz */
#define WB_N      67
#define WB_RATE   16000.0F
#define WB_FRAME  320U
#define WHIS_STEP_REL  0.08F /* largest pitch step between two 20 ms frames of one tone, relative */
#define WHIS_STEP_MIN  60.0F /* ... but never below this (the scan resolves 50 Hz) */
#define WHIS_BAND_MIN  0.30F

static float s_coef[WB_N];
static int   s_coef_ok;

static const float k_clap_min[10]  = {3000, 2200, 1500, 1100, 800, 600, 450, 320, 220, 140};
static const float k_clap_rat[10]  = {8, 7, 6, 5.5F, 5, 4.5F, 4, 3.5F, 3, 2.5F};
static const float k_blow_min[10]  = {1000, 750, 580, 440, 340, 250, 190, 140, 100, 70};
static const float k_whis_min[10]  = {700, 500, 350, 260, 200, 150, 110, 80, 60, 45};
static const float k_whis_rat[10]  = {0.75F, 0.70F, 0.65F, 0.60F, 0.55F, 0.50F, 0.47F, 0.44F, 0.40F, 0.36F};

void aq_det_cfg_default(aq_det_cfg_t *c)
{
    c->clap_ratio   = 5.0F;
    c->clap_min     = 800.0F;
    c->clap_hf      = 0.5F;
    c->clap_cool_ms = 500U;
    c->blow_min     = 250.0F;
    c->blow_hf_max  = 0.45F;
    c->blow_ms      = 300U;
    c->blow_lf      = 0.4F;
    c->whis_on      = 1;
    c->whis_min     = 200.0F;
    c->whis_ratio   = 0.55F;
    c->whis_ms      = 200U;
    c->whis_cool_ms = 5000U;
}

void aq_det_init(aq_det_t *d)
{
    aq_det_cfg_t c = d->cfg;

    memset(d, 0, sizeof(*d));
    d->cfg = c;
    d->nf  = 60.0F;
    d->whis_armed = 1;
    if (!s_coef_ok) {
        for (int j = 0; j < WB_N; j++) {
            s_coef[j] = 2.0F * cosf(6.2831853F * (float)(WB_K0 + j) * 50.0F / WB_RATE);
        }
        s_coef_ok = 1;
    }
}

static int after(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static int nearest(const float *tab, float v)
{
    int   best = 0;
    float bd   = 1e30F;

    for (int i = 0; i < 10; i++) {
        float r = logf(v > 1.0F ? v : 1.0F) - logf(tab[i]);
        r       = r < 0.0F ? -r : r;
        if (r < bd) {
            bd   = r;
            best = i;
        }
    }
    return best + 1;
}

static int lv(int level)
{
    return (level < 1 ? 1 : (level > 10 ? 10 : level)) - 1;
}

void aq_det_set_clap_level(aq_det_cfg_t *c, int level)
{
    c->clap_min   = k_clap_min[lv(level)];
    c->clap_ratio = k_clap_rat[lv(level)];
}

void aq_det_set_blow_level(aq_det_cfg_t *c, int level)
{
    c->blow_min = k_blow_min[lv(level)];
}

void aq_det_set_whis_level(aq_det_cfg_t *c, int level)
{
    c->whis_min   = k_whis_min[lv(level)];
    c->whis_ratio = k_whis_rat[lv(level)];
}

int aq_det_clap_level(const aq_det_cfg_t *c)
{
    return nearest(k_clap_min, c->clap_min);
}

int aq_det_blow_level(const aq_det_cfg_t *c)
{
    return nearest(k_blow_min, c->blow_min);
}

int aq_det_whis_level(const aq_det_cfg_t *c)
{
    return nearest(k_whis_min, c->whis_min);
}

/* Goertzel scan of the 800-4000 Hz band. mean removed; en = sum((x-mean)^2). Returns the share of the three bins around
 * the peak in the band energy; *hz = interpolated peak pitch, *band = band energy / frame energy. */
static float whistle_scan(const int16_t *x, float mean, float en, float *hz, float *band)
{
    float p[WB_N], sum = 0.0F;
    int   pk = 1;

    for (int j = 0; j < WB_N; j++) {
        float c = s_coef[j], s1 = 0.0F, s2 = 0.0F;
        for (uint32_t i = 0; i < WB_FRAME; i++) {
            float s0 = ((float)x[i] - mean) + c * s1 - s2;
            s2       = s1;
            s1       = s0;
        }
        float pw = s1 * s1 + s2 * s2 - c * s1 * s2;
        p[j]     = pw > 0.0F ? pw : 0.0F;
    }
    for (int j = 1; j < WB_N - 1; j++) {
        sum += p[j];
        if (p[j] > p[pk]) {
            pk = j;
        }
    }
    float peak3 = p[pk - 1] + p[pk] + p[pk + 1];
    float a = sqrtf(p[pk - 1]), b = sqrtf(p[pk]), c = sqrtf(p[pk + 1]);
    float den = a - 2.0F * b + c, d = 0.0F;
    if (den < -1e-6F) {
        d = 0.5F * (a - c) / den;
        d = d < -0.5F ? -0.5F : (d > 0.5F ? 0.5F : d);
    }
    *hz   = ((float)(WB_K0 + pk) + d) * 50.0F;
    *band = en > 1.0F ? sum / ((float)WB_FRAME * en * 0.5F) : 0.0F;
    return sum > 1e-3F ? peak3 / sum : 0.0F;
}

/* one code judgement into the ring read by the main thread (written before the matching counter moves) */
static void code_put(aq_det_t *d, uint8_t kind, float hz1, float hz2, uint32_t gap, uint8_t reason)
{
    aq_code_rec_t *r = &d->code_ring[d->code_n % AQ_CODE_RING];

    r->kind   = kind;
    r->reason = reason;
    r->hz1    = hz1;
    r->hz2    = hz2;
    r->gap_ms = gap;
    d->code_n++;
}

int aq_det_frame(aq_det_t *d, const int16_t *x, uint32_t n, uint32_t now_ms)
{
    if (n < 16U) {
        return 0;
    }
    /* the DC offset of the ADC is removed with the frame mean; the first difference does not need it */
    float sum = 0.0F, sq = 0.0F, dsq = 0.0F;
    int   clip = 0;
    for (uint32_t i = 0; i < n; i++) {
        float v = (float)x[i];
        sum += v;
        sq += v * v;
        if (x[i] >= 32000 || x[i] <= -32000) {
            clip = 1;
        }
        if (i > 0U) {
            float df = v - (float)x[i - 1U];
            dsq += df * df;
        }
    }
    float mean = sum / (float)n;
    float e    = sq / (float)n - mean * mean;
    if (e < 1.0F) {
        e = 1.0F;
    }
    float rms = sqrtf(e);
    float hf  = (dsq / (float)(n - 1U)) / e;
    /* low-frequency share: one-pole low-pass at about 400 Hz on the mean-free signal */
    float lsq = 0.0F, lp = d->lp;
    for (uint32_t i = 0; i < n; i++) {
        lp += 0.145F * (((float)x[i] - mean) - lp);
        lsq += lp * lp;
    }
    d->lp   = lp;
    float lf = lsq / ((float)n * e);
    lf       = lf > 1.0F ? 1.0F : lf;

    d->last_rms = rms;
    d->last_hf  = hf;
    d->last_lf  = lf;
    d->frames++;
    uint32_t frame_ms = n * 1000U / 16000U;

    /* clap: sudden, loud, broadband (and not a pure tone) */
    int   clap  = 0;
    float floor = d->nf * d->cfg.clap_ratio;
    if (floor < d->cfg.clap_min) {
        floor = d->cfg.clap_min;
    }
    int clap_cand = rms >= floor && rms >= 2.5F * d->prev_rms && hf >= d->cfg.clap_hf && after(now_ms, d->cool_until);

    /* tone analysis: only for loud frames (a quiet room costs nothing) */
    int tone = 0;
    d->whis_conf = 0.0F;
    if (n == WB_FRAME && s_coef_ok && ((d->cfg.whis_on && rms >= 0.5F * d->cfg.whis_min) || clap_cand)) {
        float band = 0.0F, hz = 0.0F;
        float ratio = whistle_scan(x, mean, e * (float)n, &hz, &band);
        d->whis_conf = band >= WHIS_BAND_MIN ? ratio : 0.0F;
        d->whis_hz   = hz;
        tone         = band >= WHIS_BAND_MIN && ratio >= d->cfg.whis_ratio;
    }
    if (clap_cand && !tone) {
        clap          = 1;
        d->cool_until = now_ms + d->cfg.clap_cool_ms;
        d->claps++;
        d->last_intensity = rms / floor;
        if (d->last_intensity > 4.0F) {
            d->last_intensity = 4.0F;
        }
    }

    /* whistle: a steady narrow-band tone for whis_ms */
    if (d->cfg.whis_on) {
        int ok = tone && rms >= d->cfg.whis_min && rms >= 2.5F * d->nf;
        if (ok) {
            /* continuity: relative step against the PREVIOUS frame (not the running mean), so a drift or a glide stays one
             * tone and only a jump breaks it */
            float tol = WHIS_STEP_REL * d->whis_track;
            tol       = tol < WHIS_STEP_MIN ? WHIS_STEP_MIN : tol;
            if (d->whis_run_ms == 0U || fabsf(d->whis_hz - d->whis_track) <= tol) {
                d->whis_ref = d->whis_run_ms == 0U ? d->whis_hz : 0.7F * d->whis_ref + 0.3F * d->whis_hz;
                d->whis_sm  = d->whis_run_ms == 0U ? d->whis_hz : 0.5F * d->whis_sm + 0.5F * d->whis_hz;
                d->whis_run_ms += frame_ms;
                d->whis_nfr++;
            } else {
                d->whis_ref    = d->whis_hz; /* the pitch jumped: start again */
                d->whis_sm     = d->whis_hz;
                d->whis_run_ms = frame_ms;
                d->whis_nfr    = 1;
            }
            d->whis_track = d->whis_hz;
            d->whis_miss  = 0;
            if (d->whis_nfr == 1U) {
                d->whis_start_hz = d->whis_hz; /* pitch of the first frame: the start of a glide, not smoothed so it does not lag */
            }
            if (d->whis_run_ms >= d->cfg.whis_ms && d->whis_armed) { /* one event per whistle: it re-arms after the tone stops */
                d->whis_armed    = 0;
                d->whis_fired_hz = d->whis_ref;
                if (d->whis_prev_set) { /* second tone: is it the code? */
                    float    a = d->whis_prev_hz, b = d->whis_ref, lo = a < b ? a : b;
                    uint32_t gap = now_ms - d->whis_prev_end_ms;
                    int      rs  = gap > AQ_CODE_GAP_MS ? AQ_CODE_R_GAP : (fabsf(b - a) < AQ_CODE_PITCH * lo ? AQ_CODE_R_PITCH : AQ_CODE_R_OK);
                    code_put(d, 1, a, b, gap, rs);
                    if (rs == AQ_CODE_R_OK) {
                        d->whis_prev_set = 0;
                        d->whis_is_code  = 1;
                    }
                }
                d->whistles++; /* after the record: the main thread sees the record when it sees the event */
            }
        } else if (d->whis_run_ms != 0U && ++d->whis_miss > 2U) { /* two lost frames are tolerated: the tone has ended */
            if (d->whis_run_ms >= AQ_CODE_SLIDE_MS && d->whis_nfr >= 3U && !d->whis_is_code) { /* a glide is judged when the tone ends */
                float lo = d->whis_start_hz < d->whis_sm ? d->whis_start_hz : d->whis_sm;
                int   gl = fabsf(d->whis_sm - d->whis_start_hz) >= AQ_CODE_SLIDE * lo;
                code_put(d, 2, d->whis_start_hz, d->whis_sm, d->whis_run_ms, gl ? AQ_CODE_R_OK : AQ_CODE_R_PITCH);
                if (gl) {
                    d->whis_is_code  = 1;
                    d->whis_prev_set = 0;
                }
            }
            if (!d->whis_armed && !d->whis_is_code) { /* this tone was a whistle event: it may be the first half of the code */
                d->whis_prev_set    = 1;
                d->whis_prev_hz     = d->whis_sm;
                d->whis_prev_end_ms = now_ms;
            }
            if (d->whis_armed) { /* a tone that never became a whistle: remember how long it lasted */
                d->whis_lost_ms = d->whis_run_ms;
                d->whis_lost_at = now_ms | 1U;
            }
            d->whis_end_ms  = now_ms;
            d->whis_end_hz  = d->whis_sm;
            d->whis_is_code = 0;
            d->whis_run_ms  = 0;
            d->whis_nfr     = 0;
            d->whis_miss    = 0;
            d->whis_armed   = 1;
        }
    } else {
        d->whis_run_ms = 0;
        d->whis_armed  = 1;
    }

    /* blow: a loud, low-frequency (or clipping), steady level */
    d->sm += (rms - d->sm) * 0.25F;
    d->sm_hf += (hf - d->sm_hf) * 0.25F;
    d->sm_lf += (lf - d->sm_lf) * 0.25F;
    float on_thr = 3.0F * d->nf;
    if (on_thr < d->cfg.blow_min) {
        on_thr = d->cfg.blow_min;
    }
    float thr    = d->blowing ? 0.6F * on_thr : on_thr;
    int   lowish = clip || d->sm_lf >= d->cfg.blow_lf || d->sm_hf <= d->cfg.blow_hf_max;
    int   ok     = d->sm >= thr && lowish && !clap && !tone;
    if (ok) {
        if (d->blow_since == 0U) {
            d->blow_since = now_ms | 1U;
        }
        d->blow_last_ok = now_ms;
        if (!d->blowing && (int32_t)(now_ms - d->blow_since) >= (int32_t)d->cfg.blow_ms) {
            d->blowing = 1;
            d->blows++;
        }
        if (d->blowing && (int32_t)(now_ms - d->blow_since) > 10000) { /* ten seconds: it is the room, not a blow */
            d->nf         = d->sm;
            d->blowing    = 0;
            d->blow_since = 0;
        }
    } else if (d->blow_since != 0U && (int32_t)(now_ms - d->blow_last_ok) > 150) {
        d->blow_since = 0;
        d->blowing    = 0;
    }

    /* the noise floor follows quiet frames slowly and never follows an event or a possible blow */
    if (!clap && !tone && !d->blowing && d->blow_since == 0U && rms < d->nf * 2.0F + 30.0F && d->sm < d->nf * 1.5F + 30.0F) {
        d->nf += (rms - d->nf) * 0.02F;
        if (d->nf < 5.0F) {
            d->nf = 5.0F;
        }
    }
    d->prev_rms = rms;
    return clap;
}
