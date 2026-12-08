/**
 * @file aq_menu.h
 * @brief Configuration menu (state machine and row texts; drawn by aq_ui.c). Pure C, tested on a PC.
 *
 * Knob: turn = select / change, press = enter edit / confirm, long press or K6 = leave. Every change is applied at once
 * (live) and sets m->changed so the main loop saves it. The menu only touches the plain settings it is given;
 * switching BLE scanning, day/night and setting the clock are requests the main loop carries out.
 */

#ifndef AQ_MENU_H
#define AQ_MENU_H

#include <stddef.h>
#include <stdint.h>

#include "aq_ble.h"
#include "aq_crew.h"
#include "aq_wifi_store.h"
#include "aq_clock.h"
#include "aq_detect.h"

/** The user settings that are not in the detector or BLE configuration. */
typedef struct {
    uint8_t sound_on, phone_on, led_on, led_bright /* 1..10 */;
    uint8_t dn_auto, clock_show, clock_12h, net_sync;
    uint8_t egg_rand /* 0 off, 1 rare, 2 medium, 3 often */, egg_whis, egg_keys, egg_hour, egg_fed;
    uint8_t weed_on;        /* 0.4.4: the decor of the theme is animated (was: the weed sways) */
    uint8_t crew_on;        /* 0.3.0: Kiro Crew interaction, default off */
    uint8_t kiro_spd;       /* 0.3.7: Kiro ghost speed, AQ_KSPD_SLOW / MID / FAST (default mid) */
    uint8_t theme;          /* 0.4.0: the theme in use, 0 built-in, 1 slot A, 2 slot B (kept in its own KV key, set by the main loop) */
    uint8_t sfx_on;         /* 0.4.6: sound effects (the bubble glug on a blow), default on */
    uint8_t sfx_vol;        /* 0.4.6: effects volume 1..AQ_SFX_VOL_MAX, default 3 */
    uint8_t bar_page;       /* K6 information page: 0 off, 1 system, 2 clock */
    int16_t tz_min;         /* minutes east of UTC */
    uint16_t dawn_min, dusk_min;
} aq_settings_t;

enum { AQ_KSPD_SLOW, AQ_KSPD_MID, AQ_KSPD_FAST, AQ_KSPD_COUNT };
#define AQ_SFX_VOL_MAX 5
#define AQ_SFX_VOL_DEF 3

void aq_settings_default(aq_settings_t *s);

/** Live values shown by the menu (filled by the main loop every frame). */
typedef struct {
    float   rms, nf, hf;
    float   whis_hz, whis_conf;
    int     clap_lit, blow_lit, whis_lit; /* 1 while the event is recent */
    int     rssi;                         /* strongest phone RSSI in the last second, -127 = none */
    /* whistle code status line (same source as #KIROCODE) */
    int     code_state;                   /* AQ_CS_*: none yet, waiting for the second whistle, last judgement */
    int     code_wait_hz, code_wait_ms;   /* waiting: pitch of the first whistle, time left */
    int     code_run_ms, code_need_ms;    /* a tone heard but not (yet) a whistle: how long / how long is needed */
    int     crew_conn, crew_n;            /* AQ_CC_* and watched sessions (0.3.0) */
    uint8_t crew_st[AQ_CREW_SLOTS];       /* 0.3.1: shown state of each slot (AQ_CST_*) and its title, for the sessions page */
    char    crew_title[AQ_CREW_SLOTS][AQ_CREW_TITLE_MAX + 1];
    int     code_hz1, code_hz2, code_gap_ms, code_ok, code_reason, code_kind; /* last judgement; reason = AQ_CV_* */
} aq_live_t;

enum { AQ_CS_NONE, AQ_CS_WAIT, AQ_CS_RESULT, AQ_CS_TONE, AQ_CS_SHORT };
/* AQ_CV_OK/GAP/PITCH equal AQ_CODE_R_*; the main loop adds the rest */
enum { AQ_CV_OK, AQ_CV_GAP, AQ_CV_PITCH, AQ_CV_OFF, AQ_CV_SOUND_OFF, AQ_CV_ACTIVE };
/** Text of the whistle-code line (second footer line of the menu); returns 0 hint, 1 waiting, 2 triggered, 3 not triggered, 4 tone too short. */
int aq_menu_code_line(const aq_live_t *l, char *out, size_t n);

enum {
    AQM_LANG, AQM_SOUND, AQM_CLAP, AQM_BLOW, AQM_WHIS_ON, AQM_WHIS, AQM_PHONE_ON, AQM_PH_THR, AQM_PH_HOLD, AQM_PH_GAP,
    AQM_PH_COOL, AQM_LED, AQM_LED_B, AQM_WEED, AQM_DN_MODE, AQM_DN, AQM_DAWN, AQM_DUSK, AQM_CLOCK, AQM_FMT, AQM_TZ, AQM_NET,
    AQM_WIFI, AQM_SETT, AQM_EGG_RAND, AQM_EGG_WHIS, AQM_EGG_KEYS, AQM_EGG_HOUR, AQM_EGG_FED, AQM_CREW, AQM_CREW_ST, AQM_RESET, AQM_BACK,
    AQM_KIRO_SPD,                                                  /* 0.3.7 */
    AQM_THEME,                                                     /* 0.4.0 */
    AQM_SFX, AQM_SFX_VOL,                                          /* 0.4.6 */
    AQM_G_SOUND, AQM_G_PHONE, AQM_G_DISP, AQM_G_TIME, AQM_G_EGG, AQM_G_SYS, /* group entries of the first level */
    AQM_UP,                                                        /* "Back" at the end of every second-level list */
    AQM_COUNT
};

/* 0.3.7 two-level menu: grp 0 = first level, 1..AQM_NGROUPS = a group (second level). sel and top are row numbers of the
 * list that is shown; aq_menu_item() turns a row into its AQM_* item. */
enum { AQM_GRP_ROOT, AQM_GRP_SOUND, AQM_GRP_PHONE, AQM_GRP_DISP, AQM_GRP_TIME, AQM_GRP_EGG, AQM_GRP_SYS, AQM_NGROUPS_ };
#define AQM_NGROUPS (AQM_NGROUPS_ - 1)

#define AQM_VISIBLE 12 /* rows of the list (0.2.5: the footer is two lines, was 9 rows) */

typedef struct {
    aq_settings_t *s;
    aq_det_cfg_t  *det;
    aq_ble_cfg_t  *ble;
    uint8_t  open, editing;
    int8_t   sel, top;       /* row number in the shown list */
    uint8_t  grp;            /* 0 = first level, else the group whose rows are shown */
    int8_t   root_sel, root_top; /* the first-level cursor, restored when a group is left */
    uint8_t  field;          /* AQM_SETT: 0 year, 1 month, 2 day, 3 hour, 4 minute */
    aq_tm_t  edit_tm, now_tm;
    uint8_t  now_valid;
    /* outputs for the main loop */
    uint8_t  changed;        /* something to save */
    int8_t   req_night;      /* -1 none, 0 day, 1 night (current day/night item) */
    uint8_t  req_settime;
    uint32_t settime_utc;
    uint8_t  req_defaults;   /* the defaults were restored */
    uint8_t  night_now;      /* the main loop tells the menu the current theme */
    /* "Saved Wi-Fi" page (pressing the AQM_WIFI row): knob selects, K6 twice deletes, knob press goes back */
    uint8_t  page;           /* 0 = the settings list, 1 = Saved Wi-Fi, 2 = Kiro Crew sessions (press the AQM_CREW_ST row) */
    uint8_t  wifi_n, wifi_sel, wifi_arm; /* wifi_arm = K6 was pressed once on wifi_sel */
    char     wifi_ssid[AQ_WIFI_MAX][AQ_WIFI_SSID_MAX + 1U]; /* SSIDs only (most recent first), set by aq_menu_set_wifi */
    int8_t   req_wifi_del;   /* -1 none, else index to delete (the main loop does it and sets the list again) */
    uint8_t  req_sfx_test;   /* 0.4.6: the volume (or the switch) was changed: the main loop plays one sample burst */
    int8_t   req_theme;      /* 0.4.0: -1 none, else the theme (0 built-in, 1, 2) the user picked; the main loop loads it and sets s->theme */
    char     theme_zh[3][32], theme_en[3][32]; /* names of the built-in pack and of the packs in slot A and B ("" = no pack there) */
} aq_menu_t;

void aq_menu_init(aq_menu_t *m, aq_settings_t *s, aq_det_cfg_t *det, aq_ble_cfg_t *ble);
void aq_menu_open(aq_menu_t *m);
void aq_menu_close(aq_menu_t *m);
/** The main loop gives the current local time (valid = 0 when there is none) before every frame. */
void aq_menu_set_now(aq_menu_t *m, int valid, const aq_tm_t *tm);
/** The main loop gives the names of the three themes (built-in first) before every frame. */
void aq_menu_set_themes(aq_menu_t *m, const char (*zh)[32], const char (*en)[32]);
/** The main loop gives the saved networks (SSIDs only, most recent first) before every frame. */
void aq_menu_set_wifi(aq_menu_t *m, int n, const char (*ssid)[AQ_WIFI_SSID_MAX + 1U]);
/** Feed one input event (AQ_EV_ENC_CW / CCW / PRESS / LONG, AQ_EV_K6). Returns 1 when the event was used. */
int aq_menu_event(aq_menu_t *m, int ev);

/** Number of rows of the shown list, the AQM_* item of a row, and the item under the cursor. */
int aq_menu_count(const aq_menu_t *m);
int aq_menu_item(const aq_menu_t *m, int row);
int aq_menu_sel_item(const aq_menu_t *m);
/** Title of the shown list ("Settings" or the group name). */
const char *aq_menu_title(const aq_menu_t *m);
/** Put the cursor on item id (opens its group; for tests and the screenshots). Returns 0 when the item is not in any list. */
int aq_menu_goto(aq_menu_t *m, int item);
/** Label (translated) and value text of row idx. */
void aq_menu_row(const aq_menu_t *m, int idx, const aq_live_t *live, const char **label, char *val, size_t n);
/** Key help shown right-aligned in the title bar (or the edited field of the clock; the Saved Wi-Fi page keeps its own). */
void aq_menu_hint(const aq_menu_t *m, char *out, size_t n);
/** RMS threshold to draw as a line on the level bar for the selected row, 0 = none. */
float aq_menu_threshold(const aq_menu_t *m, const aq_live_t *live);
/** "HH:MM" (24 h) of minutes after midnight; "UTC+5:30" of a zone. */
void aq_fmt_hm(char *out, size_t n, int minutes);
void aq_fmt_tz(char *out, size_t n, int tz_min);

#endif
