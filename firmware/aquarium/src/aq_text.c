/**
 * @file aq_text.c
 * @brief String table of the interface, see aq_text.h.
 */

#include "aq_text.h"

uint8_t g_aq_lang = AQ_LANG_ZH;

static const char *const k_tr[AQT_COUNT][2] = {
#define AQT(id, en, zh) [AQT_##id] = {zh, en},
#include "aq_text.def"
#undef AQT
};

const char *aq_tr(int id)
{
    if (id < 0 || id >= AQT_COUNT) {
        return "";
    }
    return k_tr[id][g_aq_lang == AQ_LANG_EN ? 1 : 0];
}
