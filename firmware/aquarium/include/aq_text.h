/**
 * @file aq_text.h
 * @brief Interface strings in two languages (the table is aq_text.def, the only place to edit text).
 *        aq_tr(AQT_xxx) returns the string of the current language (g_aq_lang); several of them are printf formats.
 */

#ifndef AQ_TEXT_H
#define AQ_TEXT_H

#include <stdint.h>

enum {
    AQT_NONE_ = -1,
#define AQT(id, en, zh) AQT_##id,
#include "aq_text.def"
#undef AQT
    AQT_COUNT
};

enum { AQ_LANG_ZH = 0, AQ_LANG_EN = 1 };

extern uint8_t g_aq_lang;

const char *aq_tr(int id);

#endif
