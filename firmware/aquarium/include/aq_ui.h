/**
 * @file aq_ui.h
 * @brief Interface layer drawn on top of the tank: boot screen, toast, clock, whistle icon, K6 information pages and the
 *        configuration menu. 12 px pixel font (ASCII 6x12, Chinese 12x12, aq_font12.c), strings from aq_text.def.
 *        Pure C (the PC test writes the frames to PPM files). Panels are semi-transparent: the pixels under them are
 *        read, darkened and written back, so they are only drawn while a page or the menu is open.
 */

#ifndef AQ_UI_H
#define AQ_UI_H

#include <stdint.h>

#include <stddef.h>

#include "aq_crew_fx.h"
#include "aq_menu.h"

typedef struct {
    const char *version;
    unsigned    fps10;
    int         heap_kb;
    unsigned    psram_kb;
    int         rms, nf;
    unsigned    claps, blows, whistles;
    unsigned    code_try, code_ok;  /* whistle code attempts / successes */
    int         rssi, rssi_thr;     /* rssi -127 = none seen */
    int         phone_on;
    unsigned    phone_feeds;
    int         nfish, hunger_pct;
    char        time[24];           /* "2026-12-04 12:30" or "--" */
    char        sync[24];           /* last network sync, "" = never */
    int         src;                /* AQ_TIME_* */
    int         wifi;               /* AQ_WIFI_* of aq_ui.h below */
    int         dn;                 /* AQ_DN_* */
} aq_info_t;

enum { AQ_WIFI_OFF, AQ_WIFI_SYNCING, AQ_WIFI_NOCRED, AQ_WIFI_FAIL, AQ_WIFI_OK, AQ_WIFI_DISABLED };
enum { AQ_DN_AUTO, AQ_DN_MANUAL, AQ_DN_AUTO_NOTIME, AQ_DN_AUTO_TEMP };

typedef struct {
    int               swap;
    int               night;
    float             nightf;
    int               toast;         /* AQT_ id or -1 */
    int               clock_show;
    char              clock[8];      /* "12:30" or "--:--" */
    char              ampm[3];       /* "AM"/"PM" or "" */
    int               info_page;     /* 0 none, 1, 2 */
    const aq_info_t  *info;
    const aq_menu_t  *menu;          /* NULL or closed: no menu */
    const aq_live_t  *live;
} aq_ui_view_t;

/** Fit a UTF-8 text into maxw pixels (ASCII 6 px, other characters 12 px): when it is wider it is cut on a character boundary and
 *  "..." is added (the result is never wider than maxw and never longer than n - 1 bytes). */
void aq_ui_fit(const char *s, char *out, size_t n, int maxw);
/** 0.3.3: split a title into at most 2 lines of maxw pixels: one line when it fits, else a break at the last space of the first
 *  line (English) or at the character boundary; the second line is cut with "..." when it is still too long. n = size of l1 and l2. */
void aq_ui_wrap(const char *s, char *l1, char *l2, size_t n, int maxw);
/** 0.3.3: the pill of a label (box = x, y, w, h) for a title centred on cx with the wanted top y: kept on the screen by moving it up,
 *  but not above ymin. Returns 0 for an empty title. */
int aq_ui_label_box(const char *title, int cx, int y, int ymin, int box[4]);
/** 0.3.1: Kiro Crew session labels over the tank (call right after aq_crew_fx_draw, only while it is active): a small tag with the
 *  slot's fish icon and the session title under the ghost (the session it acts out), and under the fish of any other session
 *  that is waiting or in error. Nothing is drawn for an empty title. */
void aq_ui_crew_labels(uint16_t *fb, int swap, const aq_crew_fx_t *fx, const aq_crew_t *c, const aq_world_t *w, uint32_t now_ms);
/** Boot screen over an already drawn tank frame. */
/** The theme install screen: progress bar, percent, speed and baud rate; phase 1 receiving, 2 done, 3 failed. */
void aq_ui_install(uint16_t *fb, int swap, int percent, unsigned kbps, unsigned baud, int phase);
void aq_ui_boot(uint16_t *fb, int swap, const char *version);
/** Everything else, called after aq_render_frame(). */
void aq_ui_draw(uint16_t *fb, const aq_ui_view_t *v);

#endif
