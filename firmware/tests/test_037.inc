/* 0.3.7: the two-level settings menu, the Kiro speed setting and the new product name.
 * Uses crew_state, write_ppm, Q_N. */

/* how many lists an item is in */
static int t037_lists_of(aq_menu_t *m, int item)
{
    int n = 0;

    for (int g = 0; g <= AQM_NGROUPS; g++) {
        m->grp = (uint8_t)g;
        for (int r = 0; r < aq_menu_count(m); r++) {
            n += aq_menu_item(m, r) == item;
        }
    }
    m->grp = 0;
    return n;
}

static void test_037_menu(void)
{
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_menu_t     m;

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_open(&m);

    /* every setting is in exactly one list; group entries only on the first level, "Back" in every group */
    for (int i = 0; i < AQM_COUNT; i++) {
        int in_group_entry = i >= AQM_G_SOUND && i <= AQM_G_SYS;
        CHECK(t037_lists_of(&m, i) == (i == AQM_UP ? AQM_NGROUPS : 1) || (in_group_entry && t037_lists_of(&m, i) == 1));
    }
    /* first level: at most 6 usual settings, then the 6 group entries, "Back to main screen" last */
    CHECK(aq_menu_count(&m) == 13 && aq_menu_item(&m, 0) == AQM_SOUND && aq_menu_item(&m, 12) == AQM_BACK);
    int plain = 0, groups = 0;
    for (int r = 0; r < aq_menu_count(&m); r++) {
        int it = aq_menu_item(&m, r);
        groups += it >= AQM_G_SOUND && it <= AQM_G_SYS;
        plain += it != AQM_BACK && !(it >= AQM_G_SOUND && it <= AQM_G_SYS);
    }
    CHECK(plain == 6 && groups == AQM_NGROUPS);
    for (int g = 1; g <= AQM_NGROUPS; g++) { /* each group ends with Back and fits one screen */
        m.grp = (uint8_t)g;
        CHECK(aq_menu_item(&m, aq_menu_count(&m) - 1) == AQM_UP && aq_menu_count(&m) <= AQM_VISIBLE);
    }
    m.grp = 0;

    /* enter each group with the knob, Back returns with the cursor on that group (also after scrolling) */
    for (int g = 1; g <= AQM_NGROUPS; g++) {
        aq_menu_close(&m);
        aq_menu_open(&m);
        for (int r = 0; r < aq_menu_count(&m) && aq_menu_sel_item(&m) != AQM_G_SOUND + g - 1; r++) {
            aq_menu_event(&m, AQ_EV_ENC_CW);
        }
        CHECK(aq_menu_sel_item(&m) == AQM_G_SOUND + g - 1);
        int sel = m.sel, top = m.top;
        CHECK(aq_menu_event(&m, AQ_EV_ENC_PRESS) == 1 && m.grp == g && m.sel == 0 && m.top == 0 && !m.editing);
        aq_menu_event(&m, AQ_EV_ENC_CCW); /* turning up from the first row wraps to Back */
        CHECK(aq_menu_sel_item(&m) == AQM_UP);
        aq_menu_event(&m, AQ_EV_ENC_PRESS);
        CHECK(m.grp == 0 && m.sel == sel && m.top == top && m.open && !m.editing && !m.changed);
    }
    /* a setting inside a group edits as before; K6 / long press leave the whole menu from a group, the next open starts on the first level */
    aq_menu_goto(&m, AQM_PH_HOLD);
    CHECK(m.grp == AQM_GRP_PHONE);
    uint32_t h0 = ble.hold_ms;
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(ble.hold_ms == h0 + 100U && m.changed);
    aq_menu_event(&m, AQ_EV_ENC_LONG);
    CHECK(!m.open && m.grp == 0 && aq_menu_sel_item(&m) == AQM_G_PHONE);
    aq_menu_open(&m);
    CHECK(m.grp == 0 && aq_menu_sel_item(&m) == AQM_G_PHONE);

    /* the value column stays where it is: a group row shows ">" and the value text of a row never moves the label (labels are drawn at x 8, values at 132) */
    const char *label;
    char        val[64];
    aq_menu_row(&m, AQM_G_SOUND, NULL, &label, val, sizeof(val));
    CHECK(strcmp(val, ">") == 0 && label[0] != '\0');

    /* sessions page and saved Wi-Fi: reached from the first level / the time group, and come back to the same list */
    aq_menu_goto(&m, AQM_CREW_ST);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(m.page == 2U && m.grp == 0);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(m.page == 0U && aq_menu_sel_item(&m) == AQM_CREW_ST);
    aq_menu_goto(&m, AQM_WIFI);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(m.page == 1U && m.grp == AQM_GRP_TIME);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(m.page == 0U && m.grp == AQM_GRP_TIME && aq_menu_sel_item(&m) == AQM_WIFI);

    /* titles and group names exist in both languages and fit the title bar next to the key help */
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        for (int g = 0; g <= AQM_NGROUPS; g++) {
            m.grp = (uint8_t)g;
            CHECK(aq_menu_title(&m)[0] != '\0');
        }
    }
    m.grp     = 0;
    g_aq_lang = AQ_LANG_ZH;

    /* the product name: boot title in both languages, no old name left in any text */
    CHECK(strstr(aq_tr(AQT_BOOT_TITLE), "\xE6\x91\xB8\xE9\xB1\xBC") != NULL); /* 摸鱼 */
    g_aq_lang = AQ_LANG_EN;
    CHECK(strstr(aq_tr(AQT_BOOT_TITLE), "Off the Hook") != NULL && strstr(aq_tr(AQT_BOOT_TITLE), "Aquarium") == NULL);
    g_aq_lang = AQ_LANG_ZH;
    CHECK(strstr(aq_tr(AQT_BOOT_TITLE), "\xE8\xB5\x9B\xE5\x8D\x9A\xE9\xB1\xBC\xE7\xBC\xB8") == NULL); /* 赛博鱼缸 */
    CHECK(aq_font12_find(0x6478, &(int){0}) != NULL); /* 摸 is in the 12 px font */
}

/* peak horizontal speed (px/s) of the ghost while running, over 20 s, for a level; with_label = a session title is shown */
static float t037_peak(int level, int with_label)
{
    aq_crew_t    c;
    aq_crew_fx_t fx;
    aq_world_t   w;
    uint32_t     now = 1000;
    float        peak = 0.0F, last;

    aq_world_init(&w, 9);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    aq_crew_fx_set_speed(&fx, level);
    crew_state(&c, now, 0, "running", with_label ? "fix tests" : "", "", 1);
    for (int i = 0; i < 100; i++, now += 50) { /* settle: the label slow-down is smooth */
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    last = fx.gx;
    for (int i = 0; i < 400; i++, now += 50) {
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
        float v = fabsf(fx.gx - last) / 0.05F;
        peak    = v > peak ? v : peak;
        last    = fx.gx;
    }
    return peak;
}

static void test_037_speed(void)
{
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_menu_t     m;
    const char   *label;
    char          val[64];

    /* default medium; the menu row steps slow / medium / fast and stops at both ends; the change is saved by the main loop (changed) */
    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_open(&m);
    CHECK(s.kiro_spd == AQ_KSPD_MID);
    aq_menu_goto(&m, AQM_KIRO_SPD);
    CHECK(m.grp == 0); /* on the first level */
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    CHECK(s.kiro_spd == AQ_KSPD_FAST && m.changed);
    aq_menu_row(&m, AQM_KIRO_SPD, NULL, &label, val, sizeof(val));
    CHECK(strcmp(val, aq_tr(AQT_V_FAST)) == 0);
    aq_menu_event(&m, AQ_EV_ENC_CCW);
    aq_menu_event(&m, AQ_EV_ENC_CCW);
    aq_menu_event(&m, AQ_EV_ENC_CCW);
    CHECK(s.kiro_spd == AQ_KSPD_SLOW);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    s.kiro_spd = AQ_KSPD_SLOW; /* "Restore defaults" brings back medium */
    aq_menu_goto(&m, AQM_RESET);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(s.kiro_spd == AQ_KSPD_MID);

    /* factors: slow 0.375, medium 0.6, fast = the 0.3.6 speed */
    CHECK(aq_crew_fx_speed_of(0) == 0.375F && aq_crew_fx_speed_of(1) == 0.6F && aq_crew_fx_speed_of(2) == 1.0F);
    /* measured: peak speed without a label; the fast level is the old swimming speed (110 px * 0.8 rad/s = 88 px/s at most) */
    float p0 = t037_peak(0, 0), p1 = t037_peak(1, 0), p2 = t037_peak(2, 0);
    CHECK(p2 > 70.0F && p2 < 92.0F);
    CHECK(p1 > 0.55F * p2 && p1 < 0.65F * p2);
    CHECK(p0 > 0.33F * p2 && p0 < 0.42F * p2);
    /* with a session label under the ghost it is half as fast again, at every level */
    float l0 = t037_peak(0, 1), l1 = t037_peak(1, 1), l2 = t037_peak(2, 1);
    CHECK(l1 < 0.55F * p1 && l1 > 0.45F * p1 && l2 < 0.55F * p2 && l2 > 0.45F * p2 && l0 < 0.55F * p0);
    CHECK(l1 < 35.0F);
}

static void test_037(void)
{
    test_037_menu();
    test_037_speed();
}

/* screenshots: first level, a group, the boot screen with the new name, the main screen with a two-line session label */
static void shots_037(const char *dir)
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

    CHECK(aq_render_init(malloc) == 0);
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
    live.rms = 300.0F; live.nf = 40.0F; live.hf = 0.1F; live.rssi = -60;
    live.crew_conn = AQ_CC_OK;
    live.crew_n    = 3;
    snprintf(uv.clock, sizeof(uv.clock), "12:30");
    uv.clock_show = 1;
    for (int lang = 0; lang < 2; lang++) {
        const char *suf = lang ? "en" : "zh";
        g_aq_lang       = (uint8_t)lang;
        aq_render_frame(fb, &w, &v);
        aq_ui_boot(fb, 0, "0.3.7");
        snprintf(nm, sizeof(nm), "037_boot_%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_close(&m);
        aq_menu_open(&m);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "037_menu_root_%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_goto(&m, AQM_WHIS);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "037_menu_sound_%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_goto(&m, AQM_WIFI);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "037_menu_time_%s", suf);
        write_ppm(dir, nm, fb);
        aq_menu_close(&m);
        aq_menu_open(&m);
        aq_menu_goto(&m, AQM_KIRO_SPD);
        m.editing = 1;
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "037_menu_kiro_speed_%s", suf);
        write_ppm(dir, nm, fb);
        m.editing = 0;
        aq_menu_close(&m);
    }
    /* main screen with a two-line label under the ghost (medium speed) */
    for (int lang = 0; lang < 2; lang++) {
        uint32_t now = 1000;
        g_aq_lang    = (uint8_t)lang;
        aq_world_init(&w, 4);
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        aq_crew_fx_init(&fx);
        aq_crew_fx_set_speed(&fx, AQ_KSPD_MID);
        crew_state(&c, now, 0, "running", lang ? "fix the flaky network test and update docs" : "\xE4\xBF\xAE\xE5\xA4\x8D\xE6\x94\xAF\xE4\xBB\x98\xE6\xA8\xA1\xE5\x9D\x97\xE7\x9A\x84\xE5\xB9\xB6\xE5\x8F\x91\xE9\x97\xAE\xE9\xA2\x98", "", 1);
        for (int i = 0; i < 160; i++, now += 50) {
            aq_world_step(&w, 0.05F);
            aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
        }
        uv.menu = NULL;
        v.time  = w.time;
        aq_render_frame(fb, &w, &v);
        aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
        aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "037_main_label_%s", lang ? "en" : "zh");
        write_ppm(dir, nm, fb);
        uv.menu = &m;
    }
    g_aq_lang = AQ_LANG_ZH;
}
