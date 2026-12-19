#ifndef BIONZ_CC_SHM_H
#define BIONZ_CC_SHM_H

/* Clean-room MIT shared-memory ABI between im.elf (FilmSimulations.mod) and
 * the syscall-free Thumb-2 LIRO CC hook in av-cam.bin tail RAM.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BIONZ_CC_SHM_MAGIC      0x42434353u /* "BCCS" */
#define BIONZ_CC_HDR_MAGIC      0x42434348u /* "BCCH" */
#define BIONZ_CC_PROTO_VER      1u

#define BIONZ_CC_MODE_BYPASS    0u
#define BIONZ_CC_MODE_ACTIVE    1u

#define BIONZ_CC_CH_MATRIX      (1u << 0)
#define BIONZ_CC_CH_COEF8       (1u << 1)
#define BIONZ_CC_CH_GAMMA96     (1u << 2)
#define BIONZ_CC_CH_LUT3D       (1u << 3)

#define BIONZ_CC_FLAG_FORCE_LUT (1u << 0)
#define BIONZ_CC_FLAG_MAT_MUL   (1u << 1)

#define BIONZ_CC_EC_DIR_MAX     72u
#define BIONZ_CC_STOCK_SLOTS    8u
#define BIONZ_CC_RESTORE_FRAMES 3u
#define BIONZ_CC_CAP_HOOKS      7u
#define BIONZ_CC_LIVE_HOOKS     11u

/* Parameterized per-body descriptor (populated by packer / installer). */
typedef struct bionz_cc_desc {
    uint32_t coord_out_ptr_off;   /* offset of coord_out* in param2 (e.g. 0x64) */
    uint16_t off_lut_en;
    uint16_t off_lut_blend_y;
    uint16_t off_lut_blend_c;
    uint16_t off_lut_mode_flag;
    uint16_t off_lut_bypass_hi;
    uint16_t off_lut_ptr;
    uint16_t off_lut_write_flag;
    uint16_t off_coef8;
    uint16_t off_mat3x3;
    uint16_t ec_dir_cnt;
    uint32_t ec_dir_va;
} bionz_cc_desc_t;

typedef struct bionz_cc_ec_rec_u16 {
    uint16_t y[96];
    uint16_t exps[9];
    uint16_t bit_depth;
    uint16_t flag0;
    uint16_t flag1;
    uint16_t flag2;
} bionz_cc_ec_rec_u16_t;

typedef struct bionz_cc_bank {
    uint32_t generation;
    uint32_t ch_mask;
    uint32_t flags;
    int16_t  photo_mat3x3[9];
    int16_t  live_mat3x3[9];
    int16_t  photo_coef8[8];
    int16_t  live_coef8[8];
    uint8_t  lut_blend_y;
    uint8_t  lut_blend_c;
    uint8_t  lut_mode_flag;
    uint8_t  reserved0;
    uint32_t lut3d_hw[405];
    /* EC gamma record the hook points EC_DIR at (&ec_sub0). u16 bodies: one 218 B record each.
     * ILCE-7RM4A (u32 EC, E0894): ec_sub0+ec_sub1 together hold one 436 B u32 record
     * (y[96] 16-bit scale, exps[9], bit_depth, tail[3]); see make_scinetone_data.py. */
    bionz_cc_ec_rec_u16_t ec_sub0;
    bionz_cc_ec_rec_u16_t ec_sub1;
} bionz_cc_bank_t;

typedef struct bionz_cc_stock_slot {
    uint32_t coord_va;
    uint8_t  valid;
    uint8_t  dirty;
    uint8_t  restore_left;
    uint8_t  lut_en;
    uint8_t  lut_blend_y;
    uint8_t  lut_blend_c;
    uint8_t  lut_mode_flag;
    uint8_t  lut_bypass_hi;
    uint32_t lut_ptr;
    int16_t  coef8[8];
    int16_t  mat[9];
    int16_t  last_coef8[8];
    int16_t  last_mat[9];
} bionz_cc_stock_slot_t;

typedef struct bionz_cc_shm {
    volatile uint32_t magic;
    volatile uint32_t proto_ver;
    volatile uint32_t mode;
    volatile uint32_t active_bank;
    volatile uint32_t generation;

    bionz_cc_desc_t desc;

    uint32_t orig_cap_fn[BIONZ_CC_CAP_HOOKS];
    uint32_t orig_live_fn[BIONZ_CC_LIVE_HOOKS];
    uint32_t orig_ec_dir[BIONZ_CC_EC_DIR_MAX];

    volatile uint32_t ec_dir_redirected;
    volatile uint32_t cap_hits;
    volatile uint32_t live_hits;
    volatile uint32_t bypass_hits;
    volatile uint32_t stock_captures;
    volatile uint32_t stock_restores;
    volatile uint32_t mat_mul_hits;
    volatile uint32_t null_guard_hits;

    bionz_cc_bank_t banks[2];
    bionz_cc_stock_slot_t stock_slots[BIONZ_CC_STOCK_SLOTS];

    /* Picture-Profile gate (appended at struct end so no earlier offset moves and the
     * hand-written trampoline's hardcoded orig_cap_fn/orig_live_fn offsets stay valid).
     * 0 = no gate (always active, original behaviour). Nonzero = VA of a 1-byte flag;
     * the bank is applied only while *(uint8_t*)pp_gate_va != 0, else stock passes through.
     * On a7rm4a_113 this is pp_mode (PA 0x044E1E10 -> VA 0x644E1E10): 0 at PP Off, 1 at any PP. */
    volatile uint32_t pp_gate_va;
} bionz_cc_shm_t;

typedef struct bionz_cc_header {
    uint32_t hdr_magic;
    uint32_t proto_ver;
    uint32_t code_vma;
    uint32_t shm_vma;
    uint32_t cap_entry;
    uint32_t live_entry;
} bionz_cc_header_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(bionz_cc_ec_rec_u16_t) == 218u, "EC u16 record must be 218 bytes");
_Static_assert(sizeof(bionz_cc_shm_t) <= 0x4000u, "bionz_cc_shm_t must fit 16 KiB");
#endif

#ifdef __cplusplus
}
#endif

#endif /* BIONZ_CC_SHM_H */
