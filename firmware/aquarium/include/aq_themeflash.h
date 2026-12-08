/**
 * @file aq_themeflash.h
 * @brief Where the user's theme packs live and the guard in front of every flash write. Pure C (the PC test uses a RAM flash).
 *
 * Flash map (T5 8 MB, firmware/aquarium builds with the Beken partitions_gen.h of the app, checked 2026-12-07):
 *   0x000000-0x022000 bootloader + tuyaboot   0x022000-0x4EA000 application (cp, ap)
 *   0x4EA000-0x7C9000 "ota" partition, unused by this firmware (no cloud, no Tuya OTA)  <- two theme slots
 *   0x7C9000-0x800000 ota_mgr, usr_config, tuya_data (kv, uf, key), sys_rf, sys_net      <- never written here
 * Slot A 0x4EA000..0x659000, slot B 0x659000..0x7C8000 (1468 KB each), 4 KB left free before 0x7C9000.
 */

#ifndef AQ_THEMEFLASH_H
#define AQ_THEMEFLASH_H

#include <stddef.h>
#include <stdint.h>

#define AQ_TF_SECTOR   4096U
#define AQ_TF_SLOT_SZ  0x16F000U
#define AQ_TF_SLOT_A   0x4EA000U
#define AQ_TF_SLOT_B   0x659000U
#define AQ_TF_END      0x7C8000U /* end of slot B; nothing at or after this address is ever written */

/** Flash driver: read, write and erase return 0 on success. */
typedef struct {
    int (*read)(uint32_t addr, uint8_t *dst, uint32_t n);
    int (*write)(uint32_t addr, const uint8_t *src, uint32_t n);
    int (*erase)(uint32_t addr, uint32_t n);
} aq_tf_ops_t;

/** Start address of slot 1 (A) or 2 (B); 0 for anything else. */
uint32_t aq_tf_slot_addr(int slot);
/** 1 when [addr, addr + len) lies inside a slot, addr and len are multiples of 4096 and len > 0. The only thing that lets a write or erase through. */
int aq_tf_guard(uint32_t addr, uint32_t len);
/** Guarded erase / write: -1 when the guard refuses (nothing is touched), else the driver's result. */
int aq_tf_erase(const aq_tf_ops_t *ops, uint32_t addr, uint32_t len);
int aq_tf_write(const aq_tf_ops_t *ops, uint32_t addr, const uint8_t *src, uint32_t len);
/** Read inside a slot (any alignment): -1 outside [AQ_TF_SLOT_A, AQ_TF_END). */
int aq_tf_read(const aq_tf_ops_t *ops, uint32_t addr, uint8_t *dst, uint32_t len);

#endif
