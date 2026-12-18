/* Clean-room MIT Thumb-2 VTable thunk trampoline for LIRO CC hook.
 * Placed at CODE_VMA (with bionz_cc_header_t at +0x00).
 * Each thunk saves {r0-r3, r4-r6, lr}, calls bionz_cc_pre(shm, r1),
 * calls orig_fn(r0, r1, r2, r3), calls bionz_cc_post(shm, r1, is_live),
 * and returns orig_fn's r0.
 */
.syntax unified
.thumb

.text
.global _start
_start:
hdr_magic:      .word 0x42434348    /* "BCCH" */
hdr_proto:      .word 1
hdr_code_vma:   .word 0             /* patched by installer */
hdr_shm_vma:    .word 0             /* patched by installer */
hdr_cap_entry:  .word cap_thunk_0 + 1
hdr_live_entry: .word live_thunk_0 + 1

.align 2
/* Common dispatcher: r12 = (is_live << 8) | slot_idx */
.thumb_func
cc_dispatch_common:
    push    {r0, r1, r2, r3, r4, r5, r6, lr}
    mov     r4, r1                  /* r4 = param2 */
    mov     r5, r12                 /* r5 = (is_live << 8) | slot_idx */
    ldr     r6, hdr_shm_vma         /* r6 = shm_vma */
    /* 1. bionz_cc_pre(shm, param2) */
    mov     r0, r6
    mov     r1, r4
    bl      bionz_cc_pre
    /* 2. Resolve orig_fn from shm->orig_cap_fn[slot] or orig_live_fn[slot] */
    lsrs    r2, r5, #8              /* r2 = is_live */
    and     r3, r5, #0xff           /* r3 = slot */
    cmp     r2, #0
    ite     eq
    moveq   r1, #0x30               /* offsetof(bionz_cc_shm_t, orig_cap_fn) = 0x14 + 28 = 0x30 */
    movne   r1, #0x4c               /* offsetof(bionz_cc_shm_t, orig_live_fn) = 0x30 + 28 = 0x4c */
    add     r1, r6, r1
    ldr     r12, [r1, r3, lsl #2]   /* r12 = orig_fn */
    /* Restore original r0..r3 from stack and call orig_fn */
    ldmia   sp, {r0, r1, r2, r3}
    blx     r12
    str     r0, [sp, #0]            /* save orig_fn return value into stacked r0 */
    /* 3. bionz_cc_post(shm, param2, is_live) */
    mov     r0, r6
    mov     r1, r4
    lsrs    r2, r5, #8
    bl      bionz_cc_post
    pop     {r0, r1, r2, r3, r4, r5, r6, pc}

.macro MAKE_THUNK name, is_live, slot
.align 2
.global \name
.thumb_func
\name:
    mov.w   r12, #((\is_live << 8) | \slot)
    b.w     cc_dispatch_common
.endm

MAKE_THUNK cap_thunk_0,  0, 0
MAKE_THUNK cap_thunk_1,  0, 1
MAKE_THUNK cap_thunk_2,  0, 2
MAKE_THUNK cap_thunk_3,  0, 3
MAKE_THUNK cap_thunk_4,  0, 4
MAKE_THUNK cap_thunk_5,  0, 5
MAKE_THUNK cap_thunk_6,  0, 6

MAKE_THUNK live_thunk_0,  1, 0
MAKE_THUNK live_thunk_1,  1, 1
MAKE_THUNK live_thunk_2,  1, 2
MAKE_THUNK live_thunk_3,  1, 3
MAKE_THUNK live_thunk_4,  1, 4
MAKE_THUNK live_thunk_5,  1, 5
MAKE_THUNK live_thunk_6,  1, 6
MAKE_THUNK live_thunk_7,  1, 7
MAKE_THUNK live_thunk_8,  1, 8
MAKE_THUNK live_thunk_9,  1, 9
MAKE_THUNK live_thunk_10, 1, 10
