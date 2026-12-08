/**
 * @file aq_crew.h
 * @brief Kiro Crew interaction (0.3.0): state of up to six watched Kiro Crew sessions received from the Aquarium Companion
 *        over the serial port (docs/crew-link-protocol.md). Pure C (PC tested), no SDK calls, no I/O: the main loop feeds
 *        it lines and sends back the reply frames it builds.
 *
 * Independent feature: with the switch off (aq_crew_enable(c, 0)) nothing is stored or drawn, and the only frame that is
 * answered is `hello` (with crew:0), so the Companion can tell the user to turn the switch on.
 */

#ifndef AQ_CREW_H
#define AQ_CREW_H

#include <stddef.h>
#include <stdint.h>

#define AQ_CREW_SLOTS      6
#define AQ_CREW_TITLE_MAX  48 /* 0.3.3: session title bytes (was 15); the protocol limit */
#define AQ_CREW_TOOL_MAX   15
#define AQ_CREW_TIMEOUT_MS 30000U /* no valid frame for this long: back to the plain tank */
#define AQ_CREW_DONE_MS    8000U  /* "done" is shown this long, then the slot counts as idle */
#define AQ_CREW_ERROR_MS   20000U /* an error nobody acknowledged fades to idle after this */
#define AQ_CREW_FRAME_MAX  300U
#define AQ_CREW_MANUAL_MS  10000U /* 0.3.5: after a turn of the knob the auto rotation waits this long */
#define AQ_CREW_ROTATE_MS  4000U  /* 0.3.5: several sessions in the same top group take turns on the ghost label this long each */

/* Agent states (the `st` field of a state frame). AQ_CST_OFF = slot not watched. Order = priority for aq_crew_top. */
enum { AQ_CST_OFF, AQ_CST_IDLE, AQ_CST_DONE, AQ_CST_RUNNING, AQ_CST_TOOL, AQ_CST_WAITING, AQ_CST_ERROR, AQ_CST_COUNT };

/* connection state shown in the menu */
enum { AQ_CC_OFF, AQ_CC_WAIT, AQ_CC_OK, AQ_CC_LOST };

typedef struct {
    uint8_t  st;                         /* AQ_CST_* as received */
    uint8_t  acked;                      /* waiting / error was acknowledged on the board */
    char     title[AQ_CREW_TITLE_MAX + 1];
    char     tool[AQ_CREW_TOOL_MAX + 1];
    uint32_t since_ms;                   /* when st last changed */
} aq_crew_slot_t;

typedef struct {
    uint8_t        enabled;
    uint8_t        connected;
    uint8_t        was_connected;        /* connected at least once since enable (separates "waiting" from "lost") */
    uint32_t       last_rx_ms;
    uint32_t       rev;                  /* last `rev` received */
    uint32_t       seq;                  /* seq of the next frame we send */
    uint32_t       frames_ok, frames_bad;
    int8_t         focus;                /* 0.3.5: slot the ghost label shows now (-1 = none) */
    uint32_t       focus_ms;             /* when the focus last changed */
    uint8_t        manual;               /* the focus was set by the knob and stays until manual_until */
    uint32_t       manual_until;
    aq_crew_slot_t s[AQ_CREW_SLOTS];
} aq_crew_t;

void aq_crew_init(aq_crew_t *c);
/** Switch on / off. Both clear every slot and the connection. */
void aq_crew_enable(aq_crew_t *c, int on);

/** 1 when the line looks like a Crew Link frame (starts with {"v":). The main loop routes those lines here. */
int aq_crew_is_frame(const char *line);

/**
 * Handle one received line. Returns the length of a reply frame written to reply (with the trailing newline), 0 for none.
 * Frames with a bad checksum, bad version or unknown type are counted and ignored. fw = firmware version, up_ms = uptime.
 */
size_t aq_crew_line(aq_crew_t *c, const char *line, uint32_t now_ms, const char *fw, char *reply, size_t n);

/** Call every frame: 30 s without a valid frame disconnects and clears the slots. */
void aq_crew_tick(aq_crew_t *c, uint32_t now_ms);

/** Shown state of a slot: AQ_CST_OFF when disconnected or not watched; acknowledged waiting / error, old done / error read as idle. */
int aq_crew_slot_state(const aq_crew_t *c, int i, uint32_t now_ms);
/** Highest-priority shown state over all slots (AQ_CST_OFF when none is watched). */
int aq_crew_top(const aq_crew_t *c, uint32_t now_ms);
/** Number of watched slots, and of unacknowledged waiting / error slots. */
int aq_crew_count(const aq_crew_t *c, uint32_t now_ms);
int aq_crew_alerts(const aq_crew_t *c, uint32_t now_ms);
/** AQ_CC_*. */
int aq_crew_conn(const aq_crew_t *c);

/**
 * 0.3.5: the session the ghost label shows. Groups by priority: error > waiting > busy (tool and running together) > done;
 * idle shows nothing. The sessions of the highest group take turns every AQ_CREW_ROTATE_MS; a session that newly starts
 * waiting / error takes the label at once and restarts the turn. Returns the slot, or -1 when nothing is to be labelled
 * (all idle, or no session). idx = its place (1-based) among the cnt sessions of the group, age_ms = time since it took the label.
 */
int aq_crew_focus(const aq_crew_t *c, uint32_t now_ms, int *idx, int *cnt, uint32_t *age_ms);

/**
 * 0.3.5: knob turn. Pages through all sessions that are not idle (priority high to low, equal priority by slot), dir = +1
 * next / -1 previous, cyclic. The label follows (and the ghost acts that session, see aq_crew_manual) and the auto
 * rotation pauses for AQ_CREW_MANUAL_MS. Returns 1 when a session is labelled (the turn is used up, even with only one),
 * 0 when not: the caller then uses the turn for something else. While paging, aq_crew_focus counts idx / cnt over this list.
 */
int aq_crew_browse(aq_crew_t *c, uint32_t now_ms, int dir);
/** 1 while the label was put there by the knob and has not timed out. */
int aq_crew_manual(const aq_crew_t *c, uint32_t now_ms);

/**
 * "Got it": acknowledge the alert the ghost label shows (only that one; the others stay and take their turn). When the
 * label shows a session that is no alert, the highest-priority alert is acknowledged instead. Returns the
 * length of the `ack` frame in out (slot = the acknowledged one), 0 when there was nothing to acknowledge and nothing is
 * changed. why = "knob" or "whistle".
 */
size_t aq_crew_ack(aq_crew_t *c, uint32_t now_ms, const char *why, char *out, size_t n);

/** Name of a state as used in frames ("idle" ...), NULL for an invalid value. */
const char *aq_crew_state_name(int st);
/** XOR checksum of the bytes (the `*HH` of a frame). */
uint8_t aq_crew_xor(const char *s, size_t len);
/** Frame helpers shared with the theme transfer (aq_theme_xfer.c): length of the JSON of a frame whose "*HH" is right (0 = bad),
 *  integer and string values of a key, and "*HH\n" appended to a JSON text of length jl in buf (returns the frame length, 0 = no room). */
size_t aq_crew_check_frame(const char *line);
int aq_crew_get_int(const char *json, size_t jl, const char *key, long *out);
int aq_crew_get_str(const char *json, size_t jl, const char *key, char *out, size_t max);
size_t aq_crew_seal(char *buf, size_t n, size_t jl);

#endif /* AQ_CREW_H */
