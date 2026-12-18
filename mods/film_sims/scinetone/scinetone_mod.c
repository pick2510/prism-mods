/* S-Cinetone for ILCE-7RM4A 1.13 — SMOD v2 lifecycle colour mod.
 *
 * Installs the liro_cc cc_out hook + the firmware-exact S-Cinetone bank (matrix m=15,
 * EC row-39 gamma, slot-1 3D LUT) entirely in free LIRO tail RAM. The loader calls
 * scine_life(1) after ON and scine_life(0) before OFF. RAM-only: nothing that Sony's
 * backup saves is written, so a battery pull reverts. Same install route and lifecycle
 * model as mods/ilce_7m3/color/arrivederci_full and FilmSims3D.
 *
 * Picture-Profile gated: the hook applies S-Cinetone only while a Picture Profile is active
 * (pp_mode at 0x644E1E10 nonzero) and passes stock through at PP Off, so the look follows the
 * camera's PP switch rather than applying globally.
 *
 * Firmware addresses are fixed tail-RAM / vtable locations, reached in im.elf context as
 * VA = 0x60000000 + PA. No syscalls, no /dev/mem.
 */
#include <stdint.h>
#include <stddef.h>
#include "bionz_cc_shm.h"
#include "targets/a7rm4a_113.h"
#include "bionz_cc_blob.h"
#include "scinetone_bank_data.h"

#define FW_BASE 0x60000000u
#define SHM_PA  A7RM4A_113_SHM_PA
#define CODE_PA A7RM4A_113_CODE_PA
#define VTA_PA  A7RM4A_113_CC_VTABLE_A_PA
#define VTB_PA  A7RM4A_113_CC_VTABLE_B_PA

static volatile uint8_t *va(uint32_t pa) { return (volatile uint8_t *)(uintptr_t)(FW_BASE + pa); }

static void rd(uint32_t pa, void *dst, uint32_t n) {
    volatile uint8_t *s = va(pa); uint8_t *d = (uint8_t *)dst;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}
static void wr(uint32_t pa, const void *src, uint32_t n) {
    volatile uint8_t *d = va(pa); const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}
static void wzero(uint32_t pa, uint32_t n) {
    volatile uint8_t *d = va(pa);
    for (uint32_t i = 0; i < n; i++) d[i] = 0;
}

static volatile uint32_t *ec_dir(void) {
    return (volatile uint32_t *)(uintptr_t)A7RM4A_113_EC_DIR_VA;
}

/* ---- ON: install hook + activate the S-Cinetone bank ---- */
static int install(void) {
    uint32_t vt_a[8], vt_b[24], ec[72];
    rd(VTA_PA, vt_a, sizeof(vt_a));
    rd(VTB_PA, vt_b, sizeof(vt_b));
    for (uint32_t i = 0; i < 72u; i++) ec[i] = ec_dir()[i];

    /* Fail-closed stock signature check — refuse if not the known 1.13 layout. */
    if (vt_a[0] != A7RM4A_113_ORIG_CAP0 || vt_b[2] != A7RM4A_113_ORIG_LIVE0 || ec[0] != A7RM4A_113_ORIG_EC0)
        return -1;

    uint32_t code_vma = FW_BASE + CODE_PA;
    uint32_t shm_vma  = FW_BASE + SHM_PA;

    /* Zero 16 KiB SHM, then write the patched blob to CODE. */
    wzero(SHM_PA, 0x4000u);
    uint8_t blob[BIONZ_CC_BLOB_SIZE];
    for (uint32_t i = 0; i < BIONZ_CC_BLOB_SIZE; i++) blob[i] = BIONZ_CC_BLOB[i];
    *(uint32_t *)(blob + 8)  = code_vma;
    *(uint32_t *)(blob + 12) = shm_vma;
    wr(CODE_PA, blob, BIONZ_CC_BLOB_SIZE);

    /* Descriptor + saved originals + header (BYPASS first). */
    bionz_cc_desc_t desc = a7rm4a_113_cc_desc();
    uint32_t orig_cap[7]  = { vt_a[0], vt_a[1], vt_a[2], vt_a[3], vt_a[5], vt_a[6], vt_a[7] };
    uint32_t orig_live[11] = { vt_b[2], vt_b[3], vt_b[4], vt_b[6], vt_b[8], vt_b[10],
                               vt_b[11], vt_b[16], vt_b[17], vt_b[22], vt_b[1] };
    wr(SHM_PA + offsetof(bionz_cc_shm_t, desc), &desc, sizeof(desc));
    wr(SHM_PA + offsetof(bionz_cc_shm_t, orig_cap_fn), orig_cap, sizeof(orig_cap));
    wr(SHM_PA + offsetof(bionz_cc_shm_t, orig_live_fn), orig_live, sizeof(orig_live));
    wr(SHM_PA + offsetof(bionz_cc_shm_t, orig_ec_dir), ec, sizeof(ec));
    uint32_t hdr[5] = { BIONZ_CC_SHM_MAGIC, BIONZ_CC_PROTO_VER, BIONZ_CC_MODE_BYPASS, 0u, 0u };
    wr(SHM_PA, hdr, sizeof(hdr));

    /* Patch VTable A & B to the installed thunks. */
    uint32_t cap0  = code_vma + BIONZ_CC_CAP_THUNK0_OFF + 1u;
    uint32_t live0 = code_vma + BIONZ_CC_LIVE_THUNK0_OFF + 1u;
    vt_a[0] = cap0 + 0u * 8u; vt_a[1] = cap0 + 1u * 8u; vt_a[2] = cap0 + 2u * 8u; vt_a[3] = cap0 + 3u * 8u;
    vt_a[5] = cap0 + 4u * 8u; vt_a[6] = cap0 + 5u * 8u; vt_a[7] = cap0 + 6u * 8u;
    vt_b[1]  = live0 + 10u * 8u; vt_b[2]  = live0 + 0u * 8u; vt_b[3]  = live0 + 1u * 8u;
    vt_b[4]  = live0 + 2u * 8u;  vt_b[5]  = live0 + 2u * 8u; vt_b[6]  = live0 + 3u * 8u;
    vt_b[7]  = live0 + 2u * 8u;  vt_b[8]  = live0 + 4u * 8u; vt_b[9]  = live0 + 4u * 8u;
    vt_b[10] = live0 + 5u * 8u;  vt_b[11] = live0 + 6u * 8u; vt_b[16] = live0 + 7u * 8u;
    vt_b[17] = live0 + 8u * 8u;  vt_b[18] = live0 + 5u * 8u; vt_b[19] = live0 + 1u * 8u;
    vt_b[21] = live0 + 2u * 8u;  vt_b[22] = live0 + 9u * 8u;
    wr(VTA_PA, vt_a, sizeof(vt_a));
    wr(VTB_PA, vt_b, sizeof(vt_b));

    /* Picture-Profile gate: apply S-Cinetone only while a Picture Profile is active
     * (pp_mode nonzero). At PP Off the hook passes stock through. */
    uint32_t pp_gate = A7RM4A_113_PP_MODE_VA;
    wr(SHM_PA + offsetof(bionz_cc_shm_t, pp_gate_va), &pp_gate, 4u);

    /* Write the S-Cinetone bank into banks[0], generation 1, and go ACTIVE. */
    wr(SHM_PA + offsetof(bionz_cc_shm_t, banks), SCINETONE_BANK, SCINETONE_BANK_SIZE);
    uint32_t gen = 1u;
    wr(SHM_PA + offsetof(bionz_cc_shm_t, banks) + offsetof(bionz_cc_bank_t, generation), &gen, 4u);
    uint32_t ctrl[3] = { BIONZ_CC_MODE_ACTIVE, 0u, 1u }; /* mode, active_bank, generation */
    wr(SHM_PA + offsetof(bionz_cc_shm_t, mode), ctrl, sizeof(ctrl));
    return 0;
}

/* ---- OFF: full software revert (restore vtables + ec_dir, neutralize SHM) ---- */
static int uninstall(void) {
    uint32_t magic;
    rd(SHM_PA, &magic, 4u);
    if (magic != BIONZ_CC_SHM_MAGIC) return 0; /* nothing installed */

    uint32_t orig_cap[7], orig_live[11], orig_ec[72];
    rd(SHM_PA + offsetof(bionz_cc_shm_t, orig_cap_fn), orig_cap, sizeof(orig_cap));
    rd(SHM_PA + offsetof(bionz_cc_shm_t, orig_live_fn), orig_live, sizeof(orig_live));
    rd(SHM_PA + offsetof(bionz_cc_shm_t, orig_ec_dir), orig_ec, sizeof(orig_ec));

    /* Stop applying, restore the gamma directory. */
    uint32_t mode = BIONZ_CC_MODE_BYPASS;
    wr(SHM_PA + offsetof(bionz_cc_shm_t, mode), &mode, 4u);
    for (uint32_t i = 0; i < 72u; i++) ec_dir()[i] = orig_ec[i];

    /* Restore VTable A (patched 0,1,2,3,5,6,7). */
    uint32_t vt_a[8];
    rd(VTA_PA, vt_a, sizeof(vt_a));
    vt_a[0] = orig_cap[0]; vt_a[1] = orig_cap[1]; vt_a[2] = orig_cap[2]; vt_a[3] = orig_cap[3];
    vt_a[5] = orig_cap[4]; vt_a[6] = orig_cap[5]; vt_a[7] = orig_cap[6];
    wr(VTA_PA, vt_a, sizeof(vt_a));

    /* Restore VTable B (collapsed duplicates to their thunk class's saved original). */
    uint32_t vt_b[24];
    rd(VTB_PA, vt_b, sizeof(vt_b));
    vt_b[1]  = orig_live[10];
    vt_b[2]  = orig_live[0];
    vt_b[3]  = orig_live[1];  vt_b[19] = orig_live[1];
    vt_b[4]  = orig_live[2];  vt_b[5]  = orig_live[2]; vt_b[7] = orig_live[2]; vt_b[21] = orig_live[2];
    vt_b[6]  = orig_live[3];
    vt_b[8]  = orig_live[4];  vt_b[9]  = orig_live[4];
    vt_b[10] = orig_live[5];  vt_b[18] = orig_live[5];
    vt_b[11] = orig_live[6];
    vt_b[16] = orig_live[7];
    vt_b[17] = orig_live[8];
    vt_b[22] = orig_live[9];
    wr(VTB_PA, vt_b, sizeof(vt_b));

    /* Neutralize SHM so any stale thunk early-returns. */
    wzero(SHM_PA, 4u);
    return 0;
}

/* SMOD v2 lifecycle entry: reason 1 = after ON, reason 0 = before OFF. */
__attribute__((used)) int scine_life(int on) {
    return on ? install() : uninstall();
}
