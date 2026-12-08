/**
 * @file aq_clock.h
 * @brief Wall clock kept from the system tick, set from SNTP (source 1) or by hand (source 2). Pure C, tested on a PC.
 *        The time is lost at power-off; there is no RTC chip. Call aq_clock_tick() at least once a minute (the main loop
 *        calls it every frame), so the 32-bit millisecond tick may wrap without losing time.
 */

#ifndef AQ_CLOCK_H
#define AQ_CLOCK_H

#include <stdint.h>

enum { AQ_TIME_NONE = 0, AQ_TIME_NET = 1, AQ_TIME_MANUAL = 2 };

typedef struct {
    int year, mon, day;      /* mon 1..12, day 1..31 */
    int hour, min, sec;
    int wday;                /* 0 = Sunday */
} aq_tm_t;

void     aq_clock_tick(uint32_t now_ms);
/** Set the time (UTC seconds since 1970) and its source (AQ_TIME_NET / AQ_TIME_MANUAL). */
void     aq_clock_set(uint32_t utc, uint32_t now_ms, int source);
int      aq_clock_source(void);
int      aq_clock_valid(void);
uint32_t aq_clock_utc(void);
/** UTC time of the last successful network sync, 0 = never. */
uint32_t aq_clock_last_net_sync(void);
void     aq_clock_local(uint32_t utc, int tz_min, aq_tm_t *tm);
/** UTC seconds of a local civil time (the inverse of aq_clock_local). */
uint32_t aq_clock_from_civil(int year, int mon, int day, int hour, int min, int tz_min);
int      aq_clock_days_in_month(int year, int mon);
/** 1 when minute_of_day lies in the night span [dusk, dawn) (the span may cross midnight). */
int      aq_clock_is_night(int minute_of_day, int dawn_min, int dusk_min);

#endif
