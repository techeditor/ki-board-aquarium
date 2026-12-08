#include "aq_linebuf.h"

int aq_lb_next(aq_lb_t *lb)
{
    while (lb->rx_pos < lb->rx_len) {
        uint8_t b = lb->rx[lb->rx_pos++];

        if (b == '\n' || b == '\r') {
            int had = lb->len > 0 && !lb->discard;

            if (lb->discard) {
                lb->dropped++;
            }
            lb->discard = 0;
            if (had) {
                lb->line[lb->len] = '\0';
                lb->len           = 0;
                return 1;
            }
            lb->len = 0;
        } else if (lb->discard) {
            continue;
        } else if (lb->len < AQ_LB_LINE_MAX - 1U) {
            lb->line[lb->len++] = (char)b;
        } else {
            lb->discard = 1;
            lb->len     = 0;
        }
    }
    return 0;
}

int aq_lb_flush(aq_lb_t *lb)
{
    if (lb->discard) { /* an over-long line that never ended: the silence ends it */
        lb->discard = 0;
        lb->dropped++;
        return 0;
    }
    if (lb->len == 0) {
        return 0;
    }
    lb->line[lb->len] = '\0';
    lb->len           = 0;
    return 1;
}
