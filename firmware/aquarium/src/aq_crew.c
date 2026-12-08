/**
 * @file aq_crew.c
 * @brief Kiro Crew interaction state, see aq_crew.h and docs/crew-link-protocol.md.
 */

#include "aq_crew.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_names[AQ_CST_COUNT] = {"off", "idle", "done", "running", "tool", "waiting", "error"};

const char *aq_crew_state_name(int st)
{
    return st >= 0 && st < AQ_CST_COUNT ? k_names[st] : NULL;
}

uint8_t aq_crew_xor(const char *s, size_t len)
{
    uint8_t x = 0;

    for (size_t i = 0; i < len; i++) {
        x ^= (uint8_t)s[i];
    }
    return x;
}

void aq_crew_init(aq_crew_t *c)
{
    memset(c, 0, sizeof(*c));
    c->focus = -1;
}

void aq_crew_enable(aq_crew_t *c, int on)
{
    uint32_t seq = c->seq;

    aq_crew_init(c);
    c->enabled = on ? 1U : 0U;
    c->seq     = seq;
}

int aq_crew_is_frame(const char *line)
{
    return strncmp(line, "{\"v\":", 5) == 0;
}

/* Verify "<json>*HH" and return the length of <json>, or 0 when the checksum or the shape is wrong. */
size_t aq_crew_check_frame(const char *line)
{
    size_t len = strlen(line);

    while (len > 0 && (line[len - 1U] == '\n' || line[len - 1U] == '\r' || line[len - 1U] == ' ')) {
        len--;
    }
    if (len < 8U || len > AQ_CREW_FRAME_MAX || line[len - 3U] != '*' || line[len - 4U] != '}') {
        return 0;
    }
    char     hex[3] = {line[len - 2U], line[len - 1U], 0};
    char    *end    = NULL;
    unsigned want   = (unsigned)strtoul(hex, &end, 16);
    if (end != hex + 2) {
        return 0;
    }
    size_t jl = len - 3U;
    return aq_crew_xor(line, jl) == (uint8_t)want ? jl : 0U;
}

/* Find "key": in the JSON text (length jl) and return a pointer to the value, or NULL. */
static const char *find_key(const char *json, size_t jl, const char *key)
{
    char   pat[24];
    int    pn = snprintf(pat, sizeof(pat), "\"%s\":", key);
    size_t i;

    if (pn <= 0 || (size_t)pn >= sizeof(pat)) {
        return NULL;
    }
    for (i = 0; i + (size_t)pn <= jl; i++) {
        if (memcmp(json + i, pat, (size_t)pn) == 0) {
            return json + i + pn;
        }
    }
    return NULL;
}

int aq_crew_get_int(const char *json, size_t jl, const char *key, long *out)
{
    const char *p = find_key(json, jl, key);
    char       *end;

    if (p == NULL || *p == '"') {
        return 0;
    }
    long v = strtol(p, &end, 10);
    if (end == p) {
        return 0;
    }
    *out = v;
    return 1;
}

/* Copy a string value (at most max bytes, cut on a UTF-8 character boundary); control characters become spaces. */
int aq_crew_get_str(const char *json, size_t jl, const char *key, char *out, size_t max)
{
    const char *p = find_key(json, jl, key);
    size_t      n = 0;

    out[0] = '\0';
    if (p == NULL || *p != '"') {
        return 0;
    }
    p++;
    while (p < json + jl && *p != '"' && n < max) {
        out[n++] = (uint8_t)*p < 0x20U ? ' ' : *p;
        p++;
    }
    if (p < json + jl && ((uint8_t)*p & 0xC0U) == 0x80U) { /* cut inside a multi-byte character: drop the partial one */
        while (n > 0U && ((uint8_t)out[n - 1U] & 0xC0U) == 0x80U) {
            n--;
        }
        if (n > 0U) {
            n--; /* its lead byte */
        }
    }
    out[n] = '\0';
    return 1;
}

static int state_from_name(const char *s)
{
    for (int i = 0; i < AQ_CST_COUNT; i++) {
        if (strcmp(s, k_names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

/* seal "{...}" with *HH and a newline; returns the frame length */
size_t aq_crew_seal(char *buf, size_t n, size_t jl)
{
    if (jl + 5U > n) {
        return 0;
    }
    int k = snprintf(buf + jl, n - jl, "*%02X\n", (unsigned)aq_crew_xor(buf, jl));
    return k > 0 ? jl + (size_t)k : 0U;
}

static size_t frame_pong(aq_crew_t *c, uint32_t now_ms, char *out, size_t n)
{
    int jl = snprintf(out, n, "{\"v\":1,\"seq\":%u,\"type\":\"pong\",\"payload\":{\"rev\":%u,\"up\":%u,\"alert\":%d,\"conn\":1}}",
                      (unsigned)c->seq++, (unsigned)c->rev, (unsigned)now_ms, aq_crew_alerts(c, now_ms));
    return jl > 0 ? aq_crew_seal(out, n, (size_t)jl) : 0U;
}

/* Priority group of a shown state: error > waiting > busy (tool, running) > done > idle / off. */
static int grp(int st)
{
    switch (st) {
    case AQ_CST_ERROR: return 4;
    case AQ_CST_WAITING: return 3;
    case AQ_CST_TOOL:
    case AQ_CST_RUNNING: return 2;
    case AQ_CST_DONE: return 1;
    default: return 0;
    }
}

/* Bit mask of the slots in the highest group (0 when everything is idle or off). */
static unsigned top_group_mask(const aq_crew_t *c, uint32_t now_ms)
{
    int      g = 0;
    unsigned m = 0;

    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        int gi = grp(aq_crew_slot_state(c, i, now_ms));
        if (gi > g) {
            g = gi;
            m = 0;
        }
        if (gi == g && g > 0) {
            m |= 1U << i;
        }
    }
    return m;
}

/* The member of mask that follows slot `after` (cyclic); after = -1 gives the lowest. */
static int next_member(unsigned mask, int after)
{
    for (int k = 1; k <= AQ_CREW_SLOTS; k++) {
        int j = (after + k + AQ_CREW_SLOTS) % AQ_CREW_SLOTS;
        if (mask & (1U << j)) {
            return j;
        }
    }
    return -1;
}

static int popcount_slots(unsigned m)
{
    int n = 0;

    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        n += (int)((m >> i) & 1U);
    }
    return n;
}

/* Every session that is not idle, highest group first, equal groups by slot. Returns the count. */
static int browse_list(const aq_crew_t *c, uint32_t now_ms, int out[AQ_CREW_SLOTS])
{
    int n = 0;

    for (int g = 4; g >= 1; g--) {
        for (int i = 0; i < AQ_CREW_SLOTS; i++) {
            if (grp(aq_crew_slot_state(c, i, now_ms)) == g) {
                out[n++] = i;
            }
        }
    }
    return n;
}

int aq_crew_manual(const aq_crew_t *c, uint32_t now_ms)
{
    return c->manual && (int32_t)(c->manual_until - now_ms) > 0 && c->focus >= 0 && grp(aq_crew_slot_state(c, c->focus, now_ms)) > 0;
}

/* Keep the label on a member of the top group and turn it every AQ_CREW_ROTATE_MS (not while the knob holds it). */
static void focus_update(aq_crew_t *c, uint32_t now_ms)
{
    if (aq_crew_manual(c, now_ms)) {
        return;
    }
    c->manual  = 0;
    unsigned m = top_group_mask(c, now_ms);

    if (m == 0U) {
        c->focus = -1;
        return;
    }
    if (c->focus < 0 || !(m & (1U << c->focus))) {
        c->focus    = (int8_t)next_member(m, c->focus);
        c->focus_ms = now_ms;
    } else if (popcount_slots(m) > 1 && (int32_t)(now_ms - c->focus_ms) >= (int32_t)AQ_CREW_ROTATE_MS) {
        c->focus    = (int8_t)next_member(m, c->focus);
        c->focus_ms = now_ms;
    }
}

int aq_crew_focus(const aq_crew_t *c, uint32_t now_ms, int *idx, int *cnt, uint32_t *age_ms)
{
    unsigned m = top_group_mask(c, now_ms);

    if (aq_crew_manual(c, now_ms)) {
        int l[AQ_CREW_SLOTS], n = browse_list(c, now_ms, l), p = 0;
        while (p < n && l[p] != c->focus) {
            p++;
        }
        if (idx != NULL) {
            *idx = p + 1;
        }
        if (cnt != NULL) {
            *cnt = n;
        }
        if (age_ms != NULL) {
            *age_ms = now_ms - c->focus_ms;
        }
        return c->focus;
    }
    if (m == 0U || c->focus < 0 || !(m & (1U << c->focus))) {
        return -1;
    }
    if (idx != NULL) {
        *idx = popcount_slots(m & ((1U << c->focus) - 1U)) + 1;
    }
    if (cnt != NULL) {
        *cnt = popcount_slots(m);
    }
    if (age_ms != NULL) {
        *age_ms = now_ms - c->focus_ms;
    }
    return c->focus;
}

size_t aq_crew_line(aq_crew_t *c, const char *line, uint32_t now_ms, const char *fw, char *reply, size_t n)
{
    size_t jl = aq_crew_check_frame(line);
    long   v  = 0;
    char   type[12];

    if (jl == 0U || !aq_crew_get_int(line, jl, "v", &v) || v != 1 || !aq_crew_get_str(line, jl, "type", type, sizeof(type) - 1U)) {
        c->frames_bad++;
        return 0;
    }
    if (strcmp(type, "hello") == 0) {
        if (c->enabled) {
            c->frames_ok++;
            c->connected  = 1;
            c->was_connected = 1;
            c->last_rx_ms = now_ms;
        }
        int k = snprintf(reply, n, "{\"v\":1,\"seq\":%u,\"type\":\"hello_ack\",\"payload\":{\"fw\":\"%s\",\"crew\":%d,\"slots\":%d,\"proto\":1}}",
                         (unsigned)c->seq++, fw, c->enabled ? 1 : 0, AQ_CREW_SLOTS);
        return k > 0 ? aq_crew_seal(reply, n, (size_t)k) : 0U;
    }
    if (!c->enabled) {
        return 0; /* switch off: every other frame is ignored without a trace */
    }
    if (strcmp(type, "state") == 0) {
        long slot = -1, rev = 0;
        char st[12], title[AQ_CREW_TITLE_MAX + 1], tool[AQ_CREW_TOOL_MAX + 1];
        if (!aq_crew_get_int(line, jl, "slot", &slot) || slot < 0 || slot >= AQ_CREW_SLOTS || !aq_crew_get_str(line, jl, "st", st, sizeof(st) - 1U)) {
            c->frames_bad++;
            return 0;
        }
        int sv = state_from_name(st);
        if (sv < 0) {
            c->frames_bad++;
            return 0;
        }
        (void)aq_crew_get_str(line, jl, "title", title, AQ_CREW_TITLE_MAX);
        (void)aq_crew_get_str(line, jl, "tool", tool, AQ_CREW_TOOL_MAX);
        (void)aq_crew_get_int(line, jl, "rev", &rev);
        aq_crew_slot_t *s = &c->s[slot];
        if (s->st != sv) {
            s->st       = (uint8_t)sv;
            s->acked    = 0;
            s->since_ms = now_ms;
            if (sv == AQ_CST_WAITING || sv == AQ_CST_ERROR) { /* a new alert takes the ghost label at once and restarts the turn */
                c->focus    = (int8_t)slot;
                c->focus_ms = now_ms;
                c->manual   = 0;
            }
        }
        memcpy(s->title, title, sizeof(s->title));
        memcpy(s->tool, tool, sizeof(s->tool));
        c->rev = (uint32_t)rev;
    } else if (strcmp(type, "ping") == 0) {
        long rev = 0;
        if (aq_crew_get_int(line, jl, "rev", &rev)) {
            c->rev = (uint32_t)rev;
        }
    } else {
        return 0; /* unknown type: ignored (not counted as bad, a newer frame type is not an error) */
    }
    c->frames_ok++;
    c->connected     = 1;
    c->was_connected = 1;
    c->last_rx_ms    = now_ms;
    focus_update(c, now_ms);
    return frame_pong(c, now_ms, reply, n);
}

void aq_crew_tick(aq_crew_t *c, uint32_t now_ms)
{
    if (!c->enabled || !c->connected) {
        return;
    }
    if ((int32_t)(now_ms - c->last_rx_ms) >= (int32_t)AQ_CREW_TIMEOUT_MS) {
        uint32_t seq = c->seq, ok = c->frames_ok, bad = c->frames_bad;
        aq_crew_init(c);
        c->enabled       = 1;
        c->was_connected = 1; /* so the menu says "lost", not "waiting" */
        c->seq           = seq;
        c->frames_ok     = ok;
        c->frames_bad    = bad;
        return;
    }
    focus_update(c, now_ms);
}

int aq_crew_slot_state(const aq_crew_t *c, int i, uint32_t now_ms)
{
    if (!c->enabled || !c->connected || i < 0 || i >= AQ_CREW_SLOTS) {
        return AQ_CST_OFF;
    }
    const aq_crew_slot_t *s = &c->s[i];
    uint32_t              age = now_ms - s->since_ms;

    if ((s->st == AQ_CST_WAITING || s->st == AQ_CST_ERROR) && s->acked) {
        return AQ_CST_IDLE;
    }
    if ((s->st == AQ_CST_DONE && age > AQ_CREW_DONE_MS) || (s->st == AQ_CST_ERROR && age > AQ_CREW_ERROR_MS)) {
        return AQ_CST_IDLE;
    }
    return s->st;
}

int aq_crew_top(const aq_crew_t *c, uint32_t now_ms)
{
    int top = AQ_CST_OFF;

    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        int st = aq_crew_slot_state(c, i, now_ms);
        top    = st > top ? st : top;
    }
    return top;
}

int aq_crew_count(const aq_crew_t *c, uint32_t now_ms)
{
    int n = 0;

    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        n += aq_crew_slot_state(c, i, now_ms) != AQ_CST_OFF ? 1 : 0;
    }
    return n;
}

int aq_crew_alerts(const aq_crew_t *c, uint32_t now_ms)
{
    int n = 0;

    for (int i = 0; i < AQ_CREW_SLOTS; i++) {
        int st = aq_crew_slot_state(c, i, now_ms);
        n += (st == AQ_CST_WAITING || st == AQ_CST_ERROR) ? 1 : 0;
    }
    return n;
}

int aq_crew_conn(const aq_crew_t *c)
{
    if (!c->enabled) {
        return AQ_CC_OFF;
    }
    if (c->connected) {
        return AQ_CC_OK;
    }
    return c->was_connected ? AQ_CC_LOST : AQ_CC_WAIT;
}

int aq_crew_browse(aq_crew_t *c, uint32_t now_ms, int dir)
{
    int l[AQ_CREW_SLOTS], n, p = 0;

    focus_update(c, now_ms);
    n = browse_list(c, now_ms, l);
    if (n == 0 || c->focus < 0) {
        return 0;
    }
    while (p < n && l[p] != c->focus) {
        p++;
    }
    if (n > 1) {
        c->focus        = (int8_t)l[(p + (dir < 0 ? n - 1 : 1)) % n];
        c->focus_ms     = now_ms;
        c->manual       = 1;
        c->manual_until = now_ms + AQ_CREW_MANUAL_MS;
    }
    return 1;
}

size_t aq_crew_ack(aq_crew_t *c, uint32_t now_ms, const char *why, char *out, size_t n)
{
    focus_update(c, now_ms);
    int f  = c->focus;
    int st = f >= 0 ? aq_crew_slot_state(c, f, now_ms) : AQ_CST_OFF;
    if (st != AQ_CST_WAITING && st != AQ_CST_ERROR) { /* the label shows a busy session: clear the highest alert instead */
        int l[AQ_CREW_SLOTS], cnt = browse_list(c, now_ms, l);
        f = -1;
        for (int i = 0; i < cnt && f < 0; i++) {
            int s2 = aq_crew_slot_state(c, l[i], now_ms);
            f      = (s2 == AQ_CST_WAITING || s2 == AQ_CST_ERROR) ? l[i] : -1;
        }
        if (f < 0) {
            return 0;
        }
    }
    c->s[f].acked = 1;
    c->manual     = 0;
    focus_update(c, now_ms); /* the next alert (or busy session) takes the label */
    int k = snprintf(out, n, "{\"v\":1,\"seq\":%u,\"type\":\"ack\",\"payload\":{\"slot\":%d,\"why\":\"%s\"}}", (unsigned)c->seq++, f, why);
    return k > 0 ? aq_crew_seal(out, n, (size_t)k) : 0U;
}
