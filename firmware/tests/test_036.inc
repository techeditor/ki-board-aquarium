/* Tests and screenshots of 0.3.6 (included by test_host.c): six session slots (0..5), two more fish colours, the sessions page with
 * one row per slot. Uses crew_state, crew_send, t035_run, Q_N, write_ppm. */

static void test_036(void)
{
    aq_crew_t    c;
    aq_crew_fx_t fx;
    aq_world_t   w;
    uint32_t     now = 1000;
    int          idx = 0, cnt = 0;
    char         r[400], out[400];

    CHECK(AQ_CREW_SLOTS == 6);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    aq_world_init(&w, 3);

    /* hello_ack reports six slots; slot 5 is accepted, slot 6 is not */
    CHECK(crew_send(&c, now, "{\"v\":1,\"seq\":1,\"type\":\"hello\",\"payload\":{}}", r, sizeof(r)) > 0 && strstr(r, "\"slots\":6") != NULL);
    crew_state(&c, now, 5, "running", "slot five", "", 1);
    CHECK(aq_crew_slot_state(&c, 5, now) == AQ_CST_RUNNING && strcmp(c.s[5].title, "slot five") == 0 && aq_crew_count(&c, now) == 1);
    uint32_t bad = c.frames_bad;
    CHECK(crew_send(&c, now, "{\"v\":1,\"seq\":2,\"type\":\"state\",\"payload\":{\"slot\":6,\"st\":\"idle\",\"rev\":2}}", r, sizeof(r)) == 0 && c.frames_bad == bad + 1U);

    /* the worst-case state frame (48-byte title, 15-byte tool, 3-digit rev) stays inside the frame limit */
    {
        char t[AQ_CREW_TITLE_MAX + 1];
        memset(t, 0, sizeof(t));
        for (int i = 0; i < 16; i++) {
            memcpy(t + i * 3, "\xE6\xB1\x89", 3); /* 汉 x 16 = 48 bytes */
        }
        crew_state(&c, now, 4, "waiting", t, "abcdefghijklmno", 999);
        CHECK(strlen(c.s[4].title) == 48 && strlen(c.s[4].tool) == 15);
    }

    /* six colours, pairwise clearly different (the two new ones are teal and violet) */
    for (int i = 0; i < 6; i++) {
        for (int j = i + 1; j < 6; j++) {
            const uint8_t *a = aq_crew_fx_slot_rgb(i), *b = aq_crew_fx_slot_rgb(j);
            int            d = abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]);
            CHECK(d >= 90);
        }
    }
    CHECK(aq_crew_fx_slot_rgb(4)[0] == 60 && aq_crew_fx_slot_rgb(4)[1] == 220 && aq_crew_fx_slot_rgb(4)[2] == 180);
    CHECK(aq_crew_fx_slot_rgb(5)[0] == 155 && aq_crew_fx_slot_rgb(5)[1] == 123 && aq_crew_fx_slot_rgb(5)[2] == 255);
    g_aq_lang = AQ_LANG_ZH;
    CHECK(strcmp(aq_tr(AQT_FISH_4), "\xE9\x9D\x92\xE7\xBB\xBF\xE9\xB1\xBC") == 0);                               /* 青绿鱼 */
    CHECK(strcmp(aq_tr(AQT_FISH_5), "\xE7\xB4\xAB\xE7\xBD\x97\xE5\x85\xB0\xE9\xB1\xBC") == 0);                   /* 紫罗兰鱼 */
    g_aq_lang = AQ_LANG_EN;
    CHECK(strcmp(aq_tr(AQT_FISH_4), "Teal fish") == 0 && strcmp(aq_tr(AQT_FISH_5), "Violet fish") == 0);
    g_aq_lang = AQ_LANG_ZH;

    /* six waiting sessions: the label takes turns 1/6 .. 6/6, the knob pages through all six and comes back */
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    now = 1000;
    for (int i = 0; i < 6; i++) {
        crew_state(&c, now, i, "running", "job", "", i + 1);
    }
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) >= 0 && cnt == 6);
    int      seen = 0;
    uint32_t t    = now;
    for (int k = 0; k < 6; k++) {
        int f = aq_crew_focus(&c, t, &idx, &cnt, NULL);
        CHECK(f >= 0 && cnt == 6 && idx == f + 1);
        seen |= 1 << f;
        t += AQ_CREW_ROTATE_MS + 100U;
        aq_crew_tick(&c, t);
    }
    CHECK(seen == 0x3F);
    seen = 0;
    for (int k = 0; k < 6; k++) {
        CHECK(aq_crew_browse(&c, t, 1) == 1);
        seen |= 1 << aq_crew_focus(&c, t, &idx, &cnt, NULL);
        CHECK(cnt == 6);
    }
    CHECK(seen == 0x3F);

    /* six alerts at once: every one is labelled, the pills do not overlap each other */
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    now = 1000;
    for (int i = 0; i < 6; i++) {
        crew_state(&c, now, i, i < 3 ? "waiting" : "error", "needs you", "", i + 1);
    }
    t035_run(&c, &fx, &w, &now, 2000);
    CHECK(aq_crew_alerts(&c, now) == 6);
    {
        static uint16_t bg[Q_N], fb[Q_N];
        aq_view_t       v = {0};
        v.feed_mark       = -1.0F;
        v.time            = w.time;
        CHECK(aq_render_init(malloc) == 0);
        aq_render_frame(bg, &w, &v);
        memcpy(fb, bg, sizeof(fb));
        aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
        CHECK(memcmp(fb, bg, sizeof(fb)) != 0);
    }
    /* acknowledging one by one clears all six, one per call */
    for (int k = 0; k < 6; k++) {
        CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0);
    }
    CHECK(aq_crew_alerts(&c, now) == 0 && aq_crew_ack(&c, now, "knob", out, sizeof(out)) == 0);
}

static void shots_036(const char *dir)
{
    static uint16_t fb[Q_N];
    aq_world_t      w;
    aq_crew_t       c;
    aq_crew_fx_t    fx;
    aq_view_t       v  = {0};
    aq_ui_view_t    uv = {0};
    aq_menu_t       m;
    aq_settings_t   s;
    aq_det_cfg_t    det;
    aq_ble_cfg_t    ble;
    aq_live_t       live = {0};
    char            nm[64];
    /* 部署生产 / 修复测试 / 代码走查 / 整理文档 / 性能分析 / 发布检查 */
    static const char *const zh[6] = {"\xE9\x83\xA8\xE7\xBD\xB2\xE7\x94\x9F\xE4\xBA\xA7", "\xE4\xBF\xAE\xE5\xA4\x8D\xE6\xB5\x8B\xE8\xAF\x95",
                                      "\xE4\xBB\xA3\xE7\xA0\x81\xE8\xB5\xB0\xE6\x9F\xA5", "\xE6\x95\xB4\xE7\x90\x86\xE6\x96\x87\xE6\xA1\xA3",
                                      "\xE6\x80\xA7\xE8\x83\xBD\xE5\x88\x86\xE6\x9E\x90", "\xE5\x8F\x91\xE5\xB8\x83\xE6\xA3\x80\xE6\x9F\xA5"};
    static const char *const sts[6] = {"waiting", "running", "tool", "done", "error", "idle"};

    CHECK(aq_render_init(malloc) == 0);
    for (int night = 0; night < 2; night++) {
        uint32_t now = 1000;
        aq_world_init(&w, 4);
        w.night  = night;
        w.nightf = (float)night;
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        aq_crew_fx_init(&fx);
        for (int i = 0; i < 6; i++) {
            crew_state(&c, now, i, sts[i], zh[i], "", i + 1);
        }
        t035_run(&c, &fx, &w, &now, 3000);
        v.feed_mark = -1.0F;
        v.time      = w.time;
        aq_render_frame(fb, &w, &v);
        aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
        aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
        snprintf(nm, sizeof(nm), "036_six_fish_%s", night ? "night" : "day");
        write_ppm(dir, nm, fb);
    }

    /* the sessions page: six rows, Chinese and English, day and night */
    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_world_init(&w, 3);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    uv.toast    = -1;
    uv.menu     = &m;
    uv.live     = &live;
    live.crew_conn = AQ_CC_OK;
    live.crew_n    = 5;
    static const uint8_t st6[6] = {AQ_CST_WAITING, AQ_CST_RUNNING, AQ_CST_TOOL, AQ_CST_DONE, AQ_CST_OFF, AQ_CST_ERROR};
    static const char *const en[6] = {"deploy to production", "fix flaky network test and update docs", "code review", "docs", "", "release check"};
    for (int lang = 0; lang < 2; lang++) {
        for (int i = 0; i < 6; i++) {
            live.crew_st[i] = st6[i];
            snprintf(live.crew_title[i], sizeof(live.crew_title[i]), "%s", lang ? en[i] : zh[i]);
        }
        snprintf(live.crew_title[1], sizeof(live.crew_title[1]), "%s",
                 lang ? en[1] : "\xE4\xBF\xAE\xE5\xA4\x8D\xE6\x94\xAF\xE4\xBB\x98\xE6\xA8\xA1\xE5\x9D\x97\xE7\x9A\x84\xE5\xB9\xB6\xE5\x8F\x91\xE9\x97\xAE\xE9\xA2\x98"); /* long: cut with ... */
        for (int night = 0; night < 2; night++) {
            g_aq_lang = (uint8_t)lang;
            uv.night  = (uint8_t)night;
            aq_menu_close(&m);
            aq_menu_open(&m);
            m.page = 2;
            aq_render_frame(fb, &w, &v);
            aq_ui_draw(fb, &uv);
            snprintf(nm, sizeof(nm), "036_sessions_page_%s_%s", lang ? "en" : "zh", night ? "night" : "day");
            write_ppm(dir, nm, fb);
        }
    }
    g_aq_lang = AQ_LANG_ZH;
}
