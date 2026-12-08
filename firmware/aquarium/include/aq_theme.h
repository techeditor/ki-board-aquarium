/**
 * @file aq_theme.h
 * @brief Theme packs (0.4.0): everything the renderer draws from pictures (backgrounds, the seven fish, the animated decor, the
 *        four icons) and the colours of the six Crew slots come from one pack in PSRAM. The built-in "Classic" pack is a const
 *        array in flash (aq_theme_builtin.c, generated, the same pack as themes/classic/package/classic.aqtheme); the user's packs live in two slots of
 *        the OTA partition (aq_themeflash.h). Both are the same format (the .aqtheme format), so there is one render path.
 *
 * A pack is copied into one PSRAM buffer and used in place. It is fully checked before use (header CRC, data CRC, every
 * section and sprite inside its plane); a pack that fails any check is refused and the built-in pack is used. Pure C
 * without SDK calls (the PC test loads packs from memory).
 */

#ifndef AQ_THEME_H
#define AQ_THEME_H

#include <stddef.h>
#include <stdint.h>

#define AQ_THEME_MAGIC    0x50545141U /* "AQTP" */
#define AQ_THEME_VERSION  3U
#define AQ_THEME_HDR      256U
#define AQ_THEME_MAX      0x16F000U   /* bytes of one slot, 1468 KB */
#define AQ_THEME_NAME     32U

#define AQ_THEME_FISH    7            /* 0..5 the session fish (slot colour), 6 the free fish */
#define AQ_THEME_CREW    6
#define AQ_FREE_FISH     6
#define AQ_ASSET_ICONS   4            /* mic, phone, save, music */
#define AQ_DECOR_MAX     6
#define AQ_DECOR_FRAMES  8
#define AQ_THEME_FLAG_PIXEL 1U

typedef struct {
    uint8_t  w, h;      /* box size in pixels */
    int8_t   ox, oy;    /* box offset from the fish centre / icon centre / decor anchor, fish facing right */
    uint32_t off;       /* first pixel in the colour / alpha plane */
} aq_sprite_t;

enum { AQ_DECOR_SWAY = 0, AQ_DECOR_ROTATE, AQ_DECOR_BOB, AQ_DECOR_PULSE };
enum { AQ_DECOR_BACK = 0, AQ_DECOR_FRONT };

typedef struct {
    uint8_t  motion, layer, root;
    uint16_t period_ms, amp, phase1000;
    int16_t  ax, ay;    /* anchor on the screen */
} aq_decor_t;

enum {
    AQ_TH_OK = 0, AQ_TH_E_SHORT, AQ_TH_E_MAGIC, AQ_TH_E_VERSION, AQ_TH_E_HDRCRC, AQ_TH_E_LEN, AQ_TH_E_DIR, AQ_TH_E_DATACRC,
    AQ_TH_E_SECTION, AQ_TH_E_MISSING, AQ_TH_E_SIZE, AQ_TH_E_SPRITE, AQ_TH_E_READ, AQ_TH_E_MEM
};

typedef struct {
    const uint16_t    *bg[2];       /* 320 x 240 RGB565, [0] day, [1] night */
    const uint16_t    *col;         /* the pixel plane: premultiplied RGB565 of every sprite (fish, icons, decor) */
    const uint8_t     *al;          /* alpha plane */
    const aq_sprite_t *sp;          /* [7 fish][2 day/night][2 tail frame][3 tilt] */
    const aq_sprite_t *icon;        /* [2 day/night][4] mic, phone, save, music */
    const aq_sprite_t *dsp;         /* [decor 0..3][8 frames] */
    aq_decor_t         decor[AQ_DECOR_MAX];
    uint8_t            ndecor;
    uint8_t            pixel;       /* 1: pixel-art theme */
    uint8_t            crew[AQ_THEME_CREW][3];            /* slot colours: label, ring, halo, Companion cards */
    char               name_zh[AQ_THEME_NAME], name_en[AQ_THEME_NAME];
    uint32_t           pack_id, total;
} aq_theme_t;

#define AQ_SP(th, fish, night, f, tl) (&(th)->sp[((((fish) * 2 + (night)) * 2) + (f)) * 3 + (tl)])
#define AQ_DSP(th, d, fr)             (&(th)->dsp[(d) * AQ_DECOR_FRAMES + (fr)])

/** Check a whole pack in memory (len = its length, blob 4-byte aligned) and fill *out with pointers into it. */
int aq_theme_parse(const uint8_t *blob, uint32_t len, aq_theme_t *out);

/** What the header alone says (the first 256 bytes): names and sizes; 0 = the header is good (magic, version, CRC, length). */
typedef struct {
    char     name_zh[AQ_THEME_NAME], name_en[AQ_THEME_NAME];
    uint32_t total, pack_id;
} aq_theme_head_t;
int aq_theme_head(const uint8_t *hdr, aq_theme_head_t *out);

/** Allocate the pack buffer (AQ_THEME_MAX bytes) and load the built-in pack into it. 0 on success. */
int aq_theme_init(void *(*alloc)(size_t));
/** The pack in use (never NULL after aq_theme_init). */
const aq_theme_t *aq_theme(void);
/** Which one: 0 built-in, 1 slot A, 2 slot B. */
int aq_theme_active(void);
/** Load the built-in pack. 0 on success. */
int aq_theme_use_builtin(void);

/** Read through a callback (flash on the board, memory in tests): load slot 1 or 2 into the buffer. On any failure the built-in
 *  pack is loaded instead and the reason (AQ_TH_E_*) is returned. */
typedef int (*aq_theme_read_fn)(uint32_t off, uint8_t *dst, uint32_t n);
int aq_theme_use_slot(int slot, aq_theme_read_fn rd);
/** Names of the pack in a slot without loading it: 0 = a pack with a good header is there. */
int aq_theme_slot_head(int slot, aq_theme_read_fn rd, aq_theme_head_t *out);

extern const uint32_t aq_theme_builtin[];
extern const uint32_t aq_theme_builtin_len;

#endif /* AQ_THEME_H */
