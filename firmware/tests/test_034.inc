/* Tests of the 0.3.4 serial line assembler (included by test_host.c): several lines in one read, a line over many chunks,
 * back-to-back Crew Link frames, over-long lines. The root cause test replays the 0.3.3 cmd_poll (32-byte chunk, bytes after the
 * first line end dropped). */

#include "aq_linebuf.h"

/* the 0.3.3 cmd_poll, kept only to reproduce the bug: returns the lines it would have delivered */
static int old_poll_lines(const uint8_t *data, size_t total, char lines[][400], int maxl)
{
    char   cmd[384];
    size_t len = 0, pos = 0;
    int    nl = 0;

    while (pos < total) {
        size_t n = total - pos > 32 ? 32 : total - pos;
        for (size_t i = 0; i < n; i++) {
            uint8_t b = data[pos + i];
            if (b == '\n' || b == '\r') {
                if (len > 0) {
                    cmd[len] = '\0';
                    len      = 0;
                    if (nl < maxl) {
                        snprintf(lines[nl++], 400, "%s", cmd);
                    }
                    break; /* return 1: the rest of the chunk is lost */
                }
            } else if (len < 383U) {
                cmd[len++] = (char)b;
            } else {
                len = 0;
            }
        }
        pos += n;
    }
    return nl;
}

/* the new cmd_poll loop: the chunk size is the UART read size; collects every line, at most 8 per "main loop" is not modelled here */
static int new_poll_lines(aq_lb_t *lb, const uint8_t *data, size_t total, size_t chunk, char lines[][400], int maxl)
{
    size_t pos = 0;
    int    nl  = 0;

    for (;;) {
        if (lb->rx_pos >= lb->rx_len) {
            if (pos >= total) {
                break;
            }
            size_t n = total - pos > chunk ? chunk : total - pos;
            memcpy(lb->rx, data + pos, n);
            lb->rx_len = (uint32_t)n;
            lb->rx_pos = 0;
            pos += n;
        }
        while (aq_lb_next(lb)) {
            if (nl < maxl) {
                snprintf(lines[nl++], 400, "%s", lb->line);
            }
        }
    }
    return nl;
}

static size_t crew_state_frame(char *out, size_t n, int slot, int rev)
{
    char j[300];

    snprintf(j, sizeof(j),
             "{\"v\":1,\"seq\":%d,\"type\":\"state\",\"payload\":{\"slot\":%d,\"st\":\"tool\",\"title\":\"session number %d with a fairly long title text\",\"tool\":\"fs_write\",\"rev\":%d}}",
             rev, slot, slot, rev);
    return (size_t)snprintf(out, n, "%s*%02X\n", j, (unsigned)aq_crew_xor(j, strlen(j)));
}

static void test_034(void)
{
    static char lines[16][400];
    uint8_t     in[2048];
    size_t      len = 0;
    aq_lb_t     lb;

    /* 4 frames without a gap: the 0.3.3 loop loses the start of the frames after the first, the new one parses all 4 */
    for (int s = 0; s < 4; s++) {
        len += crew_state_frame((char *)in + len, sizeof(in) - len, s, s + 1);
    }
    CHECK(len > 4 * 120);
    int nold = old_poll_lines(in, len, lines, 16);
    {
        aq_crew_t c;
        char      r[400];
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        for (int i = 0; i < nold; i++) {
            (void)aq_crew_line(&c, lines[i], 1000, "0.3.4", r, sizeof(r));
        }
        CHECK(c.frames_bad > 0 || nold < 4); /* root cause: the old loop breaks frames */
    }
    for (size_t chunk = 1; chunk <= 128; chunk = chunk < 8 ? chunk + 1 : chunk * 2) {
        memset(&lb, 0, sizeof(lb));
        int       nl = new_poll_lines(&lb, in, len, chunk, lines, 16);
        aq_crew_t c;
        char      r[400];
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        CHECK(nl == 4);
        for (int i = 0; i < nl; i++) {
            (void)aq_crew_line(&c, lines[i], 1000, "0.3.4", r, sizeof(r));
        }
        CHECK(c.frames_bad == 0 && c.frames_ok == 4U);
        for (int s = 0; s < 4; s++) {
            CHECK(aq_crew_slot_state(&c, s, 1000) == AQ_CST_TOOL);
        }
    }

    /* several commands in one read, CR, LF, CRLF and empty lines */
    {
        const char *t = "VER\nSTAT\r\nFISH 3\r\r\n\nLANG en\rBAR 1\n";
        memset(&lb, 0, sizeof(lb));
        int nl = new_poll_lines(&lb, (const uint8_t *)t, strlen(t), 128, lines, 16);
        CHECK(nl == 5 && strcmp(lines[0], "VER") == 0 && strcmp(lines[1], "STAT") == 0 && strcmp(lines[2], "FISH 3") == 0 &&
              strcmp(lines[3], "LANG en") == 0 && strcmp(lines[4], "BAR 1") == 0);
        nl = old_poll_lines((const uint8_t *)t, strlen(t), lines, 16);
        CHECK(nl < 5); /* the old loop loses commands */
    }

    /* a line over several chunks (300 bytes in 128-byte reads) */
    {
        memset(in, 'a', 300);
        in[300] = '\n';
        memcpy(in + 301, "VER\n", 4);
        memset(&lb, 0, sizeof(lb));
        int nl = new_poll_lines(&lb, in, 305, 128, lines, 16);
        CHECK(nl == 2 && strlen(lines[0]) == 300 && strcmp(lines[1], "VER") == 0);
    }

    /* the longest line: 383 bytes fit, 384 and more are dropped up to the line end and counted; the next line is intact */
    {
        memset(in, 'b', 383);
        in[383] = '\n';
        memset(in + 384, 'c', 384);
        in[768] = '\r';
        in[769] = '\n';
        memset(in + 770, 'd', 2000 - 770); /* a very long line without any end, then the end */
        in[2000] = '\n';
        memcpy(in + 2001, "NIGHT 1\n", 8);
        memset(&lb, 0, sizeof(lb));
        int nl = new_poll_lines(&lb, in, 2009, 128, lines, 16);
        CHECK(nl == 2 && strlen(lines[0]) == 383 && strcmp(lines[1], "NIGHT 1") == 0);
        CHECK(lb.dropped == 2U && lb.len == 0 && !lb.discard);
    }

    /* a line without CR/LF ends after the silence; an unfinished over-long line is dropped by the silence and does not eat the next one */
    {
        memset(&lb, 0, sizeof(lb));
        CHECK(new_poll_lines(&lb, (const uint8_t *)"WIFILIST", 8, 128, lines, 16) == 0 && lb.len == 8U);
        CHECK(aq_lb_flush(&lb) == 1 && strcmp(lb.line, "WIFILIST") == 0 && aq_lb_flush(&lb) == 0);
        memset(in, 'x', 500);
        (void)new_poll_lines(&lb, in, 500, 128, lines, 16);
        CHECK(lb.discard == 1 && aq_lb_flush(&lb) == 0 && lb.discard == 0 && lb.dropped == 1U);
        CHECK(new_poll_lines(&lb, (const uint8_t *)"VER\n", 4, 128, lines, 16) == 1 && strcmp(lines[0], "VER") == 0);
    }
}
