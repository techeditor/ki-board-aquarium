/* Tests of 0.3.1 (included by test_host.c, after test_030.inc): the waiting look without the waving arm, session labels on the tank,
 * the Kiro Crew sessions page of the menu, the GB2312 font and its placeholder box, UTF-8 safe truncation. */

#define Q_N (AQ_W * AQ_H)

static uint16_t rgb565(int r, int g, int b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/* a UTF-8 text is well formed: every lead byte is followed by exactly its continuation bytes */
static int utf8_ok(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;

    while (*p != 0U) {
        int n = *p < 0x80U ? 0 : ((*p & 0xE0U) == 0xC0U ? 1 : ((*p & 0xF0U) == 0xE0U ? 2 : ((*p & 0xF8U) == 0xF0U ? 3 : -1)));
        if (n < 0) {
            return 0;
        }
        p++;
        for (int i = 0; i < n; i++, p++) {
            if ((*p & 0xC0U) != 0x80U) {
                return 0;
            }
        }
    }
    return 1;
}

static int utf8_w(const char *s) /* the width the font draws: ASCII 6, everything else 12 */
{
    int w = 0;

    for (const unsigned char *p = (const unsigned char *)s; *p != 0U; p++) {
        if (*p < 0x80U) {
            w += 6;
        } else if ((*p & 0xC0U) != 0x80U) {
            w += 12;
        }
    }
    return w;
}

static void test_font_gb2312(void)
{
    int w = 0, hanzi = 0;

    /* common characters of level 1 and level 2 have glyphs of width 12 */
    static const uint32_t common[] = {0x4E00, 0x7684, 0x662F, 0x90E8, 0x7F72, 0x751F, 0x4EA7, 0x9F99, 0x9F20, 0x9F9F /* 龟 */, 0x7ADE /* 竞 */};
    for (size_t i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
        CHECK(aq_font12_find(common[i], &w) != NULL && w == 12);
    }
    /* 36 rare level 2 hanzi are not in Fusion Pixel: no glyph (the UI draws a box) */
    CHECK(aq_font12_find(0x9F17 /* 鼗 */, &w) == NULL);
    CHECK(aq_font12_find(0x886E /* 衮 */, &w) == NULL);
    CHECK(aq_font12_find(0x9F37 /* 鼷 */, &w) == NULL);
    CHECK(aq_font12_count() >= 7000);
    /* full-width punctuation and symbols */
    static const uint32_t punct[] = {0x3001, 0x3002, 0xFF0C, 0xFF01, 0xFF1F, 0xFF08, 0xFF09, 0x201C, 0x201D, 0x300A, 0x300B, 0x3010, 0x3011, 0xFF1A, 0xFF1B, 0x2026, 0x2015};
    for (size_t i = 0; i < sizeof(punct) / sizeof(punct[0]); i++) {
        CHECK(aq_font12_find(punct[i], &w) != NULL && w == 12);
    }
    for (uint32_t cp = 0x4E00; cp <= 0x9FA5; cp++) {
        hanzi += aq_font12_find(cp, &w) != NULL;
    }
    CHECK(hanzi == 6727); /* GB2312: 3755 + 3008 hanzi = 6763, minus the 36 the font lacks */
    for (uint32_t c = 0x20; c < 0x7F; c++) {
        CHECK(aq_font12_find(c, &w) != NULL && w == 6);
    }
    CHECK(aq_font12_find(0x7F, &w) == NULL && aq_font12_find(0x1F600, &w) == NULL && aq_font12_find(0xFFFD, &w) == NULL);
}

static void test_ui_fit(void)
{
    char out[64];

    aq_ui_fit("main", out, sizeof(out), 72);
    CHECK(strcmp(out, "main") == 0);
    aq_ui_fit("abcdefghijklmno", out, sizeof(out), 72); /* 90 px: cut to 9 characters + "..." = 72 px */
    CHECK(strcmp(out, "abcdefghi...") == 0 && utf8_w(out) <= 72);
    aq_ui_fit("\xE4\xBB\xBB\xE5\x8A\xA1\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89", out, sizeof(out), 72); /* 5 hanzi = 60 px: fits */
    CHECK(strcmp(out, "\xE4\xBB\xBB\xE5\x8A\xA1\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89") == 0);
    aq_ui_fit("\xE4\xBB\xBB\xE5\x8A\xA1\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89\xE5\x9B\x9B\xE4\xBA\x94", out, sizeof(out), 48); /* 7 hanzi: 2 + "..." */
    CHECK(strcmp(out, "\xE4\xBB\xBB\xE5\x8A\xA1...") == 0 && utf8_ok(out) && utf8_w(out) <= 48);
    /* mixed text: always a whole character, never wider than the limit, whatever the limit */
    for (int maxw = 18; maxw < 100; maxw++) {
        aq_ui_fit("a\xE4\xB8\xAD" "b\xE6\x96\x87" "c\xF0\x9F\x90\x9F" "defghijkl", out, sizeof(out), maxw);
        CHECK(utf8_ok(out) && utf8_w(out) <= maxw);
    }
    /* a small buffer never overflows and still ends in a whole character */
    char tiny[8];
    memset(tiny, 'x', sizeof(tiny));
    aq_ui_fit("\xE4\xB8\xAD\xE6\x96\x87\xE4\xB8\xAD\xE6\x96\x87", tiny, sizeof(tiny), 200);
    CHECK(strlen(tiny) < sizeof(tiny) && utf8_ok(tiny));
    aq_ui_fit("\xE4\xB8\xAD\xE6\x96\x87\xE4\xB8\xAD\xE6\x96\x87", tiny, sizeof(tiny), 30);
    CHECK(strlen(tiny) < sizeof(tiny) && utf8_ok(tiny));
}

/* the title of a state frame is cut on a character boundary: 5 hanzi fit (15 bytes), a sixth one is dropped whole */
static void test_crew_title_utf8(void)
{
    aq_crew_t c;

    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    crew_state(&c, 1000, 0, "idle", "\xE4\xBB\xBB\xE5\x8A\xA1\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89", "", 1);
    CHECK(strlen(c.s[0].title) == 15 && utf8_ok(c.s[0].title)); /* short titles are kept whole */
    /* 0.3.3: the limit is 48 bytes: 16 hanzi fit exactly, a 17th is dropped whole; "ab" + 15 hanzi = 47, the 16th would need 50 */
    char t[200] = "";
    for (int i = 0; i < 20; i++) {
        strcat(t, "\xE4\xBB\xBB");
    }
    crew_state(&c, 1000, 1, "idle", t, "", 2);
    CHECK(strlen(c.s[1].title) == 48 && utf8_ok(c.s[1].title));
    snprintf(t, sizeof(t), "ab");
    for (int i = 0; i < 20; i++) {
        strcat(t, "\xE4\xBB\xBB");
    }
    crew_state(&c, 1000, 2, "idle", t, "", 3);
    CHECK(strlen(c.s[2].title) == 47 && utf8_ok(c.s[2].title));
    /* a title of exactly 48 ASCII bytes and the tool name keep working; a frame over the length limit is refused without a change */
    crew_state(&c, 1000, 3, "idle", "0123456789012345678901234567890123456789ABCDEFGH", "fs_write", 4);
    CHECK(strlen(c.s[3].title) == 48 && strcmp(c.s[3].tool, "fs_write") == 0);
    uint32_t bad = c.frames_bad;
    char     big[400], r[400];
    memset(big, 'x', sizeof(big));
    big[330] = '\0';
    CHECK(aq_crew_line(&c, big, 1000, "0.3.3", r, sizeof(r)) == 0 && c.frames_bad == bad + 1U);
    crew_state(&c, 1000, 0, "idle", "0123456789012345678901234567890123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789012345678901234", "", 5);
    CHECK(strlen(c.s[0].title) == 48 && c.s[0].st == AQ_CST_IDLE); /* long title: cut, not refused (the frame is still under 300 bytes) */
}

/* 0.3.3: wrapping of the label text: one line when it fits, two lines for a long title, English at spaces, "..." at the end */
static void test_label_wrap(void)
{
    char l1[200], l2[200];
    int  box[4];

    aq_ui_wrap("main", l1, l2, sizeof(l1), 96);
    CHECK(strcmp(l1, "main") == 0 && l2[0] == '\0');
    aq_ui_wrap("\xE9\x83\xA8\xE7\xBD\xB2\xE7\x94\x9F\xE4\xBA\xA7", l1, l2, sizeof(l1), 96); /* 4 hanzi: one line */
    CHECK(l2[0] == '\0' && utf8_ok(l1));
    char zh[200] = ""; /* 12 hanzi = 8 on the first line + 4 on the second */
    for (int i = 0; i < 12; i++) {
        strcat(zh, "\xE4\xBB\xBB");
    }
    aq_ui_wrap(zh, l1, l2, sizeof(l1), 96);
    CHECK(strlen(l1) == 24 && strlen(l2) == 12 && utf8_ok(l1) && utf8_ok(l2) && strstr(l2, "...") == NULL);
    zh[0] = '\0'; /* 20 hanzi: the second line is cut with "..." */
    for (int i = 0; i < 20; i++) {
        strcat(zh, "\xE4\xBB\xBB");
    }
    aq_ui_wrap(zh, l1, l2, sizeof(l1), 96);
    CHECK(strlen(l1) == 24 && utf8_ok(l2) && utf8_w(l2) <= 96 && strlen(l2) > 3 && strcmp(l2 + strlen(l2) - 3, "...") == 0);
    aq_ui_wrap("fix the flaky network test now", l1, l2, sizeof(l1), 96); /* English breaks at a space, not inside a word */
    CHECK(strcmp(l1, "fix the flaky") == 0 && strcmp(l2, "network test now") == 0);
    aq_ui_wrap("abcdefghijklmnopqrstuvwxyz", l1, l2, sizeof(l1), 96); /* no space: break at the width */
    CHECK(strlen(l1) == 16 && strcmp(l2, "qrstuvwxyz") == 0);
    aq_ui_wrap("0123456789012345678901234567890123456789ABCDEFGH", l1, l2, sizeof(l1), 96); /* 48 bytes */
    CHECK(strlen(l1) == 16 && utf8_w(l2) <= 96);
    for (int maxw = 24; maxw <= 120; maxw++) { /* never wider than the limit, always whole characters, whatever the text */
        aq_ui_wrap("a\xE4\xB8\xAD" "b c\xE6\x96\x87 d\xF0\x9F\x90\x9F" "efghij klmnop qrstuvw xyz", l1, l2, sizeof(l1), maxw);
        CHECK(utf8_ok(l1) && utf8_ok(l2) && utf8_w(l1) <= maxw && utf8_w(l2) <= maxw);
    }
    /* the pill never leaves the screen, also for a ghost at the bottom, and never covers the area above the head (the "!" bubble) */
    for (int gy = 40; gy <= 220; gy += 10) {
        int want = gy + AQ_KIRO_H / 2 + 1, head = gy - AQ_KIRO_H / 2;
        CHECK(aq_ui_label_box(zh, 160, want, head, box) == 1);
        CHECK(box[0] >= 0 && box[1] >= head && box[0] + box[2] <= AQ_W && box[1] + box[3] <= AQ_H);
        CHECK(aq_ui_label_box("main", 5, want, head, box) == 1 && box[0] >= 0 && box[1] + box[3] <= AQ_H);
        CHECK(aq_ui_label_box("main", 315, want, head, box) == 1 && box[0] + box[2] <= AQ_W);
    }
    CHECK(aq_ui_label_box("", 160, 100, 0, box) == 0);
}

static int q_diff_bbox(const uint16_t *a, const uint16_t *b, int *x0, int *y0, int *x1, int *y1)
{
    int n = 0;

    *x0 = AQ_W;
    *y0 = AQ_H;
    *x1 = *y1 = -1;
    for (int y = 0; y < AQ_H; y++) {
        for (int x = 0; x < AQ_W; x++) {
            if (a[y * AQ_W + x] != b[y * AQ_W + x]) {
                n++;
                *x0 = x < *x0 ? x : *x0;
                *y0 = y < *y0 ? y : *y0;
                *x1 = x > *x1 ? x : *x1;
                *y1 = y > *y1 ? y : *y1;
            }
        }
    }
    return n;
}

/* waiting: no waving arm (no pixel beside the ghost), the ghost sways, the "!" bubble hops */
static void test_crew_waiting_look(void)
{
    static uint16_t bg[Q_N], fb[Q_N];
    aq_crew_t       c;
    aq_crew_fx_t    fx;
    aq_world_t      w;
    aq_view_t       v = {0};
    float           rgb[3];
    uint32_t        now = 1000;
    int             lmin = 999, lmax = -999, tmin = 999, tmax = -999, bad = 0;

    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 3);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    crew_state(&c, now, 0, "waiting", "ask", "", 1);
    for (int i = 0; i < 100; i++, now += 50) { /* settle at the front */
        aq_world_step(&w, 0.05F);
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    CHECK(fx.top == AQ_CST_WAITING && fx.gy > 140.0F && aq_crew_fx_led(&fx, &c, now, rgb) > 0.0F && rgb[0] > rgb[2]); /* amber breathing stays */
    v.feed_mark = -1.0F;
    v.time      = w.time;
    aq_render_frame(bg, &w, &v);
    int gx = (int)fx.gx, gy = (int)fx.gy;
    for (int i = 0; i < 80; i++, now += 50) { /* 4 s: several sway and hop cycles; the tank itself stands still */
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F); /* (nothing feeds the tank in this state) */
        memcpy(fb, bg, sizeof(fb));
        aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, 0.0F);
        /* 0.3.0 drew a white arm line and a hand dot at x = gx+16..gx+35, y = gy-28..gy+3. The ghost itself reaches gx+23 (+5 swaying),
         * so the strip beside it must be untouched (rows kept above the small fish's alert dot) */
        for (int y = gy - 24; y <= gy - 6; y++) {
            for (int x = gx + 29; x <= gx + 42; x++) {
                bad += fb[y * AQ_W + x] != bg[y * AQ_W + x];
            }
        }
        for (int x = gx - 42; x < gx - 29; x++) { /* and nothing on the other side either */
            for (int y = gy - 24; y <= gy - 6; y++) {
                bad += fb[y * AQ_W + x] != bg[y * AQ_W + x];
            }
        }
        int l = 999, t = 999;
        for (int x = gx - 40; x <= gx + 40 && l == 999; x++) { /* left edge of the ghost on the rows around its middle */
            for (int y = gy - 4; y <= gy + 4; y++) {
                if (fb[y * AQ_W + x] != bg[y * AQ_W + x]) {
                    l = x;
                    break;
                }
            }
        }
        for (int y = gy - 80; y <= gy - 30 && t == 999; y++) { /* top of the bubble above the head */
            for (int x = gx - 14; x <= gx + 14; x++) {
                if (fb[y * AQ_W + x] != bg[y * AQ_W + x]) {
                    t = y;
                    break;
                }
            }
        }
        lmin = l < lmin ? l : lmin;
        lmax = l > lmax ? l : lmax;
        tmin = t < tmin ? t : tmin;
        tmax = t > tmax ? t : tmax;
    }
    CHECK(bad == 0);
    CHECK(lmax - lmin >= 6 && lmax - lmin <= 12); /* sways about +-5 px */
    CHECK(tmax - tmin >= 3 && tmax - tmin <= 8);  /* the bubble hops, it does not blink away */
    CHECK(tmax < 999);                            /* the bubble is there in every frame */
}

/* session labels on the tank */
static void test_crew_labels(void)
{
    static uint16_t bg[Q_N], fb[Q_N];
    aq_crew_t       c;
    aq_crew_fx_t    fx;
    aq_world_t      w;
    aq_view_t       v = {0};
    uint32_t        now = 1000;
    int             x0, y0, x1, y1;

    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 3);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    aq_render_frame(bg, &w, &v);

    /* nothing connected / not active: nothing is drawn */
    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
    CHECK(memcmp(fb, bg, sizeof(fb)) == 0);

    /* one running session: a tag under the ghost, centred on it, inside the 4 + 9 + 3 + text + 4 pill */
    crew_state(&c, now, 1, "running", "build", "", 1);
    for (int i = 0; i < 60; i++, now += 50) {
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
    CHECK(q_diff_bbox(fb, bg, &x0, &y0, &x1, &y1) > 100);
    int gx = (int)fx.gx, gy = (int)fx.gy;
    CHECK(y0 >= gy + AQ_KIRO_H / 2 && y1 <= gy + AQ_KIRO_H / 2 + 16);
    CHECK(x1 - x0 + 1 == 4 + 9 + 3 + 30 + 4);         /* "build" = 5 x 6 px */
    CHECK(abs((x0 + x1) / 2 - gx) <= 2 || x0 == 2 || x1 == AQ_W - 3);
    /* the pill is see-through: a pixel of the water shows through (darker, not replaced) */
    CHECK(fb[(y0 + 1) * AQ_W + x0 + 1] != bg[(y0 + 1) * AQ_W + x0 + 1]);

    /* an empty title: no tag; a long title is cut: never wider than the limit */
    crew_state(&c, now, 1, "running", "", "", 2);
    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
    CHECK(memcmp(fb, bg, sizeof(fb)) == 0);
    crew_state(&c, now, 1, "running", "abcdefghijklmno", "", 3);
    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
    q_diff_bbox(fb, bg, &x0, &y0, &x1, &y1);
    CHECK(x1 - x0 + 1 == 4 + 9 + 3 + 90 + 4); /* 0.3.3: 15 x 6 = 90 px fits on one line (limit 96) */

    /* with a waiting session in slot 3 and the running one in slot 1: the ghost acts the waiting one (top), the running one gets no tag */
    crew_state(&c, now, 1, "running", "run", "", 4);
    crew_state(&c, now, 3, "waiting", "ask", "", 5);
    for (int i = 0; i < 60; i++, now += 50) {
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
    q_diff_bbox(fb, bg, &x0, &y0, &x1, &y1);
    CHECK(x1 - x0 + 1 == 4 + 9 + 3 + 18 + 4 && y1 - y0 + 1 == 14); /* only "ask" under the ghost */
    /* after the knob press the waiting one is idle: the running one is the top session again */
    char out[400];
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
    q_diff_bbox(fb, bg, &x0, &y0, &x1, &y1);
    CHECK(x1 - x0 + 1 == 4 + 9 + 3 + 18 + 4); /* "run" */

    /* two sessions waiting: the second one gets a tag under its own fish, and the two tags never overlap */
    crew_state(&c, now, 1, "waiting", "second", "", 6);
    crew_state(&c, now, 3, "waiting", "third", "", 7);
    for (int i = 0; i < 80; i++, now += 50) {
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
    CHECK(q_diff_bbox(fb, bg, &x0, &y0, &x1, &y1) > 100);
    CHECK(utf8_ok(c.s[1].title));
}

static void test_crew_sessions_page(void)
{
    static uint16_t fb[Q_N];
    aq_settings_t   s;
    aq_det_cfg_t    det;
    aq_ble_cfg_t    ble;
    aq_menu_t       m;
    aq_live_t       live = {0};
    aq_ui_view_t    uv   = {0};
    aq_world_t      w;
    aq_view_t       v = {0};
    char            hint[96];

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_open(&m);
    aq_menu_goto(&m, AQM_CREW_ST);
    CHECK(m.page == 0U);
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* the status row opens the sessions page */
    CHECK(m.page == 2U && !m.editing && m.open);
    aq_menu_event(&m, AQ_EV_ENC_CW);    /* read only: the knob changes nothing */
    aq_menu_event(&m, AQ_EV_ENC_CCW);
    CHECK(m.page == 2U && aq_menu_sel_item(&m) == AQM_CREW_ST && !m.changed);
    aq_menu_event(&m, AQ_EV_ENC_PRESS); /* press = back */
    CHECK(m.page == 0U && m.open);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_K6);        /* K6 = back too (it does not leave the menu from here) */
    CHECK(m.page == 0U && m.open);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_LONG);  /* long press = leave the menu */
    CHECK(!m.open && m.page == 0U);

    /* texts: both languages, every state and fish name exists and differs */
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        for (int st = 0; st < AQ_CST_COUNT; st++) {
            CHECK(aq_tr(AQT_CRS_OFF + st)[0] != '\0');
            for (int o = st + 1; o < AQ_CST_COUNT; o++) {
                CHECK(strcmp(aq_tr(AQT_CRS_OFF + st), aq_tr(AQT_CRS_OFF + o)) != 0);
            }
        }
        for (int i = 0; i < AQ_CREW_SLOTS; i++) {
            CHECK(aq_tr(AQT_FISH_0 + i)[0] != '\0');
        }
        aq_menu_open(&m);
        m.page = 2;
        aq_menu_hint(&m, hint, sizeof(hint));
        CHECK(strcmp(hint, aq_tr(AQT_H_CREW)) == 0);
        aq_menu_close(&m);
    }
    g_aq_lang = AQ_LANG_ZH;
    CHECK(strcmp(aq_tr(AQT_CRS_OFF), "\xE7\xA9\xBA\xE6\xA7\xBD") == 0 && strcmp(aq_tr(AQT_CRS_WAIT), "\xE7\xAD\x89\xE4\xBD\xA0\xE7\xA1\xAE\xE8\xAE\xA4") == 0);
    CHECK(strcmp(aq_tr(AQT_FISH_0), "\xE6\xA9\x99\xE8\x89\xB2\xE9\xB1\xBC") == 0); /* 橙色鱼 */

    /* the page draws: row 0's colour block is the slot colour, an empty slot is a frame only */
    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 3);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    memset(&live, 0, sizeof(live));
    live.crew_conn = AQ_CC_OK;
    live.crew_n    = 1;
    live.crew_st[0] = AQ_CST_RUNNING;
    snprintf(live.crew_title[0], sizeof(live.crew_title[0]), "main");
    uv.menu  = &m;
    uv.live  = &live;
    uv.toast = -1;
    aq_menu_open(&m);
    m.page = 2;
    aq_render_frame(fb, &w, &v);
    aq_ui_draw(fb, &uv);
    const uint8_t *c0 = aq_crew_fx_slot_rgb(0), *c1 = aq_crew_fx_slot_rgb(1); /* the theme's slot colours (0.4.0) */
    CHECK(fb[(21 + 10 + 5) * AQ_W + 10 + 5] == rgb565(c0[0], c0[1], c0[2]));  /* slot 0: filled */
    CHECK(fb[(21 + 32 + 10 + 5) * AQ_W + 10 + 5] != rgb565(c1[0], c1[1], c1[2])); /* slot 1 is empty: only a frame, the middle is not filled */
    CHECK(fb[(21 + 32 + 10) * AQ_W + 10 + 5] == rgb565(c1[0], c1[1], c1[2]));     /* ... whose top edge is */
    aq_menu_close(&m);
}

/* a code point the font does not have (rare hanzi, emoji, a broken byte) is a hollow box of the character's width */
static void test_font_placeholder(void)
{
    static uint16_t fb[Q_N], fb2[Q_N];
    aq_settings_t   s;
    aq_det_cfg_t    det;
    aq_ble_cfg_t    ble;
    aq_menu_t       m;
    aq_live_t       live = {0};
    aq_ui_view_t    uv   = {0};
    aq_world_t      w;
    aq_view_t       v = {0};
    const uint16_t  ink = rgb565(190, 215, 235);
    /* the session title is drawn at (204, 21 + 9) on the sessions page */
    const char *titles[3] = {"\xE9\xBC\x97",             /* U+9F97, a GB2312 hanzi the font lacks */
                             "\xF0\x9F\x90\x9F",         /* an emoji: 4 bytes, one box */
                             "\xFF\xFE"};                /* two broken bytes: one box each */
    const int   boxes[3]  = {1, 1, 2};

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 3);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    uv.menu     = &m;
    uv.live     = &live;
    uv.toast    = -1;
    aq_menu_open(&m);
    m.page          = 2;
    live.crew_st[0] = AQ_CST_IDLE;
    for (int k = 0; k < 3; k++) {
        snprintf(live.crew_title[0], sizeof(live.crew_title[0]), "%s", titles[k]);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        for (int b = 0; b < boxes[k]; b++) {
            int x = 204 + b * 12, y = 30;
            CHECK(fb[(y + 1) * AQ_W + x + 1] == ink && fb[(y + 1) * AQ_W + x + 10] == ink);   /* top edge */
            CHECK(fb[(y + 10) * AQ_W + x + 1] == ink && fb[(y + 10) * AQ_W + x + 10] == ink); /* bottom edge */
            CHECK(fb[(y + 5) * AQ_W + x + 1] == ink && fb[(y + 5) * AQ_W + x + 10] == ink);   /* sides */
            CHECK(fb[(y + 5) * AQ_W + x + 5] != ink);                                          /* hollow */
            CHECK(fb[(y + 0) * AQ_W + x + 5] != ink && fb[(y + 11) * AQ_W + x + 5] != ink);   /* a box inside the cell */
        }
        CHECK(fb[(30 + 5) * AQ_W + 204 + boxes[k] * 12 + 1] != ink); /* nothing after the last box */
    }
    /* a known hanzi is a real glyph, not a box */
    snprintf(live.crew_title[0], sizeof(live.crew_title[0]), "\xE4\xB8\xAD");
    aq_render_frame(fb2, &w, &v);
    aq_ui_draw(fb2, &uv);
    CHECK(memcmp(fb, fb2, sizeof(fb)) != 0);
    CHECK(!(fb2[(30 + 5) * AQ_W + 204 + 1] == ink && fb2[(30 + 5) * AQ_W + 204 + 10] == ink && fb2[(30 + 1) * AQ_W + 204 + 1] == ink));
}

static void test_031(void)
{
    test_font_gb2312();
    test_ui_fit();
    test_crew_title_utf8();
    test_label_wrap();
    test_crew_waiting_look();
    test_crew_labels();
    test_crew_sessions_page();
    test_font_placeholder();
}

/* screenshots */
static void shots_031(const char *dir)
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
    uint32_t        now;

    CHECK(aq_render_init(malloc) == 0);
    /* waiting: a few frames of the sway (for a GIF), day and night */
    for (int night = 0; night < 2; night++) {
        aq_world_init(&w, 3);
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        aq_crew_fx_init(&fx);
        w.night  = night;
        w.nightf = (float)night;
        now      = 1000;
        crew_state(&c, now, 0, "waiting", "\xE9\x83\xA8\xE7\xBD\xB2\xE7\x94\x9F\xE4\xBA\xA7", "", 1); /* 部署生产 */
        for (int i = 0; i < 80; i++, now += 50) {
            aq_world_step(&w, 0.05F);
            aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
        }
        for (int f = 0; f < 24; f++, now += 50) {
            aq_world_step(&w, 0.05F);
            aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
            v.feed_mark = -1.0F;
            v.time      = w.time;
            aq_render_frame(fb, &w, &v);
            aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
            aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
            snprintf(nm, sizeof(nm), "wait_%s_%02d", night ? "night" : "day", f);
            write_ppm(dir, nm, fb);
        }
    }
    /* main screen with Chinese session names: all four slots, day and night; and a long title */
    static const char *const sets[6][4] = {
        {"\xE9\x83\xA8\xE7\xBD\xB2\xE7\x94\x9F\xE4\xBA\xA7", "\xE4\xBF\xAE\xE5\xA4\x8D\xE6\xB5\x8B\xE8\xAF\x95", "notes", "\xE4\xBB\xA3\xE7\xA0\x81\xE8\xB5\xB0\xE6\x9F\xA5"}, /* 部署生产 修复测试 notes 代码走查 */
        {"abcdefghijklmno", "\xE5\x8D\x81\xE4\xBA\x94\xE4\xB8\xAA\xE5\xAD\x97\xE7\x9A\x84\xE5\xBE\x88\xE9\x95\xBF", "", ""},                                        /* long ASCII, 5 hanzi + ... */
        {"\xE9\xBC\x97\xE8\xA1\xAE\xE6\xB5\x8B\xE8\xAF\x95", "\xF0\x9F\x90\x9F\xE9\xB1\xBC", "", ""},                                                       /* missing glyphs */
        {"\xE4\xBF\xAE\xE5\xA4\x8D\xE6\x94\xAF\xE4\xBB\x98\xE6\xA8\xA1\xE5\x9D\x97\xE7\x9A\x84\xE5\xB9\xB6\xE5\x8F\x91\xE9\x97\xAE\xE9\xA2\x98\xE5\xB9\xB6\xE8\xA1\xA5\xE5\x85\x85\xE6\xB5\x8B\xE8\xAF\x95", "", "", ""}, /* 修复支付模块的并发问题并补充测试: two lines */
        {"fix the flaky network test and update the docs", "refactor the payment module", "", ""},                              /* English: wraps at a space */
        {"\xE4\xBF\xAE\xE5\xA4\x8D\xE6\x94\xAF\xE4\xBB\x98\xE6\xA8\xA1\xE5\x9D\x97\xE7\x9A\x84\xE5\xB9\xB6\xE5\x8F\x91\xE9\x97\xAE\xE9\xA2\x98\xE5\xB9\xB6\xE8\xA1\xA5\xE5\x85\x85\xE6\xB5\x8B\xE8\xAF\x95", "", "", ""}}; /* ghost pushed to the bottom */
    static const char *const sts[6][4] = {{"waiting", "running", "idle", "tool"}, {"running", "waiting", "off", "off"}, {"waiting", "running", "off", "off"},
                                          {"waiting", "off", "off", "off"}, {"waiting", "running", "off", "off"}, {"running", "off", "off", "off"}};
    static const char *const names[6]  = {"main", "long", "missing", "twolines_zh", "twolines_en", "bottom"};
    for (int set = 0; set < 6; set++) {
        for (int night = 0; night < 2; night++) {
            aq_world_init(&w, 4);
            aq_crew_init(&c);
            aq_crew_enable(&c, 1);
            aq_crew_fx_init(&fx);
            w.night  = night;
            w.nightf = (float)night;
            now      = 1000;
            for (int i = 0; i < 4; i++) {
                if (strcmp(sts[set][i], "off") != 0) {
                    crew_state(&c, now, i, sts[set][i], sets[set][i], "", i + 1);
                }
            }
            for (int i = 0; i < 100; i++, now += 50) {
                aq_world_step(&w, 0.05F);
                aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
            }
            if (set == 5) {
                fx.gy = 205.0F; /* the ghost at the bottom of the tank: the label has to move up */
            }
            v.feed_mark = -1.0F;
            v.time      = w.time;
            aq_render_frame(fb, &w, &v);
            aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
            aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
            snprintf(nm, sizeof(nm), "labels_%s_%s", names[set], night ? "night" : "day");
            write_ppm(dir, nm, fb);
        }
    }
    /* the menu: the Crew link row and the sessions page, Chinese and English */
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
    snprintf(uv.clock, sizeof(uv.clock), "12:30");
    live.rssi      = -127;
    live.crew_conn = AQ_CC_OK;
    live.crew_n    = 3;
    live.crew_st[0] = AQ_CST_WAITING;
    live.crew_st[1] = AQ_CST_RUNNING;
    live.crew_st[2] = AQ_CST_OFF;
    live.crew_st[3] = AQ_CST_TOOL;
    snprintf(live.crew_title[0], sizeof(live.crew_title[0]), "\xE9\x83\xA8\xE7\xBD\xB2\xE7\x94\x9F\xE4\xBA\xA7");
    snprintf(live.crew_title[1], sizeof(live.crew_title[1]), "fix flaky test");
    snprintf(live.crew_title[3], sizeof(live.crew_title[3]), "\xE4\xBF\xAE\xE5\xA4\x8D\xE6\x94\xAF\xE4\xBB\x98\xE6\xA8\xA1\xE5\x9D\x97\xE7\x9A\x84\xE5\xB9\xB6\xE5\x8F\x91\xE9\x97\xAE\xE9\xA2\x98\xE5\xB9\xB6\xE8\xA1\xA5\xE5\x85\x85\xE6\xB5\x8B\xE8\xAF\x95"); /* long: cut with ... on the page */
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        aq_menu_close(&m);
        aq_menu_open(&m);
        s.crew_on = 1;
        aq_menu_goto(&m, AQM_CREW_ST);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "sessions_row_%s", lang ? "en" : "zh");
        write_ppm(dir, nm, fb);
        aq_menu_event(&m, AQ_EV_ENC_PRESS);
        aq_render_frame(fb, &w, &v);
        aq_ui_draw(fb, &uv);
        snprintf(nm, sizeof(nm), "sessions_page_%s", lang ? "en" : "zh");
        write_ppm(dir, nm, fb);
    }
    g_aq_lang = AQ_LANG_ZH;
}
