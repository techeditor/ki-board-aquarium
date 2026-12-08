/**
 * @file aq_clock.c
 * @brief Wall clock, see aq_clock.h.
 */

#include "aq_clock.h"

static uint32_t s_utc, s_last_ms, s_ms_rem, s_net_sync;
static int      s_src;

void aq_clock_tick(uint32_t now_ms)
{
    uint32_t dt = now_ms - s_last_ms; /* wrap-safe */

    s_last_ms = now_ms;
    s_ms_rem += dt;
    if (s_src != AQ_TIME_NONE) {
        s_utc += s_ms_rem / 1000U;
    }
    s_ms_rem %= 1000U;
}

void aq_clock_set(uint32_t utc, uint32_t now_ms, int source)
{
    s_utc     = utc;
    s_last_ms = now_ms;
    s_ms_rem  = 0;
    s_src     = source;
    if (source == AQ_TIME_NET) {
        s_net_sync = utc;
    }
}

int aq_clock_source(void)
{
    return s_src;
}

int aq_clock_valid(void)
{
    return s_src != AQ_TIME_NONE;
}

uint32_t aq_clock_utc(void)
{
    return s_utc;
}

uint32_t aq_clock_last_net_sync(void)
{
    return s_net_sync;
}

/* days since 1970-01-01 of a civil date (proleptic Gregorian) */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void aq_clock_local(uint32_t utc, int tz_min, aq_tm_t *tm)
{
    int64_t t    = (int64_t)utc + (int64_t)tz_min * 60;
    int64_t days = t / 86400, rem = t % 86400;

    if (rem < 0) {
        rem += 86400;
        days--;
    }
    tm->hour = (int)(rem / 3600);
    tm->min  = (int)(rem % 3600 / 60);
    tm->sec  = (int)(rem % 60);
    tm->wday = (int)((days + 4) % 7 + 7) % 7;
    int64_t z   = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y   = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp  = (5 * doy + 2) / 153;
    tm->day     = (int)(doy - (153 * mp + 2) / 5 + 1);
    tm->mon     = (int)(mp < 10 ? mp + 3 : mp - 9);
    tm->year    = (int)(y + (tm->mon <= 2));
}

uint32_t aq_clock_from_civil(int year, int mon, int day, int hour, int min, int tz_min)
{
    int64_t t = days_from_civil(year, mon, day) * 86400 + hour * 3600 + min * 60 - (int64_t)tz_min * 60;

    return t < 0 ? 0U : (uint32_t)t;
}

int aq_clock_days_in_month(int year, int mon)
{
    static const int8_t d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int                 leap  = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;

    return mon == 2 && leap ? 29 : d[(mon < 1 ? 1 : (mon > 12 ? 12 : mon)) - 1];
}

int aq_clock_is_night(int m, int dawn, int dusk)
{
    if (dusk == dawn) {
        return 0;
    }
    return dusk > dawn ? (m >= dusk || m < dawn) : (m >= dusk && m < dawn);
}
