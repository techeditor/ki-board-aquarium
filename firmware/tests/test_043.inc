/* 0.4.6: the bubble sound (aq_bubble_snd.c): burst plan, pitch, length, peak, determinism, and the detector gate. */

#include "aq_bubble_snd.h"

/* power at hz in x[0..n) (Goertzel) */
static float t43_pow(const int16_t *x, int n, float hz)
{
    float w = 2.0F * cosf(6.2831853F * hz / 16000.0F), s1 = 0.0F, s2 = 0.0F;

    for (int i = 0; i < n; i++) {
        float s = (float)x[i] + w * s1 - s2;
        s2      = s1;
        s1      = s;
    }
    return s1 * s1 + s2 * s2 - w * s1 * s2;
}

static int16_t s_t43_buf[48000];

/* render a whole burst into s_t43_buf in pieces of `piece` samples; returns its length */
static uint32_t t43_render(aq_bsnd_t *b, uint32_t piece)
{
    uint32_t n = 0, k;

    while ((k = aq_bsnd_render(b, s_t43_buf + n, piece)) > 0U) {
        n += k;
    }
    return n;
}

static void t43_plan(void)
{
    for (uint32_t seed = 1; seed <= 40; seed++) {
        aq_bsnd_t b;

        aq_bsnd_start(&b, seed, 0.8F);
        CHECK(b.count >= 7U && b.count <= 9U);
        CHECK(b.bub[0].start == 320U); /* 0.02 s */
        for (uint32_t k = 0; k < b.count; k++) {
            const aq_bsnd_bub_t *u = &b.bub[k];
            CHECK(u->f0 >= 220.0F && u->f0 <= 480.0F);
            CHECK(u->rise >= 0.2F && u->rise <= 0.42F);
            CHECK(u->dur >= 0.09F - 1e-4F && u->dur <= 0.27F + 1e-4F); /* (0.05..0.15) x 1.8 */
            if (k > 0U) {
                float gap = (float)(u->start - b.bub[k - 1U].start) / 16000.0F;
                CHECK(gap >= 0.1099F && gap <= 0.2201F);
            }
        }
        CHECK(b.total >= 30400U && b.total <= 36000U);
    }
}

static void t43_peak_length(void)
{
    aq_bsnd_t b;

    for (uint32_t seed = 1; seed <= 12; seed++) {
        aq_bsnd_start(&b, seed, 0.8F);
        uint32_t n  = t43_render(&b, 320);
        int      pk = 0;
        for (uint32_t i = 0; i < n; i++) {
            int a = s_t43_buf[i] < 0 ? -s_t43_buf[i] : s_t43_buf[i];
            pk    = a > pk ? a : pk;
        }
        CHECK(n == b.total);
        CHECK(pk >= (int)(0.8F * 32767.0F * 0.995F) && pk <= (int)(0.8F * 32767.0F * 1.005F));
        CHECK(aq_bsnd_render(&b, s_t43_buf, 320) == 0); /* over */
    }
    /* the volume steps: rising, and the top step is well below full scale (the amplifier shares the 5 V rail) */
    for (int l = 1; l < AQ_BSND_LEVELS; l++) {
        CHECK(aq_bsnd_level_peak(l) < aq_bsnd_level_peak(l + 1));
    }
    CHECK(aq_bsnd_level_peak(AQ_BSND_LEVELS) <= 0.5F && aq_bsnd_level_peak(1) > 0.0F);
    CHECK(aq_bsnd_level_peak(0) == aq_bsnd_level_peak(1) && aq_bsnd_level_peak(99) == aq_bsnd_level_peak(AQ_BSND_LEVELS));
    aq_bsnd_start(&b, 5, aq_bsnd_level_peak(3));
    uint32_t n  = t43_render(&b, 320);
    int      pk = 0;
    for (uint32_t i = 0; i < n; i++) {
        int a = s_t43_buf[i] < 0 ? -s_t43_buf[i] : s_t43_buf[i];
        pk    = a > pk ? a : pk;
    }
    CHECK(pk > (int)(0.18F * 32767.0F * 0.99F) && pk < (int)(0.18F * 32767.0F * 1.01F));
}

static void t43_deterministic(void)
{
    static int16_t a[48000];
    aq_bsnd_t      b;

    aq_bsnd_start(&b, 7, 0.5F);
    uint32_t na = t43_render(&b, 320);
    memcpy(a, s_t43_buf, na * 2U);
    aq_bsnd_start(&b, 7, 0.5F);
    uint32_t nb = t43_render(&b, 1000); /* another piece size, the same samples */
    CHECK(na == nb && memcmp(a, s_t43_buf, na * 2U) == 0);
    aq_bsnd_start(&b, 8, 0.5F);
    nb = t43_render(&b, 320);
    CHECK(nb != na || memcmp(a, s_t43_buf, na * 2U) != 0);
}

/* the spectrum of the first bubble (alone for its first 0.11 s) peaks where its pitch is */
static void t43_pitch(void)
{
    for (uint32_t seed = 1; seed <= 20; seed++) {
        aq_bsnd_t b;

        aq_bsnd_start(&b, seed, 0.8F);
        (void)t43_render(&b, 320);
        const aq_bsnd_bub_t *u = &b.bub[0];
        int                  w = 1500; /* 94 ms, before the second bubble starts (>= 0.11 s later) */
        const int16_t       *x = s_t43_buf + u->start;
        float                lo = u->f0 * 0.94F, hi = u->f0 * (1.0F + u->rise * (float)w / 16000.0F / u->dur) * 1.06F;
        float                best = 0.0F, best_hz = 0.0F;
        for (float hz = 150.0F; hz < 900.0F; hz += 4.0F) {
            float p = t43_pow(x, w, hz);
            if (p > best) {
                best    = p;
                best_hz = hz;
            }
        }
        CHECK(best_hz >= lo && best_hz <= hi);
        /* the second harmonic is there but weaker than the fundamental */
        float p2 = 0.0F;
        for (float hz = 2.0F * lo; hz <= 2.0F * hi; hz += 4.0F) {
            float p = t43_pow(x, w, hz);
            p2      = p > p2 ? p : p2;
        }
        CHECK(p2 > best * 0.01F && p2 < best * 0.5F);
    }
}

/* 0.4.9: the TONE test tone: length, peak, pitch, fades, clamped arguments */
static void t43_tone(void)
{
    aq_tone_t t;
    uint32_t  n = 0, k;

    aq_tone_start(&t, 1000.0F, 1000U, 0.3F);
    while ((k = aq_tone_render(&t, s_t43_buf + n, 320)) > 0U) {
        n += k;
    }
    CHECK(n == 16000U);
    int pk = 0;
    for (uint32_t i = 0; i < n; i++) {
        int a = s_t43_buf[i] < 0 ? -s_t43_buf[i] : s_t43_buf[i];
        pk    = a > pk ? a : pk;
    }
    CHECK(pk > (int)(0.3F * 32767.0F * 0.99F) && pk <= (int)(0.3F * 32767.0F) + 1);
    CHECK(s_t43_buf[0] == 0 && abs(s_t43_buf[n - 1U]) < 50); /* faded in and out */
    float best = 0.0F, best_hz = 0.0F;
    for (float hz = 900.0F; hz <= 1100.0F; hz += 5.0F) {
        float p = t43_pow(s_t43_buf + 4000, 4000, hz);
        if (p > best) {
            best    = p;
            best_hz = hz;
        }
    }
    CHECK(best_hz >= 995.0F && best_hz <= 1005.0F);
    aq_tone_start(&t, 1.0F, 1U, 0.1F);
    CHECK(t.hz == 50.0F && t.n == 160U);
    aq_tone_start(&t, 99999.0F, 99999U, 0.1F);
    CHECK(t.hz == 7000.0F && t.n == 80000U);
}

static void t43_gate(void)
{
    aq_gate_t g;
    memset(&g, 0, sizeof(g));
    CHECK(!aq_gate_active(&g, 1000)); /* never played: open */
    aq_gate_begin(&g);
    CHECK(aq_gate_active(&g, 1000) && aq_gate_active(&g, 900000));
    aq_gate_end(&g, 5000);
    CHECK(aq_gate_active(&g, 5000) && aq_gate_active(&g, 5149));
    CHECK(!aq_gate_active(&g, 5150) && !aq_gate_active(&g, 9000));
    aq_gate_end(&g, 0xFFFFFFF0U); /* the millisecond counter wraps */
    CHECK(aq_gate_active(&g, 0xFFFFFFF0U + 100U) && !aq_gate_active(&g, 0xFFFFFFF0U + 150U));
    aq_gate_begin(&g); /* a new burst closes it at once */
    CHECK(aq_gate_active(&g, 0xFFFFFFF0U + 150U));
}

/* the detector does not hear a clap or a blow while the gate is closed or in the tail, and hears the next ones */
static void t43_gate_detector(void)
{
    aq_det_t  d;
    aq_gate_t g;
    int16_t   x[320];
    uint32_t  now = 1000;

    memset(&g, 0, sizeof(g));
    aq_det_cfg_default(&d.cfg);
    aq_det_init(&d);
    for (int i = 0; i < 100; i++, now += 20) {
        make_frame(x, 40.0F, 0, 0, 0);
        (void)aq_gate_frame(&g, &d, x, 320, now);
    }
    uint32_t frames0 = d.frames;
    /* a blow starts, the sound starts: the detector sees nothing more */
    for (int i = 0; i < 25; i++, now += 20) {
        make_frame(x, 40.0F, 1500.0F, 120.0F, 0);
        (void)aq_gate_frame(&g, &d, x, 320, now);
    }
    CHECK(d.blowing == 1 && d.blows == 1);
    aq_gate_begin(&g);
    uint32_t seen = d.frames;
    for (int i = 0; i < 90; i++, now += 20) { /* 1.8 s of playback: loud claps and a blow at the microphone */
        make_frame(x, 40.0F, i % 2 ? 1500.0F : 0.0F, 120.0F, i % 7 == 0 ? 12000.0F : 0.0F);
        CHECK(aq_gate_frame(&g, &d, x, 320, now) == 0);
    }
    CHECK(d.frames == seen && d.claps == 0 && d.blows == 1);
    aq_gate_end(&g, now);
    for (int i = 0; i < 7; i++, now += 20) { /* the 150 ms tail (7 frames of 20 ms = 140 ms) */
        make_frame(x, 40.0F, 0, 0, 12000.0F);
        CHECK(aq_gate_frame(&g, &d, x, 320, now) == 0);
    }
    CHECK(d.frames == seen && d.claps == 0);
    now += 20; /* 160 ms after the end: open, and the old blow state was cleared on the way */
    make_frame(x, 40.0F, 0, 0, 0);
    (void)aq_gate_frame(&g, &d, x, 320, now);
    CHECK(d.frames == seen + 1U && d.blowing == 0 && d.blow_since == 0U);
    now += 20;
    for (int i = 0; i < 60; i++, now += 20) {
        make_frame(x, 40.0F, 0, 0, 0);
        (void)aq_gate_frame(&g, &d, x, 320, now);
    }
    make_frame(x, 40.0F, 0, 0, 12000.0F);
    CHECK(aq_gate_frame(&g, &d, x, 320, now) == 1 && d.claps == 1); /* a clap after the sound counts again */
    now += 20;
    for (int i = 0; i < 40; i++, now += 20) {
        make_frame(x, 40.0F, 1500.0F, 120.0F, 0);
        (void)aq_gate_frame(&g, &d, x, 320, now);
    }
    CHECK(d.blowing == 1 && d.blows == 2);
    (void)frames0;
}

static void t43_menu(void)
{
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_menu_t     m;
    const char   *label;
    char          val[32];

    aq_settings_default(&s);
    CHECK(s.sfx_on == 1 && s.sfx_vol == AQ_SFX_VOL_DEF && AQ_SFX_VOL_DEF == 3);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_open(&m);
    /* both rows are in the second-level group "Sound", not in the first level */
    CHECK(aq_menu_goto(&m, AQM_SFX) && m.grp == AQM_GRP_SOUND && aq_menu_sel_item(&m) == AQM_SFX);
    CHECK(aq_menu_goto(&m, AQM_SFX_VOL) && m.grp == AQM_GRP_SOUND);
    aq_menu_close(&m);
    aq_menu_open(&m);
    for (int r = 0; r < aq_menu_count(&m); r++) {
        CHECK(aq_menu_item(&m, r) != AQM_SFX && aq_menu_item(&m, r) != AQM_SFX_VOL);
    }
    /* switch: turning it on plays a sample, turning it off does not */
    aq_menu_goto(&m, AQM_SFX);
    aq_menu_row(&m, AQM_SFX, NULL, &label, val, sizeof(val));
    CHECK(label != NULL && label[0] != '\0' && val[0] != '\0');
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* edit */
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(s.sfx_on == 0 && m.changed && m.req_sfx_test == 0);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(s.sfx_on == 1 && m.req_sfx_test == 1);
    m.req_sfx_test = 0;
    /* volume: 1..5, clamped, every change asks for a sample */
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* leave edit */
    aq_menu_goto(&m, AQM_SFX_VOL);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(s.sfx_vol == AQ_SFX_VOL_MAX && m.req_sfx_test == 1);
    aq_menu_row(&m, AQM_SFX_VOL, NULL, &label, val, sizeof(val));
    CHECK(strstr(val, "5/5") != NULL);
    for (int i = 0; i < 8; i++) {
        aq_menu_event(&m, AQ_EV_ENC_CCW);
    }
    CHECK(s.sfx_vol == 1);
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* leave edit */
    /* restore defaults brings back on / 3 */
    s.sfx_on  = 0;
    s.sfx_vol = 5;
    aq_menu_goto(&m, AQM_RESET);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(s.sfx_on == 1 && s.sfx_vol == AQ_SFX_VOL_DEF);
}

/* --bubble-wav <seed> <peak> <out.wav> <plan.txt>: the board's synthesis written out, for the comparison with the Python reference */
static int t43_dump(const char *seed, const char *peak, const char *wav, const char *plan)
{
    aq_bsnd_t b;

    aq_bsnd_start(&b, (uint32_t)strtoul(seed, NULL, 10), (float)atof(peak));
    uint32_t n = t43_render(&b, 320);
    FILE    *f = fopen(wav, "wb");
    FILE    *p = fopen(plan, "w");

    if (f == NULL || p == NULL) {
        return 1;
    }
    uint32_t hdr[11] = {0x46464952U, 36U + n * 2U, 0x45564157U, 0x20746D66U, 16U, 0x00010001U, 16000U, 32000U, 0x00100002U, 0x61746164U, n * 2U};
    fwrite(hdr, 4, 11, f);
    fwrite(s_t43_buf, 2, n, f);
    fclose(f);
    fprintf(p, "total %u peak %.6f\n", (unsigned)n, (double)atof(peak));
    for (uint32_t k = 0; k < b.count; k++) {
        const aq_bsnd_bub_t *u = &b.bub[k];
        fprintf(p, "bubble %u %u %.9g %.9g %.9g %.9g %.9g\n", (unsigned)u->start, (unsigned)u->n, (double)u->f0, (double)u->rise,
                (double)u->dur, (double)u->decay, (double)u->amp);
    }
    fclose(p);
    return 0;
}

static void test_043(void)
{
    t43_plan();
    t43_peak_length();
    t43_deterministic();
    t43_pitch();
    t43_tone();
    t43_gate();
    t43_gate_detector();
    t43_menu();
}
