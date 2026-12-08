/**
 * @file tuya_app_main.c
 * @brief Ki-board Aquarium (赛博鱼缸) 0.2.6: a fish tank on the 320x240 LCD (day: flat illustration, night: neon, K3
 *        switches with a fade; K6 shows information pages; a long press of the knob opens the configuration menu) with
 *        boids fish, sound reaction (clap, blow, whistle), keys / knob, phone feeding over BLE RSSI, ambient WS2812 light,
 *        a clock (SNTP over Wi-Fi or set by hand) with automatic day/night, and a small saved state. No Tuya cloud.
 *
 * Serial command port: UART0, 115200 8N1, one command per line (CR or LF, or 500 ms of silence). Answers start with '#'.
 *
 *   HELP | VER | STAT | FEED [x] | SCARE | BLOW | BUBBLE [1-5] | TONE [hz] [ms] [1-5] | SFXDIAG | SFX [0|1] [1-5] | CALL | NIGHT [0|1] | BAR [0|1] | MIC [0|1] | PHONE [0|1]
 *   LED [0|1] | MICLOG [0|1] | CLAPCFG <ratio> <min_rms> <min_hf%> [cool_ms] | BLOWCFG <min_rms> <max_hf%> [ms]
 *   RSSI <dBm> | PHHOLD <ms> | PHGAP <ms> | PHCOOL <s> | BLEDUTY <scan_ms> <period_ms> | DEFAULTS | SAVE | RESETSAVE
 *   WHISCFG <min_rms> <purity%> [ms] [cool_s] | WHISTLE [0|1] | LANG [zh|en] | TIME [YYYY-MM-DD HH:MM | SYNC]
 *   WIFIJOIN <ssid hex> [<password hex>|-] | WIFISCAN | WIFI | WIFIOFF | WIFILIST | WIFIDEL <n> | WIFIFORGET (all)
 *   CREW [0|1] | BLEDUAL [on|off|stat] | THEME [0|1|2] | THEMEDEL <1|2>
 * Lines that start with {"v": are Crew Link frames (aq_crew, docs/crew-link-protocol.md), not commands.
 *
 * Privacy: the microphone frames are reduced to two numbers and dropped; the BLE scan reads only the RSSI of each report.
 * Flash use: only the KV store (two 64-byte slots), see aq_save.h.
 */

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agentic_board_io.h"
#include "aq_audio.h"
#include "aq_ble.h"
#include "aq_input.h"
#include "aq_kiro.h"
#include "aq_clock.h"
#include "aq_crew.h"
#include "aq_crew_fx.h"
#include "aq_leds.h"
#include "aq_menu.h"
#include "aq_nettime.h"
#include "aq_render.h"
#include "aq_save.h"
#include "aq_sfx.h"
#include "aq_text.h"
#include "aq_theme.h"
#include "aq_theme_xfer.h"
#include "aq_themeflash.h"
#include "aq_ui.h"
#include "aq_world.h"
#include "spec_lcd.h"
#include "tal_api.h"
#include "tal_uart.h"
#include "aq_linebuf.h"
#include "tkl_flash.h"
#include "tkl_output.h"
#include "tkl_system.h"

#define FW_NAME        "ki-board-aquarium"
#define FW_VERSION     AQ_FW_VERSION
#define UART_PORT      TUYA_UART_NUM_0
#define UART_BAUD      115200U
#define UART_RX_BUF    2048U /* a Crew Link frame is up to 300 bytes; 0.3.6: a full resend of 6 slots (6 x 300) fits */
#define APP_TASK_STACK (12U * 1024U)
#define FRAME_MS       50U       /* 20 fps target */
#define LINE_TIMEOUT_MS 500U
#define SAVE_PERIOD_MS (5U * 60U * 1000U)
#define SAVE_MIN_GAP_MS 30000U
#define SAVE_DEBOUNCE_MS 2000U

static THREAD_HANDLE s_thread;
static aq_world_t    s_w;
static aq_lb_t       s_lb;
static uint32_t      s_rx_last_ms;
#define s_cmd s_lb.line

/* settings */
static aq_settings_t s_set;
#define s_sound_on s_set.sound_on
#define s_phone_on s_set.phone_on
#define s_led_on   s_set.led_on
static aq_menu_t s_menu;
static aq_kiro_t s_kiro;
static aq_crew_t    s_crew;     /* Kiro Crew interaction (0.3.0), see docs/crew-link-protocol.md */
static aq_crew_fx_t s_crew_fx;
static char         s_crew_buf[AQ_CREW_FRAME_MAX + 16U];
static uint8_t      s_crew_conn_prev;
static uint8_t      s_bledual_log;
static uint32_t     s_bd_reports0, s_bd_t0;
static uint8_t   s_kiro_cmd;
static aq_live_t s_live;
static int       s_toast_id = -1;
static uint8_t   s_dn_override, s_dn_prev_want, s_dn_have_prev; /* auto day/night: K3 gives manual until the next switch */
static uint8_t   s_wifi_pause_ble;
static uint32_t  s_whis_icon_t, s_whistle_feeds, s_last_sync_ms;
static int     s_mic_ok;
static float   s_feed_x = 160.0F;
static uint32_t s_mark_until, s_toast_until;
static uint32_t s_flash_until;
static uint8_t  s_flash_kind;
static uint8_t  s_miclog;
/* small icons (mic, phone, save) light up for ICON_LIT_MS after their event; scare rings */
#define ICON_LIT_MS 1500U
#define RING_MS     1200U
static uint32_t s_icon_t[3], s_ring_t;
static float    s_ring_x, s_ring_y;

/* statistics */
static uint32_t s_frames, s_frames_total, s_fps10, s_fps_min10 = 0xFFFFU, s_lcd_skips, s_render_max_ms, s_render_sum_ms;
static uint32_t s_code_try, s_code_ok, s_code_res_ms;
static uint32_t s_claps_seen, s_blows_seen, s_whis_seen, s_phone_feeds, s_audio_restarts, s_mic_fps;
static int      s_heap_min = 0x7FFFFFFF, s_psram_min = 0x7FFFFFFF;

/* save */
static uint32_t  s_save_due, s_last_save_ms, s_next_periodic;
static uint8_t   s_save_pending;
static aq_save_t s_last_saved;
static uint8_t   s_last_sfx;    /* 0.4.6: the sound effects switch and volume last stored in their own key: on | vol << 1, 0 = nothing */
static int       s_save_ok;

static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...)
{
    char    buf[384];
    va_list ap;

    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        tal_uart_write(UART_PORT, (const uint8_t *)buf, (uint32_t)(n >= (int)sizeof(buf) ? sizeof(buf) - 1U : (uint32_t)n));
    }
}

static uint32_t now_ms(void)
{
    return (uint32_t)tal_system_get_millisecond();
}

static const char *reset_name(int r)
{
    switch (r) {
    case TUYA_RESET_REASON_POWERON:   return "poweron_or_unknown";
    case TUYA_RESET_REASON_HW_WDOG:   return "hw_watchdog";
    case TUYA_RESET_REASON_FAULT:     return "fault";
    case TUYA_RESET_REASON_SW_WDOG:   return "sw_watchdog";
    case TUYA_RESET_REASON_SOFTWARE:  return "software";
    case TUYA_RESET_REASON_DEEPSLEEP: return "deepsleep";
    case TUYA_RESET_REASON_CRASH:     return "crash";
    default:                          return "other";
    }
}

static void heap_line(const char *stage)
{
    out("#HEAP,%s,free=%d,psram_free=%d\n", stage, tal_system_get_free_heap_size(), tal_psram_get_free_heap_size());
}

/* ---------------------------------------------------------------- serial line input (as in the RF probe 0.2.2) */

/* 1 when a complete line is in s_cmd. A line without CR/LF counts as complete after 500 ms of silence.
 * 0.3.4: the bytes after a line end stay in s_lb for the next call (0.3.3 dropped them), so back-to-back frames all arrive. */
static int cmd_poll(void)
{
    if (s_lb.rx_pos >= s_lb.rx_len) {
        int n = tal_uart_read(UART_PORT, s_lb.rx, AQ_LB_CHUNK);

        s_lb.rx_pos = 0;
        s_lb.rx_len = n > 0 ? (uint32_t)n : 0U;
        if (n > 0) {
            s_rx_last_ms = now_ms();
        }
    }
    if (aq_lb_next(&s_lb)) {
        return 1;
    }
    if (s_lb.len > 0 && now_ms() - s_rx_last_ms >= LINE_TIMEOUT_MS) {
        return aq_lb_flush(&s_lb);
    }
    return 0;
}

static int is_cmd(const char *line, const char *name)
{
    size_t n = strlen(name);
    return strncmp(line, name, n) == 0 && (line[n] == '\0' || line[n] == ' ');
}

/* integer argument idx (0 = the command itself), def when missing */
static long arg_int(const char *line, int idx, long def)
{
    const char *p = line;

    for (int i = 0; i < idx; i++) {
        p = strchr(p, ' ');
        if (p == NULL) {
            return def;
        }
        while (*p == ' ') {
            p++;
        }
    }
    char *end = NULL;
    long  v   = strtol(p, &end, 10);
    return end == p ? def : v;
}

static long clampl(long v, long lo, long hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ---------------------------------------------------------------- state <-> save */

static void fill_save(aq_save_t *s)
{
    memset(s, 0, sizeof(*s));
    s->night    = (uint8_t)s_w.night;
    s->sound_on = s_sound_on;
    s->phone_on = s_phone_on;
    s->bar_on   = s_set.bar_page;
    s->led_on   = s_led_on;
    s->lang     = g_aq_lang;
    s->whis_on  = g_aq_det.cfg.whis_on;
    for (int i = 0; i < s_w.nfish && i < AQ_SAVE_FISH; i++) {
        s->hunger[i]  = (uint8_t)((int)(s_w.fish[i].hunger * 10.0F + 0.5F) * 25);
    }
    s->rssi_thr       = (int16_t)g_aq_ble_cfg.rssi_thr;
    s->ph_hold_ms     = (uint16_t)g_aq_ble_cfg.hold_ms;
    s->ph_gap_ms      = (uint16_t)g_aq_ble_cfg.gap_ms;
    s->ph_cool_s      = (uint16_t)(g_aq_ble_cfg.cool_ms / 1000U);
    s->clap_ratio_x10 = (uint16_t)(g_aq_det.cfg.clap_ratio * 10.0F + 0.5F);
    s->clap_min       = (uint16_t)g_aq_det.cfg.clap_min;
    s->clap_hf_x100   = (uint16_t)(g_aq_det.cfg.clap_hf * 100.0F + 0.5F);
    s->clap_cool_ms   = (uint16_t)g_aq_det.cfg.clap_cool_ms;
    s->blow_min       = (uint16_t)g_aq_det.cfg.blow_min;
    s->blow_hf_x100   = (uint16_t)(g_aq_det.cfg.blow_hf_max * 100.0F + 0.5F);
    s->blow_ms        = (uint16_t)g_aq_det.cfg.blow_ms;
    s->whis_min       = (uint16_t)g_aq_det.cfg.whis_min;
    s->whis_ratio_x100 = (uint16_t)(g_aq_det.cfg.whis_ratio * 100.0F + 0.5F);
    s->whis_ms        = (uint16_t)g_aq_det.cfg.whis_ms;
    s->whis_cool_s    = (uint16_t)(g_aq_det.cfg.whis_cool_ms / 1000U);
    s->led_bright     = s_set.led_bright;
    s->dn_auto        = s_set.dn_auto;
    s->clock_show     = s_set.clock_show;
    s->clock_12h      = s_set.clock_12h;
    s->net_sync       = s_set.net_sync;
    s->tz_min         = s_set.tz_min;
    s->dawn_min       = s_set.dawn_min;
    s->dusk_min       = s_set.dusk_min;
    s->egg_rand       = s_set.egg_rand;
    s->egg_whis       = s_set.egg_whis;
    s->egg_keys       = s_set.egg_keys;
    s->egg_hour       = s_set.egg_hour;
    s->egg_fed        = s_set.egg_fed;
    s->weed_off       = s_set.weed_on ? 0U : 1U;
    s->crew_on        = s_set.crew_on;
    s->kiro_spd1      = (uint8_t)(s_set.kiro_spd + 1U);
    s->ble_dual       = (uint8_t)aq_ble_dual_boot();
}

static void apply_save(const aq_save_t *s)
{
    for (int i = 0; i < AQ_MAX_FISH; i++) {
        s_w.fish[i].hunger  = (float)s->hunger[i] / 250.0F > 1.0F ? 1.0F : (float)s->hunger[i] / 250.0F;
    }
    s_w.night      = s->night ? 1 : 0;
    s_w.nightf     = (float)s_w.night;
    s_sound_on     = s->sound_on ? 1 : 0;
    s_phone_on     = s->phone_on ? 1 : 0;
    s_set.bar_page = s->bar_on > 2U ? 0U : s->bar_on;
    s_led_on       = s->led_on ? 1 : 0;
    g_aq_lang      = s->lang == AQ_LANG_EN ? AQ_LANG_EN : AQ_LANG_ZH;
    g_aq_det.cfg.whis_on = s->whis_on ? 1 : 0;
    g_aq_ble_cfg.rssi_thr = (int)clampl(s->rssi_thr, -100, -20);
    g_aq_ble_cfg.hold_ms  = (uint32_t)clampl(s->ph_hold_ms, 200, 5000);
    g_aq_ble_cfg.gap_ms   = (uint32_t)clampl(s->ph_gap_ms, 100, 3000);
    g_aq_ble_cfg.cool_ms  = (uint32_t)clampl(s->ph_cool_s, 1, 3600) * 1000U;
    g_aq_det.cfg.clap_ratio   = (float)clampl(s->clap_ratio_x10, 15, 200) / 10.0F;
    g_aq_det.cfg.clap_min     = (float)clampl(s->clap_min, 20, 20000);
    g_aq_det.cfg.clap_hf      = (float)clampl(s->clap_hf_x100, 0, 200) / 100.0F;
    g_aq_det.cfg.clap_cool_ms = (uint32_t)clampl(s->clap_cool_ms, 100, 5000);
    g_aq_det.cfg.blow_min     = (float)clampl(s->blow_min, 20, 20000);
    g_aq_det.cfg.blow_hf_max  = (float)clampl(s->blow_hf_x100, 1, 200) / 100.0F;
    g_aq_det.cfg.blow_ms      = (uint32_t)clampl(s->blow_ms, 100, 5000);
    g_aq_det.cfg.whis_min     = (float)clampl(s->whis_min, 20, 20000);
    g_aq_det.cfg.whis_ratio   = (float)clampl(s->whis_ratio_x100, 20, 95) / 100.0F;
    g_aq_det.cfg.whis_ms      = (uint32_t)clampl(s->whis_ms, 100, 3000);
    g_aq_det.cfg.whis_cool_ms = (uint32_t)clampl(s->whis_cool_s, 1, 300) * 1000U;
    s_set.led_bright = (uint8_t)clampl(s->led_bright, 1, 10);
    s_set.dn_auto    = s->dn_auto ? 1 : 0;
    s_set.clock_show = s->clock_show ? 1 : 0;
    s_set.clock_12h  = s->clock_12h ? 1 : 0;
    s_set.net_sync   = s->net_sync ? 1 : 0;
    s_set.tz_min     = (int16_t)clampl(s->tz_min, -720, 840);
    s_set.dawn_min   = (uint16_t)(s->dawn_min % 1440U);
    s_set.dusk_min   = (uint16_t)(s->dusk_min % 1440U);
    s_set.egg_rand   = s->egg_rand > 3U ? 2U : s->egg_rand;
    s_set.egg_whis   = s->egg_whis ? 1 : 0;
    s_set.egg_keys   = s->egg_keys ? 1 : 0;
    s_set.egg_hour   = s->egg_hour ? 1 : 0;
    s_set.egg_fed    = s->egg_fed ? 1 : 0;
    s_set.weed_on    = s->weed_off ? 0 : 1;
    s_set.crew_on    = s->crew_on ? 1 : 0;
    s_set.kiro_spd   = s->kiro_spd1 >= 1U && s->kiro_spd1 <= AQ_KSPD_COUNT ? (uint8_t)(s->kiro_spd1 - 1U) : AQ_KSPD_MID;
    aq_ble_set_dual_boot(s->ble_dual ? 1 : 0);
}

/* content equality without seq and crc */
static int same_content(const aq_save_t *a, const aq_save_t *b)
{
    aq_save_t x = *a, y = *b;

    x.seq = y.seq = 0;
    x.crc = y.crc = 0;
    return memcmp(&x, &y, sizeof(x)) == 0;
}

static void request_save(uint32_t now)
{
    uint32_t due = now + SAVE_DEBOUNCE_MS;

    if ((int32_t)(due - (s_last_save_ms + SAVE_MIN_GAP_MS)) < 0 && s_last_save_ms != 0U) {
        due = s_last_save_ms + SAVE_MIN_GAP_MS; /* a burst of changes costs one write */
    }
    s_save_pending = 1;
    s_save_due     = due;
}

static void do_save(uint32_t now, const char *why)
{
    aq_save_t s;

    s_save_pending = 0;
    s_last_save_ms = now | 1U;
    fill_save(&s);
    uint8_t sx = (uint8_t)((s_set.sfx_on ? 1U : 0U) | (uint32_t)s_set.sfx_vol << 1);
    if (s_save_ok && sx != s_last_sfx && aq_save_sfx_store(s_set.sfx_on, s_set.sfx_vol, spec_lcd_hold, spec_lcd_resume) == 0) {
        s_last_sfx = sx;
    }
    if (s_save_ok && same_content(&s, &s_last_saved)) {
        return; /* nothing changed since the last write: no wear */
    }
    int rt = s_save_ok ? aq_save_store(&s, spec_lcd_hold, spec_lcd_resume) : -1;
    if (rt == 0) {
        s_last_saved = s;
    }
    if (rt == 0) {
        s_icon_t[2] = now | 1U;
    }
    out("#SAVE,%s,rt=%d,count=%u,seq=%u\n", why, rt, (unsigned)aq_save_count(), (unsigned)s.seq);
}

/* ---------------------------------------------------------------- actions */

static void toast(uint32_t now, int id)
{
    s_toast_id    = id;
    s_toast_until = now + 1500U;
}

/* Kiro ghost: automatic triggers wait 60 s after the last one; K1+K6 and the serial command do not wait.
 * limited = a random or on-the-hour visit: those two share one visit per hour (aq_kiro_hourly_ok); the on-the-hour
 * visit always goes and starts the hour, the random one is skipped when a limited visit ran in the last hour. */
static void kiro_try(uint32_t now, int force, uint32_t *last_auto, int limited)
{
    if (aq_crew_fx_active(&s_crew_fx)) { /* a shown Crew state has priority over the egg */
        out("#KIRO,skip,reason=crew\n");
        return;
    }
    if (!force && *last_auto != 0U && now - *last_auto < 60000U) {
        out("#KIRO,skip,reason=cooldown\n");
        return;
    }
    if (limited == 2 && !aq_kiro_hourly_ok(&s_kiro, now)) {
        out("#KIRO,skip,reason=hourly\n");
        return;
    }
    if (aq_kiro_start(&s_kiro, now)) {
        *last_auto = now | 1U;
        if (limited != 0) {
            aq_kiro_mark_hourly(&s_kiro, now);
        }
        out("#KIRO,start\n");
    } else {
        out("#KIRO,skip,reason=active\n");
    }
}

/* Kiro Crew: acknowledge the pending alerts ("got it") and tell the Companion. Returns 1 when there was one. */
static int crew_ack(uint32_t now, const char *why)
{
    size_t n = aq_crew_ack(&s_crew, now, why, s_crew_buf, sizeof(s_crew_buf));

    if (n == 0U) {
        return 0;
    }
    tal_uart_write(UART_PORT, (const uint8_t *)s_crew_buf, (uint32_t)n);
    toast(now, AQT_T_CREW_ACK);
    out("#CREW,ack,why=%s\n", why);
    return 1;
}

/* ---------------------------------------------------------------- themes (0.4.0) */

static aq_xfer_t s_xfer;
static char      s_th_zh[3][32], s_th_en[3][32]; /* names: built-in, slot A, slot B ("" = no pack in the slot) */

static int th_read(uint32_t addr, uint8_t *dst, uint32_t n)
{
    return tkl_flash_read(addr, dst, n) == OPRT_OK ? 0 : -1;
}

static int th_write(uint32_t addr, const uint8_t *src, uint32_t n)
{
    return tkl_flash_write(addr, src, n) == OPRT_OK ? 0 : -1;
}

static int th_erase(uint32_t addr, uint32_t n)
{
    return tkl_flash_erase(addr, n) == OPRT_OK ? 0 : -1;
}

static const aq_tf_ops_t k_th_ops = {th_read, th_write, th_erase};

/* the loader reads only inside the two slots, through the guard module */
static int th_guarded_read(uint32_t addr, uint8_t *dst, uint32_t n)
{
    return aq_tf_read(&k_th_ops, addr, dst, n);
}

static void th_send(const char *buf, size_t n)
{
    tal_uart_write(UART_PORT, (const uint8_t *)buf, (uint32_t)n);
}

static int uart_open(uint32_t baud)
{
    TAL_UART_CFG_T cfg = {0};

    cfg.base_cfg.baudrate = baud;
    cfg.base_cfg.databits = TUYA_UART_DATA_LEN_8BIT;
    cfg.base_cfg.stopbits = TUYA_UART_STOP_LEN_1BIT;
    cfg.base_cfg.parity   = TUYA_UART_PARITY_TYPE_NONE;
    cfg.base_cfg.flowctrl = TUYA_UART_FLOWCTRL_NONE;
    cfg.rx_buffer_size    = UART_RX_BUF;
    return tal_uart_init(UART_PORT, &cfg) == OPRT_OK ? 0 : -1;
}

/* The reply that told the Companion about the new rate (or that the install is over) is sent: give the TX FIFO time to
 * drain (a reply is under 300 bytes, 40 ms covers it even at 115200), re-open the port, then throw away what the rate change
 * left in the RX ring (noise from the moment both ends were at different rates), so the next frame starts clean. */
static int th_set_baud(uint32_t baud)
{
    uint8_t junk[64];
    int     rc = 0;

    tal_system_sleep(40);
    (void)tal_uart_deinit(UART_PORT);
    if (uart_open(baud) != 0) {
        (void)uart_open(UART_BAUD);
        rc = -1;
    }
    tal_system_sleep(5);
    while (tal_uart_read(UART_PORT, junk, sizeof(junk)) > 0) {
    }
    return rc;
}

static void th_refresh_names(void)
{
    aq_theme_head_t hd;

    memset(s_th_zh, 0, sizeof(s_th_zh));
    memset(s_th_en, 0, sizeof(s_th_en));
    if (aq_theme_head((const uint8_t *)aq_theme_builtin, &hd) == AQ_TH_OK) {
        memcpy(s_th_zh[0], hd.name_zh, 32);
        memcpy(s_th_en[0], hd.name_en, 32);
    }
    for (int sl = 1; sl <= 2; sl++) {
        if (aq_theme_slot_head(sl, th_guarded_read, &hd) == AQ_TH_OK) {
            memcpy(s_th_zh[sl], hd.name_zh, 32);
            memcpy(s_th_en[sl], hd.name_en, 32);
        }
    }
    aq_menu_set_themes(&s_menu, (const char(*)[32])s_th_zh, (const char(*)[32])s_th_en);
    s_xfer.active_slot = (uint8_t)aq_theme_active();
}

/* tell the Companion which theme is in use (names, six slot colours, the packs in the slots) */
static void th_send_info(void)
{
    size_t n = aq_xfer_info_frame(&s_xfer, s_crew_buf, sizeof(s_crew_buf), aq_theme_active(), aq_theme());

    if (n > 0U) {
        tal_uart_write(UART_PORT, (const uint8_t *)s_crew_buf, (uint32_t)n);
    }
    for (int sl = 1; sl <= 2; sl++) { /* what is in each slot: empty, a good pack (names, colours, id) or a damaged one */
        n = aq_xfer_slot_frame(&s_xfer, s_crew_buf, sizeof(s_crew_buf), sl);
        if (n > 0U) {
            tal_uart_write(UART_PORT, (const uint8_t *)s_crew_buf, (uint32_t)n);
        }
    }
}

static int th_apply(int t, int save);

/* a slot is about to be erased while its pack is in use: back to the built-in theme (and remembered, so a reboot does not look for it) */
static int th_release(int slot)
{
    (void)slot;
    return th_apply(0, 1) == 0 ? 0 : -1;
}

/* load theme t (0 built-in, 1, 2); a pack that fails its checks leaves the built-in theme in use. Returns 0 when t is what is shown now. */
static int th_apply(int t, int save)
{
    int e = 0;

    if (t != 0) {
        e = aq_theme_use_slot(t, th_guarded_read);
    } else {
        e = aq_theme_use_builtin();
    }
    s_set.theme = (uint8_t)aq_theme_active();
    out("#THEME,want=%d,active=%d,err=%d,%s%s\n", t, aq_theme_active(), e, aq_theme()->name_en,
        e == AQ_TH_E_VERSION ? ",old pack format: rebuild it with the new theme tools" : "");
    if (save && s_save_ok) {
        (void)aq_save_theme_store(s_set.theme, spec_lcd_hold, spec_lcd_resume);
    }
    th_refresh_names();
    th_send_info();
    return e;
}

/* The install mode (aq_theme_xfer.c): this loop owns the serial port and the screen until the transfer ends, fails or times out. */
static void th_install(int lcd_ok)
{
    uint8_t  buf[256];
    uint32_t t_draw = 0, t_rate = now_ms(), got_rate = s_xfer.got, kbps = 0;
    int      phase = 1;

    out("#THEME,install,slot=%u,size=%u\n", (unsigned)s_xfer.slot, (unsigned)s_xfer.size);
    while (aq_xfer_active(&s_xfer)) {
        uint32_t t = now_ms();
        int      n = tal_uart_read(UART_PORT, buf, sizeof(buf));
        if (n > 0) {
            aq_xfer_feed(&s_xfer, buf, (size_t)n, t);
        } else {
            tal_system_sleep(1);
        }
        aq_xfer_tick(&s_xfer, t);
        if (t - t_rate >= 1000U) {
            kbps     = (s_xfer.got - got_rate) / 1024U * 1000U / (t - t_rate);
            got_rate = s_xfer.got;
            t_rate   = t;
        }
        if (lcd_ok && t - t_draw >= 250U) {
            t_draw = t;
            uint16_t *fb = spec_lcd_begin();
            if (fb != NULL) {
                aq_view_t v = {0};
                v.swap      = spec_lcd_is_swap();
                v.feed_mark = -1.0F;
                aq_render_frame(fb, &s_w, &v);
                aq_ui_install(fb, v.swap, aq_xfer_percent(&s_xfer), kbps, s_xfer.baud, phase);
                spec_lcd_present();
            }
        }
    }
    int slot = aq_xfer_take_done(&s_xfer);
    out("#THEME,install_end,slot=%d,frames=%u,bad=%u\n", slot, (unsigned)s_xfer.frames_ok, (unsigned)s_xfer.frames_bad);
    if (slot > 0) {
        (void)th_apply(slot, 1);
        phase = 2;
    } else {
        phase = 3;
    }
    if (lcd_ok) { /* the result for a moment */
        uint16_t *fb = spec_lcd_begin();
        if (fb != NULL) {
            aq_view_t v = {0};
            v.swap      = spec_lcd_is_swap();
            v.feed_mark = -1.0F;
            aq_render_frame(fb, &s_w, &v);
            aq_ui_install(fb, v.swap, slot > 0 ? 100 : aq_xfer_percent(&s_xfer), 0, s_xfer.baud, phase);
            spec_lcd_present();
        }
        tal_system_sleep(1500);
    }
}

/* a line that starts with {"v": is a Crew Link frame; the reply (pong / hello_ack) goes back on the same port */
static void crew_line(char *line, uint32_t now)
{
    size_t n = aq_crew_line(&s_crew, line, now, FW_VERSION, s_crew_buf, sizeof(s_crew_buf));

    if (n > 0U) {
        tal_uart_write(UART_PORT, (const uint8_t *)s_crew_buf, (uint32_t)n);
    }
    if (strstr(line, "\"type\":\"hello\"") != NULL) { /* a Companion that just connected learns the theme and its six slot colours */
        th_send_info();
    }
}

/* Whistle code (0.2.4): one #KIROCODE line per judgement. A code the user whistled is not an automatic visit: it ignores
 * the 60 s gate and the hourly limit and only waits while the ghost is already on screen. Returns 1 when the code was
 * accepted by the detector and is enabled (the caller then does not feed the fish with the second whistle). */
static int kiro_code(uint32_t now, const aq_code_rec_t *r, uint32_t *last_auto)
{
    static const char *const k_why[6] = {"ok", "gap", "pitch", "off", "sound_off", "active"};
    static uint32_t          k1_ms;
    int                      rc = r->reason < 3U ? (int)r->reason : AQ_CV_PITCH;
    const char              *why;
    int                      ok = 0, taken = 0;
    float       lo  = r->hz1 < r->hz2 ? r->hz1 : r->hz2, ratio = lo > 1.0F ? (r->hz2 > r->hz1 ? r->hz2 / r->hz1 : r->hz1 / r->hz2) : 0.0F;

    s_code_try++;
    if (r->reason == AQ_CODE_R_OK) {
        if (!s_set.egg_whis && !(s_crew.enabled && aq_crew_alerts(&s_crew, now) > 0)) {
            rc = AQ_CV_OFF;
        } else if (!s_sound_on) {
            rc = AQ_CV_SOUND_OFF;
        } else if (s_crew.enabled && aq_crew_alerts(&s_crew, now) > 0 && crew_ack(now, "whistle")) { /* "got it" instead of the egg */
            taken = 1;
            ok    = 1;
            s_code_ok++;
        } else {
            taken = 1;
            if (aq_kiro_start(&s_kiro, now)) {
                *last_auto = now | 1U;
                ok         = 1;
                s_code_ok++;
                out("#KIRO,start\n");
            } else {
                rc = AQ_CV_ACTIVE; /* shortcut: the only way aq_kiro_start refuses is a ghost already on screen */
            }
        }
    }
    why = k_why[rc];
    out("#KIROCODE,hz1=%d,hz2=%d,gap_ms=%u,ratio=%d.%02d,ok=%d,reason=%s,kind=%d\n", (int)r->hz1, (int)r->hz2, (unsigned)r->gap_ms,
        (int)ratio, (int)((ratio - (float)(int)ratio) * 100.0F), ok, why, r->kind);
    /* menu status line: a glide that fell short does not hide a two-whistle judgement made in the last 1.5 s */
    if (r->kind == 1) {
        k1_ms = now | 1U;
    }
    if (r->kind == 1 || ok || k1_ms == 0U || now - k1_ms > 1500U) {
        s_code_res_ms      = now | 1U;
        s_live.code_hz1    = (int)r->hz1;
        s_live.code_hz2    = (int)r->hz2;
        s_live.code_gap_ms = (int)r->gap_ms;
        s_live.code_ok     = ok;
        s_live.code_reason = rc;
        s_live.code_kind   = r->kind;
    }
    return taken;
}

static void flash(uint32_t now, uint8_t kind)
{
    s_flash_kind  = kind;
    s_flash_until = now + 1200U;
}

static void do_feed(uint32_t now, float x)
{
    aq_world_feed(&s_w, x, 8);
    flash(now, 2);
}

static void do_scare(uint32_t now, float strength)
{
    s_ring_x    = 120.0F + (float)(now % 80U);
    s_ring_y    = 110.0F + (float)(now % 50U);
    s_ring_t    = now | 1U;
    s_icon_t[0] = now | 1U;
    aq_world_scare(&s_w, s_ring_x, s_ring_y, strength);
    flash(now, 1);
}

static void set_phone(uint32_t now, int on)
{
    s_phone_on = on ? 1 : 0;
    if (s_phone_on) {
        if (aq_ble_start() != 0) {
            out("#ERR,ble_start\n");
        }
    } else {
        aq_ble_stop();
    }
    toast(now, s_phone_on ? AQT_T_PHONE_ON : AQT_T_PHONE_OFF);
    request_save(now);
}

static void set_night(uint32_t now, int on)
{
    s_w.night = on ? 1 : 0;
    toast(now, on ? AQT_T_NIGHT : AQT_T_DAY);
    request_save(now);
}

/* K3 / menu / serial: in auto mode with a valid time this is a manual choice until the next dawn or dusk */
static void user_night(uint32_t now, int on)
{
    if (s_set.dn_auto && aq_clock_valid()) {
        s_dn_override = 1;
    }
    set_night(now, on);
}

static void set_sound(uint32_t now, int on)
{
    s_sound_on = on ? 1 : 0;
    toast(now, s_sound_on ? AQT_T_SOUND_ON : AQT_T_SOUND_OFF);
    request_save(now);
}

static void on_event(int ev, uint32_t now)
{
    if (s_menu.open) { /* the configuration menu takes the knob and K6; the other keys are ignored meanwhile */
        (void)aq_menu_event(&s_menu, ev);
        return;
    }
    switch (ev) {
    case AQ_EV_K1:
        aq_world_call(&s_w);
        toast(now, AQT_T_CALL);
        break;
    case AQ_EV_ENC_PRESS:
        if (s_crew.enabled && crew_ack(now, "knob")) { /* a pending Crew alert: the press means "got it" */
            break;
        }
        do_feed(now, s_feed_x);
        break;
    case AQ_EV_K2:
        do_feed(now, s_feed_x);
        break;
    case AQ_EV_K3: user_night(now, !s_w.night); break;
    case AQ_EV_K4: set_sound(now, !s_sound_on); break;
    case AQ_EV_K5: set_phone(now, !s_phone_on); break;
    case AQ_EV_K6:
        s_set.bar_page = (uint8_t)((s_set.bar_page + 1U) % 3U); /* off, system page, clock page */
        request_save(now);
        break;
    case AQ_EV_ENC_LONG:
        aq_menu_open(&s_menu);
        break;
    case AQ_EV_ENC_CW:
    case AQ_EV_ENC_CCW:
        if (s_crew.enabled && aq_crew_browse(&s_crew, now, ev == AQ_EV_ENC_CW ? 1 : -1)) { /* the ghost shows a session: the knob pages through them */
            break;
        }
        s_feed_x += ev == AQ_EV_ENC_CW ? 14.0F : -14.0F;
        s_feed_x     = s_feed_x < 12.0F ? 12.0F : (s_feed_x > 308.0F ? 308.0F : s_feed_x);
        s_mark_until = now + 3000U;
        break;
    default: break;
    }
}

/* ---------------------------------------------------------------- serial commands */

/* BLEDUAL on|off (next boot uses both roles) | adv | noadv | log [0|1] | stat. Compare "scan only", "advertising", "connected":
 * #BLEDUAL lines give scan reports per second and the last phone-feeding trigger time (first near report -> trigger). */
static void bledual_line(const char *tag)
{
    uint32_t t = now_ms();
    uint32_t dt = t - s_bd_t0, dr = aq_ble_reports() - s_bd_reports0;
    unsigned rps10 = dt > 0U ? (unsigned)(dr * 10000U / dt) : 0U;

    s_bd_t0       = t;
    s_bd_reports0 = aq_ble_reports();
    out("#BLEDUAL,%s,boot_dual=%d,running_dual=%d,scan=%d,peripheral=%d,reports_s=%u.%u,max_rssi=%d,feeds=%u,last_feed_ms=%u\n", tag,
        aq_ble_dual_boot(), aq_ble_dual_running(), aq_ble_running(), aq_ble_peripheral_state(), rps10 / 10U, rps10 % 10U,
        aq_ble_max_rssi(), (unsigned)s_phone_feeds, (unsigned)aq_ble_last_feed_ms());
}

static void cmd_bledual(const char *line, uint32_t now)
{
    const char *a = strchr(line, ' ');

    if (a != NULL && strstr(a, "noadv") != NULL) {
        out("#BLEDUAL,noadv,rt=%d\n", aq_ble_adv(0));
    } else if (a != NULL && strstr(a, "adv") != NULL) {
        out("#BLEDUAL,adv,rt=%d (-1 = the running stack is not dual: BLEDUAL on, then power-cycle)\n", aq_ble_adv(1));
    } else if (a != NULL && strstr(a, "log") != NULL) {
        s_bledual_log = (uint8_t)(arg_int(line, 2, 1) != 0);
        out("#BLEDUAL,log=%d (one line per second)\n", s_bledual_log);
    } else if (a != NULL && (strstr(a, "on") != NULL || strstr(a, "off") != NULL)) {
        aq_ble_set_dual_boot(strstr(a, "off") == NULL);
        out("#BLEDUAL,boot_dual=%d (saved; takes effect after a power cycle: the SDK cannot re-init the BLE stack with another role)\n",
            aq_ble_dual_boot());
        request_save(now);
    } else {
        bledual_line("stat");
    }
}

/* 0.4.9: the sound output state (STAT line and SFXDIAG); rt values are OPRT_* (1 = step not run yet) */
static void sfx_line(const char *tag)
{
    aq_audio_diag_t d;

    aq_audio_diag(&d);
    out("%s,sfx=%d,sfx_vol=%d,sfx_busy=%d,sfx_played=%u,sfx_failed=%u,fail_step=%s,dev_open=%d,p39=%d,hw_vol=%d,"
        "blocks=%u,blocks_ok=%u,last_rt=%d,last_peak=%d\n",
        tag, s_set.sfx_on, s_set.sfx_vol, aq_sfx_busy(), (unsigned)aq_sfx_played(), (unsigned)aq_sfx_failed(), aq_sfx_fail_step(),
        d.opened, d.p39, d.hw_volume, (unsigned)d.blocks, (unsigned)d.blocks_ok, d.last_rt, d.last_peak);
}

static void print_stat(uint32_t now)
{
    out("#STAT,fps=%u.%u,fps_min=%u.%u,frames=%u,lcd_skips=%u,render_ms_max=%u,render_ms_avg=%u,heap=%d,heap_min=%d,"
        "psram=%d,psram_min=%d\n",
        (unsigned)(s_fps10 / 10U), (unsigned)(s_fps10 % 10U), (unsigned)(s_fps_min10 == 0xFFFFU ? 0U : s_fps_min10 / 10U),
        (unsigned)(s_fps_min10 == 0xFFFFU ? 0U : s_fps_min10 % 10U), (unsigned)s_frames_total, (unsigned)s_lcd_skips,
        (unsigned)s_render_max_ms, (unsigned)(s_frames_total ? s_render_sum_ms / s_frames_total : 0U),
        tal_system_get_free_heap_size(), s_heap_min, tal_psram_get_free_heap_size(), s_psram_min);
    out("#STAT,fish=%d,hunger=%d%%,food=%d,eaten=%u,scares=%u,night=%d,calm=%d%%,uptime_s=%u\n", s_w.nfish,
        (int)(aq_world_avg_hunger(&s_w) * 100.0F), aq_world_food_count(&s_w), (unsigned)s_w.eaten, (unsigned)s_w.scares,
        s_w.night, (int)(s_w.calm * 100.0F), (unsigned)(now / 1000U));
    out("#STAT,mic=%d,sound_on=%d,mic_fps=%u,rms=%d,floor=%d,hf=%d%%,claps=%u,blows=%u,blowing=%d,mic_restarts=%u\n",
        s_mic_ok, s_sound_on, (unsigned)s_mic_fps, (int)g_aq_det.last_rms, (int)g_aq_det.nf, (int)(g_aq_det.last_hf * 100.0F),
        (unsigned)g_aq_det.claps, (unsigned)g_aq_det.blows, g_aq_det.blowing, (unsigned)s_audio_restarts);
    sfx_line("#STAT");
    out("#STAT,phone_on=%d,scanning=%d,ble_reports=%u,ble_near=%u,ble_max_rssi=%d,rssi_thr=%d,phone_feeds=%u,saves=%u,"
        "save_ok=%d\n",
        s_phone_on, aq_ble_running(), (unsigned)aq_ble_reports(), (unsigned)aq_ble_near_reports(), aq_ble_max_rssi(),
        g_aq_ble_cfg.rssi_thr, (unsigned)s_phone_feeds, (unsigned)aq_save_count(), s_save_ok);
    out("#STAT,whistle_on=%d,whistles=%u,whistle_feeds=%u,lf=%d%%,wifi=%d,wifi_syncs=%u,wifi_fails=%u,time_source=%d,"
        "dn_auto=%d,dn_override=%d\n",
        g_aq_det.cfg.whis_on, (unsigned)g_aq_det.whistles, (unsigned)s_whistle_feeds, (int)(g_aq_det.last_lf * 100.0F),
        aq_nettime_state(), (unsigned)aq_nettime_syncs(), (unsigned)aq_nettime_fails(), aq_clock_source(), s_set.dn_auto,
        s_dn_override);
    out("#STAT,code_try=%u,code_ok=%u\n", (unsigned)s_code_try, (unsigned)s_code_ok);
    out("#STAT,crew=%d,conn=%d,sessions=%d,alerts=%d,frames_ok=%u,frames_bad=%u\n", s_crew.enabled, aq_crew_conn(&s_crew),
        aq_crew_count(&s_crew, now), aq_crew_alerts(&s_crew, now), (unsigned)s_crew.frames_ok, (unsigned)s_crew.frames_bad);
}

static void cmd_time(char *line, uint32_t now)
{
    aq_tm_t tm;
    int     y, mo, d, h, mi;
    char    extra;

    if (strstr(line, "SYNC") != NULL) {
        aq_nettime_sync_now();
        out("#TIME,sync requested\n");
    } else if (sscanf(line, "TIME %d-%d-%d %d:%d%c", &y, &mo, &d, &h, &mi, &extra) == 5 && y >= 2024 && y <= 2099 && mo >= 1 &&
               mo <= 12 && d >= 1 && d <= aq_clock_days_in_month(y, mo) && h >= 0 && h <= 23 && mi >= 0 && mi <= 59) {
        aq_clock_set(aq_clock_from_civil(y, mo, d, h, mi, s_set.tz_min), now, AQ_TIME_MANUAL);
    } else if (strcmp(line, "TIME") != 0) {
        out("#ERR,time_args,use: TIME YYYY-MM-DD HH:MM (local time) | TIME SYNC\n");
        return;
    }
    if (aq_clock_valid()) {
        aq_clock_local(aq_clock_utc(), s_set.tz_min, &tm);
        out("#TIME,%04d-%02d-%02d %02d:%02d:%02d,tz_min=%d,source=%d,last_net_sync_utc=%u,wifi=%d\n", tm.year, tm.mon, tm.day,
            tm.hour, tm.min, tm.sec, s_set.tz_min, aq_clock_source(), (unsigned)aq_clock_last_net_sync(), aq_nettime_state());
    } else {
        out("#TIME,none,wifi=%d,saved=%d\n", aq_nettime_state(), aq_nettime_has_saved());
    }
}

static void wipe_buf(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;

    while (n--) {
        *v++ = 0;
    }
}

/* "WIFIJOIN <ssid hex> [<password hex>|-]" joins your own AP, keeps it after got_ip and syncs the clock (aq_wifi_cmd.h).
 * The password is never printed; the command line and the decoded copies are wiped. rt: 0 started, -1 bad arguments, -2 busy. */
static void cmd_wifijoin(char *line)
{
    char        ssid[33], pass[64];
    const char *a  = strchr(line, ' ');
    int         rt = a == NULL ? -1 : aq_wifi_join_parse(a, ssid, pass);

    if (rt == 0) {
        rt = aq_nettime_connect_new(ssid, pass) == 0 ? 0 : -2;
    }
    wipe_buf(ssid, sizeof(ssid));
    wipe_buf(pass, sizeof(pass));
    wipe_buf(s_lb.line, sizeof(s_lb.line));
    out("#WIFIJOIN,rt=%d\n", rt);
}

/* "WIFI": one #WSTAT line for the Companion (SSID as hex, no password) */
static void cmd_wifi_status(void)
{
    char        ip[20], hex[2U * 32U + 1U];
    int         rssi = 0;
    int         link = aq_nettime_link(&rssi, ip, sizeof(ip));
    const char *ls   = aq_nettime_last_ssid();

    (void)aq_hex_encode((const uint8_t *)ls, strlen(ls), hex, sizeof(hex));
    out("#WSTAT,link=%d,busy=%d,phase=%d,reason=%d,ssid=%s,rssi=%d,ip=%s,saved=%d,max=%d,last_sync=%u,syncs=%u,fails=%u,state=%d\n",
        link, aq_nettime_busy(), aq_nettime_phase(), aq_nettime_reason(), hex, rssi, ip, aq_nettime_count(), (int)AQ_WIFI_MAX,
        (unsigned)aq_clock_last_net_sync(), (unsigned)aq_nettime_syncs(), (unsigned)aq_nettime_fails(), aq_nettime_state());
}

/* the finished WIFISCAN: #WSCAN,begin / #WSCAN,ap,<ssid hex>,<rssi>,<channel>,<secure>,<saved> / #WSCAN,end */
static void print_scan(const aq_wscan_t *sc)
{
    char hex[2U * 32U + 1U];

    out("#WSCAN,begin,n=%u\n", (unsigned)sc->n);
    for (unsigned i = 0; i < sc->n; i++) {
        (void)aq_hex_encode((const uint8_t *)sc->ap[i].ssid, strlen(sc->ap[i].ssid), hex, sizeof(hex));
        out("#WSCAN,ap,%s,%d,%u,%u,%d\n", hex, (int)sc->ap[i].rssi, (unsigned)sc->ap[i].channel, (unsigned)sc->ap[i].secure,
            aq_nettime_is_saved(sc->ap[i].ssid));
    }
    out("#WSCAN,end\n");
}

static void handle(char *line, uint32_t now)
{
    if (strcmp(line, "VER") == 0) {
        out("#VER," FW_NAME "," FW_VERSION "\n");
    } else if (strcmp(line, "HELP") == 0 || strcmp(line, "?") == 0) {
        out("#HELP,STAT|FEED [x]|SCARE|BLOW|BUBBLE [1-5]|TONE [hz] [ms] [1-5]|SFXDIAG|SFX [0|1] [1-5]|CALL|NIGHT [0|1]|BAR [0|1]|MIC [0|1]|PHONE [0|1]|LED [0|1]|MICLOG [0|1]|"
            "CLAPCFG <ratio> <min_rms> <min_hf%%> [cool_ms]|BLOWCFG <min_rms> <max_hf%%> [ms]|RSSI <dBm>|PHHOLD <ms>|"
            "PHGAP <ms>|PHCOOL <s>|BLEDUTY <scan_ms> <period_ms>|WHISCFG <min_rms> <purity%%> [ms] [cool_s]|WHISTLE [0|1]|LANG [zh|en]|"
            "TIME [YYYY-MM-DD HH:MM|SYNC]|WIFIJOIN <ssid hex> [<password hex>|-]|WIFISCAN|WIFI|WIFIOFF|WIFILIST|WIFIDEL <n>|WIFIFORGET|CREW [0|1]|BLEDUAL [on|off|stat]|THEME [0|1|2]|THEMEDEL <1|2>|DEFAULTS|SAVE|RESETSAVE|VER\n");
    } else if (strcmp(line, "STAT") == 0) {
        print_stat(now);
        for (int i = 0; i < s_w.nfish; i++) {
            out("#FISH,%d,sp=%u,x=%d,y=%d,hunger=%d%%\n", i, (unsigned)s_w.fish[i].species, (int)s_w.fish[i].x,
                (int)s_w.fish[i].y, (int)(s_w.fish[i].hunger * 100.0F));
        }
    } else if (is_cmd(line, "FEED")) {
        do_feed(now, (float)clampl(arg_int(line, 1, (long)s_feed_x), 8, 312));
        out("#FEED,ok\n");
    } else if (is_cmd(line, "THEME")) { /* THEME [0|1|2]: show or choose the theme (0 built-in, 1 slot A, 2 slot B) */
        long t = arg_int(line, 1, -1);
        if (t >= 0 && t <= 2) {
            (void)th_apply((int)t, 1);
        } else {
            out("#THEME,active=%d,builtin=%s,a=%s,b=%s\n", aq_theme_active(), s_th_en[0], s_th_en[1], s_th_en[2]);
        }
    } else if (is_cmd(line, "THEMEDEL")) { /* THEMEDEL <1|2>: empty slot A or B (the one in use: built-in theme first) */
        int e = aq_xfer_delete(&s_xfer, (int)arg_int(line, 1, 0));
        out("#THEME,del,slot=%ld,err=%d\n", arg_int(line, 1, 0), e);
        th_refresh_names();
        th_send_info();
    } else if (is_cmd(line, "CREW")) { /* CREW [0|1]: Kiro Crew interaction switch (same as the menu row) */
        s_set.crew_on = (uint8_t)(arg_int(line, 1, s_set.crew_on) != 0);
        out("#CREW,on=%d,conn=%d,sessions=%d,alerts=%d\n", s_set.crew_on, aq_crew_conn(&s_crew), aq_crew_count(&s_crew, now),
            aq_crew_alerts(&s_crew, now));
        request_save(now);
    } else if (is_cmd(line, "BLEDUAL")) { /* BLEDUAL [on|off|stat]: experiment, see aq_ble.h */
        cmd_bledual(line, now);
    } else if (strcmp(line, "KIRO") == 0) {
        s_kiro_cmd = 1;
        out("#KIRO,requested\n");
    } else if (strcmp(line, "SCARE") == 0) {
        do_scare(now, 1.5F);
        out("#SCARE,ok\n");
    } else if (strcmp(line, "BLOW") == 0) {
        aq_world_blow(&s_w, 2.0F, 3.0F);
        if (s_set.sfx_on) {
            (void)aq_sfx_play(s_set.sfx_vol, now * 2654435761U);
        }
        out("#BLOW,ok,3s\n");
    } else if (is_cmd(line, "TONE")) { /* TONE [hz] [ms] [volume 1..5]: a sine on the speaker, whatever the switch says */
        long hz = clampl(arg_int(line, 1, 1000), 50, 7000), ms = clampl(arg_int(line, 2, 1000), 10, 5000);
        int  lv = (int)clampl(arg_int(line, 3, s_set.sfx_vol), 1, AQ_SFX_VOL_MAX);
        out("#TONE,hz=%ld,ms=%ld,vol=%d,started=%d\n", hz, ms, lv, aq_sfx_tone((float)hz, (uint32_t)ms, lv));
    } else if (strcmp(line, "SFXDIAG") == 0) {
        aq_audio_diag_t d;
        aq_audio_diag(&d);
        out("#SFXDIAG,register=%d,find=%d,open=%d,volume_set=%d,mic=%d,mic_frames=%u\n", d.rt_register, d.rt_find, d.rt_open,
            d.rt_volume, s_mic_ok, (unsigned)aq_audio_frames());
        sfx_line("#SFXDIAG");
    } else if (is_cmd(line, "BUBBLE")) { /* BUBBLE [volume 1..5]: play one burst now, whatever the switch says */
        int lv = (int)clampl(arg_int(line, 1, s_set.sfx_vol), 1, AQ_SFX_VOL_MAX);
        out("#BUBBLE,vol=%d,started=%d\n", lv, aq_sfx_play(lv, now * 2654435761U));
    } else if (is_cmd(line, "SFX")) { /* SFX [0|1] [volume 1..5] */
        s_set.sfx_on  = (uint8_t)(arg_int(line, 1, !s_set.sfx_on) != 0);
        s_set.sfx_vol = (uint8_t)clampl(arg_int(line, 2, s_set.sfx_vol), 1, AQ_SFX_VOL_MAX);
        out("#SFX,on=%d,vol=%d\n", s_set.sfx_on, s_set.sfx_vol);
        request_save(now);
    } else if (strcmp(line, "CALL") == 0) {
        aq_world_call(&s_w);
        out("#CALL,ok\n");
    } else if (is_cmd(line, "NIGHT")) {
        set_night(now, (int)arg_int(line, 1, !s_w.night) != 0);
        out("#NIGHT,%d\n", s_w.night);
    } else if (is_cmd(line, "BAR")) {
        s_set.bar_page = (uint8_t)clampl(arg_int(line, 1, (s_set.bar_page + 1) % 3), 0, 2);
        out("#BAR,page=%d (0 off, 1 system, 2 clock)\n", s_set.bar_page);
        request_save(now);
    } else if (is_cmd(line, "MIC")) {
        set_sound(now, (int)arg_int(line, 1, !s_sound_on) != 0);
        out("#MIC,sound_on=%d,capture=%d\n", s_sound_on, s_mic_ok);
    } else if (is_cmd(line, "PHONE")) {
        set_phone(now, (int)arg_int(line, 1, !s_phone_on) != 0);
        out("#PHONE,%d,scanning=%d\n", s_phone_on, aq_ble_running());
    } else if (is_cmd(line, "LED")) {
        s_led_on = (uint8_t)(arg_int(line, 1, !s_led_on) != 0);
        out("#LED,%d,available=%d\n", s_led_on, aq_leds_available());
        request_save(now);
    } else if (is_cmd(line, "MICLOG")) {
        s_miclog = (uint8_t)(arg_int(line, 1, 1) != 0);
        out("#MICLOG,%d (#M,rms,floor,hf%%,blow,claps,lf%%,whistle_conf%%,whistle_hz,whistles,run_ms,start_hz at 5 Hz)\n", s_miclog);
    } else if (is_cmd(line, "CLAPCFG")) {
        g_aq_det.cfg.clap_ratio = (float)clampl(arg_int(line, 1, (long)g_aq_det.cfg.clap_ratio), 2, 20);
        g_aq_det.cfg.clap_min   = (float)clampl(arg_int(line, 2, (long)g_aq_det.cfg.clap_min), 20, 20000);
        g_aq_det.cfg.clap_hf    = (float)clampl(arg_int(line, 3, (long)(g_aq_det.cfg.clap_hf * 100.0F)), 0, 200) / 100.0F;
        g_aq_det.cfg.clap_cool_ms = (uint32_t)clampl(arg_int(line, 4, (long)g_aq_det.cfg.clap_cool_ms), 100, 5000);
        out("#CLAPCFG,ratio=%d,min_rms=%d,min_hf=%d%%,cool_ms=%u\n", (int)g_aq_det.cfg.clap_ratio, (int)g_aq_det.cfg.clap_min,
            (int)(g_aq_det.cfg.clap_hf * 100.0F + 0.5F), (unsigned)g_aq_det.cfg.clap_cool_ms);
        request_save(now);
    } else if (is_cmd(line, "BLOWCFG")) {
        g_aq_det.cfg.blow_min    = (float)clampl(arg_int(line, 1, (long)g_aq_det.cfg.blow_min), 20, 20000);
        g_aq_det.cfg.blow_hf_max = (float)clampl(arg_int(line, 2, (long)(g_aq_det.cfg.blow_hf_max * 100.0F)), 1, 200) / 100.0F;
        g_aq_det.cfg.blow_ms     = (uint32_t)clampl(arg_int(line, 3, (long)g_aq_det.cfg.blow_ms), 100, 5000);
        out("#BLOWCFG,min_rms=%d,max_hf=%d%%,ms=%u\n", (int)g_aq_det.cfg.blow_min, (int)(g_aq_det.cfg.blow_hf_max * 100.0F + 0.5F),
            (unsigned)g_aq_det.cfg.blow_ms);
        request_save(now);
    } else if (is_cmd(line, "RSSI")) {
        g_aq_ble_cfg.rssi_thr = (int)clampl(arg_int(line, 1, g_aq_ble_cfg.rssi_thr), -100, -20);
        out("#RSSI,%d\n", g_aq_ble_cfg.rssi_thr);
        request_save(now);
    } else if (is_cmd(line, "PHHOLD")) {
        g_aq_ble_cfg.hold_ms = (uint32_t)clampl(arg_int(line, 1, (long)g_aq_ble_cfg.hold_ms), 200, 5000);
        out("#PHHOLD,%u\n", (unsigned)g_aq_ble_cfg.hold_ms);
        request_save(now);
    } else if (is_cmd(line, "PHGAP")) {
        g_aq_ble_cfg.gap_ms = (uint32_t)clampl(arg_int(line, 1, (long)g_aq_ble_cfg.gap_ms), 100, 3000);
        out("#PHGAP,%u\n", (unsigned)g_aq_ble_cfg.gap_ms);
        request_save(now);
    } else if (is_cmd(line, "PHCOOL")) {
        g_aq_ble_cfg.cool_ms = (uint32_t)clampl(arg_int(line, 1, (long)(g_aq_ble_cfg.cool_ms / 1000U)), 1, 3600) * 1000U;
        out("#PHCOOL,%u\n", (unsigned)(g_aq_ble_cfg.cool_ms / 1000U));
        request_save(now);
    } else if (is_cmd(line, "BLEDUTY")) {
        g_aq_ble_cfg.scan_ms   = (uint32_t)clampl(arg_int(line, 1, 0), 0, 60000);
        g_aq_ble_cfg.period_ms = g_aq_ble_cfg.scan_ms == 0U ? 0U : (uint32_t)clampl(arg_int(line, 2, 5000), (long)g_aq_ble_cfg.scan_ms, 120000);
        out("#BLEDUTY,scan_ms=%u,period_ms=%u (0 = scan all the time; not saved)\n", (unsigned)g_aq_ble_cfg.scan_ms,
            (unsigned)g_aq_ble_cfg.period_ms);
    } else if (is_cmd(line, "WHISCFG")) {
        g_aq_det.cfg.whis_min   = (float)clampl(arg_int(line, 1, (long)g_aq_det.cfg.whis_min), 20, 20000);
        g_aq_det.cfg.whis_ratio = (float)clampl(arg_int(line, 2, (long)(g_aq_det.cfg.whis_ratio * 100.0F)), 20, 95) / 100.0F;
        g_aq_det.cfg.whis_ms    = (uint32_t)clampl(arg_int(line, 3, (long)g_aq_det.cfg.whis_ms), 100, 3000);
        g_aq_det.cfg.whis_cool_ms = (uint32_t)clampl(arg_int(line, 4, (long)(g_aq_det.cfg.whis_cool_ms / 1000U)), 1, 300) * 1000U;
        out("#WHISCFG,min_rms=%d,purity=%d%%,ms=%u,cool_s=%u\n", (int)g_aq_det.cfg.whis_min,
            (int)(g_aq_det.cfg.whis_ratio * 100.0F + 0.5F), (unsigned)g_aq_det.cfg.whis_ms, (unsigned)(g_aq_det.cfg.whis_cool_ms / 1000U));
        request_save(now);
    } else if (is_cmd(line, "WHISTLE")) {
        g_aq_det.cfg.whis_on = (uint8_t)(arg_int(line, 1, !g_aq_det.cfg.whis_on) != 0);
        out("#WHISTLE,%d\n", g_aq_det.cfg.whis_on);
        request_save(now);
    } else if (is_cmd(line, "LANG")) {
        const char *a = strchr(line, ' ');
        g_aq_lang     = a != NULL && strstr(a, "en") != NULL ? AQ_LANG_EN : (a != NULL && strstr(a, "zh") != NULL ? AQ_LANG_ZH : (uint8_t)!g_aq_lang);
        out("#LANG,%s\n", g_aq_lang == AQ_LANG_EN ? "en" : "zh");
        request_save(now);
    } else if (is_cmd(line, "TIME")) {
        cmd_time(line, now);
    } else if (strcmp(line, "WIFIFORGET") == 0) { /* all saved networks */
        int rt = aq_nettime_forget();
        out("#WIFIFORGET,rt=%d\n", rt);
    } else if (strcmp(line, "WIFILIST") == 0) { /* number and SSID only, most recently connected first; never a password */
        char ssid[AQ_WIFI_SSID_MAX + 1U];
        char hex[2U * AQ_WIFI_SSID_MAX + 1U];
        out("#WLIST,count=%d,max=%d\n", aq_nettime_count(), (int)AQ_WIFI_MAX);
        for (int i = 0; aq_nettime_ssid(i, ssid, sizeof(ssid)) == 0; i++) {
            (void)aq_hex_encode((const uint8_t *)ssid, strlen(ssid), hex, sizeof(hex));
            out("#WLIST,%d,%s\n", i + 1, hex);
        }
    } else if (is_cmd(line, "WIFIDEL")) { /* n = the number WIFILIST shows */
        long n  = arg_int(line, 1, 0);
        int  rt = n >= 1 && n <= (long)AQ_WIFI_MAX ? aq_nettime_delete((int)n - 1) : -1;
        out("#WIFIDEL,%ld,rt=%d\n", n, rt);
    } else if (strcmp(line, "WIFIOFF") == 0) {
        aq_nettime_disconnect();
        out("#WIFI,disconnected\n");
    } else if (is_cmd(line, "WIFIJOIN")) {
        cmd_wifijoin(line);
    } else if (strcmp(line, "WIFISCAN") == 0) { /* the list follows as #WSCAN lines when the scan is done (a few seconds) */
        out("#WSCAN,start,rt=%d\n", aq_nettime_scan_start());
    } else if (strcmp(line, "WIFI") == 0) {
        cmd_wifi_status();
    } else if (strcmp(line, "DEFAULTS") == 0) {
        aq_det_cfg_default(&g_aq_det.cfg);
        aq_ble_cfg_default(&g_aq_ble_cfg);
        out("#DEFAULTS,thresholds reset\n");
        request_save(now);
    } else if (strcmp(line, "SAVE") == 0) {
        s_last_saved.magic = 0; /* force a write even when nothing changed */
        s_last_sfx = 0;
        do_save(now, "manual");
    } else if (strcmp(line, "RESETSAVE") == 0) {
        int rt = s_save_ok ? aq_save_erase(spec_lcd_hold, spec_lcd_resume) : -1;
        out("#RESETSAVE,rt=%d (the next boot starts with the defaults)\n", rt);
        s_save_pending = 0;
    } else {
        out("#ERR,unknown_command\n");
    }
}

/* ---------------------------------------------------------------- ambient light */

static void leds_update(uint32_t now)
{
    uint8_t rgb[AQ_LEDS_COUNT][3];
    float   t = (float)now / 1000.0F, nf = s_w.nightf;

    memset(rgb, 0, sizeof(rgb));
    if (s_led_on) {
        float base[3] = {0.0F * (1.0F - nf) + 22.0F * nf, 26.0F * (1.0F - nf) + 3.0F * nf, 34.0F * (1.0F - nf) + 32.0F * nf}; /* night: neon violet */
        float hun     = aq_world_avg_hunger(&s_w);
        float amber   = hun > 0.5F ? (hun - 0.5F) * 1.6F : 0.0F; /* hungry school: the light turns warm */
        const float warm[3] = {36.0F, 16.0F, 0.0F};
        float fl = 0.0F, fc[3] = {0, 0, 0};
        if ((int32_t)(s_flash_until - now) > 0) {
            fl = (float)(s_flash_until - now) / 1200.0F;
            if (s_flash_kind == 1) {
                fc[0] = fc[1] = fc[2] = 40.0F;
            } else {
                fc[0] = 40.0F;
                fc[1] = 24.0F;
            }
        }
        float cc[3] = {0, 0, 0}, cm = s_crew.enabled ? aq_crew_fx_led(&s_crew_fx, &s_crew, now, cc) : 0.0F;
        for (uint32_t i = 0; i < AQ_LEDS_COUNT; i++) {
            float br = 0.65F + 0.35F * sinf(t * 1.1F + (float)i * 0.8F);
            float shim = s_w.blow_t > 0.0F ? 10.0F * (0.5F + 0.5F * sinf(t * 9.0F + (float)i)) : 0.0F;
            for (int k = 0; k < 3; k++) {
                float c = (base[k] * (1.0F - amber) + warm[k] * amber) * br;
                c       = c * (1.0F - fl) + fc[k] * fl;
                if (cm > 0.0F) { /* Kiro Crew cue (waiting: amber breathing, error: red flash) */
                    c = c * (1.0F - cm) + cc[k] * br * cm;
                }
                if (k > 0) {
                    c += shim;
                }
                rgb[i][k] = (uint8_t)(c < 0.0F ? 0.0F : (c > 255.0F ? 255.0F : c));
            }
        }
    }
    if (s_set.led_bright != 6U) { /* menu brightness 1..10, 6 = the 0.2.1 level */
        for (uint32_t i = 0; i < AQ_LEDS_COUNT; i++) {
            for (int k = 0; k < 3; k++) {
                unsigned v = (unsigned)rgb[i][k] * s_set.led_bright / 6U;
                rgb[i][k]  = (uint8_t)(v > 255U ? 255U : v);
            }
        }
    }
    aq_leds_show(rgb);
}

/* ---------------------------------------------------------------- main loop */

/* 1 right after the event, fading to 0 */
static float icon_lit(uint32_t t, uint32_t now)
{
    uint32_t age = now - t;
    return (t == 0U || age >= ICON_LIT_MS) ? 0.0F : 1.0F - (float)age / (float)ICON_LIT_MS;
}

static void app_thread(void *arg)
{
    (void)arg;
    TAL_UART_CFG_T cfg = {0};
    int            lcd_ok = 0;

    tal_log_init(TAL_LOG_LEVEL_NOTICE, 2048, (TAL_LOG_OUTPUT_CB)tkl_log_output);
    cfg.base_cfg.baudrate = UART_BAUD;
    cfg.base_cfg.databits = TUYA_UART_DATA_LEN_8BIT;
    cfg.base_cfg.stopbits = TUYA_UART_STOP_LEN_1BIT;
    cfg.base_cfg.parity   = TUYA_UART_PARITY_TYPE_NONE;
    cfg.base_cfg.flowctrl = TUYA_UART_FLOWCTRL_NONE;
    cfg.rx_buffer_size    = UART_RX_BUF;
    if (tal_uart_init(UART_PORT, &cfg) != OPRT_OK) {
        PR_ERR("UART0 init failed");
        return;
    }
    int r = (int)tkl_system_get_reset_reason(NULL);
    out("#BOOT,reset=%d,%s," FW_NAME "," FW_VERSION ",free=%d,psram_free=%d\n", r, reset_name(r), tal_system_get_free_heap_size(),
        tal_psram_get_free_heap_size());

    aq_settings_default(&s_set);
    aq_world_init(&s_w, now_ms() | 1U);
    aq_kiro_init(&s_kiro, now_ms());
    aq_det_cfg_default(&g_aq_det.cfg);
    aq_det_init(&g_aq_det);
    aq_ble_cfg_default(&g_aq_ble_cfg);
    aq_menu_init(&s_menu, &s_set, &g_aq_det.cfg, &g_aq_ble_cfg);
    aq_nettime_init();

    s_save_ok = aq_save_init() == 0;
    aq_save_t sv;
    if (s_save_ok && aq_save_load(&sv) == 0) {
        apply_save(&sv);
        s_last_saved = sv;
        out("#SAVE,loaded,seq=%u,fish=%d,night=%d\n", (unsigned)sv.seq, s_w.nfish, s_w.night);
    } else {
        out("#SAVE,none (defaults),kv=%d\n", s_save_ok);
    }
    {   /* 0.4.6: sound effects switch and volume (own KV key) */
        uint8_t on = 0, vol = 0;
        if (s_save_ok && aq_save_sfx_load(&on, &vol) == 0) {
            s_set.sfx_on  = on;
            s_set.sfx_vol = vol;
            s_last_sfx    = (uint8_t)(on | (uint32_t)vol << 1);
        }
        out("#SFX,on=%d,vol=%d,init=%d\n", s_set.sfx_on, s_set.sfx_vol, aq_sfx_init());
    }

    lcd_ok = spec_lcd_init() == OPRT_OK && aq_render_init(tal_psram_malloc) == 0;
    out("#LCD,%s\n", lcd_ok ? "ok" : "FAILED (continuing without a screen)");
    {   /* 0.4.0: the theme in use (built-in unless the user chose a pack in a slot) */
        aq_xfer_io_t io = {k_th_ops, th_send, th_set_baud, th_release};
        aq_xfer_init(&s_xfer, &io);
        s_set.theme = 0;
        if (lcd_ok) {
            int want = s_save_ok ? aq_save_theme_load() : 0;
            (void)th_apply(want, 0);
        }
    }
    heap_line("lcd");
    out("#WIFI,saved=%d,max=%d\n", aq_nettime_count(), (int)AQ_WIFI_MAX);
    uint32_t boot_until = now_ms() + 2000U;
    if (lcd_ok) { /* boot screen: the tank with the title and the version for 2 s (the other start-up work runs meanwhile) */
        uint16_t *fb = spec_lcd_begin();
        if (fb != NULL) {
            aq_view_t v = {0};
            v.swap      = spec_lcd_is_swap();
            v.feed_mark = -1.0F;
            aq_render_frame(fb, &s_w, &v);
            aq_ui_boot(fb, v.swap, FW_VERSION);
            spec_lcd_present();
        }
    }
    if (aq_input_init() != 0) {
        out("#ERR,keys_knob_init (serial commands still work)\n");
    }
    s_mic_ok = aq_audio_start() == OPRT_OK;
    out("#MIC,capture=%d\n", s_mic_ok);
    heap_line("audio");
    if (aq_leds_init() != OPRT_OK) {
        out("#ERR,leds_init\n");
    }
    heap_line("leds");
    if (s_phone_on && aq_ble_start() != 0) {
        out("#ERR,ble_start\n");
    }
    heap_line("ble");
    out("#CLOCK,tz_min=%d,auto=%d,net_sync=%d\n", s_set.tz_min, s_set.dn_auto, s_set.net_sync);
    s_next_periodic = now_ms() + SAVE_PERIOD_MS;

    uint32_t last_hello = 0, hello_n = 0, last_led = 0, last_sec = now_ms(), last_frame = now_ms(), last_log = 0;
    uint32_t sec_frames0 = 0, mic_f0 = 0, mic_change = now_ms(), mic_last = 0, claps_seen = 0, blows_seen = 0;

    uint32_t whis_seen = 0, whis_cool_until = 0, clap_t = 0, combo_since = 0, egg_last_auto = 0, hour_key = 0xFFFFFFFFU;
    uint32_t code_seen = 0;
    uint8_t  code_skip_feed = 0;
    uint8_t  combo_done = 0, fed_armed = 0, egg_lvl_prev = 0xFF;
    uint32_t egg_next = 0;
    aq_info_t info;
    memset(&info, 0, sizeof(info));
    while ((int32_t)(now_ms() - boot_until) < 0) { /* the boot screen stays for 2 s in all */
        tal_system_sleep(20);
    }
    last_frame = now_ms();

    while (1) {
        uint32_t t0 = now_ms();

        for (int lines = 0; lines < 8 && cmd_poll(); lines++) { /* at most 8 lines per loop so a flood cannot stall a frame */
            if (aq_xfer_is_frame(s_cmd)) {
                aq_xfer_line(&s_xfer, s_cmd, t0);
                if (aq_xfer_active(&s_xfer)) {
                    th_install(lcd_ok);
                    s_lb.rx_pos = s_lb.rx_len = s_lb.len = 0;
                    /* 0.4.6: t0 too. It was taken before the install, so t0 - last_frame wrapped to ~4.29e9 ms and the
                     * Crew ghost got a step of 4.29e6 s: its float clocks stopped advancing and it stood still until a reboot. */
                    t0 = mic_change = last_frame = now_ms();
                    break;
                }
            } else if (aq_crew_is_frame(s_cmd)) {
                crew_line(s_cmd, t0);
            } else {
                handle(s_cmd, t0);
            }
        }
        /* Kiro Crew interaction: follows the menu switch; off = nothing below runs */
        if (s_crew.enabled != s_set.crew_on) {
            aq_crew_enable(&s_crew, s_set.crew_on);
            aq_crew_fx_init(&s_crew_fx);
            out("#CREW,enable=%d\n", s_set.crew_on);
        }
        if (s_crew.enabled) {
            aq_crew_tick(&s_crew, t0);
            if (aq_crew_conn(&s_crew) != s_crew_conn_prev) {
                s_crew_conn_prev = (uint8_t)aq_crew_conn(&s_crew);
                out("#CREW,conn=%d,sessions=%d\n", s_crew_conn_prev, aq_crew_count(&s_crew, t0));
            }
        }
        for (int ev = aq_input_poll(); ev != AQ_EV_NONE; ev = aq_input_poll()) {
            on_event(ev, t0);
        }

        /* clock, network time and automatic day/night */
        aq_clock_tick(t0);
        uint32_t nt;
        if (aq_nettime_take(&nt)) {
            aq_clock_set(nt, t0, AQ_TIME_NET);
            s_last_sync_ms = t0 | 1U;
            toast(t0, AQT_T_SYNC_OK);
            out("#TIME,synced from network\n");
        }
        aq_nettime_tick(t0, s_set.net_sync);
        const aq_wscan_t *scan = aq_nettime_scan_take();
        if (scan != NULL) {
            print_scan(scan);
        }
        int net_busy = aq_nettime_busy();
        if (net_busy && aq_ble_running()) { /* the radio is shared: no BLE scan while Wi-Fi talks to the NTP server */
            aq_ble_stop();
            s_wifi_pause_ble = 1;
        } else if (!net_busy && s_wifi_pause_ble) {
            s_wifi_pause_ble = 0;
            if (s_phone_on) {
                (void)aq_ble_start();
            }
        }
        aq_tm_t ltm = {0};
        int     tvalid = aq_clock_valid();
        if (tvalid) {
            aq_clock_local(aq_clock_utc(), s_set.tz_min, &ltm);
        }
        if (s_set.dn_auto && tvalid) {
            int want = aq_clock_is_night(ltm.hour * 60 + ltm.min, s_set.dawn_min, s_set.dusk_min);
            if (!s_dn_have_prev) {
                s_dn_have_prev = 1;
                s_dn_prev_want = (uint8_t)want;
                s_dn_override  = 0;
                s_w.night      = want;
            } else if (want != s_dn_prev_want) { /* dawn or dusk: back to automatic */
                s_dn_prev_want = (uint8_t)want;
                s_dn_override  = 0;
                set_night(t0, want);
            }
        } else {
            s_dn_have_prev = 0;
            s_dn_override  = 0;
        }

        /* configuration menu: apply what it changed */
        s_menu.night_now = (uint8_t)s_w.night;
        aq_menu_set_now(&s_menu, tvalid, &ltm);
        if (s_menu.open) { /* Saved Wi-Fi page: the SSID list in, a delete request out (never a password) */
            char ssids[AQ_WIFI_MAX][AQ_WIFI_SSID_MAX + 1U];
            int  nw = aq_nettime_count();
            for (int i = 0; i < nw; i++) {
                (void)aq_nettime_ssid(i, ssids[i], sizeof(ssids[i]));
            }
            if (s_menu.req_wifi_del >= 0) {
                int rt = aq_nettime_delete(s_menu.req_wifi_del);
                out("#WIFIDEL,%d,rt=%d\n", s_menu.req_wifi_del + 1, rt);
                s_menu.req_wifi_del = -1;
                toast(t0, rt == 0 ? AQT_T_WIFI_DEL : (rt == -2 ? AQT_T_WIFI_BUSY : AQT_T_SYNC_FAIL));
                nw = aq_nettime_count();
                for (int i = 0; i < nw; i++) {
                    (void)aq_nettime_ssid(i, ssids[i], sizeof(ssids[i]));
                }
            }
            aq_menu_set_wifi(&s_menu, nw, (const char(*)[AQ_WIFI_SSID_MAX + 1U])ssids);
        }
        if (s_menu.req_theme >= 0) {
            int want = s_menu.req_theme;
            s_menu.req_theme = -1;
            if (lcd_ok && th_apply(want, 1) != 0) {
                toast(t0, AQT_T_THEME_FAIL);
            }
        }
        if (s_menu.req_night >= 0) {
            user_night(t0, s_menu.req_night);
            s_menu.req_night = -1;
        }
        if (s_menu.req_settime) {
            s_menu.req_settime = 0;
            aq_clock_set(s_menu.settime_utc, t0, AQ_TIME_MANUAL);
        }
        if (s_menu.req_sfx_test) {
            s_menu.req_sfx_test = 0;
            (void)aq_sfx_play(s_set.sfx_vol, t0 * 2654435761U);
        }
        if (s_menu.changed) {
            s_menu.changed = 0;
            request_save(t0);
            if (s_phone_on && !aq_ble_running() && !s_wifi_pause_ble && g_aq_ble_cfg.period_ms == 0U) {
                (void)aq_ble_start();
            } else if (!s_phone_on && aq_ble_running()) {
                aq_ble_stop();
            }
        }

        /* sound: the detector runs in the capture thread; here its event counters are turned into fish behaviour */
        uint32_t c = g_aq_det.claps, b = g_aq_det.blows, wv = g_aq_det.whistles;
        if (c != claps_seen) {
            claps_seen = c;
            s_claps_seen++;
            clap_t = t0 | 1U;
            if (s_sound_on) {
                do_scare(t0, g_aq_det.last_intensity > 0.0F ? g_aq_det.last_intensity : 1.0F);
            }
        }
        if (b != blows_seen) {
            blows_seen = b;
            s_blows_seen++;
            s_icon_t[0] = t0 | 1U;
            if (s_sound_on && s_set.sfx_on && !s_menu.open) {
                (void)aq_sfx_play(s_set.sfx_vol, t0 * 2654435761U + (uint32_t)b);
            }
        }
        if (s_sound_on && g_aq_det.blowing) {
            aq_world_blow(&s_w, g_aq_det.sm / g_aq_det.cfg.blow_min, 0.4F);
        }
        /* whistle code judgements of the detector (written before the matching whistle event, so they are handled first) */
        uint32_t code_n = g_aq_det.code_n;
        if (code_n - code_seen > AQ_CODE_RING) {
            code_seen = code_n - AQ_CODE_RING;
        }
        while (code_seen != code_n) {
            aq_code_rec_t r = g_aq_det.code_ring[code_seen % AQ_CODE_RING];
            code_seen++;
            if (kiro_code(t0, &r, &egg_last_auto) && r.kind == 1) {
                code_skip_feed = 1; /* the second whistle of the code does not feed */
            }
        }
        if (wv != whis_seen) {
            whis_seen = wv;
            s_whis_seen++;
            float hz = g_aq_det.whis_fired_hz;
            if (s_sound_on) {
                if (code_skip_feed) {
                    code_skip_feed = 0;
                } else {
                    if (g_aq_det.cfg.whis_on && (int32_t)(t0 - whis_cool_until) >= 0) {
                        float x = 20.0F + 280.0F * log2f(hz / 800.0F) / 2.3219F; /* 800 Hz left ... 4 kHz right */
                        x       = x < 20.0F ? 20.0F : (x > 300.0F ? 300.0F : x);
                        aq_world_feed_spread(&s_w, x);
                        whis_cool_until = t0 + g_aq_det.cfg.whis_cool_ms;
                        s_whistle_feeds++;
                        s_whis_icon_t = t0 | 1U;
                        flash(t0, 2);
                        toast(t0, AQT_T_WHISTLE);
                        out("#WHISTLE,hz=%d,x=%d,feeds=%u\n", (int)hz, (int)x, (unsigned)s_whistle_feeds);
                    }
                }
            }
        }

        if (s_phone_on && aq_ble_poll(t0)) {
            aq_world_feed_spread(&s_w, 60.0F + (float)(t0 % 200U));
            s_phone_feeds++;
            s_icon_t[1] = t0 | 1U;
            flash(t0, 2);
            toast(t0, AQT_T_PHONEFEED);
            out("#PHONEFEED,count=%u\n", (unsigned)s_phone_feeds);
        }

        /* Kiro ghost triggers: random, on the hour, all fish fed, K1+K6 held for 2 s */
        if (s_set.egg_rand != egg_lvl_prev) {
            egg_lvl_prev = s_set.egg_rand;
            egg_next     = t0 + (s_set.egg_rand != 0U ? aq_kiro_random_interval_ms(&s_kiro, s_set.egg_rand) : 0U);
        }
        if (s_set.egg_rand != 0U && (int32_t)(t0 - egg_next) >= 0) {
            egg_next = t0 + aq_kiro_random_interval_ms(&s_kiro, s_set.egg_rand);
            kiro_try(t0, 0, &egg_last_auto, 2);
        }
        if (tvalid) {
            uint32_t hk = aq_clock_utc() / 3600U;
            if (hour_key != 0xFFFFFFFFU && hk != hour_key && s_set.egg_hour) {
                kiro_try(t0, 0, &egg_last_auto, 1);
            }
            hour_key = hk;
        }
        float maxh = 0.0F;
        for (int i = 0; i < s_w.nfish; i++) {
            maxh = s_w.fish[i].hunger > maxh ? s_w.fish[i].hunger : maxh;
        }
        if (maxh > 0.35F) {
            fed_armed = 1;
        } else if (fed_armed && maxh < 0.10F) { /* everybody is full again: once, until somebody gets hungry again */
            fed_armed = 0;
            if (s_set.egg_fed) {
                kiro_try(t0, 0, &egg_last_auto, 0);
            }
        }
        if (s_set.egg_keys && aq_input_held(AQ_EV_K1) && aq_input_held(AQ_EV_K6)) {
            if (combo_since == 0U) {
                combo_since = t0 | 1U;
            } else if (!combo_done && t0 - combo_since >= 2000U) {
                combo_done = 1;
                kiro_try(t0, 1, &egg_last_auto, 0);
            }
        } else {
            combo_since = 0;
            combo_done  = 0;
        }
        if (s_kiro_cmd) {
            s_kiro_cmd = 0;
            kiro_try(t0, 1, &egg_last_auto, 0);
        }

        /* the capture stream may stall (a flash write stops the mic DMA): restart it when no frame came for 3 s */
        uint32_t mf = aq_audio_frames();
        if (mf != mic_last) {
            mic_last   = mf;
            mic_change = t0;
        } else if (t0 - mic_change > 3000U && !aq_sfx_busy()) { /* the device also plays: never reopen it under a sound */
            s_mic_ok = aq_audio_start() == OPRT_OK;
            s_audio_restarts++;
            mic_last   = aq_audio_frames();
            mic_change = now_ms();
            out("#MIC,restart,capture=%d\n", s_mic_ok);
        }

        uint32_t dt_ms = (int32_t)(t0 - last_frame) > 0 ? t0 - last_frame : 0U; /* never a wrapped (negative) step */
        last_frame     = t0;
        aq_world_step(&s_w, (float)dt_ms / 1000.0F);
        aq_kiro_step(&s_kiro, &s_w, (float)dt_ms / 1000.0F);
        if (s_crew.enabled) {
            aq_crew_fx_set_speed(&s_crew_fx, s_set.kiro_spd);
            aq_crew_fx_step(&s_crew_fx, &s_crew, t0, &s_w, (float)dt_ms / 1000.0F);
        }

        if (lcd_ok) {
            uint16_t *fb = spec_lcd_begin();
            if (fb != NULL) {
                aq_view_t v = {0};
                v.swap      = spec_lcd_is_swap();
                v.feed_mark = (int32_t)(s_mark_until - t0) > 0 ? s_feed_x : -1.0F;
                v.time      = s_w.time;
                v.ring_x    = s_ring_x;
                v.ring_y    = s_ring_y;
                v.ring_age  = (s_ring_t != 0U && t0 - s_ring_t < RING_MS) ? (float)(t0 - s_ring_t) / 1000.0F + 0.001F : 0.0F;
                v.decor_still = !s_set.weed_on;
                for (int ic = 0; ic < 3; ic++) { /* mic, phone, save; the music icon (4th) lights on a whistle feed */
                    v.icon[ic] = icon_lit(s_icon_t[ic], t0);
                }
                v.icon[3] = icon_lit(s_whis_icon_t, t0);
                aq_render_frame(fb, &s_w, &v);
                if (s_crew.enabled && aq_crew_fx_active(&s_crew_fx)) {
                    aq_crew_fx_draw(&s_crew_fx, &s_crew, &s_w, t0, fb, v.swap, s_w.nightf);
                    aq_ui_crew_labels(fb, v.swap, &s_crew_fx, &s_crew, &s_w, t0);
                } else {
                    aq_kiro_draw(&s_kiro, fb, v.swap, s_w.nightf, s_w.time);
                }

                aq_ui_view_t uv = {0};
                uv.swap       = v.swap;
                uv.night      = s_w.nightf >= 0.5F;
                uv.nightf     = s_w.nightf;
                uv.toast      = (int32_t)(s_toast_until - t0) > 0 ? s_toast_id : -1;
                uv.clock_show = s_set.clock_show;
                if (tvalid) {
                    if (s_set.clock_12h) {
                        snprintf(uv.clock, sizeof(uv.clock), "%d:%02d", ltm.hour % 12 == 0 ? 12 : ltm.hour % 12, ltm.min);
                        snprintf(uv.ampm, sizeof(uv.ampm), "%s", ltm.hour < 12 ? "AM" : "PM");
                    } else {
                        snprintf(uv.clock, sizeof(uv.clock), "%02d:%02d", ltm.hour, ltm.min);
                    }
                } else {
                    snprintf(uv.clock, sizeof(uv.clock), "--:--");
                }
                uv.info_page = s_set.bar_page;
                if (s_set.bar_page != 0U) {
                    info.version    = FW_VERSION;
                    info.fps10      = s_fps10;
                    info.heap_kb    = tal_system_get_free_heap_size() / 1024;
                    info.psram_kb   = (unsigned)(tal_psram_get_free_heap_size() / 1024);
                    info.rms        = (int)g_aq_det.last_rms;
                    info.nf         = (int)g_aq_det.nf;
                    info.claps      = s_claps_seen;
                    info.blows      = s_blows_seen;
                    info.whistles   = s_whis_seen;
                    info.code_try   = s_code_try;
                    info.code_ok    = s_code_ok;
                    info.rssi       = aq_ble_max_rssi();
                    info.rssi_thr   = g_aq_ble_cfg.rssi_thr;
                    info.phone_on   = s_phone_on;
                    info.phone_feeds = s_phone_feeds;
                    info.nfish      = s_w.nfish;
                    info.hunger_pct = (int)(aq_world_avg_hunger(&s_w) * 100.0F);
                    info.src        = aq_clock_source();
                    info.wifi       = aq_nettime_state();
                    info.dn         = !s_set.dn_auto ? AQ_DN_MANUAL : (!tvalid ? AQ_DN_AUTO_NOTIME : (s_dn_override ? AQ_DN_AUTO_TEMP : AQ_DN_AUTO));
                    if (tvalid) {
                        snprintf(info.time, sizeof(info.time), "%04d-%02d-%02d %02d:%02d", ltm.year, ltm.mon, ltm.day, ltm.hour, ltm.min);
                    } else {
                        snprintf(info.time, sizeof(info.time), "--");
                    }
                    info.sync[0] = '\0';
                    if (aq_clock_last_net_sync() != 0U) {
                        aq_tm_t st;
                        aq_clock_local(aq_clock_last_net_sync(), s_set.tz_min, &st);
                        snprintf(info.sync, sizeof(info.sync), "%04d-%02d-%02d %02d:%02d", st.year, st.mon, st.day, st.hour, st.min);
                    }
                    uv.info = &info;
                }
                if (s_menu.open) {
                    /* whistle code line: waiting for the 2nd whistle > a tone still too short > its last verdict > last judgement */
                    uint32_t wait_left = AQ_CODE_GAP_MS - (t0 - g_aq_det.whis_prev_end_ms); /* wraps huge when over */
                    s_live.code_need_ms = (int)g_aq_det.cfg.whis_ms;
                    if (g_aq_det.whis_prev_set && wait_left <= AQ_CODE_GAP_MS) {
                        s_live.code_state   = AQ_CS_WAIT;
                        s_live.code_wait_hz = (int)g_aq_det.whis_prev_hz;
                        s_live.code_wait_ms = (int)wait_left;
                    } else if (g_aq_det.whis_run_ms != 0U && g_aq_det.whis_armed) {
                        s_live.code_state  = AQ_CS_TONE;
                        s_live.code_run_ms = (int)g_aq_det.whis_run_ms;
                    } else if (g_aq_det.whis_lost_at != 0U && t0 - g_aq_det.whis_lost_at < 3000U &&
                               (s_code_res_ms == 0U || (int32_t)(g_aq_det.whis_lost_at - s_code_res_ms) > 0)) {
                        s_live.code_state  = AQ_CS_SHORT;
                        s_live.code_run_ms = (int)g_aq_det.whis_lost_ms;
                    } else {
                        s_live.code_state = s_code_res_ms != 0U ? AQ_CS_RESULT : AQ_CS_NONE;
                    }
                    s_live.rms       = g_aq_det.last_rms;
                    s_live.nf        = g_aq_det.nf;
                    s_live.hf        = g_aq_det.last_hf;
                    s_live.whis_hz   = g_aq_det.whis_hz;
                    s_live.whis_conf = g_aq_det.whis_conf;
                    s_live.clap_lit  = clap_t != 0U && t0 - clap_t < 400U;
                    s_live.blow_lit  = g_aq_det.blowing;
                    s_live.whis_lit  = s_whis_icon_t != 0U && t0 - s_whis_icon_t < 800U;
                    s_live.rssi      = aq_ble_max_rssi();
                    s_live.crew_conn = aq_crew_conn(&s_crew);
                    s_live.crew_n    = aq_crew_count(&s_crew, t0);
                    for (int ci = 0; ci < AQ_CREW_SLOTS; ci++) {
                        s_live.crew_st[ci] = (uint8_t)aq_crew_slot_state(&s_crew, ci, t0);
                        memcpy(s_live.crew_title[ci], s_crew.s[ci].title, sizeof(s_live.crew_title[ci]));
                    }
                    uv.menu          = &s_menu;
                    uv.live          = &s_live;
                }
                aq_ui_draw(fb, &uv);
                spec_lcd_present();
                uint32_t rms = now_ms() - t0;
                s_render_sum_ms += rms;
                if (rms > s_render_max_ms) {
                    s_render_max_ms = rms;
                }
                s_frames++;
                s_frames_total++;
            } else {
                s_lcd_skips++;
            }
        }

        if (t0 - last_led >= 100U) {
            last_led = t0;
            leds_update(t0);
        }

        if (s_miclog && t0 - last_log >= 200U) {
            last_log = t0;
            out("#M,%d,%d,%d,%d,%u,%d,%d,%d,%u,%u,%d\n", (int)g_aq_det.last_rms, (int)g_aq_det.nf, (int)(g_aq_det.last_hf * 100.0F),
                g_aq_det.blowing, (unsigned)g_aq_det.claps, (int)(g_aq_det.last_lf * 100.0F), (int)(g_aq_det.whis_conf * 100.0F),
                (int)g_aq_det.whis_hz, (unsigned)g_aq_det.whistles, (unsigned)g_aq_det.whis_run_ms, (int)g_aq_det.whis_start_hz);
        }

        if (s_bledual_log && t0 - s_bd_t0 >= 1000U) {
            bledual_line("log");
        }

        if (t0 - last_sec >= 1000U) { /* once a second: fps, heap minimum, mic rate */
            uint32_t el = t0 - last_sec;
            s_fps10     = (s_frames - sec_frames0) * 10000U / el;
            sec_frames0 = s_frames;
            mic_last    = mf;
            s_mic_fps   = (mf - mic_f0) * 1000U / el;
            mic_f0      = mf;
            last_sec    = t0;
            if (s_frames_total > 200U && s_fps10 < s_fps_min10) { /* skip the first seconds: sprites, BLE start */
                s_fps_min10 = s_fps10;
            }
            int h = tal_system_get_free_heap_size(), p = tal_psram_get_free_heap_size();
            s_heap_min  = h < s_heap_min ? h : s_heap_min;
            s_psram_min = p < s_psram_min ? p : s_psram_min;
        }

        if (s_save_pending && (int32_t)(t0 - s_save_due) >= 0) {
            do_save(t0, "change");
        } else if ((int32_t)(t0 - s_next_periodic) >= 0) {
            s_next_periodic = t0 + SAVE_PERIOD_MS;
            do_save(t0, "periodic");
        }

        if (t0 - last_hello >= (hello_n < 3U ? 2000U : 60000U)) { /* three greetings, then once a minute */
            out("#HELLO," FW_NAME "," FW_VERSION ",type HELP\n");
            last_hello = t0;
            hello_n++;
        }

        uint32_t used = now_ms() - t0;
        tal_system_sleep(used < FRAME_MS ? (uint32_t)(FRAME_MS - used) : 1U);
    }
}

void tuya_app_main(void)
{
    THREAD_CFG_T cfg = {.stackDepth = APP_TASK_STACK, .priority = THREAD_PRIO_4, .thrdname = "aquarium"};

    tal_thread_create_and_start(&s_thread, NULL, NULL, app_thread, NULL, &cfg);
}
