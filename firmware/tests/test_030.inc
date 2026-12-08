/* Tests of the 0.3.0 Kiro Crew interaction (included by test_host.c): frame parsing, state machine, 30 s timeout, switch off =
 * no effect, acknowledgement, menu rows and the look (screenshots with --ppm). */

#include "aq_crew.h"
#include "aq_crew_fx.h"

/* wrap a JSON text into a frame with the XOR checksum */
static void crew_frame(char *out, size_t n, const char *json)
{
    snprintf(out, n, "%s*%02X\n", json, (unsigned)aq_crew_xor(json, strlen(json)));
}

static size_t crew_send(aq_crew_t *c, uint32_t now, const char *json, char *reply, size_t rn)
{
    char f[400];

    crew_frame(f, sizeof(f), json);
    return aq_crew_line(c, f, now, "0.3.0", reply, rn);
}

static void crew_state(aq_crew_t *c, uint32_t now, int slot, const char *st, const char *title, const char *tool, int rev)
{
    char j[300], r[400];

    snprintf(j, sizeof(j), "{\"v\":1,\"seq\":%d,\"type\":\"state\",\"payload\":{\"slot\":%d,\"st\":\"%s\",\"title\":\"%s\",\"tool\":\"%s\",\"rev\":%d}}", rev,
             slot, st, title, tool, rev);
    (void)crew_send(c, now, j, r, sizeof(r));
}

static void test_crew_frames(void)
{
    aq_crew_t c;
    char      r[400], f[400];

    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    CHECK(aq_crew_is_frame("{\"v\":1,\"seq\":1}") && !aq_crew_is_frame("#STAT,fps=20") && !aq_crew_is_frame("FISH 3"));
    CHECK(aq_crew_xor("{}", 2) == (uint8_t)('{' ^ '}'));

    /* hello -> hello_ack with the switch state, connects */
    CHECK(aq_crew_conn(&c) == AQ_CC_WAIT);
    size_t n = crew_send(&c, 1000, "{\"v\":1,\"seq\":1,\"type\":\"hello\",\"payload\":{\"app\":\"aq-companion\",\"ver\":1}}", r, sizeof(r));
    CHECK(n > 0 && strstr(r, "\"type\":\"hello_ack\"") != NULL && strstr(r, "\"crew\":1") != NULL && strstr(r, "\"fw\":\"0.3.0\"") != NULL);
    CHECK(r[n - 1] == '\n' && r[n - 4] == '*'); /* checksum of our own reply is right */
    r[n - 1] = '\0';
    {
        size_t jl = n - 4;
        char   hex[3] = {r[n - 3], r[n - 2], 0};
        CHECK(aq_crew_xor(r, jl) == (uint8_t)strtoul(hex, NULL, 16));
        r[n - 1] = '\n';
    }
    CHECK(aq_crew_conn(&c) == AQ_CC_OK);

    /* a state frame sets the slot, truncates the title on a character boundary and gets a pong with the rev */
    n = crew_send(&c, 2000, "{\"v\":1,\"seq\":2,\"type\":\"state\",\"payload\":{\"slot\":2,\"st\":\"tool\",\"title\":\"0123456789abcd\xE4\xB8\xAD\xE6\x96\x87\",\"tool\":\"fs_write\",\"rev\":7}}", r, sizeof(r));
    CHECK(n > 0 && strstr(r, "\"type\":\"pong\"") != NULL && strstr(r, "\"rev\":7") != NULL);
    CHECK(aq_crew_slot_state(&c, 2, 2000) == AQ_CST_TOOL && aq_crew_slot_state(&c, 0, 2000) == AQ_CST_OFF);
    CHECK(strcmp(c.s[2].tool, "fs_write") == 0);
    CHECK(strlen(c.s[2].title) <= AQ_CREW_TITLE_MAX && strncmp(c.s[2].title, "0123456789abcd", 14) == 0);
    CHECK(strlen(c.s[2].title) == 20); /* 0.3.3: 14 + 2 hanzi = 20 bytes fit the 48-byte limit */
    CHECK(aq_crew_count(&c, 2000) == 1 && aq_crew_top(&c, 2000) == AQ_CST_TOOL);

    /* bad frames are counted and change nothing: checksum, version, unknown state, slot out of range, no frame shape */
    uint32_t bad = c.frames_bad;
    crew_frame(f, sizeof(f), "{\"v\":1,\"seq\":3,\"type\":\"state\",\"payload\":{\"slot\":1,\"st\":\"running\",\"rev\":8}}");
    f[10] ^= 1; /* corrupt one byte */
    CHECK(aq_crew_line(&c, f, 2100, "0.3.0", r, sizeof(r)) == 0 && aq_crew_slot_state(&c, 1, 2100) == AQ_CST_OFF);
    CHECK(crew_send(&c, 2100, "{\"v\":2,\"seq\":3,\"type\":\"state\",\"payload\":{\"slot\":1,\"st\":\"running\",\"rev\":8}}", r, sizeof(r)) == 0);
    CHECK(crew_send(&c, 2100, "{\"v\":1,\"seq\":3,\"type\":\"state\",\"payload\":{\"slot\":1,\"st\":\"flying\",\"rev\":8}}", r, sizeof(r)) == 0);
    CHECK(crew_send(&c, 2100, "{\"v\":1,\"seq\":3,\"type\":\"state\",\"payload\":{\"slot\":6,\"st\":\"idle\",\"rev\":8}}", r, sizeof(r)) == 0);
    CHECK(aq_crew_line(&c, "{\"v\":1,*00\n", 2100, "0.3.0", r, sizeof(r)) == 0);
    CHECK(c.frames_bad == bad + 5U && aq_crew_count(&c, 2100) == 1);
    /* an unknown type is ignored but is not an error and does not reconnect */
    CHECK(crew_send(&c, 2100, "{\"v\":1,\"seq\":3,\"type\":\"future\",\"payload\":{}}", r, sizeof(r)) == 0 && c.frames_bad == bad + 5U);

    /* ping keeps the link and answers with the board's rev */
    n = crew_send(&c, 5000, "{\"v\":1,\"seq\":4,\"type\":\"ping\",\"payload\":{\"rev\":9}}", r, sizeof(r));
    CHECK(n > 0 && strstr(r, "\"rev\":9") != NULL && strstr(r, "\"alert\":0") != NULL);

    /* off frees the slot */
    crew_state(&c, 5100, 2, "off", "", "", 10);
    CHECK(aq_crew_count(&c, 5100) == 0 && aq_crew_top(&c, 5100) == AQ_CST_OFF);
}

static void test_crew_timeout(void)
{
    aq_crew_t c;
    char      r[400];

    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    crew_state(&c, 1000, 0, "running", "a", "", 1);
    CHECK(aq_crew_conn(&c) == AQ_CC_OK && aq_crew_top(&c, 1000) == AQ_CST_RUNNING);
    aq_crew_tick(&c, 1000 + AQ_CREW_TIMEOUT_MS - 1U);
    CHECK(aq_crew_conn(&c) == AQ_CC_OK); /* just under 30 s of silence: still linked */
    aq_crew_tick(&c, 1000 + AQ_CREW_TIMEOUT_MS);
    CHECK(aq_crew_conn(&c) == AQ_CC_LOST && aq_crew_count(&c, 40000) == 0 && aq_crew_top(&c, 40000) == AQ_CST_OFF);
    CHECK(c.s[0].st == AQ_CST_OFF && c.s[0].title[0] == '\0'); /* nothing stays */
    /* any valid frame brings it back */
    CHECK(crew_send(&c, 41000, "{\"v\":1,\"seq\":5,\"type\":\"ping\",\"payload\":{\"rev\":2}}", r, sizeof(r)) > 0);
    CHECK(aq_crew_conn(&c) == AQ_CC_OK);
    /* wrap-safe */
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    crew_state(&c, 0xFFFFFF00U, 0, "idle", "", "", 1);
    aq_crew_tick(&c, 0xFFFFFF00U + 1000U);
    CHECK(aq_crew_conn(&c) == AQ_CC_OK);
    aq_crew_tick(&c, 0xFFFFFF00U + AQ_CREW_TIMEOUT_MS + 5U);
    CHECK(aq_crew_conn(&c) == AQ_CC_LOST);
}

static void test_crew_ack(void)
{
    aq_crew_t c;
    char      out[400];

    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    CHECK(aq_crew_ack(&c, 10, "knob", out, sizeof(out)) == 0); /* nothing to acknowledge: no frame, no change */
    crew_state(&c, 1000, 0, "waiting", "ask", "", 1);
    crew_state(&c, 1000, 1, "running", "run", "", 2);
    crew_state(&c, 1000, 3, "error", "bad", "", 3);
    CHECK(aq_crew_alerts(&c, 1500) == 2 && aq_crew_top(&c, 1500) == AQ_CST_ERROR);
    size_t n = aq_crew_ack(&c, 1500, "knob", out, sizeof(out));
    /* 0.3.5: the knob clears only the alert on the label (the error, slot 3); the waiting one stays and takes the label */
    CHECK(n > 0 && strstr(out, "\"type\":\"ack\"") != NULL && strstr(out, "\"slot\":3") != NULL && strstr(out, "\"why\":\"knob\"") != NULL);
    CHECK(aq_crew_alerts(&c, 1500) == 1 && aq_crew_slot_state(&c, 3, 1500) == AQ_CST_IDLE && aq_crew_slot_state(&c, 0, 1500) == AQ_CST_WAITING);
    CHECK(aq_crew_top(&c, 1500) == AQ_CST_WAITING && aq_crew_focus(&c, 1500, NULL, NULL, NULL) == 0);
    n = aq_crew_ack(&c, 1500, "knob", out, sizeof(out));
    CHECK(n > 0 && strstr(out, "\"slot\":0") != NULL);
    CHECK(aq_crew_alerts(&c, 1500) == 0 && aq_crew_slot_state(&c, 0, 1500) == AQ_CST_IDLE && aq_crew_slot_state(&c, 1, 1500) == AQ_CST_RUNNING);
    CHECK(aq_crew_top(&c, 1500) == AQ_CST_RUNNING && aq_crew_focus(&c, 1500, NULL, NULL, NULL) == 1);
    /* the same state resent by the Companion does not bring the alert back; a new state does */
    crew_state(&c, 2000, 0, "waiting", "ask", "", 4);
    CHECK(aq_crew_alerts(&c, 2000) == 0);
    crew_state(&c, 3000, 0, "running", "ask", "", 5);
    crew_state(&c, 4000, 0, "waiting", "ask2", "", 6);
    CHECK(aq_crew_alerts(&c, 4000) == 1);
    n = aq_crew_ack(&c, 4000, "whistle", out, sizeof(out));
    CHECK(n > 0 && strstr(out, "\"slot\":0") != NULL && strstr(out, "\"why\":\"whistle\"") != NULL);
    /* done and error fade to idle on their own */
    crew_state(&c, 10000, 2, "done", "", "", 7);
    CHECK(aq_crew_slot_state(&c, 2, 10000 + AQ_CREW_DONE_MS) == AQ_CST_DONE && aq_crew_slot_state(&c, 2, 10000 + AQ_CREW_DONE_MS + 1U) == AQ_CST_IDLE);
    crew_state(&c, 10000, 3, "idle", "", "", 8);
    crew_state(&c, 10000, 3, "error", "", "", 9);
    CHECK(aq_crew_slot_state(&c, 3, 10000 + AQ_CREW_ERROR_MS + 1U) == AQ_CST_IDLE);
}

/* the switch off: frames change nothing, nothing is drawn, the tank and the light are exactly as without the feature */
static void test_crew_off(void)
{
    static uint16_t fa[AQ_W * AQ_H], fb[AQ_W * AQ_H];
    aq_crew_t       c;
    aq_crew_fx_t    fx;
    aq_world_t      w1, w2;
    aq_view_t       v = {0};
    char            r[400];
    float           rgb[3] = {1, 2, 3};

    aq_crew_init(&c); /* never enabled */
    aq_crew_fx_init(&fx);
    CHECK(aq_crew_conn(&c) == AQ_CC_OFF);
    CHECK(crew_send(&c, 100, "{\"v\":1,\"seq\":1,\"type\":\"hello\",\"payload\":{\"app\":\"x\",\"ver\":1}}", r, sizeof(r)) > 0 &&
          strstr(r, "\"crew\":0") != NULL); /* the only answer: tells the Companion that the switch is off */
    CHECK(aq_crew_conn(&c) == AQ_CC_OFF && !c.connected);
    CHECK(crew_send(&c, 200, "{\"v\":1,\"seq\":2,\"type\":\"ping\",\"payload\":{\"rev\":3}}", r, sizeof(r)) == 0);
    crew_state(&c, 300, 0, "error", "x", "y", 4);
    CHECK(aq_crew_count(&c, 300) == 0 && aq_crew_alerts(&c, 300) == 0 && aq_crew_top(&c, 300) == AQ_CST_OFF);
    CHECK(aq_crew_ack(&c, 300, "knob", r, sizeof(r)) == 0);
    aq_crew_tick(&c, 1000000);
    CHECK(aq_crew_conn(&c) == AQ_CC_OFF);

    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w1, 5);
    aq_world_init(&w2, 5);
    for (int i = 0; i < 100; i++) {
        aq_world_step(&w1, 0.05F);
        aq_world_step(&w2, 0.05F);
        aq_crew_fx_step(&fx, &c, 300U + (uint32_t)i * 50U, &w2, 0.05F); /* what the main loop would do if it called it */
    }
    CHECK(memcmp(&w1, &w2, sizeof(w1)) == 0 && !aq_crew_fx_active(&fx));
    v.time = w1.time;
    aq_render_frame(fa, &w1, &v);
    memcpy(fb, fa, sizeof(fa));
    aq_crew_fx_draw(&fx, &c, &w1, 300, fb, 0, 0.0F);
    CHECK(memcmp(fa, fb, sizeof(fa)) == 0 && aq_crew_fx_led(&fx, &c, 300, rgb) == 0.0F);
    /* switching on and off again clears everything */
    aq_crew_enable(&c, 1);
    crew_state(&c, 400, 0, "waiting", "x", "", 5);
    CHECK(aq_crew_alerts(&c, 400) == 1);
    aq_crew_enable(&c, 0);
    CHECK(aq_crew_count(&c, 400) == 0 && aq_crew_conn(&c) == AQ_CC_OFF);
    /* a disconnected enabled link does not draw either */
    aq_crew_enable(&c, 1);
    aq_crew_fx_step(&fx, &c, 500, &w2, 0.05F);
    CHECK(!aq_crew_fx_active(&fx));
}

static void test_crew_fx(void)
{
    aq_crew_t    c;
    aq_crew_fx_t fx;
    aq_world_t   w;
    float        rgb[3] = {0};
    uint32_t     now = 1000;

    aq_world_init(&w, 9);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    crew_state(&c, now, 0, "idle", "a", "", 1);
    for (int i = 0; i < 40; i++, now += 50) {
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    CHECK(aq_crew_fx_active(&fx) && fx.top == AQ_CST_IDLE && aq_crew_fx_led(&fx, &c, now, rgb) == 0.0F);

    /* running: the ghost swims over a wide range */
    crew_state(&c, now, 0, "running", "a", "", 2);
    float xmin = 999.0F, xmax = -999.0F;
    for (int i = 0; i < 200; i++, now += 50) {
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
        xmin = fx.gx < xmin ? fx.gx : xmin;
        xmax = fx.gx > xmax ? fx.gx : xmax;
    }
    CHECK(fx.top == AQ_CST_RUNNING && xmax - xmin > 100.0F);

    /* waiting: the ghost comes to the front and the light turns amber, breathing */
    crew_state(&c, now, 0, "waiting", "a", "", 3);
    for (int i = 0; i < 60; i++, now += 50) {
        aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    }
    float wgt = aq_crew_fx_led(&fx, &c, now, rgb);
    CHECK(fx.top == AQ_CST_WAITING && fx.gy > 130.0F && wgt > 0.0F && rgb[0] > rgb[2] && rgb[1] > rgb[2]);
    /* acknowledged: back to the plain look of idle / running (the other slot decides) */
    char out[400];
    CHECK(aq_crew_ack(&c, now, "knob", out, sizeof(out)) > 0);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    CHECK(fx.top != AQ_CST_WAITING && aq_crew_fx_led(&fx, &c, now, rgb) == 0.0F);

    /* error: red flashing while it is not acknowledged (0.4.1; it was a 1.5 s flash), idle again after AQ_CREW_ERROR_MS */
    crew_state(&c, now, 1, "error", "b", "", 4);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    CHECK(fx.top == AQ_CST_ERROR && aq_crew_fx_led(&fx, &c, now + 100U, rgb) > 0.0F && rgb[0] > 0.0F && rgb[1] == 0.0F);
    CHECK(aq_crew_fx_led(&fx, &c, now + 2000U, rgb) > 0.0F && rgb[1] == 0.0F);
    CHECK(aq_crew_fx_led(&fx, &c, now + AQ_CREW_ERROR_MS + 100U, rgb) == 0.0F);

    /* done: one handful of food from the top, once */
    crew_state(&c, now, 1, "idle", "", "", 5);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    int food0 = aq_world_food_count(&w);
    crew_state(&c, now, 1, "done", "", "", 6);
    aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
    int food1 = aq_world_food_count(&w);
    CHECK(fx.top == AQ_CST_DONE && food1 > food0);
    aq_crew_fx_step(&fx, &c, now + 50U, &w, 0.05F);
    CHECK(aq_world_food_count(&w) <= food1);

    /* timeout: back to the plain tank */
    aq_crew_tick(&c, now + AQ_CREW_TIMEOUT_MS + 10000U);
    aq_crew_fx_step(&fx, &c, now + AQ_CREW_TIMEOUT_MS + 10000U, &w, 0.05F);
    CHECK(!aq_crew_fx_active(&fx));
}

static void test_crew_menu(void)
{
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_menu_t     m;
    aq_live_t     live = {0};
    const char   *label;
    char          val[64];

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    CHECK(s.crew_on == 0); /* default off */
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        aq_menu_row(&m, AQM_CREW, &live, &label, val, sizeof(val));
        CHECK(strstr(label, "Crew") != NULL && strcmp(val, aq_tr(AQT_V_OFF)) == 0);
        live.crew_conn = AQ_CC_WAIT;
        aq_menu_row(&m, AQM_CREW_ST, &live, &label, val, sizeof(val));
        CHECK(strstr(val, "Companion") != NULL);
        live.crew_conn = AQ_CC_OK;
        live.crew_n    = 3;
        aq_menu_row(&m, AQM_CREW_ST, &live, &label, val, sizeof(val));
        CHECK(strchr(val, '3') != NULL);
        live.crew_conn = AQ_CC_LOST;
        aq_menu_row(&m, AQM_CREW_ST, &live, &label, val, sizeof(val));
        CHECK(val[0] != '\0');
        live.crew_conn = AQ_CC_OFF;
    }
    g_aq_lang = AQ_LANG_ZH;
    /* toggling: turn the knob to the row, press, turn, press */
    aq_menu_open(&m);
    aq_menu_goto(&m, AQM_CREW);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_CW);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(s.crew_on == 1 && m.changed);
    /* the status row is read-only */
    aq_menu_goto(&m, AQM_CREW_ST);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(!m.editing);
    /* the setting survives a save round trip in the reserved byte */
    aq_save_t sv;
    memset(&sv, 0, sizeof(sv));
    sv.crew_on = 1;
    aq_save_seal(&sv);
    CHECK(aq_save_valid(&sv) && sv.crew_on == 1);
    aq_settings_default(&s);
    s.crew_on = 1;
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_open(&m);
    aq_menu_goto(&m, AQM_RESET); /* RESET restores the default, i.e. off */
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    aq_menu_event(&m, AQ_EV_ENC_PRESS);
    CHECK(s.crew_on == 0);
}

/* screenshots: six states (day and night), several sessions, menu rows */
static void shots_030(const char *dir)
{
    static uint16_t fb[AQ_W * AQ_H];
    static const char *const names[6] = {"idle", "running", "tool", "waiting", "error", "done"};
    aq_world_t     w;
    aq_crew_t      c;
    aq_crew_fx_t   fx;
    aq_view_t      v  = {0};
    aq_ui_view_t   uv = {0};
    aq_menu_t      m;
    aq_settings_t  s;
    aq_det_cfg_t   det;
    aq_ble_cfg_t   ble;
    aq_live_t      live = {0};
    char           nm[64];
    uint32_t       now = 1000;

    CHECK(aq_render_init(malloc) == 0);
    for (int night = 0; night < 2; night++) {
        for (int k = 0; k < 6; k++) {
            aq_world_init(&w, 3);
            aq_crew_init(&c);
            aq_crew_enable(&c, 1);
            aq_crew_fx_init(&fx);
            w.night  = night;
            w.nightf = (float)night;
            now      = 1000;
            crew_state(&c, now, 0, "idle", "main", "", 1);
            for (int i = 0; i < 60; i++, now += 50) {
                aq_world_step(&w, 0.05F);
                aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
            }
            crew_state(&c, now, 0, names[k], "main", k == 2 ? "fs_write" : "", 2);
            int steps = k == 5 ? 30 : (k == 1 ? 50 : 70);
            for (int i = 0; i < steps; i++, now += 50) {
                aq_world_step(&w, 0.05F);
                aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
            }
            v.feed_mark = -1.0F;
            v.time      = w.time;
            aq_render_frame(fb, &w, &v);
            aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
            snprintf(nm, sizeof(nm), "crew_%s_%s", names[k], night ? "night" : "day");
            write_ppm(dir, nm, fb);
        }
    }
    /* several sessions: running in front, others small at the back */
    for (int night = 0; night < 2; night++) {
        aq_world_init(&w, 4);
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        aq_crew_fx_init(&fx);
        w.night  = night;
        w.nightf = (float)night;
        now      = 1000;
        crew_state(&c, now, 0, "running", "build", "", 1);
        crew_state(&c, now, 1, "tool", "docs", "shell", 2);
        crew_state(&c, now, 2, "idle", "notes", "", 3);
        crew_state(&c, now, 3, "waiting", "deploy", "", 4);
        for (int i = 0; i < 90; i++, now += 50) {
            aq_world_step(&w, 0.05F);
            aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
        }
        v.time = w.time;
        aq_render_frame(fb, &w, &v);
        aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
        write_ppm(dir, night ? "crew_multi_night" : "crew_multi_day", fb);
    }
    /* menu rows (connected, 3 sessions) in both languages */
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
    for (int lang = 0; lang < 2; lang++) {
        g_aq_lang = (uint8_t)lang;
        for (int st = 0; st < 3; st++) {
            aq_menu_close(&m);
            aq_menu_open(&m);
            s.crew_on = st != 0 ? 1U : 0U;
            memset(&live, 0, sizeof(live));
            live.rssi      = -127;
            live.rms       = 300.0F;
            live.nf        = 40.0F;
            live.crew_conn = st == 0 ? AQ_CC_OFF : (st == 1 ? AQ_CC_WAIT : AQ_CC_OK);
            live.crew_n    = 3;
            aq_menu_goto(&m, AQM_CREW);
            aq_render_frame(fb, &w, &v);
            aq_ui_draw(fb, &uv);
            snprintf(nm, sizeof(nm), "crew_menu_%s_%d", lang ? "en" : "zh", st);
            write_ppm(dir, nm, fb);
        }
    }
    g_aq_lang = AQ_LANG_ZH;
}
