/* Clean-room MIT Thumb-2 LIRO CC Hook (syscall-free, RTOS task context). */
#include "bionz_cc_shm.h"

static bionz_cc_stock_slot_t *find_or_alloc_slot(bionz_cc_shm_t *shm, uint32_t coord_va) {
    for (uint32_t i = 0u; i < BIONZ_CC_STOCK_SLOTS; i++) {
        if (shm->stock_slots[i].valid && shm->stock_slots[i].coord_va == coord_va) {
            return &shm->stock_slots[i];
        }
    }
    for (uint32_t i = 0u; i < BIONZ_CC_STOCK_SLOTS; i++) {
        if (!shm->stock_slots[i].valid) {
            shm->stock_slots[i].coord_va = coord_va;
            shm->stock_slots[i].valid = 0u;
            shm->stock_slots[i].dirty = 0u;
            shm->stock_slots[i].restore_left = 0u;
            return &shm->stock_slots[i];
        }
    }
    return 0;
}

static void capture_stock(bionz_cc_shm_t *shm, const uint8_t *coord, bionz_cc_stock_slot_t *slot) {
    const bionz_cc_desc_t *d = &shm->desc;
    const volatile int16_t *mat = (const volatile int16_t *)(coord + d->off_mat3x3);
    const volatile int16_t *c8  = (const volatile int16_t *)(coord + d->off_coef8);
    for (uint32_t i = 0u; i < 9u; i++) slot->mat[i] = mat[i];
    for (uint32_t i = 0u; i < 8u; i++) slot->coef8[i] = c8[i];
    slot->lut_en        = *(const volatile uint8_t *)(coord + d->off_lut_en);
    slot->lut_blend_y   = *(const volatile uint8_t *)(coord + d->off_lut_blend_y);
    slot->lut_blend_c   = *(const volatile uint8_t *)(coord + d->off_lut_blend_c);
    slot->lut_mode_flag = *(const volatile uint8_t *)(coord + d->off_lut_mode_flag);
    slot->lut_bypass_hi = *(const volatile uint8_t *)(coord + d->off_lut_bypass_hi);
    slot->lut_ptr       = *(const volatile uint32_t *)(coord + d->off_lut_ptr);
    slot->valid = 1u;
    shm->stock_captures++;
}

static void restore_stock_to_coord(const bionz_cc_desc_t *d, uint8_t *coord, const bionz_cc_stock_slot_t *slot) {
    volatile int16_t *mat = (volatile int16_t *)(coord + d->off_mat3x3);
    volatile int16_t *c8  = (volatile int16_t *)(coord + d->off_coef8);
    for (uint32_t i = 0u; i < 9u; i++) mat[i] = slot->mat[i];
    for (uint32_t i = 0u; i < 8u; i++) c8[i] = slot->coef8[i];
    *(volatile uint8_t *)(coord + d->off_lut_en)        = slot->lut_en;
    *(volatile uint8_t *)(coord + d->off_lut_blend_y)   = slot->lut_blend_y;
    *(volatile uint8_t *)(coord + d->off_lut_blend_c)   = slot->lut_blend_c;
    *(volatile uint8_t *)(coord + d->off_lut_mode_flag) = slot->lut_mode_flag;
    *(volatile uint8_t *)(coord + d->off_lut_bypass_hi) = slot->lut_bypass_hi;
    *(volatile uint32_t *)(coord + d->off_lut_ptr)      = slot->lut_ptr;
}

static void sync_ec_dir(bionz_cc_shm_t *shm, const bionz_cc_bank_t *bank, int active) {
    const bionz_cc_desc_t *d = &shm->desc;
    if (!d->ec_dir_va || !d->ec_dir_cnt || d->ec_dir_cnt > BIONZ_CC_EC_DIR_MAX) return;
    volatile uint32_t *ec_dir = (volatile uint32_t *)(uintptr_t)d->ec_dir_va;
    if (active && (bank->ch_mask & BIONZ_CC_CH_GAMMA96)) {
        uint32_t p0 = (uint32_t)(uintptr_t)&bank->ec_sub0;
        for (uint32_t i = 0u; i < d->ec_dir_cnt; i++) {
            ec_dir[i] = p0;
        }
        shm->ec_dir_redirected = 1u;
    } else if (shm->ec_dir_redirected) {
        for (uint32_t i = 0u; i < d->ec_dir_cnt; i++) {
            ec_dir[i] = shm->orig_ec_dir[i];
        }
        shm->ec_dir_redirected = 0u;
    }
}

static int16_t clamp_i16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

void bionz_cc_pre(bionz_cc_shm_t *shm, uint32_t param2) {
    if (!shm || shm->magic != BIONZ_CC_SHM_MAGIC || !param2) {
        if (shm) shm->null_guard_hits++;
        return;
    }
    uint32_t coord_va = *(const volatile uint32_t *)(uintptr_t)(param2 + shm->desc.coord_out_ptr_off);
    if (!coord_va) {
        shm->null_guard_hits++;
        return;
    }
    bionz_cc_stock_slot_t *slot = find_or_alloc_slot(shm, coord_va);
    if (!slot || !slot->valid || !slot->dirty) return;

    /* Pre-call anti-compounding: if coord_out still holds our last_mat, restore stock
     * before the firmware's own CC function runs. */
    volatile int16_t *mat = (volatile int16_t *)((uint8_t *)(uintptr_t)coord_va + shm->desc.off_mat3x3);
    int same = 1;
    for (uint32_t i = 0u; i < 9u; i++) {
        if (mat[i] != slot->last_mat[i]) { same = 0; break; }
    }
    if (same) {
        for (uint32_t i = 0u; i < 9u; i++) mat[i] = slot->mat[i];
    }
}

void bionz_cc_post(bionz_cc_shm_t *shm, uint32_t param2, int is_live) {
    if (!shm || shm->magic != BIONZ_CC_SHM_MAGIC || !param2) {
        if (shm) shm->null_guard_hits++;
        return;
    }
    if (is_live) shm->live_hits++;
    else shm->cap_hits++;

    uint32_t coord_va = *(const volatile uint32_t *)(uintptr_t)(param2 + shm->desc.coord_out_ptr_off);
    if (!coord_va) {
        shm->null_guard_hits++;
        return;
    }
    uint8_t *coord = (uint8_t *)(uintptr_t)coord_va;
    bionz_cc_stock_slot_t *slot = find_or_alloc_slot(shm, coord_va);
    if (!slot) return;

    if (!slot->valid) {
        capture_stock(shm, coord, slot);
    }

    /* Picture-Profile gate: when shm->pp_gate_va is set, the bank is applied only while the
     * 1-byte flag it points at (a7rm4a pp_mode) is nonzero, i.e. any Picture Profile is active.
     * At PP Off the gate is closed and we take the bypass path, which cleanly restores stock
     * (matrix/LUT over RESTORE_FRAMES and the gamma ec_dir), so the look follows the PP switch. */
    int gate_open = 1;
    if (shm->pp_gate_va) {
        gate_open = (*(const volatile uint8_t *)(uintptr_t)shm->pp_gate_va != 0u);
    }

    if (shm->mode != BIONZ_CC_MODE_ACTIVE || !gate_open) {
        shm->bypass_hits++;
        sync_ec_dir(shm, 0, 0);
        if (slot->dirty) {
            slot->restore_left = BIONZ_CC_RESTORE_FRAMES;
            slot->dirty = 0u;
        }
        if (slot->restore_left > 0u) {
            restore_stock_to_coord(&shm->desc, coord, slot);
            slot->restore_left--;
            shm->stock_restores++;
        }
        return;
    }

    uint32_t bi = shm->active_bank & 1u;
    const bionz_cc_bank_t *bank = &shm->banks[bi];
    const bionz_cc_desc_t *d = &shm->desc;

    sync_ec_dir(shm, bank, 1);

    if (bank->ch_mask & BIONZ_CC_CH_MATRIX) {
        const int16_t *src_m = is_live ? bank->live_mat3x3 : bank->photo_mat3x3;
        volatile int16_t *dst_m = (volatile int16_t *)(coord + d->off_mat3x3);
        if (bank->flags & BIONZ_CC_FLAG_MAT_MUL) {
            int16_t cur[9];
            for (uint32_t i = 0u; i < 9u; i++) cur[i] = dst_m[i];
            for (uint32_t r = 0u; r < 3u; r++) {
                for (uint32_t c = 0u; c < 3u; c++) {
                    int32_t acc = 512;
                    for (uint32_t k = 0u; k < 3u; k++) {
                        acc += (int32_t)src_m[r * 3u + k] * (int32_t)cur[k * 3u + c];
                    }
                    int16_t v = clamp_i16(acc >> 10);
                    dst_m[r * 3u + c] = v;
                    slot->last_mat[r * 3u + c] = v;
                }
            }
            shm->mat_mul_hits++;
        } else {
            for (uint32_t i = 0u; i < 9u; i++) {
                dst_m[i] = src_m[i];
                slot->last_mat[i] = src_m[i];
            }
        }
    }

    if (bank->ch_mask & BIONZ_CC_CH_COEF8) {
        const int16_t *src_c = is_live ? bank->live_coef8 : bank->photo_coef8;
        volatile int16_t *dst_c = (volatile int16_t *)(coord + d->off_coef8);
        for (uint32_t i = 0u; i < 8u; i++) {
            dst_c[i] = src_c[i];
            slot->last_coef8[i] = src_c[i];
        }
    }

    if (bank->ch_mask & BIONZ_CC_CH_LUT3D) {
        *(volatile uint8_t *)(coord + d->off_lut_en)        = 1u;
        *(volatile uint8_t *)(coord + d->off_lut_blend_y)   = bank->lut_blend_y;
        *(volatile uint8_t *)(coord + d->off_lut_blend_c)   = bank->lut_blend_c;
        *(volatile uint8_t *)(coord + d->off_lut_mode_flag) = bank->lut_mode_flag;
        *(volatile uint8_t *)(coord + d->off_lut_bypass_hi) = 0u;
        *(volatile uint32_t *)(coord + d->off_lut_ptr)      = (uint32_t)(uintptr_t)&bank->lut3d_hw[0];
        if (bank->flags & BIONZ_CC_FLAG_FORCE_LUT) {
            *(volatile uint8_t *)(coord + d->off_lut_write_flag) = 1u;
        }
    }

    slot->dirty = 1u;
    slot->restore_left = 0u;
}
