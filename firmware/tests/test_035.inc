/* Tests and screenshots of 0.3.5 (included by test_host.c): the ghost label follows the top priority group of the Kiro Crew
 * sessions (nothing when all are idle), sessions of the same group take turns every 4 s with an "n/m" tag, a new alert takes
 * the label at once, "got it" clears only the alert on the label. Uses crew_state, q_diff_bbox, Q_N, write_ppm. */

/* the main loop in miniature: tick the crew link, step the fish, 50 ms per step */
static void t035_run(aq_crew_t *c, aq_crew_fx_t *fx, aq_world_t *w, uint32_t *now, uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 50U) {
        *now += 50U;
        aq_crew_tick(c, *now);
        aq_world_step(w, 0.05F);
        aq_crew_fx_step(fx, c, *now, w, 0.05F);
    }
}

static int t035_label_px(const aq_crew_fx_t *fx, const aq_crew_t *c, const aq_world_t *w, uint32_t now, const uint16_t *bg, int box[4])
{
    static uint16_t fb[Q_N];

    memcpy(fb, bg, sizeof(fb));
    aq_ui_crew_labels(fb, 0, fx, c, w, now);
    return q_diff_bbox(fb, bg, &box[0], &box[1], &box[2], &box[3]);
}

static void test_035(void)
{
    static uint16_t bg[Q_N];
    aq_crew_t       c;
    aq_crew_fx_t    fx;
    aq_world_t      w;
    aq_view_t       v = {0};
    uint32_t        now = 1000;
    int             box[4], idx = 0, cnt = 0;
    char            out[400];

    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 3);
    v.feed_mark = -1.0F;
    v.time      = w.time;
    aq_render_frame(bg, &w, &v);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);

    /* 1. every watched session idle: no label at all, the ghost is the plain idle ghost */
    crew_state(&c, now, 0, "idle", "orange idle", "", 1);
    crew_state(&c, now, 1, "idle", "blue idle", "", 2);
    t035_run(&c, &fx, &w, &now, 2000);
    CHECK(aq_crew_focus(&c, now, NULL, NULL, NULL) == -1 && fx.active);
    CHECK(t035_label_px(&fx, &c, &w, now, bg, box) == 0);

    /* 2. done: the label shows while the celebration lasts, then it is gone */
    crew_state(&c, now, 0, "done", "orange done", "", 3);
    t035_run(&c, &fx, &w, &now, 1000);
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == 0 && cnt == 1 && t035_label_px(&fx, &c, &w, now, bg, box) > 100);
    t035_run(&c, &fx, &w, &now, AQ_CREW_DONE_MS);
    CHECK(aq_crew_slot_state(&c, 0, now) == AQ_CST_IDLE && aq_crew_focus(&c, now, NULL, NULL, NULL) == -1);
    CHECK(t035_label_px(&fx, &c, &w, now, bg, box) == 0);

    /* 3. three busy sessions (running and tool are one group): a turn every 4 s, tag 1/3 2/3 3/3 */
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    now = 1000;
    crew_state(&c, now, 0, "running", "build", "", 1);
    crew_state(&c, now, 1, "tool", "build", "", 2);
    crew_state(&c, now, 2, "running", "build", "", 3);
    CHECK(aq_crew_top(&c, now) == AQ_CST_TOOL);
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == 0 && idx == 1 && cnt == 3);
    CHECK(t035_label_px(&fx, &c, &w, now, bg, box) > 100 && box[2] - box[0] + 1 == 4 + 9 + 3 + 30 + 4 + 22); /* "build" + "1/3" */
    static const int want[3] = {0, 1, 2};
    uint32_t         t0 = now;
    for (int k = 0; k < 3; k++) {
        now = t0 + (uint32_t)k * AQ_CREW_ROTATE_MS + 3900U; /* just before the next turn: still the same one */
        aq_crew_tick(&c, now);
        CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == want[k] && idx == want[k] + 1 && cnt == 3);
        now += 100U; /* the turn */
        aq_crew_tick(&c, now);
        int next = want[(k + 1) % 3];
        CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == next && idx == next + 1 && cnt == 3);
    }
    /* a short fade-in right after a change: the new label starts fainter than it ends */
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    static uint16_t f1[Q_N], f2[Q_N];
    memcpy(f1, bg, sizeof(f1));
    aq_ui_crew_labels(f1, 0, &fx, &c, &w, now);
    memcpy(f2, bg, sizeof(f2));
    aq_ui_crew_labels(f2, 0, &fx, &c, &w, now + 400U);
    CHECK(memcmp(f1, f2, sizeof(f1)) != 0);

    /* 4. a new waiting session takes the label at once and restarts the turn; a second one does the same */
    now += 1500U;
    aq_crew_tick(&c, now);
    CHECK(aq_crew_focus(&c, now, NULL, NULL, NULL) == 0);
    crew_state(&c, now, 3, "waiting", "ask", "", 4);
    uint32_t age = 99;
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, &age) == 3 && idx == 1 && cnt == 1 && age == 0);
    now += 3000U;
    crew_state(&c, now, 1, "error", "bad", "", 5); /* error outranks waiting: its group is alone at the top */
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, &age) == 1 && idx == 1 && cnt == 1 && age == 0);
    crew_state(&c, now + 100U, 2, "error", "bad2", "", 6); /* two errors: 1/2 then the newcomer takes it */
    CHECK(aq_crew_focus(&c, now + 100U, &idx, &cnt, &age) == 2 && idx == 2 && cnt == 2 && age == 0);
    now += 100U;

    /* 5. "got it" clears only the alert on the label, the other one stays and takes the label */
    size_t n = aq_crew_ack(&c, now, "knob", out, sizeof(out));
    CHECK(n > 0 && strstr(out, "\"slot\":2") != NULL);
    CHECK(aq_crew_alerts(&c, now) == 2 && aq_crew_slot_state(&c, 2, now) == AQ_CST_IDLE);
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == 1 && cnt == 1);
    n = aq_crew_ack(&c, now, "whistle", out, sizeof(out));
    CHECK(n > 0 && strstr(out, "\"slot\":1") != NULL);
    CHECK(aq_crew_focus(&c, now, NULL, NULL, NULL) == 3); /* the waiting one is next */
    n = aq_crew_ack(&c, now, "knob", out, sizeof(out));
    CHECK(n > 0 && strstr(out, "\"slot\":3") != NULL && aq_crew_alerts(&c, now) == 0);
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == 0 && cnt == 1); /* the one busy session left (slots 1 and 2 were errors, now acknowledged) */
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) == 0);
}

static void shots_035(const char *dir)
{
    static uint16_t fb[Q_N];
    aq_crew_t       c;
    aq_crew_fx_t    fx;
    aq_world_t      w;
    aq_view_t       v = {0};
    char            nm[64];
    /* 部署生产 / 修复测试 / 代码走查 */
    static const char *const zh[3] = {"\xE9\x83\xA8\xE7\xBD\xB2\xE7\x94\x9F\xE4\xBA\xA7", "\xE4\xBF\xAE\xE5\xA4\x8D\xE6\xB5\x8B\xE8\xAF\x95",
                                      "\xE4\xBB\xA3\xE7\xA0\x81\xE8\xB5\xB0\xE6\x9F\xA5"};

    CHECK(aq_render_init(malloc) == 0);
    for (int night = 0; night < 2; night++) {
        const char *dn = night ? "night" : "day";
        for (int scene = 0; scene < 3; scene++) {
            uint32_t now = 1000;
            aq_world_init(&w, 4);
            w.night  = night;
            w.nightf = (float)night;
            aq_crew_init(&c);
            aq_crew_enable(&c, 1);
            aq_crew_fx_init(&fx);
            if (scene == 0) { /* all idle */
                crew_state(&c, now, 0, "idle", zh[0], "", 1);
                crew_state(&c, now, 1, "idle", zh[1], "", 2);
            } else if (scene == 1) { /* three busy sessions: one picture per turn, then a GIF's frames every 200 ms */
                crew_state(&c, now, 0, "running", zh[0], "", 1);
                crew_state(&c, now, 1, "tool", zh[1], "", 2);
                crew_state(&c, now, 2, "running", zh[2], "", 3);
            } else { /* two waiting */
                crew_state(&c, now, 0, "waiting", zh[0], "", 1);
                crew_state(&c, now, 1, "waiting", zh[1], "", 2);
            }
            t035_run(&c, &fx, &w, &now, 1500);
            int frames = scene == 1 ? 62 : 1, step = scene == 1 ? 200 : 0;
            for (int f = 0; f < frames; f++) {
                if (f > 0) {
                    t035_run(&c, &fx, &w, &now, (uint32_t)step);
                }
                v.feed_mark = -1.0F;
                v.time      = w.time;
                aq_render_frame(fb, &w, &v);
                aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
                aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
                snprintf(nm, sizeof(nm), scene == 0 ? "035_all_idle_%s" : (scene == 1 ? "035_rotate_%s_%02d" : "035_two_waiting_%s"), dn, f);
                write_ppm(dir, nm, fb);
            }
        }
    }
}

/* knob paging: all non-idle sessions, priority first; manual choice holds 10 s; the knob still moves the feed point without labels */
static void test_035_manual(void)
{
    aq_crew_t    c;
    aq_crew_fx_t fx;
    aq_world_t   w;
    uint32_t     now = 1000;
    int          idx = 0, cnt = 0;
    char         out[400];

    aq_world_init(&w, 3);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    CHECK(aq_crew_browse(&c, now, 1) == 0); /* nothing connected: the turn is not used */
    crew_state(&c, now, 0, "idle", "a", "", 1);
    crew_state(&c, now, 1, "idle", "b", "", 2);
    CHECK(aq_crew_browse(&c, now, 1) == 0 && aq_crew_browse(&c, now, -1) == 0); /* all idle: no label, the turn moves the feed point */

    /* waiting (slot 2), running (0), tool (1): the list is 2, 0, 1 */
    crew_state(&c, now, 0, "running", "a", "", 3);
    crew_state(&c, now, 1, "tool", "b", "", 4);
    crew_state(&c, now, 2, "waiting", "c", "", 5);
    CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == 2 && !aq_crew_manual(&c, now));
    static const int fwd[4] = {0, 1, 2, 0};
    for (int k = 0; k < 4; k++) { /* clockwise: next, wraps round */
        now += 100U;
        CHECK(aq_crew_browse(&c, now, 1) == 1);
        CHECK(aq_crew_focus(&c, now, &idx, &cnt, NULL) == fwd[k] && cnt == 3 && aq_crew_manual(&c, now));
        CHECK(idx == (fwd[k] == 2 ? 1 : fwd[k] + 2));
    }
    now += 100U;
    CHECK(aq_crew_browse(&c, now, -1) == 1 && aq_crew_focus(&c, now, &idx, &cnt, NULL) == 2 && idx == 1); /* counter-clockwise: previous */
    CHECK(aq_crew_browse(&c, now, -1) == 1 && aq_crew_focus(&c, now, &idx, &cnt, NULL) == 1 && idx == 3);

    uint32_t t = now; /* when the knob last moved */
    /* the ghost acts the state of the session on the label */
    for (int i = 0; i < 10; i++) {
        now += 50U;
        aq_world_step(&w, 0.05F);
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    CHECK(fx.top == AQ_CST_TOOL && aq_crew_top(&c, now) == AQ_CST_WAITING);

    /* auto rotation is paused for 10 s, then the label goes back to the top group */
    aq_crew_tick(&c, t + 9900U);
    CHECK(aq_crew_focus(&c, t + 9900U, NULL, NULL, NULL) == 1 && aq_crew_manual(&c, t + 9900U));
    aq_crew_tick(&c, t + AQ_CREW_MANUAL_MS);
    CHECK(aq_crew_focus(&c, t + AQ_CREW_MANUAL_MS, &idx, &cnt, NULL) == 2 && cnt == 1 && !aq_crew_manual(&c, t + AQ_CREW_MANUAL_MS));
    now = t + AQ_CREW_MANUAL_MS;

    /* a new alert takes the label from the knob's choice at once */
    CHECK(aq_crew_browse(&c, now, 1) == 1 && aq_crew_focus(&c, now, NULL, NULL, NULL) == 0);
    crew_state(&c, now + 100U, 3, "error", "d", "", 6);
    CHECK(aq_crew_focus(&c, now + 100U, NULL, NULL, NULL) == 3 && !aq_crew_manual(&c, now + 100U));
    now += 100U;

    /* press while paging a busy session: the highest alert (the error, slot 3) is cleared; then the waiting one on the label */
    CHECK(aq_crew_browse(&c, now, 1) == 1 && aq_crew_browse(&c, now, 1) == 1 && aq_crew_focus(&c, now, NULL, NULL, NULL) == 0);
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0 && strstr(out, "\"slot\":3") != NULL);
    CHECK(aq_crew_focus(&c, now, NULL, NULL, NULL) == 2);
    CHECK(aq_crew_browse(&c, now, 1) == 1); /* page to a busy one, then ack the waiting one it is not on */
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0 && strstr(out, "\"slot\":2") != NULL);
    /* paged onto an alert, the press clears exactly that one */
    crew_state(&c, now, 2, "running", "c", "", 6);
    crew_state(&c, now, 2, "waiting", "c", "", 7);
    crew_state(&c, now, 3, "waiting", "d", "", 8);
    CHECK(aq_crew_focus(&c, now, NULL, NULL, NULL) == 3);
    CHECK(aq_crew_browse(&c, now, -1) == 1 && aq_crew_focus(&c, now, NULL, NULL, NULL) == 2);
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0 && strstr(out, "\"slot\":2") != NULL);
    CHECK(aq_crew_slot_state(&c, 3, now) == AQ_CST_WAITING && aq_crew_slot_state(&c, 2, now) == AQ_CST_IDLE);
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0 && aq_crew_alerts(&c, now) == 0);
    /* no alert left and a busy session on the label: the press is a feed */
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) == 0);
}

static void shots_035_manual(const char *dir)
{
    static uint16_t fb[Q_N];
    aq_crew_t       c;
    aq_crew_fx_t    fx;
    aq_world_t      w;
    aq_view_t       v = {0};
    char            nm[64];
    static const char *const zh[3] = {"\xE9\x83\xA8\xE7\xBD\xB2\xE7\x94\x9F\xE4\xBA\xA7", "\xE4\xBF\xAE\xE5\xA4\x8D\xE6\xB5\x8B\xE8\xAF\x95",
                                      "\xE4\xBB\xA3\xE7\xA0\x81\xE8\xB5\xB0\xE6\x9F\xA5"};

    CHECK(aq_render_init(malloc) == 0);
    for (int night = 0; night < 2; night++) {
        uint32_t now = 1000;
        aq_world_init(&w, 4);
        w.night  = night;
        w.nightf = (float)night;
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        aq_crew_fx_init(&fx);
        crew_state(&c, now, 0, "running", zh[0], "", 1);
        crew_state(&c, now, 1, "tool", zh[1], "", 2);
        crew_state(&c, now, 2, "waiting", zh[2], "", 3);
        t035_run(&c, &fx, &w, &now, 1500);
        for (int f = 0; f < 24; f++) { /* a turn of the knob every 1 s (5 frames of 200 ms): next, next, next, previous, previous */
            if (f % 5 == 0 && f > 0) {
                (void)aq_crew_browse(&c, now, f < 15 ? 1 : -1);
            }
            t035_run(&c, &fx, &w, &now, 200U);
            v.feed_mark = -1.0F;
            v.time      = w.time;
            aq_render_frame(fb, &w, &v);
            aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
            aq_ui_crew_labels(fb, 0, &fx, &c, &w, now);
            snprintf(nm, sizeof(nm), "035_manual_%s_%02d", night ? "night" : "day", f);
            write_ppm(dir, nm, fb);
        }
    }
}
