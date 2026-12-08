/**
 * @file aq_theme_xfer.h
 * @brief Installing a theme pack from the Companion over the USB serial port (0.4.0). Pure C: the flash, the serial port and
 *        the baud rate are given as callbacks, so the whole protocol runs in the PC tests. Protocol: the .aqtheme format and
 *        docs/crew-link-protocol.md section 8.
 *
 * Control frames are Crew Link JSON lines ("{...}*HH\n"). The pack itself travels in binary data frames
 *     A5 5A | off u32 | len u16 | payload (len <= 1024) | crc32 u32     (little endian, crc over off, len and payload)
 * one at a time (the board answers every frame with theme_ack or theme_nak, the Companion waits for it), because a flash
 * erase stops the UART for tens of milliseconds and the receive buffer is only 2 KB.
 *
 * Order: the Companion sends sector 1, 2 ... N-1 of the pack and sector 0 (with the header) last; the board writes a sector
 * when its last frame has arrived (erase, write, read back). The slot's first sector is erased when the install begins, so a
 * slot that was cut in the middle has no valid header. After the last frame the board checks the whole pack in flash (header,
 * data CRC) before it says theme_done.
 *
 * Baud rate: the handshake runs at 115200; theme_baud switches both ends (the board after its reply), then a theme_probe
 * must be answered at the new rate; if no valid frame arrives for 2.5 s the board returns to 115200 by itself, and the
 * Companion does the same after a failed probe, then continues at 115200 with theme_begin (resume).
 */

#ifndef AQ_THEME_XFER_H
#define AQ_THEME_XFER_H

#include <stddef.h>
#include <stdint.h>

#include "aq_theme.h"
#include "aq_themeflash.h"

#define AQ_XFER_FRAME_MAX   1024U  /* data bytes per frame */
#define AQ_XFER_BASE_BAUD   115200U
#define AQ_XFER_FAST_TMO_MS 3000U  /* no valid frame at a faster rate for this long: back to 115200 (the Companion waits longer than this before it gives up) */
#define AQ_XFER_IDLE_TMO_MS 60000U /* no valid frame for this long: leave the install mode (progress is kept for a resume) */
#define AQ_XFER_BYTE_TMO_MS 200U   /* half a data frame and then silence: drop it */

typedef struct {
    aq_tf_ops_t flash;
    void      (*send)(const char *buf, size_t n);    /* bytes to the serial port */
    int       (*set_baud)(uint32_t baud);            /* 0 on success */
    int       (*release)(int slot);                  /* the pack in `slot` is in use: switch to the built-in theme before the slot is erased (0 on success) */
} aq_xfer_io_t;

typedef enum { AQX_IDLE, AQX_RECV } aq_xfer_state_t;

typedef struct {
    aq_xfer_io_t  io;
    aq_xfer_state_t state;
    uint8_t       slot;            /* 1 or 2 while a pack is being installed (also after a timeout, for the resume) */
    uint8_t       resumable;       /* a transfer of (size, crc) is half done in `slot` */
    uint8_t       active_slot;     /* the pack in use, 0 built-in: never overwritten (set by the main loop) */
    uint32_t      size, crc;       /* of the pack being installed (crc = data_crc32 of its header) */
    uint32_t      got;             /* bytes accepted so far (for the progress bar) */
    uint32_t      next;            /* byte offset of the next data frame; == size when all frames are in */
    uint32_t      baud;
    uint32_t      last_ok_ms, last_byte_ms, tx_seq;
    uint8_t       done_slot;       /* set after a verified install, taken by aq_xfer_take_done */
    /* receive parser */
    uint8_t       ps;              /* parser state */
    uint16_t      pn, plen;
    uint8_t       hdr[6];
    uint8_t       lbuf[320];       /* a control line */
    uint16_t      ln;
    uint8_t       fr[AQ_XFER_FRAME_MAX + 4U];
    uint8_t       sec[AQ_TF_SECTOR];
    /* statistics for the log */
    uint32_t      frames_ok, frames_bad;
} aq_xfer_t;

void aq_xfer_init(aq_xfer_t *x, const aq_xfer_io_t *io);
/** 1 for a theme_* control frame (the main loop hands those lines to aq_xfer_line instead of Crew Link). */
int aq_xfer_is_frame(const char *line);
/** One control frame line. */
void aq_xfer_line(aq_xfer_t *x, const char *line, uint32_t now_ms);
/** Raw bytes while the install mode is active: control lines and binary data frames. */
void aq_xfer_feed(aq_xfer_t *x, const uint8_t *data, size_t n, uint32_t now_ms);
/** Timeouts; call about every 10 ms in the install mode. */
void aq_xfer_tick(aq_xfer_t *x, uint32_t now_ms);
/** 1 while the install mode owns the serial port and the screen. */
int aq_xfer_active(const aq_xfer_t *x);
/** Slot (1 or 2) of a pack that was just installed and verified, then 0. */
int aq_xfer_take_done(aq_xfer_t *x);
/** Percent done (0..100). */
int aq_xfer_percent(const aq_xfer_t *x);
/** A theme_info frame: the active pack (0 built-in, 1, 2), its names and the six slot colours. */
size_t aq_xfer_info_frame(aq_xfer_t *x, char *buf, size_t n, int active, const aq_theme_t *th);
/** A theme_slot frame about slot 1 (A) or 2 (B): state ("empty", "ok", "bad"), names, the six slot colours and the pack id read from the flash. 0 for another slot. */
size_t aq_xfer_slot_frame(aq_xfer_t *x, char *buf, size_t n, int slot);
/** Delete the pack in slot 1 or 2: erase its first sector (the header), so the slot is empty. The slot in use is released first (built-in theme).
 *  0 = done, -1 = no such slot, -2 = an install is running, -3 = the release failed, -4 = the erase failed. Nothing outside the two slots is ever touched. */
int aq_xfer_delete(aq_xfer_t *x, int slot);

#endif
