/**
 * @file aq_themeflash.c
 * @brief The guard in front of theme flash writes, see aq_themeflash.h.
 */

#include "aq_themeflash.h"

uint32_t aq_tf_slot_addr(int slot)
{
    return slot == 1 ? AQ_TF_SLOT_A : (slot == 2 ? AQ_TF_SLOT_B : 0U);
}

int aq_tf_guard(uint32_t addr, uint32_t len)
{
    if (len == 0U || (addr % AQ_TF_SECTOR) != 0U || (len % AQ_TF_SECTOR) != 0U) {
        return 0;
    }
    if (addr < AQ_TF_SLOT_A || addr >= AQ_TF_END || len > AQ_TF_END - addr) { /* written so that addr + len cannot wrap */
        return 0;
    }
    /* one slot only: the whole range must lie in A or in B */
    if (addr < AQ_TF_SLOT_B) {
        return len <= AQ_TF_SLOT_B - addr;
    }
    return 1;
}

int aq_tf_erase(const aq_tf_ops_t *ops, uint32_t addr, uint32_t len)
{
    if (ops == NULL || ops->erase == NULL || !aq_tf_guard(addr, len)) {
        return -1;
    }
    return ops->erase(addr, len);
}

int aq_tf_write(const aq_tf_ops_t *ops, uint32_t addr, const uint8_t *src, uint32_t len)
{
    if (ops == NULL || ops->write == NULL || src == NULL || !aq_tf_guard(addr, len)) {
        return -1;
    }
    return ops->write(addr, src, len);
}

int aq_tf_read(const aq_tf_ops_t *ops, uint32_t addr, uint8_t *dst, uint32_t len)
{
    if (ops == NULL || ops->read == NULL || dst == NULL || addr < AQ_TF_SLOT_A || addr >= AQ_TF_END || len > AQ_TF_END - addr) {
        return -1;
    }
    return ops->read(addr, dst, len);
}
