/* 0.4.6: the Kiro ghost keeps moving after a theme is switched or installed while running, with every theme pack of the
 * repository (found by listing the themes directory). 0.4.5: the main loop took t0 before an install and reset last_frame after it, so the next step was
 * t0 - last_frame = -x ms = ~4.29e9 ms; the Crew ghost's float clocks then stopped advancing and it stood still until a reboot. */

#define T46_WRAPPED_DT 4294967.0F /* what 0.4.5 handed the ghost after an install: (uint32_t)(-x ms) / 1000 */

#define T46_MAX_PACKS 16

/* the themes directory of the repository (path from this file) */
static void t46_themes_dir(char *out, size_t cap)
{
    const char *f = __FILE__, *s = strrchr(f, '/');
    int         dl = s != NULL ? (int)(s - f) : 1;

    snprintf(out, cap, "%.*s/../../themes", dl, s != NULL ? f : ".");
}

/* a theme pack of the repository, read from themes/<name>/package; NULL when it is not there */
static uint8_t *t46_read_pack(const char *name, uint32_t *n)
{
    char path[700], dir[600];

    t46_themes_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/%s/package/%s.aqtheme", dir, name, name);
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    (void)fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    (void)fseek(fp, 0, SEEK_SET);
    uint8_t *p = len > 0 ? (uint8_t *)malloc((size_t)len) : NULL;
    if (p != NULL && fread(p, 1, (size_t)len, fp) != (size_t)len) {
        free(p);
        p = NULL;
    }
    fclose(fp);
    *n = p != NULL ? (uint32_t)len : 0U;
    return p;
}

static int t46_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* the names of the themes/<name>/package/<name>.aqtheme files that exist, sorted; returns how many */
static int t46_list_packs(char names[][64])
{
    char           dir[600];
    int            n = 0;
    struct dirent *e;
    DIR           *d;

    t46_themes_dir(dir, sizeof(dir));
    d = opendir(dir);
    if (d == NULL) {
        return 0;
    }
    while ((e = readdir(d)) != NULL && n < T46_MAX_PACKS) {
        uint32_t len = 0;
        uint8_t *p;

        if (e->d_name[0] == '.' || strlen(e->d_name) >= 64U) {
            continue;
        }
        p = t46_read_pack(e->d_name, &len);
        if (p != NULL) {
            free(p);
            strcpy(names[n++], e->d_name);
        }
    }
    closedir(d);
    qsort(names, (size_t)n, 64U, t46_cmp);
    return n;
}

static int t46_finite(float v)
{
    return v == v && v > -1.0e6F && v < 1.0e6F;
}

/* n frames of the main loop (world, egg ghost, Crew ghost, render); returns how far the Crew ghost moved (max |dx|,|dy|) */
static float t46_frames(aq_world_t *w, aq_kiro_t *k, aq_crew_t *c, aq_crew_fx_t *fx, uint16_t *fb, uint32_t *now, int n,
                        int *fish_moved, int *decor_moved)
{
    float gx0 = fx->gx, gy0 = fx->gy, mv = 0.0F, fx0 = w->fish[0].x;
    int   d0  = aq_render_decor_frame(0), dch = 0;
    aq_view_t v = {0};
    v.feed_mark = -1.0F;

    for (int i = 0; i < n; i++) {
        *now += 33U;
        aq_world_step(w, 0.033F);
        aq_kiro_step(k, w, 0.033F);
        aq_crew_fx_step(fx, c, *now, w, 0.033F);
        v.time = w->time;
        aq_render_frame(fb, w, &v);
        aq_crew_fx_draw(fx, c, w, *now, fb, 0, w->nightf);
        float dx = fabsf(fx->gx - gx0), dy = fabsf(fx->gy - gy0);
        mv = dx > mv ? dx : mv;
        mv = dy > mv ? dy : mv;
        dch += aq_render_decor_frame(0) != d0;
        CHECK(t46_finite(fx->gx) && t46_finite(fx->gy) && t46_finite(w->fish[0].x) && t46_finite(w->fish[0].y));
    }
    *fish_moved  = fabsf(w->fish[0].x - fx0) > 1.0F;
    *decor_moved = d0 < 0 || dch > 0; /* a pack without decor has nothing to advance */
    return mv;
}

static void test_046(void)
{
    static uint16_t fb[AQ_W * AQ_H];
    static char packs[T46_MAX_PACKS][64];
    int         np;
    aq_world_t   w;
    aq_kiro_t    k;
    aq_crew_t    c;
    aq_crew_fx_t fx;
    uint32_t     now = 1000;
    int          fm = 0, dm = 0;

    np = t46_list_packs(packs);
    CHECK(np >= 1); /* at least the built-in "classic" pack is in the repository */
    int has_classic = 0;
    for (int i = 0; i < np; i++) {
        has_classic |= strcmp(packs[i], "classic") == 0;
    }
    CHECK(has_classic);
    CHECK(aq_theme_init(malloc) == AQ_TH_OK);
    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 46);
    aq_kiro_init(&k, 46);
    aq_crew_init(&c);
    aq_crew_enable(&c, 1);
    aq_crew_fx_init(&fx);
    crew_state(&c, now, 0, "idle", "a", "", 1); /* one idle session: the ghost wanders by its own clock */

    for (int r = 0; r < np; r++) { /* the two slots take turns with every pack found */
        t40_flash_reset();
        for (int i = 0; i < 2; i++) {
            uint32_t n = 0;
            uint8_t *p = t46_read_pack(packs[(r + i) % np], &n);
            CHECK(p != NULL && n > 0U);
            if (p != NULL) {
                t40_put_pack(i + 1, p, n);
                free(p);
            }
        }
        CHECK(t46_frames(&w, &k, &c, &fx, fb, &now, 60, &fm, &dm) > 0.5F && fm);

        for (int t = 0; t <= 2; t++) { /* built-in, slot A, slot B, switched while running */
            int e = t == 0 ? aq_theme_use_builtin() : aq_theme_use_slot(t, t40_rd);
            CHECK(e == AQ_TH_OK && aq_theme_active() == t);
            /* the step 0.4.5 gave after an install, and the one a long load gives */
            aq_crew_fx_step(&fx, &c, now, &w, T46_WRAPPED_DT);
            aq_world_step(&w, T46_WRAPPED_DT);
            aq_kiro_step(&k, &w, T46_WRAPPED_DT);
            CHECK(fx.t < AQ_CREW_FX_WRAP_S && fx.mt < AQ_CREW_FX_WRAP_S);
            float mv = t46_frames(&w, &k, &c, &fx, fb, &now, 150, &fm, &dm);
            CHECK(mv > 0.5F); /* 5 s: the ghost has moved */
            CHECK(fm && dm);  /* the fish swim, the decor frames advance */
            CHECK(aq_kiro_start(&k, now) == 1);
            float kx = k.x;
            (void)t46_frames(&w, &k, &c, &fx, fb, &now, 30, &fm, &dm);
            CHECK(fabsf(k.x - kx) > 10.0F); /* the egg ghost crosses too */
        }
    }

    /* about 12 days of uptime: the float clocks would have stopped too; they wrap now */
    fx.t  = 1.0e6F;
    fx.mt = 1.0e6F;
    CHECK(t46_frames(&w, &k, &c, &fx, fb, &now, 150, &fm, &dm) > 0.5F && fx.t < AQ_CREW_FX_WRAP_S && fx.mt < AQ_CREW_FX_WRAP_S);
    (void)aq_theme_use_builtin();
}
