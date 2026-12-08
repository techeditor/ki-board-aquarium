/**
 * @file aq_theme_xfer.c
 * @brief Theme pack installation protocol, see aq_theme_xfer.h.
 */

#include "aq_theme_xfer.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aq_crew.h"
#include "aq_save.h"

enum { P_IDLE, P_SYNC2, P_HDR, P_PAYLOAD, P_CRC, P_LINE };

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void aq_xfer_init(aq_xfer_t *x, const aq_xfer_io_t *io)
{
    memset(x, 0, sizeof(*x));
    x->io   = *io;
    x->baud = AQ_XFER_BASE_BAUD;
}

int aq_xfer_is_frame(const char *line)
{
    return aq_crew_is_frame(line) && strstr(line, "\"type\":\"theme_") != NULL;
}

int aq_xfer_active(const aq_xfer_t *x)
{
    return x->state != AQX_IDLE;
}

int aq_xfer_take_done(aq_xfer_t *x)
{
    int s = x->done_slot;

    x->done_slot = 0;
    return s;
}

int aq_xfer_percent(const aq_xfer_t *x)
{
    return x->size == 0U ? 0 : (int)((uint64_t)x->got * 100U / x->size);
}

/* ---------------------------------------------------------------- replies */

static void reply(aq_xfer_t *x, const char *type, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void reply(aq_xfer_t *x, const char *type, const char *fmt, ...)
{
    char    buf[AQ_CREW_FRAME_MAX + 16U];
    char    pl[200];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(pl, sizeof(pl), fmt, ap);
    va_end(ap);
    int k = snprintf(buf, sizeof(buf), "{\"v\":1,\"seq\":%u,\"type\":\"%s\",\"payload\":{%s}}", (unsigned)x->tx_seq++, type, pl);
    if (k > 0 && (size_t)k < sizeof(buf)) {
        size_t n = aq_crew_seal(buf, sizeof(buf), (size_t)k);
        if (n > 0U) {
            x->io.send(buf, n);
        }
    }
}

static void back_to_base(aq_xfer_t *x)
{
    if (x->baud != AQ_XFER_BASE_BAUD) {
        (void)x->io.set_baud(AQ_XFER_BASE_BAUD);
        x->baud = AQ_XFER_BASE_BAUD;
    }
}

/* ---------------------------------------------------------------- flash */

static uint32_t nsec_of(uint32_t size)
{
    return (size + AQ_TF_SECTOR - 1U) / AQ_TF_SECTOR;
}

/* erase, write and read back sector s of the pack in x->sec; 0 on success */
static int flush_sector(aq_xfer_t *x, uint32_t s)
{
    uint32_t addr = aq_tf_slot_addr(x->slot) + s * AQ_TF_SECTOR, have = x->size - s * AQ_TF_SECTOR;
    uint8_t  chk[256];

    if (have > AQ_TF_SECTOR) {
        have = AQ_TF_SECTOR;
    }
    memset(x->sec + have, 0xFF, AQ_TF_SECTOR - have);
    if (aq_tf_erase(&x->io.flash, addr, AQ_TF_SECTOR) != 0 || aq_tf_write(&x->io.flash, addr, x->sec, AQ_TF_SECTOR) != 0) {
        return -1;
    }
    for (uint32_t o = 0; o < have; o += sizeof(chk)) {
        uint32_t n = have - o < sizeof(chk) ? have - o : (uint32_t)sizeof(chk);
        if (aq_tf_read(&x->io.flash, addr + o, chk, n) != 0 || memcmp(chk, x->sec + o, n) != 0) {
            return -2;
        }
    }
    return 0;
}

/* header and data CRC of the pack in the slot against what the install announced; 0 = good */
static int verify_slot(aq_xfer_t *x)
{
    uint8_t         h[AQ_THEME_HDR], chk[512];
    aq_theme_head_t hd;
    uint32_t        a = aq_tf_slot_addr(x->slot), crc = 0;

    if (aq_tf_read(&x->io.flash, a, h, AQ_THEME_HDR) != 0 || aq_theme_head(h, &hd) != AQ_TH_OK || hd.total != x->size ||
        rd32(h + 24) != x->crc) {
        return -1;
    }
    for (uint32_t o = AQ_THEME_HDR; o < x->size; o += sizeof(chk)) {
        uint32_t n = x->size - o < sizeof(chk) ? x->size - o : (uint32_t)sizeof(chk);
        if (aq_tf_read(&x->io.flash, a + o, chk, n) != 0) {
            return -2;
        }
        crc = aq_crc32_cont(crc, chk, n);
    }
    return crc == x->crc ? 0 : -3;
}

/* ---------------------------------------------------------------- control frames */

static void do_begin(aq_xfer_t *x, const char *line, size_t jl, uint32_t now)
{
    long size = 0, want = 0;
    char crc[12];

    if (!aq_crew_get_int(line, jl, "size", &size) || !aq_crew_get_str(line, jl, "crc", crc, sizeof(crc) - 1U) || size < (long)AQ_THEME_HDR ||
        (uint32_t)size > AQ_THEME_MAX || (size & 3L) != 0L) {
        reply(x, "theme_err", "\"why\":\"begin\"");
        return;
    }
    if (!aq_crew_get_int(line, jl, "slot", &want) || (want != 1L && want != 2L)) { /* the Companion always names the target slot */
        reply(x, "theme_err", "\"why\":\"slot\"");
        return;
    }
    uint32_t c = (uint32_t)strtoul(crc, NULL, 16);
    if (!(x->resumable && x->size == (uint32_t)size && x->crc == c && x->slot == (uint8_t)want)) {
        if (want == (long)x->active_slot && (x->io.release == NULL || x->io.release((int)want) != 0)) { /* the pack in use: built-in first, then erase */
            reply(x, "theme_err", "\"why\":\"release\"");
            return;
        }
        x->slot = (uint8_t)want;
        x->size = (uint32_t)size;
        x->crc  = c;
        x->got  = 0;
        x->next = nsec_of(x->size) > 1U ? AQ_TF_SECTOR : 0U;
        x->resumable = 0;
        /* the slot's first sector goes first: from now on there is no valid header in it */
        if (aq_tf_erase(&x->io.flash, aq_tf_slot_addr(x->slot), AQ_TF_SECTOR) != 0) {
            x->slot = 0;
            reply(x, "theme_err", "\"why\":\"erase\"");
            return;
        }
        x->resumable = 1;
    }
    x->state      = AQX_RECV;
    x->ps         = P_IDLE;
    x->last_ok_ms = now;
    reply(x, "theme_ready", "\"slot\":%u,\"next\":%u,\"max\":%u", (unsigned)x->slot, (unsigned)x->next, (unsigned)AQ_THEME_MAX);
}

void aq_xfer_line(aq_xfer_t *x, const char *line, uint32_t now)
{
    size_t jl = aq_crew_check_frame(line);
    long   v = 0, n = 0;
    char   type[16];

    if (jl == 0U || !aq_crew_get_int(line, jl, "v", &v) || v != 1 || !aq_crew_get_str(line, jl, "type", type, sizeof(type) - 1U)) {
        return;
    }
    if (strcmp(type, "theme_begin") == 0) {
        do_begin(x, line, jl, now);
        return;
    }
    if (x->state == AQX_IDLE) {
        return;
    }
    x->last_ok_ms = now;
    if (strcmp(type, "theme_baud") == 0) {
        if (aq_crew_get_int(line, jl, "baud", &n) && n > (long)AQ_XFER_BASE_BAUD && n <= 3000000L) {
            reply(x, "theme_baud_ok", "\"baud\":%ld", n);
            if (x->io.set_baud((uint32_t)n) == 0) {
                x->baud = (uint32_t)n;
            }
        } else {
            reply(x, "theme_err", "\"why\":\"baud\"");
        }
    } else if (strcmp(type, "theme_probe") == 0) {
        char pad[160];
        (void)aq_crew_get_str(line, jl, "pad", pad, sizeof(pad) - 1U);
        reply(x, "theme_probe_ack", "\"baud\":%u,\"pad\":\"%s\"", (unsigned)x->baud, pad);
    } else if (strcmp(type, "theme_end") == 0) {
        if (x->state == AQX_RECV && x->next == x->size && x->size != 0U) {
            if (verify_slot(x) == 0) {
                x->done_slot  = x->slot;
                x->resumable  = 0;
                x->state      = AQX_IDLE;
                reply(x, "theme_done", "\"slot\":%u", (unsigned)x->slot);
                back_to_base(x);
            } else {
                x->resumable = 0;
                x->state     = AQX_IDLE;
                (void)aq_tf_erase(&x->io.flash, aq_tf_slot_addr(x->slot), AQ_TF_SECTOR);
                reply(x, "theme_err", "\"why\":\"verify\"");
                back_to_base(x);
            }
        } else {
            reply(x, "theme_err", "\"why\":\"incomplete\",\"next\":%u", (unsigned)x->next);
        }
    } else if (strcmp(type, "theme_abort") == 0) {
        x->state     = AQX_IDLE;
        x->resumable = 0;
        reply(x, "theme_abort_ok", "\"slot\":%u", (unsigned)x->slot);
        back_to_base(x);
    }
}

/* ---------------------------------------------------------------- data frames */

static void data_frame(aq_xfer_t *x, uint32_t off, uint32_t len, const uint8_t *p, uint32_t now)
{
    uint32_t s = off / AQ_TF_SECTOR, ns = nsec_of(x->size);
    uint32_t want = x->size - off < AQ_XFER_FRAME_MAX ? x->size - off : AQ_XFER_FRAME_MAX;

    if (x->state != AQX_RECV) {
        return;
    }
    x->last_ok_ms = now;
    if (x->next == x->size && off != x->size) { /* all frames are in already: a repeat of the last one */
        reply(x, "theme_ack", "\"next\":%u", (unsigned)x->next);
        return;
    }
    if (off != x->next) {
        x->frames_bad++;
        reply(x, "theme_nak", "\"next\":%u", (unsigned)x->next);
        return;
    }
    if (off >= x->size || len != want || (off % AQ_XFER_FRAME_MAX) != 0U) {
        x->frames_bad++;
        reply(x, "theme_nak", "\"next\":%u", (unsigned)x->next);
        return;
    }
    memcpy(x->sec + off % AQ_TF_SECTOR, p, len);
    x->got += len;
    x->frames_ok++;
    uint32_t sec_end = (s + 1U) * AQ_TF_SECTOR < x->size ? (s + 1U) * AQ_TF_SECTOR : x->size;
    if (off + len < sec_end) {
        x->next = off + len;
    } else {
        if (flush_sector(x, s) != 0) {
            x->got -= (off + len) - s * AQ_TF_SECTOR;
            x->next = s * AQ_TF_SECTOR;
            reply(x, "theme_nak", "\"next\":%u,\"why\":\"flash\"", (unsigned)x->next);
            return;
        }
        x->next = s == 0U ? x->size : (s + 1U == ns ? 0U : (s + 1U) * AQ_TF_SECTOR);
    }
    reply(x, "theme_ack", "\"next\":%u", (unsigned)x->next);
}

void aq_xfer_feed(aq_xfer_t *x, const uint8_t *d, size_t n, uint32_t now)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t b = d[i];
        x->last_byte_ms = now;
        switch (x->ps) {
        case P_IDLE:
            if (b == 0xA5U) {
                x->ps = P_SYNC2;
            } else if (b == '{') {
                x->ln = 0;
                x->lbuf[x->ln++] = b;
                x->ps = P_LINE;
            }
            break;
        case P_SYNC2:
            x->ps = b == 0x5AU ? P_HDR : P_IDLE;
            x->pn = 0;
            break;
        case P_HDR:
            x->hdr[x->pn++] = b;
            if (x->pn == 6U) {
                x->plen = (uint16_t)(x->hdr[4] | (x->hdr[5] << 8));
                x->pn   = 0;
                x->ps   = x->plen == 0U || x->plen > AQ_XFER_FRAME_MAX ? P_IDLE : P_PAYLOAD;
                if (x->ps == P_IDLE) {
                    x->frames_bad++;
                    reply(x, "theme_nak", "\"next\":%u", (unsigned)x->next);
                }
            }
            break;
        case P_PAYLOAD:
            x->fr[x->pn++] = b;
            if (x->pn == x->plen) {
                x->ps = P_CRC;
            }
            break;
        case P_CRC:
            x->fr[x->pn++] = b;
            if (x->pn == x->plen + 4U) {
                uint32_t want = rd32(x->fr + x->plen);
                uint32_t got  = aq_crc32_cont(aq_crc32(x->hdr, 6U), x->fr, x->plen);
                x->ps = P_IDLE;
                if (want == got) {
                    data_frame(x, rd32(x->hdr), x->plen, x->fr, now);
                } else {
                    x->frames_bad++;
                    reply(x, "theme_nak", "\"next\":%u", (unsigned)x->next);
                }
            }
            break;
        default: /* P_LINE */
            if (b == '\n' || b == '\r') {
                x->lbuf[x->ln] = '\0';
                x->ps = P_IDLE;
                aq_xfer_line(x, (const char *)x->lbuf, now);
            } else if (x->ln + 1U < sizeof(x->lbuf)) {
                x->lbuf[x->ln++] = b;
            } else {
                x->ps = P_IDLE;
            }
            break;
        }
    }
}

void aq_xfer_tick(aq_xfer_t *x, uint32_t now)
{
    if (x->state == AQX_IDLE) {
        return;
    }
    if (x->ps != P_IDLE && now - x->last_byte_ms > AQ_XFER_BYTE_TMO_MS) {
        x->ps = P_IDLE; /* half a frame, then silence: the next frame starts clean */
    }
    if (x->baud != AQ_XFER_BASE_BAUD && now - x->last_ok_ms > AQ_XFER_FAST_TMO_MS) {
        back_to_base(x);
        x->last_ok_ms = now;
    }
    if (now - x->last_ok_ms > AQ_XFER_IDLE_TMO_MS) {
        x->state = AQX_IDLE; /* resumable stays: the same theme_begin continues where it stopped */
        back_to_base(x);
    }
}

/* ---------------------------------------------------------------- info frame */

static void clean(char *dst, const char *src, size_t n)
{
    size_t i = 0;

    for (; i + 1U < n && src[i] != '\0'; i++) {
        dst[i] = (src[i] == '"' || src[i] == '\\' || (uint8_t)src[i] < 0x20U) ? ' ' : src[i];
    }
    dst[i] = '\0';
}

size_t aq_xfer_info_frame(aq_xfer_t *x, char *buf, size_t n, int active, const aq_theme_t *th)
{
    char zh[AQ_THEME_NAME], en[AQ_THEME_NAME], tc[AQ_THEME_CREW * 7U + 1U];

    clean(zh, th->name_zh, sizeof(zh));
    clean(en, th->name_en, sizeof(en));
    for (int i = 0; i < AQ_THEME_CREW; i++) {
        snprintf(tc + i * 7, 8, "%02X%02X%02X%s", th->crew[i][0], th->crew[i][1], th->crew[i][2], i + 1 < AQ_THEME_CREW ? "," : "");
    }
    int k = snprintf(buf, n, "{\"v\":1,\"seq\":%u,\"type\":\"theme_info\",\"payload\":{\"active\":%d,\"zh\":\"%s\",\"en\":\"%s\",\"tc\":\"%s\",\"max\":%u}}",
                     (unsigned)x->tx_seq++, active, zh, en, tc, (unsigned)AQ_THEME_MAX);
    return k > 0 && (size_t)k < n ? aq_crew_seal(buf, n, (size_t)k) : 0U;
}

#define SEC_PARAMS_ID 8U /* the parameter section (the .aqtheme format): the first 18 bytes are the six slot colours */

/* the six slot colours of the pack in `slot` ("RRGGBB,..."), read from its parameter section; "" when they cannot be read */
static void slot_colors(aq_xfer_t *x, int slot, const aq_theme_head_t *hd, char *tc, size_t n)
{
    uint8_t  h[AQ_THEME_HDR], d[16], c[AQ_THEME_CREW * 3U];
    uint32_t a = aq_tf_slot_addr(slot);

    tc[0] = '\0';
    if (aq_tf_read(&x->io.flash, a, h, AQ_THEME_HDR) != 0 || n < AQ_THEME_CREW * 7U) {
        return;
    }
    uint32_t dir = rd32(h + 12), cnt = (uint32_t)(h[16] | (h[17] << 8));
    for (uint32_t i = 0; i < cnt && i < 32U; i++) {
        if (aq_tf_read(&x->io.flash, a + dir + i * 16U, d, 16U) != 0) {
            return;
        }
        if ((uint32_t)(d[0] | (d[1] << 8)) == SEC_PARAMS_ID) {
            uint32_t off = rd32(d + 4), len = rd32(d + 8);
            if (len < sizeof(c) || off > hd->total || len > hd->total - off || aq_tf_read(&x->io.flash, a + off, c, sizeof(c)) != 0) {
                return;
            }
            for (uint32_t k = 0; k < AQ_THEME_CREW; k++) {
                snprintf(tc + k * 7U, 8, "%02X%02X%02X%s", c[k * 3U], c[k * 3U + 1U], c[k * 3U + 2U], k + 1U < AQ_THEME_CREW ? "," : "");
            }
            return;
        }
    }
}

size_t aq_xfer_slot_frame(aq_xfer_t *x, char *buf, size_t n, int slot)
{
    uint8_t         h[AQ_THEME_HDR];
    aq_theme_head_t hd;
    char            zh[AQ_THEME_NAME] = "", en[AQ_THEME_NAME] = "", au[AQ_THEME_NAME] = "", tc[AQ_THEME_CREW * 7U + 1U] = "";
    const char     *st = "bad";
    uint32_t        id = 0;
    int             e  = AQ_TH_E_READ;

    if (aq_tf_slot_addr(slot) == 0U) {
        return 0U;
    }
    if (aq_tf_read(&x->io.flash, aq_tf_slot_addr(slot), h, AQ_THEME_HDR) != 0) {
        st = "bad";
    } else if ((e = aq_theme_head(h, &hd)) == AQ_TH_E_VERSION) {
        st = "old"; /* 0.4.8: a pack of an older format (2): the Companion says to rebuild it with the new tools */
    } else if (e == AQ_TH_OK) {
        st = "ok";
        clean(zh, hd.name_zh, sizeof(zh));
        clean(en, hd.name_en, sizeof(en));
        clean(au, (const char *)(h + 96), sizeof(au)); /* the author, 32 bytes at 96 in the pack header */
        slot_colors(x, slot, &hd, tc, sizeof(tc));
        id = hd.pack_id;
    } else if (rd32(h) == 0xFFFFFFFFU) { /* erased: nothing was ever written, or the pack was deleted */
        st = "empty";
    }
    int k = snprintf(buf, n, "{\"v\":1,\"seq\":%u,\"type\":\"theme_slot\",\"payload\":{\"slot\":%d,\"st\":\"%s\",\"zh\":\"%s\",\"en\":\"%s\",\"au\":\"%s\",\"tc\":\"%s\",\"id\":\"%08X\"}}",
                     (unsigned)x->tx_seq++, slot, st, zh, en, au, tc, (unsigned)id);
    return k > 0 && (size_t)k < n ? aq_crew_seal(buf, n, (size_t)k) : 0U;
}

int aq_xfer_delete(aq_xfer_t *x, int slot)
{
    if (aq_tf_slot_addr(slot) == 0U) {
        return -1;
    }
    if (x->state != AQX_IDLE) {
        return -2;
    }
    if (slot == (int)x->active_slot && (x->io.release == NULL || x->io.release(slot) != 0)) {
        return -3;
    }
    if (x->slot == (uint8_t)slot) {
        x->resumable = 0; /* a half-done install of this slot cannot resume over an erased header */
    }
    return aq_tf_erase(&x->io.flash, aq_tf_slot_addr(slot), AQ_TF_SECTOR) == 0 ? 0 : -4;
}
