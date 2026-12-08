/**
 * @file aq_save.h
 * @brief Small persistent state (fish count, hunger, day/night, switches, thresholds) in TuyaOpen's KV store.
 *
 * Storage: tal_kv is littlefs on the TUYA_FLASH_TYPE_UF partition 0x7ED000-0x7FD000 (same as the RF probe 0.3.1). It
 * never touches 0x7CD000, 0x7CE000, the key area 0x7FD000 or the rf area 0x7FE000. Two slots ("aq_sa", "aq_sb") are
 * written alternately with a sequence number and a CRC-32: a power cut during a write leaves the other slot intact.
 * The caller stops the LCD around a write (spec_lcd_hold / resume) because a flash erase stalls the panel DMA.
 */

#ifndef AQ_SAVE_H
#define AQ_SAVE_H

#include <stdint.h>

#define AQ_SAVE_MAGIC    0x33535141U /* "AQS3" (0.4.4: no fish count and species any more, the tank has seven fish) */
#define AQ_SAVE_FISH     7

typedef struct {
    uint32_t magic;
    uint32_t seq;
    uint8_t  night, sound_on, phone_on, bar_on /* K6 page 0..2 */, led_on, lang, whis_on;
    uint8_t  hunger[AQ_SAVE_FISH]; /* 0..255 = 0..100 %, quantised to steps of 10 % */
    int16_t  rssi_thr;
    uint16_t ph_hold_ms, ph_gap_ms, ph_cool_s;
    uint16_t clap_ratio_x10, clap_min, clap_hf_x100, clap_cool_ms, blow_min, blow_hf_x100, blow_ms;
    uint16_t whis_min, whis_ratio_x100, whis_ms, whis_cool_s;
    uint8_t  led_bright /* 1..10 */, dn_auto, clock_show, clock_12h;
    uint8_t  net_sync, crew_on /* 0.3.0, 0 = off (was rsv2) */;
    uint8_t  egg_rand, egg_whis, egg_keys, egg_hour, egg_fed, weed_off /* 0.2.5, 0 = sway on (was rsv3) */, ble_dual /* 0.3.0, next boot starts BLE with both roles (was rsv4) */,
           kiro_spd1 /* 0.3.7: Kiro speed + 1 (1 slow, 2 medium, 3 fast); 0 = not stored, medium (was rsv5) */;
    int16_t  tz_min;                 /* minutes east of UTC */
    uint16_t dawn_min, dusk_min;     /* minutes after midnight */
    uint32_t crc; /* CRC-32 of every byte before this field */
} aq_save_t;

uint32_t aq_crc32(const void *data, uint32_t len);
/** CRC-32 over several pieces: crc = aq_crc32_cont(crc, piece, len), starting from 0 (same as zlib crc32). */
uint32_t aq_crc32_cont(uint32_t prev, const void *data, uint32_t len);
/** Fill magic and crc (seq is set by the caller). */
void aq_save_seal(aq_save_t *s);
/** 1 when magic and CRC are right. */
int aq_save_valid(const aq_save_t *s);
/** 1 when a is newer than b (wrap-safe sequence compare). */
int aq_save_newer(const aq_save_t *a, const aq_save_t *b);

#ifndef AQ_HOST
/** Start the KV store. 0 on success. */
int aq_save_init(void);
/** Read both slots and return the newest valid one in *out. 0 = found, -1 = nothing valid. */
int aq_save_load(aq_save_t *out);
/** Write *s (seq incremented, sealed) into the older slot. hold/resume stop and restart the LCD around the write. */
int aq_save_store(aq_save_t *s, void (*hold)(void), void (*resume)(void));
/** Delete both slots. */
int aq_save_erase(void (*hold)(void), void (*resume)(void));
uint32_t aq_save_count(void);
/** The chosen theme (0 built-in, 1 slot A, 2 slot B), kept in its own KV key so the save layout does not change. */
int aq_save_theme_load(void);
int aq_save_theme_store(int slot, void (*hold)(void), void (*resume)(void));
/** 0.4.6: the sound effects switch and volume (2 bytes: on, volume) in their own KV key, so the save layout and every
 *  other saved setting survive the update. load: 0 = found (*on, *vol are checked), -1 = nothing stored. */
int aq_save_sfx_load(uint8_t *on, uint8_t *vol);
int aq_save_sfx_store(uint8_t on, uint8_t vol, void (*hold)(void), void (*resume)(void));
#endif

#endif /* AQ_SAVE_H */
