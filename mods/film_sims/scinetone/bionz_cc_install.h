#ifndef BIONZ_CC_INSTALL_H
#define BIONZ_CC_INSTALL_H

/* Clean-room MIT fail-closed LIRO CC installer helpers (im.elf side).
 * Enforces:
 *   1. Non-zero SHM_PA / CODE_PA (fail-closed for unsurveyed bodies).
 *   2. 0xAAAAAAAA boot-fill check across SHM+CODE + 64 KiB guards on both sides.
 *   3. Exact stock VTable A / VTable B / EC_DIR signature check before any write.
 *   4. Mandatory readback check of SHM header + code blob before patching vtables.
 */

#include "bionz_cc_shm.h"

#define BIONZ_CC_FILL_WORD      0xAAAAAAAAu
#define BIONZ_CC_FILL_MAX_BITS  10u
#define BIONZ_CC_GUARD_BYTES    0x00010000u

static inline uint32_t bionz_cc_popcount32(uint32_t v) {
    uint32_t n = 0u;
    while (v) { v &= v - 1u; n++; }
    return n;
}

static inline int bionz_cc_word_is_fill(uint32_t w) {
    return w == 0u || bionz_cc_popcount32(w ^ BIONZ_CC_FILL_WORD) <= BIONZ_CC_FILL_MAX_BITS;
}

typedef struct bionz_cc_install_cfg {
    uint32_t shm_pa;
    uint32_t code_pa;
    uint32_t vtable_a_pa;
    uint32_t vtable_b_pa;
    uint32_t ec_dir_pa;
    uint32_t orig_cap0;
    uint32_t orig_live0;
    uint32_t orig_ec0;
} bionz_cc_install_cfg_t;

static inline int bionz_cc_cfg_valid(const bionz_cc_install_cfg_t *cfg) {
    if (!cfg) return 0;
    if (!cfg->shm_pa || !cfg->code_pa) return 0;
    if (!cfg->vtable_a_pa || !cfg->vtable_b_pa || !cfg->ec_dir_pa) return 0;
    if (!cfg->orig_cap0 || !cfg->orig_live0 || !cfg->orig_ec0) return 0;
    return 1;
}

#endif /* BIONZ_CC_INSTALL_H */
