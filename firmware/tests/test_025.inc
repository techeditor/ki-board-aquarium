/* Tests of the 0.2.5 menu footer (included by test_host.c): the key help moved into the title bar, the footer is two lines
 * (meter row + whistle-code row), so the list shows 12 rows. Checks that every text fits its space in both languages. */

/* pixel width of a UTF-8 string in the 12 px font: ASCII 6, everything else 12 */
static int w12(const char *t)
{
    int w = 0;

    for (; *t != '\0'; t++) {
        unsigned char c = (unsigned char)*t;
        if (c < 0x80U) {
            w += 6;
        } else if ((c & 0xC0U) != 0x80U) {
            w += 12;
        }
    }
    return w;
}

static void test_menu_footer(void)
{
    aq_menu_t     m;
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_live_t     l = {0};
    char          b[96], title[64];

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_open(&m);
    CHECK(AQM_VISIBLE == 12 && aq_menu_count(&m) == 13); /* 0.3.7: the first level has 13 rows, one more than the window */
    /* the window shows 12 rows: a row inside it does not scroll, the 13th does */
    for (int i = 0; i < AQM_VISIBLE; i++) {
        CHECK(m.top == 0);
        aq_menu_event(&m, AQ_EV_ENC_CW);
    }
    CHECK(m.sel == AQM_VISIBLE && m.top == 1);
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        title[0] = '\0'; /* the widest title bar of the first level and every group */
        for (int g = 0; g <= AQM_NGROUPS; g++) {
            char t2[64];
            m.grp = (uint8_t)g;
            snprintf(t2, sizeof(t2), "%s  %d/%d", aq_menu_title(&m), aq_menu_count(&m), aq_menu_count(&m));
            if (w12(t2) > w12(title)) {
                snprintf(title, sizeof(title), "%s", t2);
            }
        }
        m.grp = 0;
        for (int edit = 0; edit < 2; edit++) {
            m.page = 0; m.editing = (uint8_t)edit; aq_menu_goto(&m, AQM_BLOW);
            aq_menu_hint(&m, b, sizeof(b));
            CHECK(b[0] != '\0' && 8 + w12(title) + 12 + w12(b) <= 312); /* title, a gap, the hint: no overlap, inside the screen */
        }
        aq_menu_goto(&m, AQM_SETT); m.editing = 1; m.edit_tm = (aq_tm_t){2026, 12, 4, 13, 30, 0, 5}; /* the clock fields, longest text */
        for (int f = 0; f < 5; f++) {
            m.field = (uint8_t)f;
            aq_menu_hint(&m, b, sizeof(b));
            CHECK(8 + w12(title) + 12 + w12(b) <= 312);
        }
        /* worst case of the code line: 4 digit pitch and gap, a pitch step below 15% (the only case of the longest reason) */
        l.code_state = AQ_CS_RESULT; l.code_hz1 = 2000; l.code_hz2 = 2200; l.code_gap_ms = 2999; l.code_ok = 0;
        for (int r = 0; r < 6; r++) {
            l.code_reason = r;
            aq_menu_code_line(&l, b, sizeof(b));
            CHECK(8 + w12(b) <= 320); /* the longest, English "pitch change small" with 4 digit values, just fits (as in 0.2.4) */
        }
        l.code_state = AQ_CS_WAIT; l.code_wait_hz = 4000; l.code_wait_ms = 3000;
        aq_menu_code_line(&l, b, sizeof(b));
        CHECK(8 + w12(b) <= 316);
        /* meter text with 4 digit values: the meter + lamps (3 x 15 + gaps) + "2000Hz 100%" must stay in 320 px */
        char b2[96];
        snprintf(b2, sizeof(b2), aq_tr(AQT_L_METER), 3, 12, 0);
        snprintf(b, sizeof(b), aq_tr(AQT_L_METER), 9999, 999, 100);
        CHECK(w12(b2) == w12(b)); /* fixed width: short and long numbers occupy the same pixels */
        CHECK(70 + w12(b) + 4 + 47 + 4 <= 320 - w12("2000Hz") - 4);
        CHECK(w12(aq_tr(AQT_L_CLAP)) <= 13 && w12(aq_tr(AQT_L_BLOW)) <= 13 && w12(aq_tr(AQT_L_WHIS)) <= 13);
    }
    g_aq_lang = AQ_LANG_ZH;
}

/* decor (0.4.4, was the weed): the theme's objects play 8 frames, faster after a blow or scare, the menu switch freezes frame 0 */
static void test_weed(void)
{
    static uint16_t fa[AQ_W * AQ_H], fb2[AQ_W * AQ_H];
    aq_world_t      w;
    aq_view_t       v = {0};
    int             differ = 0, seen[8] = {0}, nseen = 0;

    aq_world_init(&w, 5);
    CHECK(aq_theme()->ndecor == 3 && aq_render_decor_frame(0) >= 0 && aq_render_decor_frame(3) == -1);
    w.nfish = 0;
    v.feed_mark = -1.0F;
    for (int i = 0; i < 20 * 5; i++) { /* five seconds: the first decor (period 4 s) has played all its frames */
        aq_world_step(&w, 0.05F);
        for (int b = 0; b < AQ_MAX_BUB; b++) {
            w.bub[b].used = 0;
        }
        aq_render_frame(fa, &w, &v);
        int fr = aq_render_decor_frame(0);
        CHECK(fr >= 0 && fr < 8);
        nseen += seen[fr] ? 0 : 1;
        seen[fr] = 1;
    }
    CHECK(nseen == 8);
    /* a scare or a blow plays it faster for a moment, then back to 1 */
    aq_world_scare(&w, 160.0F, 120.0F, 1.0F);
    CHECK(w.decor_boost > 2.5F);
    for (int i = 0; i < 20 * 3; i++) {
        aq_world_step(&w, 0.05F);
    }
    CHECK(w.decor_boost == 1.0F);
    aq_world_blow(&w, 2.0F, 2.0F);
    aq_world_step(&w, 0.05F);
    CHECK(w.decor_boost >= 2.0F);
    for (int i = 0; i < 20 * 6; i++) {
        aq_world_step(&w, 0.05F);
    }
    CHECK(w.decor_boost == 1.0F);
    /* switch off: frame 0 whatever the time, so two frames at different times are the same picture */
    for (int b = 0; b < AQ_MAX_BUB; b++) {
        w.bub[b].used = 0;
    }
    v.decor_still = 1;
    aq_render_frame(fa, &w, &v);
    CHECK(aq_render_decor_frame(0) >= 0);
    for (int i = 0; i < 17; i++) {
        aq_world_step(&w, 0.05F);
    }
    for (int b = 0; b < AQ_MAX_BUB; b++) {
        w.bub[b].used = 0;
    }
    aq_render_frame(fb2, &w, &v);
    CHECK(memcmp(fa, fb2, sizeof(fa)) == 0);
    v.decor_still = 0;
    aq_render_frame(fb2, &w, &v);
    for (int i = 0; i < AQ_W * AQ_H; i++) {
        differ += fa[i] != fb2[i];
    }
    CHECK(differ > 100);
}

/* 0.4.4: seven fixed fish (six session fish = slot, one free fish); a busy session swims faster, an idle one slower, the free
 * fish is never touched, and without Crew every fish is plain again */
static void crew_state(aq_crew_t *c, uint32_t now, int slot, const char *state, const char *title, const char *tool, int seq);
static void test_fish7(void)
{
    aq_world_t   w;
    aq_crew_t    c;
    aq_crew_fx_t fx;

    aq_world_init(&w, 7);
    CHECK(w.nfish == 7 && AQ_MAX_FISH == 7 && AQ_NSPECIES == 7 && AQ_THEME_FISH == 7);
    for (int i = 0; i < 7; i++) {
        CHECK(w.fish[i].species == i && w.fish[i].spd_k == 1.0F && w.fish[i].tail_k == 1.0F);
    }
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    crew_state(&c, 1000, 0, "running", "a", "", 1);
    crew_state(&c, 1000, 1, "idle", "b", "", 2);
    aq_crew_fx_step(&fx, &c, 1000, &w, 0.05F);
    CHECK(w.fish[0].spd_k > 1.2F && w.fish[0].tail_k > 1.5F && w.fish[0].ypull > 0.0F);
    CHECK(w.fish[1].spd_k < 1.0F && w.fish[1].ytarget < w.fish[0].ytarget); /* idle keeps higher up than busy */
    CHECK(w.fish[2].spd_k == 1.0F && w.fish[2].ypull == 0.0F);              /* a slot nobody watches: a plain fish */
    CHECK(w.fish[6].spd_k == 1.0F && w.fish[6].tail_k == 1.0F && w.fish[6].ypull == 0.0F);
    int x0, y0, ry;
    aq_crew_fx_fish_pos(&w, 0, &x0, &y0, &ry);
    CHECK(x0 == (int)w.fish[0].x && y0 == (int)w.fish[0].y && ry > 0);
    aq_crew_enable(&c, 0);
    aq_crew_fx_step(&fx, &c, 2000, &w, 0.05F);
    CHECK(w.fish[0].spd_k == 1.0F && w.fish[0].ypull == 0.0F);
}

/* host screenshots of the weed: day, night, blowing, and four frames of the sway */
static void shots_weed(const char *dir)
{
    static uint16_t fb[AQ_W * AQ_H];
    aq_world_t      w;
    aq_view_t       v = {0};
    char            nm[64];

    aq_world_init(&w, 3);
    step_n(&w, 20 * 8);
    v.feed_mark = -1.0F;
    for (int n = 0; n < 2; n++) {
        w.night = n; w.nightf = (float)n;
        v.time = w.time;
        aq_render_frame(fb, &w, &v);
        write_ppm(dir, n ? "weed_night" : "weed_day", fb);
    }
    w.night = 0; w.nightf = 0.0F;
    aq_world_blow(&w, 3.0F, 3.0F);
    step_n(&w, 20);
    v.time = w.time;
    aq_render_frame(fb, &w, &v);
    write_ppm(dir, "weed_blow", fb);
    step_n(&w, 20 * 8);
    for (int f = 0; f < 4; f++) { /* 0.6 s apart */
        step_n(&w, 12);
        v.time = w.time;
        aq_render_frame(fb, &w, &v);
        snprintf(nm, sizeof(nm), "weed_sway_%d", f + 1);
        write_ppm(dir, nm, fb);
    }
    for (int f = 0; f < 40; f++) { /* 4 s at 10 fps for a GIF */
        step_n(&w, 2);
        v.time = w.time;
        aq_render_frame(fb, &w, &v);
        snprintf(nm, sizeof(nm), "gif_%02d", f);
        write_ppm(dir, nm, fb);
    }
}

/* host screenshots of the new footer (m25_*): normal, editing, code triggered, phone RSSI, lamps lit, Saved Wi-Fi page */
static void shots_025(const char *dir)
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
    char            nm[64], ssids[5][AQ_WIFI_SSID_MAX + 1U] = {"Home-5G", "Office WiFi", "Phone hotspot", "Cafe", "Lab-2.4G"};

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
    aq_menu_set_wifi(&m, 5, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids);
    for (int lang = 0; lang < 2; lang++) {
        const char *suf = lang ? "_en" : "_zh";
        g_aq_lang       = (uint8_t)lang;
        aq_menu_close(&m);
        aq_menu_open(&m);
        aq_menu_goto(&m, AQM_EGG_WHIS); /* the 0.2.4 reference screen: egg rows at the bottom */
        memset(&live, 0, sizeof(live));
        live.rssi = -127; live.rms = 700.0F; live.nf = 40.0F; live.hf = 0.12F;
        live.code_state = AQ_CS_WAIT; live.code_wait_hz = 2000; live.code_wait_ms = 2150;
        aq_render_frame(fb, &w, &v); aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "m25_normal%s", suf); write_ppm(dir, nm, fb);
        aq_menu_goto(&m, AQM_BLOW); m.editing = 1; /* editing: the hint changes, threshold line on the bar */
        aq_render_frame(fb, &w, &v); aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "m25_edit%s", suf); write_ppm(dir, nm, fb);
        m.editing = 0; aq_menu_goto(&m, AQM_EGG_WHIS); /* code triggered */
        live.code_state = AQ_CS_RESULT; live.code_hz1 = 2000; live.code_hz2 = 2600; live.code_gap_ms = 820; live.code_ok = 1;
        aq_render_frame(fb, &w, &v); aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "m25_code_ok%s", suf); write_ppm(dir, nm, fb);
        live.code_state = AQ_CS_NONE; live.rssi = -52; aq_menu_goto(&m, AQM_PH_THR); /* phone on: RSSI after the lamps */
        aq_render_frame(fb, &w, &v); aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "m25_phone%s", suf); write_ppm(dir, nm, fb);
        live.clap_lit = 1; live.blow_lit = 1; live.whis_lit = 1; live.whis_hz = 2310.0F; live.whis_conf = 0.82F; live.rms = 1800.0F;
        aq_menu_goto(&m, AQM_WHIS); /* all lamps lit, whistle pitch and purity take the RSSI slot */
        aq_render_frame(fb, &w, &v); aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "m25_lamps%s", suf); write_ppm(dir, nm, fb);
        s.phone_on = 0; live.rssi = -52; live.whis_conf = 0.0F; /* phone feeding off: no RSSI */
        aq_render_frame(fb, &w, &v); aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "m25_phone_off%s", suf); write_ppm(dir, nm, fb);
        s.phone_on = 1;
        aq_menu_goto(&m, AQM_WIFI);
        aq_menu_event(&m, AQ_EV_ENC_PRESS); /* the Saved Wi-Fi page */
        aq_menu_event(&m, AQ_EV_ENC_CW);
        aq_render_frame(fb, &w, &v); aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "m25_wifi%s", suf); write_ppm(dir, nm, fb);
    }
    g_aq_lang = AQ_LANG_ZH;
}
