/* 0.4.0: theme packs (parsing, refusing bad packs), the flash write guard and the install protocol. */
#include "aq_crew.h"
#include "aq_theme.h"
#include "aq_theme_xfer.h"
#include "aq_themeflash.h"

#define T40_FLASH 0x800000U

static uint8_t  t40_fl[T40_FLASH];
static uint32_t t40_bad_access; /* writes or erases outside the two slots */
static uint32_t t40_writes, t40_erases;
static char     t40_out[8192];
static size_t   t40_out_n;
static uint32_t t40_baud, t40_baud_calls;
static int      t40_baud_fail;

static int t40_rd(uint32_t a, uint8_t *d, uint32_t n)
{
    if ((uint64_t)a + n > T40_FLASH) {
        return -1;
    }
    memcpy(d, t40_fl + a, n);
    return 0;
}

static int t40_wr(uint32_t a, const uint8_t *s, uint32_t n)
{
    if (a < AQ_TF_SLOT_A || (uint64_t)a + n > AQ_TF_END) {
        t40_bad_access++;
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        t40_fl[a + i] &= s[i]; /* a real flash can only clear bits */
    }
    t40_writes++;
    return 0;
}

static int t40_er(uint32_t a, uint32_t n)
{
    if (a < AQ_TF_SLOT_A || (uint64_t)a + n > AQ_TF_END) {
        t40_bad_access++;
        return -1;
    }
    memset(t40_fl + a, 0xFF, n);
    t40_erases++;
    return 0;
}

static void t40_send(const char *b, size_t n)
{
    if (t40_out_n + n < sizeof(t40_out)) {
        memcpy(t40_out + t40_out_n, b, n);
        t40_out_n += n;
        t40_out[t40_out_n] = '\0';
    }
}

static int t40_setbaud(uint32_t b)
{
    t40_baud_calls++;
    if (t40_baud_fail) {
        return -1;
    }
    t40_baud = b;
    return 0;
}

static int t40_released, t40_release_fail, t40_want_slot = 1;

static int t40_release(int slot)
{
    t40_released = slot;
    return t40_release_fail ? -1 : 0;
}

static const aq_xfer_io_t t40_io = {{t40_rd, t40_wr, t40_er}, t40_send, t40_setbaud, t40_release};

static const uint8_t *t40_pack(void)
{
    return (const uint8_t *)(const void *)aq_theme_builtin;
}

static void t40_flash_reset(void)
{
    memset(t40_fl, 0xFF, sizeof(t40_fl));
    t40_bad_access = t40_writes = t40_erases = 0;
    t40_out_n      = 0;
    t40_out[0]     = '\0';
    t40_baud       = 115200;
    t40_baud_calls = 0;
    t40_baud_fail  = 0;
    t40_released = t40_release_fail = 0;
    t40_want_slot = 1;
}

static void t40_put_pack(int slot, const uint8_t *p, uint32_t n)
{
    memcpy(t40_fl + aq_tf_slot_addr(slot), p, n);
}

/* ------------------------------------------------------------------ parsing */

static void t40_fix_crc(uint8_t *p, uint32_t n)
{
    uint32_t d = aq_crc32(p + AQ_THEME_HDR, n - AQ_THEME_HDR), h;

    memcpy(p + 24, &d, 4);
    h = aq_crc32(p, 252);
    memcpy(p + 252, &h, 4);
}

static void test_040_parse(void)
{
    uint32_t n = aq_theme_builtin_len;
    uint8_t *p = (uint8_t *)malloc(n + 8);
    aq_theme_t t;

    CHECK(aq_theme_parse(t40_pack(), n, &t) == AQ_TH_OK);
    CHECK(strcmp(t.name_en, "Classic") == 0 && strcmp(t.name_zh, "经典") == 0 && t.total == n);
    CHECK(t.crew[0][0] == 255 && t.crew[1][2] == 0xEB); /* the default slot colours: orange, blue */
    CHECK(n <= AQ_THEME_MAX);

    memcpy(p, t40_pack(), n);
    CHECK(aq_theme_parse(p, n - 4, &t) == AQ_TH_E_LEN);   /* truncated */
    CHECK(aq_theme_parse(p, 100, &t) == AQ_TH_E_SHORT);
    CHECK(aq_theme_parse(p, 0, &t) == AQ_TH_E_SHORT);
    p[0] ^= 1;
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_MAGIC);
    p[0] ^= 1;
    p[33] ^= 0x10; /* a name byte: the header CRC no longer matches */
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_HDRCRC);
    p[33] ^= 0x10;
    p[n / 2] ^= 0x01; /* one bit in the middle of the data */
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_DATACRC);
    p[n / 2] ^= 0x01;
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_OK);

    /* damage that has valid CRCs (a broken tool): every one must still be refused */
    memcpy(p + 4, "\x01\x00", 2); /* version 1 (the first format): refused, no compatibility */
    t40_fix_crc(p, n);
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_VERSION);
    memcpy(p, t40_pack(), n);
    uint32_t big = n; /* a section whose offset is past the end */
    memcpy(p + AQ_THEME_HDR + 4, &big, 4);
    t40_fix_crc(p, n);
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_SECTION);
    memcpy(p, t40_pack(), n);
    big = n - 8; /* a section that starts inside but runs past the end */
    memcpy(p + AQ_THEME_HDR + 4, &big, 4);
    t40_fix_crc(p, n);
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_SECTION);
    memcpy(p, t40_pack(), n);
    uint32_t sec_off = 0, sec_len = 0; /* the sprite table: point one sprite's pixels past the plane */
    for (uint32_t i = 0; i < 16; i++) {
        const uint8_t *d = p + AQ_THEME_HDR + i * 16U;
        if (d[0] == 5U) {
            memcpy(&sec_off, d + 4, 4);
            memcpy(&sec_len, d + 8, 4);
        }
    }
    CHECK(sec_off != 0U && sec_len == 84U * 8U);
    uint32_t far_off = 0x7FFFFFF0U;
    memcpy(p + sec_off + 4, &far_off, 4);
    t40_fix_crc(p, n);
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_SPRITE);
    memcpy(p, t40_pack(), n);
    p[sec_off] = 0; /* a sprite with width 0 */
    t40_fix_crc(p, n);
    CHECK(aq_theme_parse(p, n, &t) == AQ_TH_E_SPRITE);
    free(p);
}

static void test_040_slot_load(void)
{
    uint32_t n = aq_theme_builtin_len;
    aq_theme_head_t hd;

    CHECK(aq_theme_init(malloc) == AQ_TH_OK);
    t40_flash_reset();
    CHECK(aq_theme_use_slot(1, t40_rd) != AQ_TH_OK && aq_theme_active() == 0 && aq_theme()->bg[0] != NULL); /* empty slot: built-in */
    t40_put_pack(2, t40_pack(), n);
    CHECK(aq_theme_slot_head(2, t40_rd, &hd) == AQ_TH_OK && strcmp(hd.name_en, "Classic") == 0);
    CHECK(aq_theme_use_slot(2, t40_rd) == AQ_TH_OK && aq_theme_active() == 2);
    t40_fl[aq_tf_slot_addr(2) + 5000] ^= 0x40; /* a bit flipped in flash: refused, the built-in pack is back */
    CHECK(aq_theme_use_slot(2, t40_rd) == AQ_TH_E_DATACRC && aq_theme_active() == 0);
    CHECK(aq_theme()->bg[1] != NULL && aq_theme_parse((const uint8_t *)aq_theme()->bg[0] - 0, 0, NULL) == AQ_TH_E_SHORT);
    CHECK(aq_theme_use_slot(3, t40_rd) == AQ_TH_E_READ && aq_theme_active() == 0); /* no such slot */
    CHECK(aq_theme_use_builtin() == AQ_TH_OK);
}

/* ------------------------------------------------------------------ flash guard */

static void test_040_guard(void)
{
    const uint32_t S = AQ_TF_SECTOR, A = AQ_TF_SLOT_A, B = AQ_TF_SLOT_B, E = AQ_TF_END;

    CHECK(A == 0x4EA000U && B == 0x659000U && E == 0x7C8000U && B - A == AQ_TF_SLOT_SZ && E - B == AQ_TF_SLOT_SZ);
    CHECK(aq_tf_guard(A, S) && aq_tf_guard(A, AQ_TF_SLOT_SZ) && aq_tf_guard(B, AQ_TF_SLOT_SZ) && aq_tf_guard(E - S, S));
    CHECK(aq_tf_guard(A + 5 * S, 3 * S) && aq_tf_guard(B + S, S));
    CHECK(!aq_tf_guard(A - S, S));                 /* the sector before slot A (application) */
    CHECK(!aq_tf_guard(A, 0));                     /* empty */
    CHECK(!aq_tf_guard(A + 1, S) && !aq_tf_guard(A, S + 1) && !aq_tf_guard(A + 256, 256)); /* not 4 KB aligned */
    CHECK(!aq_tf_guard(B - S, 2 * S));             /* runs from slot A into slot B */
    CHECK(!aq_tf_guard(A, AQ_TF_SLOT_SZ + S));
    CHECK(!aq_tf_guard(E, S) && !aq_tf_guard(E - S, 2 * S)); /* the 4 KB before 0x7C9000 and everything after */
    const uint32_t bad[] = {0x0U, 0x11000U, 0x22000U, 0x132000U, 0x4E9000U, 0x7C8000U, 0x7C9000U, 0x7CB000U, 0x7CD000U, 0x7CE000U,
                            0x7DD000U, 0x7ED000U, 0x7FD000U, 0x7FE000U, 0x7FF000U, 0x800000U, 0xFFFFF000U};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!aq_tf_guard(bad[i], S));
        CHECK(!aq_tf_guard(bad[i], 0x10000U * S)); /* big lengths (and wrap-around of addr + len) */
    }
    CHECK(!aq_tf_guard(0xFFFFF000U, 0x2000U) && !aq_tf_guard(A, 0xFFFFF000U));
    /* the guarded calls never reach the driver when refused */
    uint8_t     buf[4096] = {0};
    aq_tf_ops_t ops       = {t40_rd, t40_wr, t40_er};
    t40_flash_reset();
    CHECK(aq_tf_write(&ops, 0x7CD000U, buf, S) == -1 && aq_tf_erase(&ops, 0x7FE000U, S) == -1 && aq_tf_write(&ops, A + 1, buf, S) == -1);
    CHECK(aq_tf_write(&ops, E, buf, S) == -1 && aq_tf_erase(&ops, 0x22000U, S) == -1 && t40_writes == 0 && t40_erases == 0 && t40_bad_access == 0);
    CHECK(aq_tf_erase(&ops, A, S) == 0 && aq_tf_write(&ops, A, buf, S) == 0 && t40_writes == 1 && t40_erases == 1);
    CHECK(aq_tf_read(&ops, 0x7FE000U, buf, 16) == -1 && aq_tf_read(&ops, A, buf, 16) == 0 && aq_tf_read(&ops, E - 8, buf, 16) == -1);
    CHECK(aq_tf_write(NULL, A, buf, S) == -1 && aq_tf_write(&ops, A, NULL, S) == -1);
}

/* ------------------------------------------------------------------ install protocol */

static void t40_line(aq_xfer_t *x, const char *type, const char *payload, uint32_t now)
{
    char   b[400];
    int    k = snprintf(b, sizeof(b), "{\"v\":1,\"seq\":1,\"type\":\"%s\",\"payload\":{%s}}", type, payload);
    size_t n = aq_crew_seal(b, sizeof(b), (size_t)k);

    aq_xfer_feed(x, (const uint8_t *)b, n, now);
}

static size_t t40_frame(uint8_t *o, uint32_t off, const uint8_t *p, uint32_t len)
{
    uint8_t hdr[6] = {(uint8_t)off, (uint8_t)(off >> 8), (uint8_t)(off >> 16), (uint8_t)(off >> 24), (uint8_t)len, (uint8_t)(len >> 8)};
    uint32_t c = aq_crc32_cont(aq_crc32(hdr, 6), p, len);

    o[0] = 0xA5;
    o[1] = 0x5A;
    memcpy(o + 2, hdr, 6);
    memcpy(o + 8, p, len);
    memcpy(o + 8 + len, &c, 4);
    return 12U + len;
}

/* the number after "key": in the last reply of the given type, -1 when there is none */
static long t40_last(const char *type, const char *key)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"type\":\"%s\"", type);
    const char *p = NULL, *q = t40_out;
    while ((q = strstr(q, pat)) != NULL) {
        p = q++;
    }
    if (p == NULL) {
        return -1;
    }
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *k = strstr(p, pat);
    return k == NULL ? -1 : strtol(k + strlen(pat), NULL, 10);
}

static int t40_has(const char *type)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"type\":\"%s\"", type);
    return strstr(t40_out, pat) != NULL;
}

static void t40_begin(aq_xfer_t *x, const uint8_t *pack, uint32_t n, uint32_t now)
{
    char pl[96], line[400];
    snprintf(pl, sizeof(pl), "\"size\":%u,\"crc\":\"%08X\",\"slot\":%d", (unsigned)n, (unsigned)(pack[24] | (pack[25] << 8) | (pack[26] << 16) | ((unsigned)pack[27] << 24)), t40_want_slot);
    int k = snprintf(line, sizeof(line), "{\"v\":1,\"seq\":1,\"type\":\"theme_begin\",\"payload\":{%s}}", pl);
    aq_crew_seal(line, sizeof(line), (size_t)k);
    t40_out_n = 0;
    t40_out[0] = '\0';
    aq_xfer_line(x, line, now); /* the begin frame arrives as a line, like in the main loop */
}

/* the Companion's side: send frames from *next on until all are in or `max` frames were sent; returns the frames sent */
static int t40_run(aq_xfer_t *x, const uint8_t *pack, uint32_t n, uint32_t *next, int max, uint32_t *now, int flip_at)
{
    uint8_t fr[AQ_XFER_FRAME_MAX + 12U];
    int     sent = 0;

    while (*next != n && sent < max) {
        uint32_t len = n - *next < AQ_XFER_FRAME_MAX ? n - *next : AQ_XFER_FRAME_MAX;
        size_t   m   = t40_frame(fr, *next, pack + *next, len);
        if (sent == flip_at) {
            fr[20] ^= 0x04; /* a bit flipped on the wire */
        }
        t40_out_n = 0;
        t40_out[0] = '\0';
        aq_xfer_feed(x, fr, m, *now);
        *now += 5;
        sent++;
        long nx = t40_last("theme_ack", "next");
        long nk = t40_last("theme_nak", "next");
        if (nk >= 0) {
            *next = (uint32_t)nk;
        } else if (nx >= 0) {
            *next = (uint32_t)nx;
        } else {
            break;
        }
    }
    return sent;
}

static void test_040_xfer(void)
{
    aq_xfer_t *x = (aq_xfer_t *)calloc(1, sizeof(*x));
    uint32_t   n = aq_theme_builtin_len, now = 1000, next;
    const uint8_t *pack = t40_pack();
    uint8_t    g[12];
    const uint8_t golden[] = {0xa5, 0x5a, 0x00, 0x10, 0x00, 0x00, 0x08, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x1f, 0x28, 0xe3, 0x9b};
    uint8_t    pl[8]       = {0, 1, 2, 3, 4, 5, 6, 7}, gf[20];

    (void)g;
    CHECK(t40_frame(gf, 4096, pl, 8) == sizeof(golden) && memcmp(gf, golden, sizeof(golden)) == 0); /* same bytes as the Companion's test */

    /* a whole install, built-in in use: goes to slot A, sector 0 last, header valid only at the end */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_begin(x, pack, n, now);
    CHECK(t40_last("theme_ready", "slot") == 1 && t40_last("theme_ready", "next") == 4096 && aq_xfer_active(x));
    CHECK(t40_fl[AQ_TF_SLOT_A] == 0xFF); /* the slot is invalid from the first moment */
    next = (uint32_t)t40_last("theme_ready", "next");
    CHECK(t40_run(x, pack, n, &next, 100000, &now, -1) == (int)((n + 1023U) / 1024U) && next == n);
    CHECK(aq_xfer_percent(x) == 100 && t40_bad_access == 0);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_done") && aq_xfer_take_done(x) == 1 && aq_xfer_take_done(x) == 0 && !aq_xfer_active(x));
    CHECK(memcmp(t40_fl + AQ_TF_SLOT_A, pack, n) == 0);
    CHECK(aq_theme_use_slot(1, t40_rd) == AQ_TH_OK && aq_theme_active() == 1);
    (void)aq_theme_use_builtin();

    /* the Companion names the slot: with slot A active, B is written and A stays untouched */
    x->active_slot = 1;
    t40_want_slot  = 2;
    t40_begin(x, pack, n, now);
    CHECK(t40_last("theme_ready", "slot") == 2 && t40_released == 0);
    next = (uint32_t)t40_last("theme_ready", "next");
    CHECK(t40_run(x, pack, n, &next, 100000, &now, -1) > 0 && next == n);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_done") && aq_xfer_take_done(x) == 2 && memcmp(t40_fl + AQ_TF_SLOT_A, pack, n) == 0 && memcmp(t40_fl + AQ_TF_SLOT_B, pack, n) == 0);
    CHECK(t40_bad_access == 0);

    /* writing the slot in use: the board switches to the built-in theme first (release), then erases and writes it */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_put_pack(1, pack, n);
    x->active_slot = 1;
    t40_want_slot  = 1;
    t40_begin(x, pack, n, now);
    CHECK(t40_released == 1 && t40_last("theme_ready", "slot") == 1 && t40_fl[AQ_TF_SLOT_A] == 0xFF && aq_xfer_active(x));
    next = (uint32_t)t40_last("theme_ready", "next");
    t40_run(x, pack, n, &next, 100000, &now, -1);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_done") && aq_xfer_take_done(x) == 1 && memcmp(t40_fl + AQ_TF_SLOT_A, pack, n) == 0);
    /* the release fails: nothing is erased */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_put_pack(1, pack, n);
    x->active_slot   = 1;
    t40_release_fail = 1;
    t40_begin(x, pack, n, now);
    CHECK(t40_has("theme_err") && !aq_xfer_active(x) && t40_erases == 0 && t40_fl[AQ_TF_SLOT_A] == pack[0]);
    /* a begin without a slot, or with a slot that does not exist, is refused before anything is touched */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    for (int bad_slot = 0; bad_slot < 4; bad_slot++) {
        char pl2[96], ln[300];
        int  k2 = snprintf(pl2, sizeof(pl2), "\"size\":%u,\"crc\":\"%08X\"", (unsigned)n, 0U);
        if (bad_slot > 0) {
            snprintf(pl2 + k2, sizeof(pl2) - (size_t)k2, ",\"slot\":%d", bad_slot == 1 ? 0 : (bad_slot == 2 ? 3 : -1));
        }
        k2 = snprintf(ln, sizeof(ln), "{\"v\":1,\"seq\":1,\"type\":\"theme_begin\",\"payload\":{%s}}", pl2);
        aq_crew_seal(ln, sizeof(ln), (size_t)k2);
        t40_out_n  = 0;
        t40_out[0] = '\0';
        aq_xfer_line(x, ln, now);
        CHECK(t40_has("theme_err") && !aq_xfer_active(x) && t40_erases == 0 && t40_writes == 0);
    }

    /* a bit flipped on the wire: that frame is refused (nak), resent, and the install still ends right */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_begin(x, pack, n, now);
    next = (uint32_t)t40_last("theme_ready", "next");
    CHECK(t40_run(x, pack, n, &next, 3, &now, 1) == 3 && x->frames_bad == 1 && next == 4096 + 2048); /* frame 1 was lost, the board asked again */
    CHECK(t40_run(x, pack, n, &next, 100000, &now, -1) > 0 && next == n);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_done") && memcmp(t40_fl + AQ_TF_SLOT_A, pack, n) == 0);

    /* an install that stops in the middle and continues: the slot is never valid before the end, the resume starts at the right frame */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_begin(x, pack, n, now);
    next = (uint32_t)t40_last("theme_ready", "next");
    t40_run(x, pack, n, &next, 700, &now, -1);
    CHECK(next == 4096 + 700 * 1024U && aq_theme_slot_head(1, t40_rd, NULL) != AQ_TH_OK); /* no valid header yet */
    now += AQ_XFER_IDLE_TMO_MS + 10; /* the Companion went away; the board leaves the install mode */
    aq_xfer_tick(x, now);
    CHECK(!aq_xfer_active(x));
    t40_begin(x, pack, n, now);
    CHECK(t40_last("theme_ready", "slot") == 1 && (uint32_t)t40_last("theme_ready", "next") == next); /* resumes, does not start over */
    t40_run(x, pack, n, &next, 100000, &now, -1);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_done") && memcmp(t40_fl + AQ_TF_SLOT_A, pack, n) == 0);
    /* a different pack starts over */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_begin(x, pack, n, now);
    next = (uint32_t)t40_last("theme_ready", "next");
    t40_run(x, pack, n, &next, 10, &now, -1);
    uint8_t *other = (uint8_t *)malloc(n);
    memcpy(other, pack, n);
    other[24] ^= 0xFF; /* another data CRC = another pack */
    t40_begin(x, other, n, now);
    CHECK((uint32_t)t40_last("theme_ready", "next") == 4096);
    free(other);

    /* a pack whose data does not match the announced CRC: the frames are fine, the final check refuses it and invalidates the slot */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    uint8_t *bad = (uint8_t *)malloc(n);
    memcpy(bad, pack, n);
    bad[n / 3] ^= 0x01; /* the pack on the PC is damaged, its frames carry correct frame CRCs */
    t40_begin(x, bad, n, now);
    next = (uint32_t)t40_last("theme_ready", "next");
    t40_run(x, bad, n, &next, 100000, &now, -1);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_err") && aq_xfer_take_done(x) == 0 && aq_theme_slot_head(1, t40_rd, NULL) != AQ_TH_OK && !aq_xfer_active(x));
    free(bad);

    /* bad begin frames and an end before all frames are in */
    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_out_n = 0;
    t40_line(x, "theme_begin", "\"size\":1000000000,\"crc\":\"00000000\"", now);
    CHECK(!aq_xfer_active(x)); /* the feed alone does not start an install: begin comes as a line */
    char line[200];
    int  k = snprintf(line, sizeof(line), "{\"v\":1,\"seq\":1,\"type\":\"theme_begin\",\"payload\":{\"size\":1000000000,\"crc\":\"00000000\"}}");
    aq_crew_seal(line, sizeof(line), (size_t)k);
    aq_xfer_line(x, line, now);
    CHECK(t40_has("theme_err") && !aq_xfer_active(x));
    k = snprintf(line, sizeof(line), "{\"v\":1,\"seq\":1,\"type\":\"theme_begin\",\"payload\":{\"size\":4098,\"crc\":\"00000000\"}}"); /* not a multiple of 4 */
    aq_crew_seal(line, sizeof(line), (size_t)k);
    t40_out_n = 0;
    aq_xfer_line(x, line, now);
    CHECK(t40_has("theme_err") && !aq_xfer_active(x) && t40_erases == 0);
    t40_begin(x, pack, n, now);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_err") && aq_xfer_active(x) && aq_xfer_take_done(x) == 0);
    /* a frame at the wrong offset is refused with the offset the board wants */
    next = 8192;
    t40_out_n = 0;
    t40_run(x, pack, n, &next, 1, &now, -1);
    CHECK(t40_last("theme_nak", "next") == 4096 && next == 4096);
    free(x);
}

static void test_040_baud(void)
{
    aq_xfer_t *x = (aq_xfer_t *)calloc(1, sizeof(*x));
    uint32_t   n = aq_theme_builtin_len, now = 5000;

    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_begin(x, t40_pack(), n, now);
    /* the handshake: switch to 921600, the probe is echoed at the new rate */
    t40_line(x, "theme_baud", "\"baud\":921600", now);
    CHECK(t40_has("theme_baud_ok") && t40_baud == 921600 && x->baud == 921600);
    t40_line(x, "theme_probe", "\"pad\":\"0123456789abcdef\"", now + 20);
    CHECK(t40_has("theme_probe_ack") && strstr(t40_out, "0123456789abcdef") != NULL);
    /* no frame at the new rate for 2.5 s: the board returns to 115200 by itself and still waits for the Companion */
    aq_xfer_tick(x, now + 20 + AQ_XFER_FAST_TMO_MS - 10);
    CHECK(t40_baud == 921600);
    aq_xfer_tick(x, now + 20 + AQ_XFER_FAST_TMO_MS + 10);
    CHECK(t40_baud == 115200 && x->baud == 115200 && aq_xfer_active(x));
    /* the Companion carries on at 115200 with the same begin: resumes */
    now += 3000;
    t40_begin(x, t40_pack(), n, now);
    CHECK(t40_has("theme_ready") && aq_xfer_active(x));
    /* nonsense rates are refused; a failing rate change leaves the board at 115200 */
    t40_out_n = 0;
    t40_line(x, "theme_baud", "\"baud\":115200", now);
    CHECK(t40_has("theme_err") && t40_baud == 115200);
    t40_out_n = 0;
    t40_line(x, "theme_baud", "\"baud\":99999999", now);
    CHECK(t40_has("theme_err"));
    t40_baud_fail = 1;
    t40_out_n = 0;
    t40_line(x, "theme_baud", "\"baud\":460800", now);
    CHECK(x->baud == 115200 && t40_baud == 115200);
    t40_baud_fail = 0;
    /* an install that ends at a faster rate returns to 115200 after theme_done */
    t40_line(x, "theme_baud", "\"baud\":460800", now);
    CHECK(t40_baud == 460800);
    uint32_t next = (uint32_t)t40_last("theme_ready", "next");
    next = 4096;
    t40_run(x, t40_pack(), n, &next, 100000, &now, -1);
    t40_line(x, "theme_end", "", now);
    CHECK(t40_has("theme_done") && t40_baud == 115200 && aq_xfer_take_done(x) == 1);
    /* abort: back to 115200, the slot is not resumable */
    t40_begin(x, t40_pack(), n, now);
    t40_line(x, "theme_baud", "\"baud\":921600", now);
    t40_line(x, "theme_abort", "", now);
    CHECK(t40_baud == 115200 && !aq_xfer_active(x));
    free(x);
}

/* the info frame the Companion reads */
static void test_040_info(void)
{
    aq_xfer_t *x = (aq_xfer_t *)calloc(1, sizeof(*x));
    char       b[400];
    aq_theme_t t;

    aq_xfer_init(x, &t40_io);
    CHECK(aq_theme_parse(t40_pack(), aq_theme_builtin_len, &t) == AQ_TH_OK);
    size_t n = aq_xfer_info_frame(x, b, sizeof(b), 0, &t);
    CHECK(n > 0 && n <= 300 && aq_crew_check_frame(b) > 0);
    CHECK(strstr(b, "\"tc\":\"FF9640,2F78EB,AAE65A,F06EC8,3CDCB4,9B7BFF\"") != NULL && strstr(b, "\"a\":") == NULL);
    /* theme_slot: empty, good (names, colours, id), damaged, no such slot */
    t40_flash_reset();
    n = aq_xfer_slot_frame(x, b, sizeof(b), 1);
    CHECK(n > 0 && n <= 300 && aq_crew_check_frame(b) > 0 && strstr(b, "\"slot\":1,\"st\":\"empty\"") != NULL);
    t40_put_pack(2, t40_pack(), aq_theme_builtin_len);
    n = aq_xfer_slot_frame(x, b, sizeof(b), 2);
    CHECK(n > 0 && n <= 300 && strstr(b, "\"slot\":2,\"st\":\"ok\",\"zh\":\"经典\",\"en\":\"Classic\",\"au\":\"Ki-board\",\"tc\":\"FF9640,2F78EB,AAE65A,F06EC8,3CDCB4,9B7BFF\"") != NULL);
    CHECK(strstr(b, "\"id\":\"00000000\"") == NULL);
    t40_fl[AQ_TF_SLOT_B + 40] ^= 0x01; /* a header that no longer matches its CRC */
    n = aq_xfer_slot_frame(x, b, sizeof(b), 2);
    CHECK(n > 0 && strstr(b, "\"st\":\"bad\"") != NULL && strstr(b, "\"en\":\"\"") != NULL);
    CHECK(aq_xfer_slot_frame(x, b, sizeof(b), 0) == 0 && aq_xfer_slot_frame(x, b, sizeof(b), 3) == 0);
    CHECK(aq_xfer_is_frame("{\"v\":1,\"seq\":1,\"type\":\"theme_info\",\"payload\":{}}*00") && !aq_xfer_is_frame("{\"v\":1,\"seq\":1,\"type\":\"state\",\"payload\":{}}*00"));
    free(x);
}

/* deleting a slot: only the header sector of A or B is erased, the slot in use is released first */
static void test_040_delete(void)
{
    aq_xfer_t *x = (aq_xfer_t *)calloc(1, sizeof(*x));
    uint32_t   n = aq_theme_builtin_len, now = 1000;
    char       b[400];

    t40_flash_reset();
    aq_xfer_init(x, &t40_io);
    t40_put_pack(1, t40_pack(), n);
    t40_put_pack(2, t40_pack(), n);
    CHECK(aq_xfer_delete(x, 1) == 0 && t40_erases == 1 && t40_writes == 0 && t40_released == 0);
    CHECK(aq_theme_slot_head(1, t40_rd, NULL) != AQ_TH_OK && aq_theme_slot_head(2, t40_rd, NULL) == AQ_TH_OK);
    CHECK(memcmp(t40_fl + AQ_TF_SLOT_A + AQ_TF_SECTOR, t40_pack() + AQ_TF_SECTOR, n - AQ_TF_SECTOR) == 0); /* only the first 4 KB went */
    CHECK(aq_xfer_slot_frame(x, b, sizeof(b), 1) > 0 && strstr(b, "\"st\":\"empty\"") != NULL);
    CHECK(aq_xfer_delete(x, 1) == 0); /* an empty slot: fine, still empty */
    /* the slot in use: released (built-in theme) first, then erased */
    x->active_slot = 2;
    CHECK(aq_xfer_delete(x, 2) == 0 && t40_released == 2 && aq_theme_slot_head(2, t40_rd, NULL) != AQ_TH_OK);
    /* the release fails: the pack stays */
    t40_put_pack(2, t40_pack(), n);
    t40_release_fail = 1;
    uint32_t er = t40_erases;
    CHECK(aq_xfer_delete(x, 2) == -3 && t40_erases == er && aq_theme_slot_head(2, t40_rd, NULL) == AQ_TH_OK);
    t40_release_fail = 0;
    /* no such slot: refused, nothing touched */
    uint32_t w = t40_writes;
    CHECK(aq_xfer_delete(x, 0) == -1 && aq_xfer_delete(x, 3) == -1 && aq_xfer_delete(x, -1) == -1 && aq_xfer_delete(x, 256) == -1);
    CHECK(t40_erases == er && t40_writes == w && t40_bad_access == 0);
    /* not during an install */
    x->active_slot = 0;
    t40_want_slot  = 1;
    t40_begin(x, t40_pack(), n, now);
    er = t40_erases;
    CHECK(aq_xfer_active(x) && aq_xfer_delete(x, 2) == -2 && t40_erases == er);
    /* a deleted slot cannot resume a half-done install */
    t40_line(x, "theme_abort", "", now);
    t40_begin(x, t40_pack(), n, now);
    t40_line(x, "theme_abort", "", now);
    CHECK(aq_xfer_delete(x, 1) == 0 && !x->resumable);
    t40_begin(x, t40_pack(), n, now);
    CHECK((uint32_t)t40_last("theme_ready", "next") == 4096);
    free(x);
}

/* the menu row: turning picks the next theme that has a pack, the main loop gets the request */
static void test_040_menu(void)
{
    aq_settings_t s;
    aq_det_cfg_t  det;
    aq_ble_cfg_t  ble;
    aq_menu_t     m;
    char          zh[3][32] = {"经典", "", ""}, en[3][32] = {"Classic", "", ""}, val[48];
    const char   *label;

    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_set_themes(&m, (const char(*)[32])zh, (const char(*)[32])en);
    aq_menu_open(&m);
    CHECK(aq_menu_goto(&m, AQM_THEME) == 1 && m.grp == AQM_GRP_DISP && aq_menu_sel_item(&m) == AQM_THEME);
    int row = AQM_THEME;
    g_aq_lang = AQ_LANG_EN;
    aq_menu_row(&m, row, NULL, &label, val, sizeof(val));
    CHECK(strcmp(val, "Classic") == 0);
    g_aq_lang = AQ_LANG_ZH;
    aq_menu_row(&m, row, NULL, &label, val, sizeof(val));
    CHECK(strcmp(val, "经典") == 0);
    m.editing = 1;
    CHECK(aq_menu_event(&m, AQ_EV_ENC_CW) && m.req_theme == 0); /* no pack in A or B: stays on the built-in theme */
    strcpy(en[2], "Koi");
    aq_menu_set_themes(&m, (const char(*)[32])zh, (const char(*)[32])en);
    m.req_theme = -1;
    CHECK(aq_menu_event(&m, AQ_EV_ENC_CW) && m.req_theme == 2); /* A is empty: built-in -> B */
    s.theme = 2;
    m.req_theme = -1;
    CHECK(aq_menu_event(&m, AQ_EV_ENC_CCW) && m.req_theme == 0);
    g_aq_lang = AQ_LANG_EN;
}

static void test_040(void)
{
    test_040_menu();
    test_040_parse();
    test_040_slot_load();
    test_040_guard();
    test_040_xfer();
    test_040_baud();
    test_040_info();
    test_040_delete();
}

/* screenshots: the theme row of the menu, the install screen */
static void shots_040(const char *dir)
{
    static uint16_t fb[AQ_W * AQ_H];
    aq_world_t      w;
    aq_view_t       v = {0};
    aq_settings_t   s;
    aq_det_cfg_t    det;
    aq_ble_cfg_t    ble;
    aq_menu_t       m;
    aq_live_t       live = {0};
    aq_ui_view_t    uv   = {0};
    char            zh[3][32] = {"经典", "", "水彩锦鲤池"}, en[3][32] = {"Classic", "", "Watercolor Koi"};

    CHECK(aq_render_init(malloc) == 0);
    aq_world_init(&w, 3);
    v.feed_mark = -1.0F;
    aq_render_frame(fb, &w, &v);
    aq_ui_install(fb, 0, 42, 38, 921600, 1);
    write_ppm(dir, "theme_install", fb);
    aq_settings_default(&s);
    aq_det_cfg_default(&det);
    aq_ble_cfg_default(&ble);
    aq_menu_init(&m, &s, &det, &ble);
    aq_menu_set_themes(&m, (const char(*)[32])zh, (const char(*)[32])en);
    aq_menu_open(&m);
    aq_menu_goto(&m, AQM_THEME);
    aq_render_frame(fb, &w, &v);
    uv.menu  = &m;
    uv.live  = &live;
    uv.toast = -1;
    aq_ui_draw(fb, &uv);
    write_ppm(dir, "theme_menu", fb);
}
