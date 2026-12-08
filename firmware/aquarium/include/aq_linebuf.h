/* Serial line assembler (0.3.4). Pure C, no SDK. Keeps the bytes of a read chunk that follow a line end, so several lines
 * that arrive in one read are all delivered (0.3.3 dropped everything after the first line end of a 32-byte chunk). */
#ifndef AQ_LINEBUF_H
#define AQ_LINEBUF_H

#include <stdint.h>

#define AQ_LB_LINE_MAX 384U /* line buffer incl. the terminating 0: a line has at most 383 bytes */
#define AQ_LB_CHUNK    128U /* bytes read from the UART per call */

typedef struct {
    char     line[AQ_LB_LINE_MAX]; /* the last complete line (valid after aq_lb_next / aq_lb_flush returned 1) */
    uint32_t len;                  /* bytes of the line being assembled */
    uint8_t  discard;              /* 1: the current line was too long, drop bytes up to the next CR/LF */
    uint32_t dropped;              /* number of over-long lines dropped */
    uint8_t  rx[AQ_LB_CHUNK];      /* the chunk being consumed: filled by the caller, see rx_len */
    uint32_t rx_len, rx_pos;
} aq_lb_t;

/* Scan the pending chunk (rx[rx_pos..rx_len)) until one line is complete: 1 = line is in lb->line (0-terminated, not empty),
 * 0 = chunk used up. CR, LF and CRLF all end a line; empty lines are skipped. A line over 383 bytes is dropped up to the next
 * line end and counted in dropped. The remaining bytes stay in the chunk for the next call. */
int aq_lb_next(aq_lb_t *lb);

/* Silence timeout: the unfinished line (no CR/LF) becomes the line. 1 = line is ready. */
int aq_lb_flush(aq_lb_t *lb);

#endif
