#ifndef BIONZ_CC_TARGET_A7RM4A_113_H
#define BIONZ_CC_TARGET_A7RM4A_113_H

#include "../bionz_cc_shm.h"

/* ILCE-7RM4A FW 1.13 (a7rm4a_113) CC VTable & EC_DIR addresses
 * (resolved uniquely by tools/research/cc_vtable_scanner.py against av-cam.bin 44e0c17b...).
 * SHM_PA=0x04780000 / CODE_PA=0x04784000 lie inside 0x04686000..0x048C6000, which stayed zero in three
 * QEMU sony-a7rm4a pmemsave dumps (E0894). Not surveyed on a camera.
 */
#define A7RM4A_113_SHM_PA              0x04780000u
#define A7RM4A_113_CODE_PA             0x04784000u
#define A7RM4A_113_CC_VTABLE_A_PA      0x04643A88u
#define A7RM4A_113_CC_VTABLE_B_PA      0x04643AA8u
#define A7RM4A_113_EC_DIR_VA           0x64648DC4u
#define A7RM4A_113_EC_DIR_CNT          72u

#define A7RM4A_113_ORIG_CAP0           0x63B3C331u
#define A7RM4A_113_ORIG_LIVE0          0x63DF63C5u
#define A7RM4A_113_ORIG_EC0            0x63EB7BE4u

/* Picture-Profile gate: pp_mode PA 0x044E1E10 (E0894 PP Off->PP8 diff: 0->1) -> VA 0x644E1E10
 * under the hook's FW_BASE=0x60000000 + PA convention. 0 = PP Off, nonzero = a Picture Profile
 * is active. The hook applies S-Cinetone only while this byte is nonzero. */
#define A7RM4A_113_PP_MODE_VA          0x644E1E10u

static inline bionz_cc_desc_t a7rm4a_113_cc_desc(void) {
    bionz_cc_desc_t d = {
        .coord_out_ptr_off = 0x64u,
        .off_lut_en        = 0x0Cu,
        .off_lut_blend_y   = 0x0Du,
        .off_lut_blend_c   = 0x0Eu,
        .off_lut_mode_flag = 0x0Fu,
        .off_lut_bypass_hi = 0x10u,
        .off_lut_ptr       = 0x14u,
        .off_lut_write_flag= 0x18u,
        .off_coef8         = 0x36u,
        .off_mat3x3        = 0x50u,
        .ec_dir_cnt        = A7RM4A_113_EC_DIR_CNT,
        .ec_dir_va         = A7RM4A_113_EC_DIR_VA,
    };
    return d;
}

#endif /* BIONZ_CC_TARGET_A7RM4A_113_H */
