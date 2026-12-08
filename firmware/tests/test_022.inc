/* Tests and screenshots of the 0.2.2 parts (included by test_host.c): whistle, blow, clock, unknown save, text and font,
 * menu, Kiro ghost. Uses CHECK, rnd, make_frame, write_ppm and step_n of test_host.c. */

static float s_ph2;

/* one 20 ms frame of a tone with a pitch ramp (hz0 -> hz1 over the frame), noise and a DC offset */
static void tone_frame(int16_t *x, float amp, float hz0, float hz1, float noise)
{
    for (int i = 0; i < 320; i++) {
        float hz = hz0 + (hz1 - hz0) * (float)i / 320.0F;
        s_ph2 += 6.2831853F * hz / 16000.0F;
        x[i] = (int16_t)(amp * sinf(s_ph2) + rnd() * 2.0F * noise + 300.0F);
    }
}

static void quiet(aq_det_t *d, uint32_t *now, int frames)
{
    int16_t x[320];
    for (int i = 0; i < frames; i++, *now += 20) {
        make_frame(x, 40.0F, 0, 0, 0);
        aq_det_frame(d, x, 320, *now);
    }
}

static void test_whistle(void)
{
    aq_det_t d;
    int16_t  x[320];
    uint32_t now = 1000, w0;

    aq_det_cfg_default(&d.cfg);
    aq_det_init(&d);
    quiet(&d, &now, 100);
    /* a pure 2000 Hz whistle with a soft start: one event, pitch near 2000, never a clap, never a blow */
    for (int i = 0; i < 30; i++, now += 20) {
        tone_frame(x, i == 0 ? 600.0F : 2500.0F, 2000.0F, 2000.0F, 40.0F);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == 1);
    CHECK(fabsf(d.whis_fired_hz - 2000.0F) < 60.0F);
    CHECK(d.claps == 0 && d.blows == 0);
    quiet(&d, &now, 20);
    /* a second whistle right after (no detector cooldown; the main loop applies the feeding cooldown): 3200 Hz */
    for (int i = 0; i < 25; i++, now += 20) {
        tone_frame(x, 2500.0F, 3200.0F, 3200.0F, 40.0F);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == 2 && d.whis_fired_hz > 3100.0F && d.whis_fired_hz < 3300.0F);
    quiet(&d, &now, 20);
    /* a slow glide 1500 -> 2300 Hz over 0.8 s is still one whistle */
    w0 = d.whistles;
    for (int i = 0; i < 40; i++, now += 20) {
        float f0 = 1500.0F + 20.0F * (float)i;
        tone_frame(x, 2500.0F, f0, f0 + 20.0F, 40.0F);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == w0 + 1);
    quiet(&d, &now, 20);
    /* a warble jumping between 1000 and 3000 Hz every 100 ms is not a whistle */
    w0 = d.whistles;
    for (int i = 0; i < 60; i++, now += 20) {
        float f = (i / 5) % 2 ? 3000.0F : 1000.0F;
        tone_frame(x, 2500.0F, f, f, 40.0F);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == w0);
    quiet(&d, &now, 20);
    /* a 150 ms chirp is too short */
    for (int i = 0; i < 8; i++, now += 20) {
        tone_frame(x, 2500.0F, 2500.0F, 2500.0F, 40.0F);
        aq_det_frame(&d, x, 320, now);
    }
    quiet(&d, &now, 20);
    CHECK(d.whistles == w0);
    /* loud white noise: neither whistle nor blow */
    for (int i = 0; i < 60; i++, now += 20) {
        make_frame(x, 3000.0F, 0, 0, 0);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == w0 && d.blows == 0);
    quiet(&d, &now, 40);
    /* speech-like: 100..170 Hz voice with harmonics 1/k up to 4 kHz, pitch changing every 80 ms, for 1.2 s */
    float ph = 0.0F;
    for (int i = 0; i < 60; i++, now += 20) {
        float f0 = 100.0F + 70.0F * (float)((i / 4) % 3) / 2.0F;
        for (int n = 0; n < 320; n++) {
            ph += 6.2831853F * f0 / 16000.0F;
            float v = 0.0F;
            for (int k = 1; k <= 30; k++) {
                v += sinf((float)k * ph) / (float)k;
            }
            x[n] = (int16_t)(v * 900.0F + rnd() * 80.0F + 300.0F);
        }
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == w0);
    quiet(&d, &now, 20);
    /* the whistle switch: off = no event */
    d.cfg.whis_on = 0;
    uint32_t c0   = d.claps;
    for (int i = 0; i < 30; i++, now += 20) {
        tone_frame(x, 2500.0F, 2000.0F, 2000.0F, 40.0F);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.whistles == w0 && d.claps == c0);
}

/* low-passed noise: a blow on a microphone is low-frequency and large */
static void blow_frame(int16_t *x, float amp, int clipit)
{
    static float lp;
    for (int i = 0; i < 320; i++) {
        lp += 0.12F * (rnd() * 2.0F - lp);
        float v = lp * amp * 4.0F + 300.0F;
        x[i]    = (int16_t)(clipit ? (v > 32000.0F ? 32767.0F : (v < -32000.0F ? -32768.0F : v)) : v);
    }
}

static void test_blow(void)
{
    aq_det_t d;
    int16_t  x[320];
    uint32_t now = 1000;

    aq_det_cfg_default(&d.cfg);
    aq_det_init(&d);
    quiet(&d, &now, 100);
    float nf0 = d.nf;
    /* a blow at moderate level: detected within 0.4 s, kept for 5 s, and the noise floor is not raised by it */
    for (int i = 0; i < 25; i++, now += 20) {
        blow_frame(x, 500.0F, 0);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.last_rms > 150.0F);
    CHECK(d.blowing == 1 && d.blows == 1);
    for (int i = 0; i < 250; i++, now += 20) {
        blow_frame(x, 500.0F, 0);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.blowing == 1 && d.blows == 1);
    CHECK(d.nf < nf0 * 1.5F + 5.0F);
    quiet(&d, &now, 20);
    CHECK(d.blowing == 0);
    /* a clipping blow */
    for (int i = 0; i < 30; i++, now += 20) {
        blow_frame(x, 40000.0F, 1);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.blowing == 1 && d.blows == 2);
    quiet(&d, &now, 30);
    /* a quiet breath below the threshold does nothing */
    uint32_t bl = d.blows;
    for (int i = 0; i < 40; i++, now += 20) {
        blow_frame(x, 20.0F, 0);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.blows == bl);
    /* the menu sensitivity levels map both ways */
    for (int l = 1; l <= 10; l++) {
        aq_det_set_clap_level(&d.cfg, l);
        aq_det_set_blow_level(&d.cfg, l);
        aq_det_set_whis_level(&d.cfg, l);
        CHECK(aq_det_clap_level(&d.cfg) == l && aq_det_blow_level(&d.cfg) == l && aq_det_whis_level(&d.cfg) == l);
    }
}

static void test_clock(void)
{
    aq_tm_t  tm;
    uint32_t u = aq_clock_from_civil(2026, 12, 4, 12, 30, 480);

    aq_clock_local(u, 480, &tm);
    CHECK(tm.year == 2026 && tm.mon == 12 && tm.day == 4 && tm.hour == 12 && tm.min == 30 && tm.wday == 5); /* a Friday */
    aq_clock_local(u, -330, &tm); /* UTC-5:30 */
    CHECK(tm.day == 3 && tm.hour == 23 && tm.min == 0);
    aq_clock_local(aq_clock_from_civil(2028, 2, 29, 23, 59, 0), 0, &tm);
    CHECK(tm.mon == 2 && tm.day == 29 && aq_clock_days_in_month(2028, 2) == 29 && aq_clock_days_in_month(2026, 2) == 28);
    CHECK(aq_clock_is_night(19 * 60, 7 * 60, 19 * 60) && aq_clock_is_night(3 * 60, 7 * 60, 19 * 60));
    CHECK(!aq_clock_is_night(7 * 60, 7 * 60, 19 * 60) && !aq_clock_is_night(12 * 60, 7 * 60, 19 * 60));
    CHECK(aq_clock_is_night(23 * 60, 6 * 60, 22 * 60) && !aq_clock_is_night(12 * 60, 6 * 60, 22 * 60));
    CHECK(aq_clock_is_night(12 * 60, 20 * 60, 6 * 60) == 1 && aq_clock_is_night(2 * 60, 20 * 60, 6 * 60) == 0); /* dusk 06:00, dawn 20:00 */
    /* the clock keeps time from the 32-bit tick, also across its wrap */
    aq_clock_set(u, 0xFFFFFC00U, AQ_TIME_MANUAL);
    aq_clock_tick(0xFFFFFC00U);
    for (uint32_t k = 1; k <= 20; k++) {
        aq_clock_tick(0xFFFFFC00U + 100U * k); /* 2000 ms, across the 32-bit wrap */
    }
    CHECK(aq_clock_utc() == u + 2U); /* 2000 ms */
    CHECK(aq_clock_source() == AQ_TIME_MANUAL && aq_clock_last_net_sync() == 0U);
    aq_clock_set(u + 100U, 5000U, AQ_TIME_NET);
    CHECK(aq_clock_source() == AQ_TIME_NET && aq_clock_last_net_sync() == u + 100U);
}

static void test_save_unknown(void)
{
    aq_save_t    n;
    aq_ble_cfg_t b;

    /* a save in an unknown layout (an older "AQS1" record, random bytes, erased flash) is not valid: the caller uses the defaults */
    memset(&n, 0, sizeof(n));
    CHECK(!aq_save_valid(&n));
    n.magic = 0x31535141U; /* "AQS1" */
    n.crc   = aq_crc32(&n, (uint32_t)offsetof(aq_save_t, crc));
    CHECK(!aq_save_valid(&n));
    memset(&n, 0xFF, sizeof(n));
    CHECK(!aq_save_valid(&n));
    aq_save_seal(&n);
    CHECK(aq_save_valid(&n));
    aq_ble_cfg_default(&b);
    CHECK(b.rssi_thr == -55 && b.hold_ms == 500 && b.gap_ms == 1000 && b.cool_ms == 10000);
}

static int count_conv(const char *s)
{
    int n = 0;
    for (; *s; s++) {
        if (*s == '%') {
            if (s[1] == '%') {
                s++;
            } else {
                n++;
            }
        }
    }
    return n;
}

static void test_text_font(void)
{
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        for (int id = 0; id < AQT_COUNT; id++) {
            const char *s = aq_tr(id);
            CHECK(s[0] != '\0');
            for (const unsigned char *p = (const unsigned char *)s; *p;) {
                uint32_t cp  = *p;
                int      len = 1;
                if (cp >= 0xE0U) {
                    cp  = ((cp & 0x0FU) << 12) | ((p[1] & 0x3FU) << 6) | (p[2] & 0x3FU);
                    len = 3;
                } else if (cp >= 0xC0U) {
                    cp  = ((cp & 0x1FU) << 6) | (p[1] & 0x3FU);
                    len = 2;
                }
                int w;
                if (aq_font12_find(cp, &w) == NULL) {
                    printf("missing glyph U+%04X in string %d\n", (unsigned)cp, id);
                    s_fail++;
                }
                p += len;
            }
        }
    }
    for (int id = 0; id < AQT_COUNT; id++) { /* both languages use the same printf conversions */
        g_aq_lang = AQ_LANG_ZH;
        int a     = count_conv(aq_tr(id));
        g_aq_lang = AQ_LANG_EN;
        CHECK(a == count_conv(aq_tr(id)));
    }
    g_aq_lang = AQ_LANG_ZH;
}

static void test_menu(void)
{
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_menu_t     m;
    aq_live_t     live = {0};
    const char   *label;
    char          val[64];
    aq_tm_t       now = {2026, 12, 4, 12, 30, 0, 5};

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    CHECK(aq_menu_event(&m, AQ_EV_ENC_CW) == 0); /* closed: not used */
    aq_menu_open(&m);
    live.rssi = -52;
    for (int lang = 0; lang < 2; lang++) { /* every row has a label and a value text in both languages */
        g_aq_lang = (uint8_t)lang;
        for (int i = 0; i < AQM_COUNT; i++) {
            aq_menu_row(&m, i, &live, &label, val, sizeof(val));
            CHECK(label[0] != '\0');
            CHECK(val[0] != '\0' || i == AQM_RESET || i == AQM_BACK || i == AQM_UP);
        }
    }
    g_aq_lang = AQ_LANG_ZH;
    aq_menu_event(&m, AQ_EV_ENC_CCW); /* selection wraps and the window follows */
    CHECK(m.sel == aq_menu_count(&m) - 1 && aq_menu_sel_item(&m) == AQM_BACK && m.top == aq_menu_count(&m) - AQM_VISIBLE);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(m.sel == 0 && m.top == 0);
    aq_menu_goto(&m, AQM_LANG);
    CHECK(m.grp == AQM_GRP_SYS);
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* edit the language */
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(g_aq_lang == AQ_LANG_EN && m.changed == 1);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(!m.editing);
    g_aq_lang = AQ_LANG_ZH;
    m.changed = 0;
    aq_menu_goto(&m, AQM_BLOW);
    CHECK(aq_menu_sel_item(&m) == AQM_BLOW && m.grp == AQM_GRP_SOUND);
    int l0 = aq_det_blow_level(&det);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(aq_det_blow_level(&det) == l0 + 2 && m.changed);
    live.nf = 40.0F;
    CHECK(aq_menu_threshold(&m, &live) == det.blow_min);
    aq_menu_event(&m, AQ_EV_ENC_LONG); /* a long press leaves, also while editing */
    CHECK(!m.open);
    aq_menu_open(&m); /* the phone limit row shows the live RSSI */
    aq_menu_row(&m, AQM_PH_THR, &live, &label, val, sizeof(val));
    CHECK(strstr(val, "-52") != NULL && strstr(val, "-55") != NULL);
    /* set the time by hand: year, month, day, hour, minute, confirm */
    aq_menu_set_now(&m, 1, &now);
    aq_menu_goto(&m, AQM_SETT);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW); /* year 2027 */
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW); /* month 12 -> 1 (wraps) */
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* day unchanged */
    aq_menu_event(&m, AQ_EV_ENC_CCW);   /* hour 11 */
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW);    /* minute 31 */
    CHECK(!m.req_settime);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(m.req_settime && m.settime_utc == aq_clock_from_civil(2027, 1, 4, 11, 31, s.tz_min));
    s.dn_auto = 0; /* restore defaults needs a second press; turning cancels */
    aq_menu_goto(&m, AQM_RESET);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(s.dn_auto == 0 && !m.editing);
    aq_menu_goto(&m, AQM_RESET);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(s.dn_auto == 1 && m.req_defaults && ble.rssi_thr == -55);
    aq_menu_event(&m, AQ_EV_K6);
    CHECK(!m.open);
    { /* 0.3.2: pressing the last row "Back to aquarium" leaves exactly like a long press (same menu, settings and save flag) */
        aq_menu_t     m2 = m;
        aq_settings_t s2 = s;
        aq_menu_open(&m);
        s.led_bright = 3;
        m.changed    = 1;
        aq_menu_goto(&m, AQM_BACK);
        m2 = m;
        s2 = s;
        m2.s = &s2;
        CHECK(aq_menu_event(&m, AQ_EV_ENC_PRESS) == 1 && !m.open && !m.editing && m.page == 0);
        aq_menu_event(&m2, AQ_EV_ENC_LONG);
        CHECK(m.editing == m2.editing && m.page == m2.page && m.sel == m2.sel && m.top == m2.top && m.changed == m2.changed && m.open == m2.open);
        CHECK(s.led_bright == 3 && memcmp(&s, &s2, sizeof(s)) == 0);
        aq_menu_open(&m); /* the list ends with the new row and wraps */
        m.sel = (int8_t)(aq_menu_count(&m) - 2);
        aq_menu_event(&m, AQ_EV_ENC_CW);
        CHECK(aq_menu_sel_item(&m) == AQM_BACK && m.sel == aq_menu_count(&m) - 1 && m.top == aq_menu_count(&m) - AQM_VISIBLE);
        aq_menu_event(&m, AQ_EV_ENC_CW);
        CHECK(m.sel == 0 && m.top == 0);
        aq_menu_close(&m);
    }
}

static void test_kiro(void)
{
    aq_kiro_t  k;
    aq_world_t w;
    float      t = 0.0F, minx = 1e9F, maxx = -1e9F;
    int        steps = 0;

    aq_world_init(&w, 5);
    aq_kiro_init(&k, 77);
    CHECK(aq_kiro_start(&k, 1000) == 1 && aq_kiro_start(&k, 1100) == 0); /* one at a time */
    while (k.active && steps < 20 * 10) {
        aq_kiro_step(&k, &w, 0.05F);
        aq_world_step(&w, 0.05F);
        t += 0.05F;
        steps++;
        minx = k.x < minx ? k.x : minx;
        maxx = k.x > maxx ? k.x : maxx;
    }
    CHECK(!k.active && t >= 4.0F && t <= 6.1F);
    CHECK(minx < 0.0F || maxx > (float)AQ_W); /* it came in from outside */
    CHECK(k.crossings == 1 && aq_kiro_start(&k, 9000) == 1);
    /* a fish next to the ghost leans towards it */
    aq_world_init(&w, 9);
    w.fish[0].x = 150.0F; w.fish[0].y = 120.0F; w.fish[0].vx = 0.0F; w.fish[0].vy = 0.0F;
    k.active = 1; k.dir = 1; k.t = 2.0F; k.dur = 5.0F; k.y0 = 120.0F; k.amp = 0.0F; k.phase = 0.0F;
    aq_kiro_step(&k, &w, 0.05F);
    CHECK(fabsf(k.y - 120.0F) < 1.0F);
    if (fabsf(k.x - 150.0F) < 90.0F) {
        CHECK((k.x - 150.0F) * w.fish[0].vx > 0.0F);
    }
    for (int r = 0; r < 100; r++) { /* the random interval of each level stays in its range */
        uint32_t a = aq_kiro_random_interval_ms(&k, 1), b = aq_kiro_random_interval_ms(&k, 2), c = aq_kiro_random_interval_ms(&k, 3);
        CHECK(a >= 7200000U && a <= 14400000U && b >= 3600000U && b <= 7200000U && c >= 3600000U && c <= 5400000U); /* 0.2.3: never under 1 h */
    }
}

/* screenshots of the new screens: boot, K6 pages, menu, clock, whistle feeding, Kiro ghost */
static void shots(const char *dir)
{
    static uint16_t fb[AQ_W * AQ_H];
    aq_world_t      w;
    aq_view_t       v  = {0};
    aq_ui_view_t    uv = {0};
    aq_info_t       info;
    aq_menu_t       m;
    aq_settings_t   s;
    aq_det_cfg_t    det;
    aq_ble_cfg_t    ble;
    aq_live_t       live = {0};
    aq_kiro_t       k;
    aq_tm_t         now = {2026, 12, 4, 12, 30, 0, 5};
    char            nm[64];

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_world_init(&w, 3);
    aq_kiro_init(&k, 11);
    step_n(&w, 20 * 8);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    memset(&info, 0, sizeof(info));
    info.version = "0.2.6"; info.fps10 = 200; info.heap_kb = 184; info.psram_kb = 7487320 / 1024; info.rms = 123; info.nf = 40;
    info.claps = 12; info.blows = 3; info.whistles = 2; info.rssi = -52; info.rssi_thr = -55; info.phone_on = 1; info.phone_feeds = 4;
    info.nfish = 8; info.hunger_pct = 35; info.src = AQ_TIME_NET; info.wifi = AQ_WIFI_OK; info.dn = AQ_DN_AUTO;
    snprintf(info.time, sizeof(info.time), "2026-12-04 12:30");
    snprintf(info.sync, sizeof(info.sync), "2026-12-04 09:00");
    snprintf(uv.clock, sizeof(uv.clock), "12:30");
    uv.clock_show = 1;
    uv.toast      = -1;
    uv.info       = &info;
    uv.live       = &live;
    live.rms = 700.0F; live.nf = 40.0F; live.hf = 0.12F; live.rssi = -52;

    for (int lang = 0; lang < 2; lang++) {
        const char *suf = lang ? "_en" : "_zh";
        g_aq_lang       = (uint8_t)lang;
        aq_render_frame(fb, &w, &v);
        aq_ui_boot(fb, 0, "0.2.3");
        snprintf(nm, sizeof(nm), "boot%s", suf);
        write_ppm(dir, nm, fb);
        for (int pg = 1; pg <= 2; pg++) {
            uv.info_page = pg;
            aq_render_frame(fb, &w, &v);
            aq_ui_draw(fb, &uv);
            snprintf(nm, sizeof(nm), "k6_page%d%s", pg, suf);
            write_ppm(dir, nm, fb);
        }
        uv.info_page = 0;
        aq_menu_open(&m); /* editing the blow level: threshold line on the level strip, blow lamp lit */
        aq_menu_goto(&m, AQM_BLOW); m.editing = 1;
        live.blow_lit = 1; live.rms = 420.0F;
        uv.menu = &m;
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_blow%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_goto(&m, AQM_WHIS); /* a live whistle: lamp, pitch and purity */
        live.blow_lit = 0; live.whis_lit = 1; live.whis_hz = 2310.0F; live.whis_conf = 0.82F; live.rms = 900.0F;
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_whistle%s", suf);
        write_ppm(dir, nm, fb);
        live.whis_lit = 0; live.whis_conf = 0.0F; live.rms = 60.0F; /* the clock setting: editing the hour */
        aq_menu_set_now(&m, 1, &now);
        aq_menu_goto(&m, AQM_SETT); m.editing = 0;
        for (int i = 0; i < 4; i++) {
            aq_menu_event(&m, AQ_EV_ENC_PRESS);
        }
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_time%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_goto(&m, AQM_BACK); m.editing = 0; /* 0.3.2: scrolled to the last row */
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "menu_back%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_close(&m);
        uv.menu = NULL;
    }
    g_aq_lang = AQ_LANG_ZH;
    for (int night = 0; night < 2; night++) { /* day 24 h and night 12 h clock */
        w.night = night;
        step_n(&w, 20 * 3);
        v.time    = w.time;
        uv.night  = night;
        uv.nightf = w.nightf;
        snprintf(uv.clock, sizeof(uv.clock), night ? "9:41" : "12:30");
        snprintf(uv.ampm, sizeof(uv.ampm), "%s", night ? "PM" : "");
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        write_ppm(dir, night ? "clock_night" : "clock_day", fb);
    }
    uv.ampm[0] = '\0';
    snprintf(uv.clock, sizeof(uv.clock), "12:30");
    w.night = 0; w.nightf = 0.0F; uv.night = 0; uv.nightf = 0.0F; /* whistle feeding: food at the pitch position */
    aq_world_feed_spread(&w, 20.0F + 280.0F * log2f(2400.0F / 800.0F) / 2.3219F);
    step_n(&w, 14);
    v.time       = w.time;
    uv.toast     = AQT_T_WHISTLE;
    aq_render_frame(fb, &w, &v);
    aq_ui_draw(fb, &uv);
    write_ppm(dir, "whistle_feed", fb);
    uv.toast     = -1;
    for (int night = 0; night < 2; night++) { /* the Kiro ghost: three frames of a crossing, day and night */
        aq_world_init(&w, 3);
        w.night = night; w.nightf = (float)night;
        step_n(&w, 20 * 3);
        uv.night = night; uv.nightf = (float)night;
        aq_kiro_start(&k, 1000);
        k.dir = 1; k.dur = 5.0F; k.y0 = 100.0F; k.amp = 14.0F; k.phase = 0.5F;
        for (int f = 0; f < 3; f++) {
            while (k.t < 1.2F + 1.4F * (float)f) {
                aq_kiro_step(&k, &w, 0.05F);
                aq_world_step(&w, 0.05F);
            }
            v.time = w.time;
            aq_render_frame(fb, &w, &v);
            aq_kiro_draw(&k, fb, 0, w.nightf, w.time);
            aq_ui_draw(fb, &uv);
            snprintf(nm, sizeof(nm), "kiro_%s_%d", night ? "night" : "day", f + 1);
            write_ppm(dir, nm, fb);
        }
        while (k.active) {
            aq_kiro_step(&k, &w, 0.05F);
        }
    }
}
