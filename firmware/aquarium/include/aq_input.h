/**
 * @file aq_input.h
 * @brief Keys K1-K6 and the EC11 knob (rotate + push) of the Ki-board v0.3 expansion board.
 *
 * A small thread scans the pins every 2 ms (20 ms key debounce, quadrature table for the knob) and queues events.
 * The main thread takes them with aq_input_poll(). Nothing here runs in a BLE callback.
 * Pins: agentic_board_io.h (checked against hardware/pinmap/pinmap-v0.3.json of the keyboard repository).
 */
#ifndef AQ_INPUT_H
#define AQ_INPUT_H

enum {
    AQ_EV_NONE = 0,
    AQ_EV_K1, AQ_EV_K2, AQ_EV_K3, AQ_EV_K4, AQ_EV_K5, AQ_EV_K6, /* key pressed (debounced) */
    AQ_EV_ENC_PRESS,                                                  /* knob pushed */
    AQ_EV_ENC_CW, AQ_EV_ENC_CCW,                                     /* one detent */
    AQ_EV_ENC_LONG                                                    /* knob held for 0.7 s (the press event comes on release only for a short press) */
};

/** Start the scan thread. Returns 0 on success; on failure aq_input_poll() always returns AQ_EV_NONE. */
int aq_input_init(void);

/** 1 while the key that produces event ev (AQ_EV_K1..K6) is held down (debounced). */
int aq_input_held(int ev);

/** Oldest queued event, or AQ_EV_NONE. */
int aq_input_poll(void);

#endif
