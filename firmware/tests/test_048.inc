/* 0.4.8: theme pack format 3 (up to six decor objects). A format-2 pack (0.4.4-0.4.7) is refused by the parser and by
 * aq_theme_use_slot (the built-in pack stays), and its slot is reported as "old" so the Companion can say to rebuild it. */ 

static void test_048(void)
{
    uint32_t   n = aq_theme_builtin_len;
    uint8_t   *p = (uint8_t *)malloc(n);
    aq_xfer_t *x = (aq_xfer_t *)calloc(1, sizeof(*x));
    char       b[400];
    aq_theme_t t;

    CHECK(AQ_THEME_VERSION == 3U && AQ_DECOR_MAX == 6);
    memcpy(p, t40_pack(), n);
    p[4] = 2; /* format 2, header CRC made valid again: only the version is wrong */
    p[5] = 0;
    uint32_t hc = aq_crc32(p, 252U);
    memcpy(p + 252, &hc, 4);
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_VERSION);
    CHECK(aq_theme_init(malloc) == AQ_TH_OK);
    t40_flash_reset();
    t40_put_pack(1, p, n);
    CHECK(aq_theme_use_slot(1, t40_rd) == AQ_TH_E_VERSION && aq_theme_active() == 0 && aq_theme()->bg[0] != NULL);
    aq_xfer_init(x, &t40_io);
    size_t k = aq_xfer_slot_frame(x, b, sizeof(b), 1);
    CHECK(k > 0 && aq_crew_check_frame(b) > 0 && strstr(b, "\"slot\":1,\"st\":\"old\"") != NULL && strstr(b, "\"en\":\"\"") != NULL);
    free(x);
    free(p);

    /* every pack of the repository loads; the one with the most decor objects advances all of them */
    static char names[T46_MAX_PACKS][64];
    int         np = t46_list_packs(names), best = -1, most = -1;
    for (int i = 0; i < np; i++) {
        uint32_t len = 0;
        uint8_t *q   = t46_read_pack(names[i], &len);
        aq_theme_t th;
        CHECK(q != NULL && aq_theme_parse(q, len, &th) == AQ_TH_OK);
        if (q != NULL && aq_theme_parse(q, len, &th) == AQ_TH_OK && (int)th.ndecor > most) {
            most = th.ndecor;
            best = i;
        }
        free(q);
    }
    CHECK(most >= 1 && most <= AQ_DECOR_MAX); /* at least one pack has decor objects */
    uint32_t jn = 0;
    uint8_t *jp = best >= 0 ? t46_read_pack(names[best], &jn) : NULL;
    if (jp != NULL) {
        static uint16_t fb[AQ_W * AQ_H];
        aq_world_t      w;
        aq_view_t       v = {0};
        int             f0[AQ_DECOR_MAX], moved[AQ_DECOR_MAX] = {0};
        t40_flash_reset();
        t40_put_pack(1, jp, jn);
        free(jp);
        CHECK(aq_render_init(malloc) == 0);
        CHECK(aq_theme_use_slot(1, t40_rd) == AQ_TH_OK && aq_theme()->ndecor == most);
        aq_world_init(&w, 48);
        v.feed_mark = -1.0F;
        for (int d = 0; d < most; d++) {
            f0[d] = aq_render_decor_frame(d);
        }
        for (int i = 0; i < 150; i++) {
            aq_world_step(&w, 0.033F);
            v.time = w.time;
            aq_render_frame(fb, &w, &v);
            for (int d = 0; d < most; d++) {
                moved[d] |= aq_render_decor_frame(d) != f0[d];
            }
        }
        for (int d = 0; d < most; d++) {
            CHECK(f0[d] >= 0 && moved[d]);
        }
        (void)aq_theme_use_builtin();
    }
}
