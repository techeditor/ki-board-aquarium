/* 0.4.1: the ambient light cue of the Kiro Crew slots: error is red and first, waiting slots take turns in their theme colour.
 * Uses crew_state (test_030), the RAM flash and pack helpers of test_040. */

#ifndef AQ_LED_MAX
#define AQ_LED_MAX 40U /* the value of aq_leds.h (that header needs the SDK, so the host test repeats it) */
#endif

static void t41_setup(aq_crew_t *c, aq_crew_fx_t *fx, aq_world_t *w)
{
    aq_world_init(w, 5);
    aq_crew_init(c);
    aq_crew_enable(c, 1);
    aq_crew_fx_init(fx);
    crew_state(c, 1000, 0, "idle", "a", "", 1);
    aq_crew_fx_step(fx, c, 1000, w, 0.05F);
}

/* the slot whose cue colour the light shows now: the one whose LED colour equals rgb, -1 = none */
static int t41_slot_of(const float rgb[3])
{
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        float want[3];
        aq_led_slot_rgb(aq_crew_fx_slot_rgb(i), AQ_LED_CUE_PEAK, want);
        if (fabsf(want[0] - rgb[0]) < 0.01F && fabsf(want[1] - rgb[1]) < 0.01F && fabsf(want[2] - rgb[2]) < 0.01F) {
            return i;
        }
    }
    return -1;
}

static void test_041_cue(void)
{
    aq_crew_t    c;
    aq_crew_fx_t fx;
    aq_world_t   w;
    float        rgb[3];
    uint32_t     now = 2000;

    CHECK(aq_theme_init(malloc) == AQ_TH_OK);
    t41_setup(&c, &fx, &w);
    CHECK(aq_crew_fx_led(&fx, &c, now, rgb) == 0.0F); /* nothing waits */

    /* one waiting slot: its colour, breathing */
    crew_state(&c, now, 2, "waiting", "a", "", 2);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    CHECK(aq_crew_fx_led(&fx, &c, now, rgb) > 0.0F && t41_slot_of(rgb) == 2);

    /* three waiting slots 1, 2, 4: each for AQ_CREW_LED_SLOT_MS in slot order, then around again */
    crew_state(&c, now, 1, "waiting", "b", "", 3);
    crew_state(&c, now, 4, "waiting", "c", "", 4);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    uint32_t t0 = (now / (3U * AQ_CREW_LED_SLOT_MS) + 1U) * 3U * AQ_CREW_LED_SLOT_MS; /* a turn boundary */
    const int order[3] = {1, 2, 4};
    for (int turn = 0; turn < 6; turn++) {
        for (uint32_t ms = 100; ms < AQ_CREW_LED_SLOT_MS; ms += 300) { /* inside one turn the colour does not change */
            float wgt = aq_crew_fx_led(&fx, &c, t0 + (uint32_t)turn * AQ_CREW_LED_SLOT_MS + ms, rgb);
            CHECK(wgt > 0.0F && wgt <= 1.0F && t41_slot_of(rgb) == order[turn % 3]);
        }
    }
    /* the light swells and fades in each turn: dark at the turn's edges, bright in the middle */
    float edge = aq_crew_fx_led(&fx, &c, t0 + 1, rgb), mid = aq_crew_fx_led(&fx, &c, t0 + AQ_CREW_LED_SLOT_MS / 2U, rgb);
    CHECK(edge < 0.2F && mid > 0.8F);

    /* "got it" acknowledges one slot at a time (the one on the label): it leaves the rotation */
    char out[400];
    int  shown = aq_crew_focus(&c, now, NULL, NULL, NULL);
    CHECK(shown >= 0 && aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0);
    int left = 0, seen[AQ_CREW_SLOTS] = {0};
    for (uint32_t ms = 0; ms < 6U * AQ_CREW_LED_SLOT_MS; ms += 100U) {
        if (aq_crew_fx_led(&fx, &c, t0 + ms, rgb) > 0.0F) {
            int s = t41_slot_of(rgb);
            CHECK(s >= 0 && s != shown);
            if (!seen[s]) {
                seen[s] = 1;
                left++;
            }
        }
    }
    CHECK(left == 2);
    (void)aq_crew_ack(&c, now, "knob", out, sizeof(out));
    (void)aq_crew_ack(&c, now, "knob", out, sizeof(out));
    CHECK(aq_crew_fx_led(&fx, &c, t0, rgb) == 0.0F); /* all acknowledged: no cue */

    /* error beats waiting: red, fixed, whatever the theme says; it stays while unacknowledged and the waiting slots come back after "got it" */
    crew_state(&c, now, 1, "waiting", "b", "", 5);
    crew_state(&c, now, 3, "error", "e", "", 6);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    float seen_on = 0.0F;
    for (uint32_t ms = 0; ms < 3000U; ms += 50U) {
        float wgt = aq_crew_fx_led(&fx, &c, t0 + ms, rgb);
        CHECK(wgt > 0.0F && rgb[0] == 70.0F && rgb[1] == 0.0F && rgb[2] == 0.0F);
        seen_on = wgt > seen_on ? wgt : seen_on;
    }
    CHECK(seen_on > 0.85F);
    (void)aq_crew_ack(&c, now, "whistle", out, sizeof(out)); /* the label shows the error first (it came last) */
    int guard = 0;
    while (aq_crew_alerts(&c, now) > 0 && guard++ < 6) {
        float wgt = aq_crew_fx_led(&fx, &c, t0, rgb);
        CHECK(wgt > 0.0F);
        if (rgb[1] != 0.0F || rgb[0] != 70.0F) { /* no error left: the waiting slot's colour */
            CHECK(t41_slot_of(rgb) == 1);
            break;
        }
        (void)aq_crew_ack(&c, now, "whistle", out, sizeof(out));
    }
}

/* the colour of the light follows the theme: a pack with other slot colours in slot 0 changes the cue */
static void test_041_theme(void)
{
    uint32_t n = aq_theme_builtin_len;
    uint8_t *p = (uint8_t *)malloc(n);
    uint32_t params_off = 0;
    float    before[3], after[3], want[3];
    aq_crew_t    c;
    aq_crew_fx_t fx;
    aq_world_t   w;

    memcpy(p, t40_pack(), n);
    for (uint32_t i = 0; i < 16; i++) {
        const uint8_t *d = p + AQ_THEME_HDR + i * 16U;
        if (d[0] == 8U) {
            memcpy(&params_off, d + 4, 4);
        }
    }
    CHECK(params_off != 0U);
    p[params_off] = 20; /* slot 0: a teal-blue instead of orange */
    p[params_off + 1] = 100;
    p[params_off + 2] = 255;
    t40_fix_crc(p, n);
    t40_flash_reset();
    t40_put_pack(1, p, n);
    free(p);

    t41_setup(&c, &fx, &w);
    CHECK(aq_theme_use_builtin() == AQ_TH_OK);
    crew_state(&c, 2000, 0, "waiting", "a", "", 2);
    aq_crew_fx_step(&fx, &c, 2000, &w, 0.05F);
    CHECK(aq_crew_fx_led(&fx, &c, 2000, before) > 0.0F && before[0] > before[2]); /* orange: red strongest */
    CHECK(aq_theme_use_slot(1, t40_rd) == AQ_TH_OK);
    CHECK(aq_crew_fx_led(&fx, &c, 2000, after) > 0.0F && after[2] > after[0] && after[2] == AQ_LED_CUE_PEAK);
    aq_led_slot_rgb(aq_crew_fx_slot_rgb(0), AQ_LED_CUE_PEAK, want);
    CHECK(want[0] == after[0] && want[1] == after[1] && want[2] == after[2]);
    CHECK(aq_theme_use_builtin() == AQ_TH_OK);
}

/* the six colours on the LED: gamma decoded, strongest channel at the cap, hue kept, and still easy to tell apart */
static void test_041_colours(void)
{
    float out[AQ_CREW_SLOTS][3];
    float mind = 9.0F;

    CHECK(aq_theme_use_builtin() == AQ_TH_OK);
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        aq_led_slot_rgb(aq_crew_fx_slot_rgb(i), (float)AQ_LED_MAX, out[i]);
        float m = fmaxf(out[i][0], fmaxf(out[i][1], out[i][2]));
        CHECK(fabsf(m - (float)AQ_LED_MAX) < 0.001F);
    }
    /* the numbers of the report (docs/user-guide.md section 15) */
    static const int want[AQ_CREW_SLOTS][3] = {{40, 12, 2}, {1, 9, 40}, {21, 40, 5}, {40, 7, 27}, {2, 40, 26}, {13, 8, 40}};
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        for (int k = 0; k < 3; k++) {
            CHECK((int)(out[i][k] + 0.5F) == want[i][k]);
        }
    }
    for (int i = 0; i < AQ_CREW_SLOTS; i++) { /* distance of the chromaticities (r, g, b shares) */
        for (int j = i + 1; j < AQ_CREW_SLOTS; j++) {
            float si = out[i][0] + out[i][1] + out[i][2], sj = out[j][0] + out[j][1] + out[j][2], d2 = 0.0F;
            for (int k = 0; k < 3; k++) {
                float d = out[i][k] / si - out[j][k] / sj;
                d2 += d * d;
            }
            mind = fminf(mind, sqrtf(d2));
        }
    }
    CHECK(mind > 0.2F);
    /* a plain 8-bit scale for comparison: closer together (that is why the gamma step is there) */
    float plain[AQ_CREW_SLOTS][3], pmin = 9.0F;
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        const uint8_t *s = aq_crew_fx_slot_rgb(i);
        for (int k = 0; k < 3; k++) {
            plain[i][k] = (float)s[k] * (float)AQ_LED_MAX / (float)(s[0] > s[1] ? (s[0] > s[2] ? s[0] : s[2]) : (s[1] > s[2] ? s[1] : s[2]));
        }
    }
    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        for (int j = i + 1; j < AQ_CREW_SLOTS; j++) {
            float si = plain[i][0] + plain[i][1] + plain[i][2], sj = plain[j][0] + plain[j][1] + plain[j][2], d2 = 0.0F;
            for (int k = 0; k < 3; k++) {
                float d = plain[i][k] / si - plain[j][k] / sj;
                d2 += d * d;
            }
            pmin = fminf(pmin, sqrtf(d2));
        }
    }
    CHECK(mind > pmin);
}

static void test_041(void)
{
    test_041_cue();
    test_041_theme();
    test_041_colours();
}
