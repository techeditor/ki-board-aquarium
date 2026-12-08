/* Host tests of the pure parts: sound detector, tank simulation, renderer (no SDK).
 *   firmware/tests/run.sh            run the checks
 *   firmware/tests/run.sh --ppm DIR  also write sample frames (day, night, scare) as PPM files into DIR
 */
#define _DEFAULT_SOURCE 1 /* opendir / readdir under -std=c11 (test_046 lists the theme packs) */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aq_clock.h"
#include "aq_detect.h"
#include "aq_font12.h"
#include "aq_input.h"
#include "aq_kiro.h"
#include "aq_menu.h"
#include "aq_render.h"
#include "aq_save.h"
#include "aq_theme.h"
#include "aq_text.h"
#include "aq_ui.h"
#include "aq_world.h"

static int s_fail;
#define CHECK(c)                                                                                                  \
    do {                                                                                                          \
        if (!(c)) {                                                                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                   \
            s_fail++;                                                                                             \
        }                                                                                                         \
    } while (0)

static uint32_t s_rng = 12345;
static float    rnd(void)
{
    s_rng = s_rng * 1664525U + 1013904223U;
    return (float)((s_rng >> 8) & 0xFFFF) / 65536.0F - 0.5F;
}

/* 20 ms frames at 16 kHz */
static void make_frame(int16_t *x, float noise, float tone_amp, float tone_hz, float burst)
{
    static float ph;
    for (int i = 0; i < 320; i++) {
        ph += 6.2831853F * tone_hz / 16000.0F;
        float v = rnd() * 2.0F * noise + tone_amp * sinf(ph) + rnd() * 2.0F * burst;
        x[i]    = (int16_t)(v + 300.0F); /* with a DC offset like the ADC */
    }
}

static void test_detect(void)
{
    aq_det_t d;
    int16_t  x[320];
    uint32_t now = 1000;
    int      claps;

    aq_det_cfg_default(&d.cfg);
    aq_det_init(&d);
    for (int i = 0; i < 100; i++, now += 20) { /* two seconds of room noise */
        make_frame(x, 40.0F, 0, 0, 0);
        CHECK(aq_det_frame(&d, x, 320, now) == 0);
    }
    CHECK(d.claps == 0 && !d.blowing);
    make_frame(x, 40.0F, 0, 0, 12000.0F); /* a clap: loud broadband burst, then a decay */
    CHECK(aq_det_frame(&d, x, 320, now) == 1);
    now += 20;
    for (int i = 0; i < 20; i++, now += 20) {
        make_frame(x, 40.0F, 0, 0, 4000.0F / (float)(i + 2));
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.claps == 1); /* the decay is inside the refractory time and not a second clap */
    for (int i = 0; i < 50; i++, now += 20) {
        make_frame(x, 40.0F, 0, 0, 0);
        aq_det_frame(&d, x, 320, now);
    }
    claps = 0;
    for (int k = 0; k < 10; k++) { /* ten claps one second apart are ten claps */
        make_frame(x, 40.0F, 0, 0, 9000.0F);
        claps += aq_det_frame(&d, x, 320, now);
        now += 20;
        for (int i = 0; i < 49; i++, now += 20) {
            make_frame(x, 40.0F, 0, 0, 0);
            aq_det_frame(&d, x, 320, now);
        }
    }
    CHECK(claps == 10);
    /* speech-like low tone, loud but steady and low: not a clap, and (at 700 amplitude, hf low) a blow after 400 ms */
    uint32_t c0 = d.claps;
    for (int i = 0; i < 40; i++, now += 20) {
        make_frame(x, 40.0F, 1500.0F, 120.0F, 0);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.claps == c0);
    CHECK(d.blowing == 1 && d.blows == 1);
    for (int i = 0; i < 20; i++, now += 20) {
        make_frame(x, 40.0F, 0, 0, 0);
        aq_det_frame(&d, x, 320, now);
    }
    CHECK(d.blowing == 0);
}

static void test_world(void)
{
    aq_world_t w;

    aq_world_init(&w, 7);
    for (int i = 0; i < 20 * 120; i++) { /* two minutes at 20 steps/s */
        aq_world_step(&w, 0.05F);
        for (int k = 0; k < w.nfish; k++) {
            const aq_fish_t *f = &w.fish[k];
            CHECK(f->x >= 0 && f->x <= AQ_W && f->y >= AQ_SURFACE_Y && f->y <= AQ_SAND_Y);
            CHECK(f->x == f->x && f->y == f->y); /* no NaN */
        }
    }
    CHECK(aq_world_avg_hunger(&w) > 0.1F);
    /* make everyone hungry and feed: the food is eaten and hunger drops */
    for (int k = 0; k < w.nfish; k++) {
        w.fish[k].hunger = 0.9F;
    }
    float h0 = aq_world_avg_hunger(&w);
    aq_world_feed_spread(&w, 160.0F);
    CHECK(aq_world_food_count(&w) > 0);
    for (int i = 0; i < 20 * 40; i++) {
        aq_world_step(&w, 0.05F);
    }
    CHECK(w.eaten > 0);
    CHECK(aq_world_avg_hunger(&w) < h0);
    /* scare: speeds jump, then regroup (calm back to 1) */
    float v0 = 0;
    aq_world_scare(&w, 160, 120, 1.0F);
    for (int k = 0; k < w.nfish; k++) {
        v0 += sqrtf(w.fish[k].vx * w.fish[k].vx + w.fish[k].vy * w.fish[k].vy);
    }
    CHECK(v0 / (float)w.nfish > 70.0F);
    CHECK(w.calm == 0.0F);
    for (int i = 0; i < 20 * 10; i++) {
        aq_world_step(&w, 0.05F);
    }
    CHECK(w.calm > 0.99F);
}

static void test_save(void)
{
    aq_save_t a, b;

    memset(&a, 0, sizeof(a));

    a.seq   = 5;
    aq_save_seal(&a);
    CHECK(aq_save_valid(&a));
    b = a;
    b.seq = 6;
    aq_save_seal(&b);
    CHECK(aq_save_newer(&b, &a) && !aq_save_newer(&a, &b));
    b.hunger[3] ^= 1U; /* one flipped bit is caught by the CRC */
    CHECK(!aq_save_valid(&b));
    a.seq = 0xFFFFFFFFU;
    b     = a;
    b.seq = 0U; /* wrap-around: 0 is newer than 0xFFFFFFFF */
    CHECK(aq_save_newer(&b, &a));
    CHECK(aq_crc32("123456789", 9) == 0xCBF43926U);
}

static void write_ppm(const char *dir, const char *name, const uint16_t *fb)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        printf("cannot write %s\n", path);
        return;
    }
    fprintf(fp, "P6\n%d %d\n255\n", AQ_W, AQ_H);
    for (int i = 0; i < AQ_W * AQ_H; i++) {
        uint16_t c = fb[i];
        uint8_t  p[3] = {(uint8_t)(((c >> 11) & 31) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
        fwrite(p, 1, 3, fp);
    }
    fclose(fp);
}

static void step_n(aq_world_t *w, int n)
{
    for (int i = 0; i < n; i++) {
        aq_world_step(w, 0.05F);
    }
}

static int swap_ok(const uint16_t *a, const uint16_t *b)
{
    for (int i = 0; i < AQ_W * AQ_H; i++) {
        if (b[i] != (uint16_t)((a[i] << 8) | (a[i] >> 8))) {
            return 0;
        }
    }
    return 1;
}

static void test_render(const char *dir)
{
    static uint16_t fb[AQ_W * AQ_H], fb2[AQ_W * AQ_H];
    aq_world_t      w;
    aq_view_t       v = {0};

    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 3);
    v.icon[0] = 1.0F;
    step_n(&w, 20 * 6);
    v.time = w.time;
    aq_render_frame(fb, &w, &v);
    if (dir != NULL) {
        write_ppm(dir, "day", fb);
    }
    CHECK(fb[100 * AQ_W + 5] != 0U);

    /* feeding: marker and food */
    v.feed_mark = 210.0F;
    v.icon[0]   = 0.0F;
    v.icon[1]   = 1.0F;
    aq_world_feed_spread(&w, 210.0F);
    step_n(&w, 20);
    v.time = w.time;
    aq_render_frame(fb, &w, &v);
    if (dir != NULL) {
        write_ppm(dir, "feed", fb);
    }
    v.feed_mark = -1.0F;
    v.icon[1]   = 0.0F;

    /* scare: rings at the noise, debug text on */
    aq_world_scare(&w, 160.0F, 112.0F, 1.5F);
    step_n(&w, 6);
    v.ring_x   = 160.0F;
    v.ring_y   = 112.0F;
    v.ring_age = 0.3F;
    v.icon[0]  = 1.0F;
    v.time     = w.time;
    aq_render_frame(fb, &w, &v);
    if (dir != NULL) {
        write_ppm(dir, "scare", fb);
    }
    v.ring_age = 0.0F;
    v.icon[0]  = 0.0F;

    /* switch to night: a frame in the middle of the fade, then the finished night */
    w.night = 1;
    step_n(&w, 12);
    v.time  = w.time;
    aq_render_frame(fb, &w, &v);
    CHECK(w.nightf > 0.2F && w.nightf < 0.9F);
    if (dir != NULL) {
        write_ppm(dir, "transition", fb);
    }
    step_n(&w, 20 * 3);
    v.time = w.time;
    CHECK(w.nightf > 0.99F);
    aq_render_frame(fb, &w, &v);
    if (dir != NULL) {
        write_ppm(dir, "night", fb);
    }

    /* night feeding mark and scare ring change the frame */
    aq_render_frame(fb, &w, &v);
    v.feed_mark = 100.0F;
    v.ring_age  = 0.2F;
    v.ring_x    = 200.0F;
    v.ring_y    = 100.0F;
    aq_render_frame(fb2, &w, &v);
    CHECK(memcmp(fb, fb2, sizeof(fb)) != 0);
    v.feed_mark = -1.0F;
    v.ring_age  = 0.0F;

    /* the byte-swapped variant differs only by the byte order, also in the middle of the fade */
    aq_render_frame(fb, &w, &v);
    v.swap = 1;
    aq_render_frame(fb2, &w, &v);
    CHECK(swap_ok(fb, fb2));
    v.swap   = 0;
    w.nightf = 0.5F;
    aq_render_frame(fb, &w, &v);
    v.swap = 1;
    aq_render_frame(fb2, &w, &v);
    CHECK(swap_ok(fb, fb2));
}

#include "test_022.inc"
#include "test_023.inc"
#include "test_024.inc"
#include "test_025.inc"
#include "test_026.inc"
#include "test_030.inc"
#include "test_031.inc"
#include "test_034.inc"
#include "test_035.inc"
#include "test_036.inc"
#include "test_037.inc"
#include "test_040.inc"
#include "test_041.inc"
#include "test_042.inc"
#include "test_043.inc"
#include "test_046.inc"
#include "test_048.inc"

int main(int argc, char **argv)
{
    const char *dir = (argc >= 3 && strcmp(argv[1], "--ppm") == 0) ? argv[2] : NULL;
    if (argc == 6 && strcmp(argv[1], "--bubble-wav") == 0) { /* --bubble-wav <seed> <peak> <out.wav> <plan.txt> */
        return t43_dump(argv[2], argv[3], argv[4], argv[5]);
    }

    test_detect();
    test_world();
    test_save();
    test_render(dir);
    test_whistle();
    test_blow();
    test_clock();
    test_save_unknown();
    test_text_font();
    test_menu();
    test_kiro();
    test_wifi_store();
    test_wifi_menu();
    test_kiro_hourly();
    test_code();
    test_code_menu();
    test_board_log();
    test_code_false();
    test_code_menu_tone();
    test_menu_footer();
    test_weed();
    test_fish7();
    test_kiro_hem();
    test_crew_frames();
    test_crew_timeout();
    test_crew_ack();
    test_crew_off();
    test_crew_fx();
    test_crew_menu();
    test_031();
    test_034();
    test_035();
    test_036();
    test_037();
    test_040();
    test_041();
    test_042();
    test_043();
    test_046();
    test_048();
    test_035_manual();
    if (dir != NULL) {
        shots(dir);
        shots_023(dir);
        shots_024(dir);
        shots_025(dir);
        shots_weed(dir);
        shots_030(dir);
        shots_031(dir);
        shots_035(dir);
        shots_036(dir);
        shots_037(dir);
        shots_040(dir);
        shots_035_manual(dir);
    }
    printf(s_fail ? "FAILED: %d\n" : "all host tests passed\n", s_fail);
    return s_fail ? 1 : 0;
}
