/* Tests of the 0.2.4 whistle code (included by test_host.c): two tones (up or down, >= 15%, within 3 s of the end of the
 * first) or one glide (>= 30%, >= 250 ms), judged by the detector from synthetic sine frames. Uses tone_frame, quiet. */

/* a tone gliding hz0 -> hz1 over ms milliseconds (20 ms frames) */
static void code_tone(aq_det_t *d, uint32_t *now, float hz0, float hz1, int ms)
{
    int16_t x[320];
    int     n = ms / 20;

    for (int i = 0; i < n; i++, *now += 20) {
        float a = hz0 + (hz1 - hz0) * (float)i / (float)n, b = hz0 + (hz1 - hz0) * (float)(i + 1) / (float)n;
        tone_frame(x, 2500.0F, a, b, 40.0F);
        aq_det_frame(d, x, 320, *now);
    }
}

static void code_fresh(aq_det_t *d, uint32_t *now)
{
    aq_det_cfg_default(&d->cfg);
    aq_det_init(d);
    *now = 1000;
    quiet(d, now, 100);
}

/* number of accepted judgements of the given kind, and the last record */
static int code_oks(const aq_det_t *d, int kind)
{
    int n = 0;
    for (uint32_t i = 0; i < d->code_n && i < AQ_CODE_RING; i++) {
        n += d->code_ring[i].kind == kind && d->code_ring[i].reason == AQ_CODE_R_OK;
    }
    return n;
}

/* the last two-tone judgement (kind 1), or NULL */
static const aq_code_rec_t *code_last(const aq_det_t *d)
{
    for (uint32_t i = d->code_n; i > 0U && d->code_n - i < AQ_CODE_RING; i--) {
        if (d->code_ring[(i - 1U) % AQ_CODE_RING].kind == 1) {
            return &d->code_ring[(i - 1U) % AQ_CODE_RING];
        }
    }
    return NULL;
}

/* first tone, quiet gap, second tone: returns the reason of the last judgement (-1 = none) */
static int code_two(float f1, int ms1, int quiet_ms, float f2)
{
    aq_det_t d;
    uint32_t now;

    code_fresh(&d, &now);
    code_tone(&d, &now, f1, f1, ms1);
    quiet(&d, &now, quiet_ms / 20);
    code_tone(&d, &now, f2, f2, 500);
    quiet(&d, &now, 20);
    return code_last(&d) == NULL ? -1 : (int)code_last(&d)->reason;
}

static void test_code(void)
{
    aq_det_t d;
    uint32_t now;

    CHECK(code_two(2000, 500, 500, 2600) == AQ_CODE_R_OK);  /* up 30% */
    CHECK(code_two(2600, 500, 500, 2000) == AQ_CODE_R_OK);  /* down */
    CHECK(code_two(2000, 500, 500, 2400) == AQ_CODE_R_OK);  /* up 20% */
    CHECK(code_two(2000, 500, 500, 2200) == AQ_CODE_R_PITCH); /* 10% */
    CHECK(code_two(2200, 500, 500, 2000) == AQ_CODE_R_PITCH);
    CHECK(code_two(2000, 500, 2400, 2600) == AQ_CODE_R_OK); /* inside 3 s of the END of the first */
    CHECK(code_two(2000, 500, 3200, 2600) == AQ_CODE_R_GAP); /* outside */
    CHECK(code_two(2000, 1500, 1000, 2600) == AQ_CODE_R_OK); /* a long first whistle: the time runs from its end */
    CHECK(code_two(2000, 1500, 2400, 1600) == AQ_CODE_R_OK);

    /* the whistle event of an accepted second tone is still counted, the first one has no judgement */
    code_fresh(&d, &now);
    code_tone(&d, &now, 2000, 2000, 500);
    CHECK(code_last(&d) == NULL && d.whistles == 1);
    quiet(&d, &now, 25);
    code_tone(&d, &now, 2600, 2600, 500);
    CHECK(code_last(&d) != NULL && d.whistles == 2 && fabsf(code_last(&d)->hz1 - 2000.0F) < 60.0F);
    CHECK(code_last(&d)->gap_ms >= 400U && code_last(&d)->gap_ms < 800U);
    quiet(&d, &now, 25);
    /* the code is used up: a third tone does not pair with the second */
    code_tone(&d, &now, 2000, 2000, 500);
    CHECK(code_oks(&d, 1) == 1);

    /* one glide */
    code_fresh(&d, &now);
    code_tone(&d, &now, 1500, 2300, 600); /* +53% */
    quiet(&d, &now, 20);
    CHECK(code_oks(&d, 2) == 1 && d.whistles == 1);
    code_fresh(&d, &now);
    code_tone(&d, &now, 2300, 1500, 600); /* down */
    quiet(&d, &now, 20);
    CHECK(code_oks(&d, 2) == 1);
    code_fresh(&d, &now);
    code_tone(&d, &now, 1500, 1800, 600); /* only +20% */
    quiet(&d, &now, 20);
    CHECK(code_oks(&d, 2) == 0 && d.code_n == 1U && d.code_ring[0].kind == 2 && d.code_ring[0].reason == AQ_CODE_R_PITCH);
    code_fresh(&d, &now);
    code_tone(&d, &now, 1500, 2300, 220); /* big glide but under 250 ms */
    quiet(&d, &now, 20);
    CHECK(code_oks(&d, 2) == 0);
    code_fresh(&d, &now);
    code_tone(&d, &now, 1500, 2300, 800); /* a slow glide is one tone, never split by the pitch tolerance */
    quiet(&d, &now, 20);
    CHECK(d.whistles == 1 && code_oks(&d, 2) == 1);

    /* a glide is not the first half of a two-tone code */
    code_fresh(&d, &now);
    code_tone(&d, &now, 1500, 2300, 600);
    quiet(&d, &now, 25);
    code_tone(&d, &now, 3000, 3000, 500);
    CHECK(code_oks(&d, 1) == 0);

    /* a ghost already on screen refuses a second start (the main loop reports reason=active) */
    {
        aq_kiro_t k;
        aq_kiro_init(&k, 7U);
        CHECK(aq_kiro_start(&k, 1000U) == 1 && aq_kiro_start(&k, 2000U) == 0);
    }
}

/* the whistle-code line at the bottom of the menu: hint, waiting, triggered, not triggered with the reason */
static void test_code_menu(void)
{
    aq_live_t l = {0};
    char      b[96];

    g_aq_lang = AQ_LANG_EN;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 0 && strstr(b, "two different") != NULL);
    l.code_state = AQ_CS_WAIT; l.code_wait_hz = 2000; l.code_wait_ms = 2150;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 1 && strstr(b, "2000 Hz") != NULL && strstr(b, "2.1 s") != NULL);
    l.code_state = AQ_CS_RESULT; l.code_hz1 = 2000; l.code_hz2 = 2600; l.code_gap_ms = 820; l.code_ok = 1; l.code_reason = AQ_CV_OK;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 2 && strstr(b, "2000->2600Hz +30% 0.8s TRIGGERED") != NULL);
    l.code_ok = 0; l.code_gap_ms = 41234; l.code_reason = AQ_CV_GAP; /* huge gap: no number, only ">3s"; raw ms stays on serial */
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 3 && strstr(b, ">3s") != NULL && strstr(b, "41") == NULL);
    l.code_ok = 1; l.code_gap_ms = 820; l.code_reason = AQ_CV_OK;
    l.code_ok = 0; l.code_hz2 = 1700; l.code_reason = AQ_CV_PITCH; /* down: relative to the lower pitch, the sign follows the direction */
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 3 && strstr(b, "-17%") != NULL && strstr(b, "pitch change small") != NULL);
    const char *want_en[6] = {"ok", "gap > 3 s", "pitch change small", "code off", "sound off", "ghost on screen"};
    const char *want_zh[6] = {"成功", "间隔太长", "音高差不够", "暗号已关", "声音已关", "小鬼已在屏"};
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        for (int r = 1; r < 6; r++) {
            l.code_reason = r;
            CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 3 && strstr(b, lang ? want_en[r] : want_zh[r]) != NULL);
        }
    }
    g_aq_lang = AQ_LANG_ZH;
    l.code_state = AQ_CS_NONE;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 0 && strstr(b, "口哨暗号") != NULL);
}

/* host screenshots of the menu with the code line: waiting, triggered, not triggered; both languages */
static void shots_024(const char *dir)
{
    static uint16_t fb[AQ_W * AQ_H];
    aq_world_t      w;
    aq_view_t       v  = {0};
    aq_ui_view_t    uv = {0};
    aq_menu_t       m;
    aq_settings_t   s;
    aq_det_cfg_t    det;
    aq_ble_cfg_t    ble;
    aq_live_t       live = {0};
    char            nm[64];
    const char     *names[4] = {"wait", "ok", "no", "tone"};

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_world_init(&w, 3);
    step_n(&w, 20 * 8);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    uv.toast    = -1;
    uv.menu     = &m;
    uv.live     = &live;
    snprintf(uv.clock, sizeof(uv.clock), "12:30");
    uv.clock_show = 1;
    aq_menu_open(&m);
    aq_menu_goto(&m, AQM_EGG_WHIS);
    live.rms = 700.0F; live.nf = 40.0F; live.hf = 0.12F; live.rssi = -127;
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        for (int k = 0; k < 4; k++) {
            live.code_state = k == 0 ? AQ_CS_WAIT : (k == 3 ? AQ_CS_TONE : AQ_CS_RESULT);
            live.code_run_ms = 140; live.code_need_ms = 200;
            live.code_wait_hz = 2000; live.code_wait_ms = 2150;
            live.code_hz1 = k == 1 ? 2000 : 2000; live.code_hz2 = k == 1 ? 2600 : 2200; live.code_gap_ms = 820;
            live.code_ok = k == 1; live.code_reason = k == 1 ? AQ_CV_OK : AQ_CV_PITCH;
            aq_render_frame(fb, &w, &v);
            aq_ui_draw(fb, &uv);
            snprintf(nm, sizeof(nm), "code_%s_%s", names[k], lang ? "en" : "zh");
            write_ppm(dir, nm, fb);
        }
        /* 0.2.7 comparison shots: short numbers, long numbers (+ whistle pitch slot), huge gap between the two notes */
        static const char *cmp_names[3] = {"cmp_short", "cmp_long", "cmp_biggap"};
        for (int k = 0; k < 3; k++) {
            live.rms = k == 0 ? 3.0F : 9999.0F; live.nf = k == 0 ? 12.0F : 9999.0F; live.hf = k == 0 ? 0.02F : 1.0F;
            live.whis_conf = k == 1 ? 0.9F : 0.0F; live.whis_hz = 2000.0F; live.whis_lit = k == 1;
            live.code_state = AQ_CS_RESULT; live.code_hz1 = 2000; live.code_hz2 = 2200;
            live.code_gap_ms = k == 0 ? 820 : (k == 1 ? 2999 : 41234);
            live.code_ok = 0; live.code_reason = k == 2 ? AQ_CV_GAP : AQ_CV_PITCH;
            aq_render_frame(fb, &w, &v);
            aq_ui_draw(fb, &uv);
            snprintf(nm, sizeof(nm), "%s_%s", cmp_names[k], lang ? "en" : "zh");
            write_ppm(dir, nm, fb);
        }
        live.whis_conf = 0.0F; live.whis_lit = 0; live.rms = 700.0F; live.nf = 40.0F; live.hf = 0.12F;
    }
    g_aq_lang = AQ_LANG_ZH;
}

/* a tone with a pitch and an amplitude track (rms values of the board log are turned into amplitudes by x 1.414) */
static void log_tone(aq_det_t *d, uint32_t *now, float hz0, float hz1, float rms0, float rms1, int ms)
{
    int16_t x[320];
    int     n = ms / 20;

    for (int i = 0; i < n; i++, *now += 20) {
        float t0 = (float)i / (float)n, t1 = (float)(i + 1) / (float)n;
        tone_frame(x, 1.414F * (rms0 + (rms1 - rms0) * t0), hz0 + (hz1 - hz0) * t0, hz0 + (hz1 - hz0) * t1, 40.0F);
        aq_det_frame(d, x, 320, *now);
    }
}

/* the six attempts of the 0.2.3 board log (2026-12-04): rms, pitch and the ~140 Hz drift inside a tone as logged */
static void test_board_log(void)
{
    aq_det_t d;
    uint32_t now;

    for (int a = 1; a <= 6; a++) {
        code_fresh(&d, &now);
        switch (a) {
        case 1: log_tone(&d, &now, 951, 913, 463, 331, 400); quiet(&d, &now, 20); log_tone(&d, &now, 1548, 1559, 3015, 651, 400); break;
        case 2: log_tone(&d, &now, 1001, 994, 1130, 700, 300); quiet(&d, &now, 30); log_tone(&d, &now, 1649, 1678, 3580, 280, 400); break;
        case 3: log_tone(&d, &now, 996, 995, 853, 600, 300); quiet(&d, &now, 30); log_tone(&d, &now, 1547, 1688, 986, 941, 400); break;
        case 4: log_tone(&d, &now, 1229, 1877, 1749, 326, 400); break;
        case 5: log_tone(&d, &now, 1422, 1940, 2345, 280, 400); break;
        default: log_tone(&d, &now, 1132, 1649, 1994, 4227, 400); break;
        }
        quiet(&d, &now, 25);
        CHECK(d.whistles == (a <= 3 ? 2U : 1U));
        CHECK(code_oks(&d, a <= 3 ? 1 : 2) == 1);
    }
}

/* claps, a blow and loud white noise are never whistles (whis_ms is 200 ms now) */
static void test_code_false(void)
{
    aq_det_t d;
    int16_t  x[320];
    uint32_t now;
    float    lp = 0.0F;

    code_fresh(&d, &now);
    for (int c = 0; c < 6; c++) { /* a clap: one loud broadband frame, a decaying tail */
        for (int i = 0; i < 30; i++, now += 20) {
            make_frame(x, 40.0F, 0, 0, i == 0 ? 9000.0F : (i < 8 ? 9000.0F / (float)(1 << (i < 6 ? i : 6)) : 0.0F));
            aq_det_frame(&d, x, 320, now);
        }
    }
    CHECK(d.whistles == 0 && d.claps >= 3);
    code_fresh(&d, &now);
    for (int i = 0; i < 75; i++, now += 20) { /* 1.5 s of loud white noise */
        make_frame(x, 3000.0F, 0, 0, 0);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == 0 && d.code_n == 0U);
    code_fresh(&d, &now);
    for (int i = 0; i < 100; i++, now += 20) { /* a 2 s blow: low-pass noise */
        for (int k = 0; k < 320; k++) {
            lp += 0.08F * (rnd() * 6000.0F - lp);
            x[k] = (int16_t)(lp * 3.0F + 300.0F);
        }
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == 0 && d.code_n == 0U && d.blows >= 1);
}

/* the menu line for a tone that has not (yet) become a whistle */
static void test_code_menu_tone(void)
{
    aq_live_t l = {0};
    char      b[96];

    g_aq_lang = AQ_LANG_EN;
    l.code_state = AQ_CS_TONE; l.code_run_ms = 140; l.code_need_ms = 200;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 4 && strstr(b, "0.1 / 0.2 s") != NULL);
    l.code_state = AQ_CS_SHORT; l.code_run_ms = 160;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 4 && strstr(b, "too short: 0.2 / 0.2 s") != NULL);
    g_aq_lang = AQ_LANG_ZH;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 4 && strstr(b, "音调太短：0.2 / 0.2 s") != NULL);
    l.code_state = AQ_CS_TONE;
    CHECK(aq_menu_code_line(&l, b, sizeof(b)) == 4 && strstr(b, "听到音调") != NULL);
}
