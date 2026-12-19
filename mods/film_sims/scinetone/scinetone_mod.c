/* S-Cinetone for ILCE-7RM4A 1.13 — SMOD v2 lifecycle colour mod.
 *
 * Installs the liro_cc cc_out hook + the S-Cinetone bank (Lmat approximation, EC gamma fit,
 * slot-1 3D LUT fit) in free LIRO tail RAM. The loader calls scine_life(1) after ON and
 * scine_life(0) before OFF. RAM-only: nothing that Sony's backup saves is written, so a battery
 * pull reverts.
 *
 * Memory access. scine_life runs inside im.elf (a Linux process). The firmware VA convention
 * 0x60000000 + PA is the RTOS-side view used by the hook thunks; it is not mapped in im.elf, and
 * dereferencing it from here took the camera down on the first hardware run (2026-12-19). Every
 * read and write below therefore goes through /dev/mem (O_RDWR | O_SYNC), one 4 KiB MAP_SHARED page
 * per access with a dsb after each write: the route film_sim_live.c and the ILCE-7M3 Arrivederci
 * kit use on hardware. Only the values stored for the hook (code/SHM/ec_dir/pp gate) are 0x6xxxxxxx.
 *
 * Fail-closed order (after the 7M3 kit): stock signature check of VTable A/B + EC_DIR and no vtable
 * word already pointing into the kit; the kit window (SHM..CODE + 64 KiB guards) must hold only boot
 * fill / zero or the cold-boot DRAM pattern, or already hold this kit's code; code written and read
 * back; control block written, magic last, read back; then the vtables, read back and rolled back
 * to stock on mismatch. Each step is logged to /tmp_bt/mods/scinetone.log.
 *
 * Picture-Profile gated: the hook applies S-Cinetone only while a Picture Profile is active
 * (pp_mode at VA 0x644E1E10 nonzero, read RTOS-side) and passes stock through at PP Off.
 */
#include <stdint.h>
#include <stddef.h>
#include "bionz_cc_shm.h"
#include "targets/a7rm4a_113.h"
#include "bionz_cc_blob.h"
#include "scinetone_bank_data.h"

#define FW_BASE     0x60000000u
#define SHM_PA      A7RM4A_113_SHM_PA
#define CODE_PA     A7RM4A_113_CODE_PA
#define VTA_PA      A7RM4A_113_CC_VTABLE_A_PA
#define VTB_PA      A7RM4A_113_CC_VTABLE_B_PA
#define EC_DIR_PA   (A7RM4A_113_EC_DIR_VA - FW_BASE)
#define SHM_SPAN    0x4000u
#define CODE_SPAN   0x1000u
#define GUARD       0x00010000u
#define WIN_START   (SHM_PA - GUARD)
#define WIN_END     (CODE_PA + CODE_SPAN + GUARD)
#define COLD_STRIDE 0x00010000u
#define FILL_WORD   0xAAAAAAAAu
#define FILL_BITS   10u

_Static_assert(BIONZ_CC_BLOB_SIZE <= CODE_SPAN, "hook blob exceeds the CODE window");
_Static_assert(sizeof(bionz_cc_shm_t) <= SHM_SPAN, "SHM exceeds its window");
_Static_assert(CODE_PA == SHM_PA + SHM_SPAN, "CODE must follow SHM");

/* ---------------- syscalls ---------------- */
static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}
static long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}
#define SYS_WRITE     4
#define SYS_OPEN      5
#define SYS_CLOSE     6
#define SYS_MUNMAP    91
#define SYS_NANOSLEEP 162
#define SYS_MMAP2     192

/* ---------------- log: "scine <tag> XXXXXXXX\n" ---------------- */
static void hex8(char *d, uint32_t v) {
    for (int i = 0; i < 8; i++) {
        uint32_t nib = (v >> (28 - 4 * i)) & 0xfu;
        d[i] = (char)(nib < 10u ? '0' + nib : 'a' + nib - 10u);
    }
}
static void slog(const char *tag, uint32_t v) {
    char line[32];
    uint32_t n = 0u;
    line[n++] = 's'; line[n++] = 'c'; line[n++] = 'i'; line[n++] = 'n'; line[n++] = 'e'; line[n++] = ' ';
    for (uint32_t i = 0u; tag[i] && i < 12u; i++) line[n++] = tag[i];
    line[n++] = ' ';
    hex8(line + n, v);
    n += 8u;
    line[n++] = '\n';
    long fd = sc3(SYS_OPEN, (long)"/tmp_bt/mods/scinetone.log", 01 | 0100 | 02000, 0600);
    if (fd >= 0) { sc3(SYS_WRITE, fd, (long)line, (long)n); sc3(SYS_CLOSE, fd, 0, 0); }
}

/* ---------------- /dev/mem, one page per access ---------------- */
static int pm_rw(long fd, uint32_t pa, void *buf, uint32_t len, int wr) {
    uint8_t *b = (uint8_t *)buf;
    uint32_t done = 0u;
    while (done < len) {
        uint32_t cur = pa + done, page = cur & ~0xfffu, off = cur - page, chunk = 4096u - off;
        if (chunk > len - done) chunk = len - done;
        long m = sc6(SYS_MMAP2, 0, 4096, wr ? 3 : 1, 1 /* MAP_SHARED */, fd, (long)(page >> 12));
        if (m < 0 && m > -4096) return -1;
        volatile uint8_t *p = (volatile uint8_t *)(uintptr_t)(m + (long)off);
        int aligned = !(off & 3u) && !(chunk & 3u) && !((uintptr_t)(b + done) & 3u);
        if (wr && aligned) {
            for (uint32_t i = 0u; i < chunk / 4u; i++)
                ((volatile uint32_t *)p)[i] = ((const uint32_t *)(b + done))[i];
        } else if (wr) {
            for (uint32_t i = 0u; i < chunk; i++) p[i] = b[done + i];
        } else if (aligned) {
            for (uint32_t i = 0u; i < chunk / 4u; i++)
                ((uint32_t *)(b + done))[i] = ((const volatile uint32_t *)p)[i];
        } else {
            for (uint32_t i = 0u; i < chunk; i++) b[done + i] = p[i];
        }
        if (wr) __asm__ volatile("dsb sy" ::: "memory");
        sc3(SYS_MUNMAP, m, 4096, 0);
        done += chunk;
    }
    return 0;
}
#define RD(fd, pa, buf, len) pm_rw((fd), (pa), (buf), (len), 0)
#define WR(fd, pa, buf, len) pm_rw((fd), (pa), (void *)(buf), (len), 1)

static int eq(const void *a, const void *b, uint32_t n) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    for (uint32_t i = 0u; i < n; i++) if (x[i] != y[i]) return 0;
    return 1;
}
static uint32_t pop(uint32_t v) { uint32_t n = 0u; while (v) { v &= v - 1u; n++; } return n; }
static int is_fill(uint32_t w) { return w == 0u || pop(w ^ FILL_WORD) <= FILL_BITS; }

/* 1 = window holds only boot fill / zero, 0 = data, -1 = read error */
static int region_fill(long fd) {
    uint32_t w[64];
    for (uint32_t pa = WIN_START; pa < WIN_END; pa += sizeof(w)) {
        if (RD(fd, pa, w, sizeof(w))) return -1;
        for (uint32_t i = 0u; i < 64u; i++) if (!is_fill(w[i])) return 0;
    }
    return 1;
}

/* Cold-boot DRAM pattern (E0867 rule, as in the 7M3 kit): each word within 10 bits of the word
 * 64 KiB above, 16..256 bits per 256 B block, >= 378 bits between adjacent words, unchanged after 0.5 s. */
static uint32_t win_hash(long fd, int *err) {
    uint32_t w[64], h = 0x811c9dc5u;
    for (uint32_t pa = WIN_START; pa < WIN_END + COLD_STRIDE; pa += sizeof(w)) {
        if (RD(fd, pa, w, sizeof(w))) { *err = 1; return 0u; }
        for (uint32_t i = 0u; i < 64u; i++) { h ^= w[i]; h *= 0x01000193u; }
    }
    return h;
}
static int region_cold(long fd) {
    uint32_t a[64], b[64];
    for (uint32_t pa = WIN_START; pa < WIN_END; pa += sizeof(a)) {
        if (RD(fd, pa, a, sizeof(a)) || RD(fd, pa + COLD_STRIDE, b, sizeof(b))) return -1;
        uint32_t diff = 0u, ent = 0u;
        for (uint32_t i = 0u; i < 64u; i++) {
            uint32_t d = pop(a[i] ^ b[i]);
            if (d > 10u) return 0;
            diff += d;
            if (i) ent += pop(a[i] ^ a[i - 1u]);
        }
        if (diff < 16u || diff > 256u || ent < 378u) return 0;
    }
    int err = 0;
    uint32_t h1 = win_hash(fd, &err);
    long ts[2] = {0, 500000000L};
    sc3(SYS_NANOSLEEP, (long)ts, 0, 0);
    uint32_t h2 = win_hash(fd, &err);
    if (err) return -1;
    return h1 == h2;
}

static void patched_blob(uint8_t *blob) {
    for (uint32_t i = 0u; i < BIONZ_CC_BLOB_SIZE; i++) blob[i] = BIONZ_CC_BLOB[i];
    uint32_t code_vma = FW_BASE + CODE_PA, shm_vma = FW_BASE + SHM_PA;
    for (uint32_t i = 0u; i < 4u; i++) {
        blob[8u + i]  = (uint8_t)(code_vma >> (8u * i));
        blob[12u + i] = (uint8_t)(shm_vma >> (8u * i));
    }
}

/* 1 = CODE window already holds this kit's patched blob, 0 = no, -1 = read error */
static int code_is_ours(long fd, const uint8_t *blob) {
    uint8_t buf[256];
    for (uint32_t off = 0u; off < BIONZ_CC_BLOB_SIZE; off += sizeof(buf)) {
        uint32_t n = BIONZ_CC_BLOB_SIZE - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        if (RD(fd, CODE_PA + off, buf, n)) return -1;
        if (!eq(buf, blob + off, n)) return 0;
    }
    return 1;
}

static int points_into_kit(uint32_t v) {
    return v >= FW_BASE + SHM_PA && v < FW_BASE + CODE_PA + CODE_SPAN;
}

/* ---- ON: install hook + activate the S-Cinetone bank ---- */
static int install(long fd) {
    uint32_t vt_a[8], vt_b[24], ec[72];
    if (RD(fd, VTA_PA, vt_a, sizeof(vt_a)) || RD(fd, VTB_PA, vt_b, sizeof(vt_b)) ||
        RD(fd, EC_DIR_PA, ec, sizeof(ec))) { slog("rd-fail", 0u); return -1; }
    slog("vta0", vt_a[0]);
    slog("vtb2", vt_b[2]);
    slog("ec0", ec[0]);

    /* Fail-closed stock signature check: refuse if not the known 1.13 layout or already hooked. */
    if (vt_a[0] != A7RM4A_113_ORIG_CAP0 || vt_b[2] != A7RM4A_113_ORIG_LIVE0 || ec[0] != A7RM4A_113_ORIG_EC0) {
        slog("refuse-sig", 0u);
        return -1;
    }
    for (uint32_t i = 0u; i < 8u; i++) if (points_into_kit(vt_a[i])) { slog("refuse-hookA", i); return -1; }
    for (uint32_t i = 0u; i < 24u; i++) if (points_into_kit(vt_b[i])) { slog("refuse-hookB", i); return -1; }

    uint8_t blob[BIONZ_CC_BLOB_SIZE];
    patched_blob(blob);

    /* Kit window must be free (boot fill / cold DRAM) or already hold our code (re-ON). */
    int ours = code_is_ours(fd, blob);
    if (ours < 0) { slog("rd-fail", 1u); return -1; }
    if (ours) {
        slog("win-ours", 0u);
    } else {
        int f = region_fill(fd);
        if (f < 0) { slog("rd-fail", 2u); return -1; }
        if (f) {
            slog("win-fill", 0u);
        } else {
            int c = region_cold(fd);
            if (c < 0) { slog("rd-fail", 3u); return -1; }
            if (!c) { slog("refuse-busy", 0u); return -1; }
            slog("win-cold", 0u);
        }
    }

    /* SHM zeroed (magic off), code written + read back. */
    uint32_t zero[64];
    for (uint32_t i = 0u; i < 64u; i++) zero[i] = 0u;
    for (uint32_t off = 0u; off < SHM_SPAN; off += sizeof(zero))
        if (WR(fd, SHM_PA + off, zero, sizeof(zero))) { slog("wr-fail", 0u); return -1; }
    if (WR(fd, CODE_PA, blob, BIONZ_CC_BLOB_SIZE)) { slog("wr-fail", 1u); return -1; }
    if (code_is_ours(fd, blob) != 1) { slog("verify-code", 0u); return -1; }

    /* Descriptor, saved originals, pp gate, bank; header (BYPASS) with the magic last. */
    bionz_cc_desc_t desc = a7rm4a_113_cc_desc();
    uint32_t orig_cap[7]  = { vt_a[0], vt_a[1], vt_a[2], vt_a[3], vt_a[5], vt_a[6], vt_a[7] };
    uint32_t orig_live[11] = { vt_b[2], vt_b[3], vt_b[4], vt_b[6], vt_b[8], vt_b[10],
                               vt_b[11], vt_b[16], vt_b[17], vt_b[22], vt_b[1] };
    uint32_t pp_gate = A7RM4A_113_PP_MODE_VA;
    uint32_t gen = 1u;
#ifdef SCINETONE_CH_MASK
    /* Diagnostic build: apply only these stages (BIONZ_CC_CH_*: 1 matrix, 4 gamma, 8 3D LUT). */
    uint32_t ch_mask = (uint32_t)(SCINETONE_CH_MASK);
#endif
    if (WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, desc), &desc, sizeof(desc)) ||
        WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, orig_cap_fn), orig_cap, sizeof(orig_cap)) ||
        WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, orig_live_fn), orig_live, sizeof(orig_live)) ||
        WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, orig_ec_dir), ec, sizeof(ec)) ||
        WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, pp_gate_va), &pp_gate, 4u) ||
        WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, banks), SCINETONE_BANK, SCINETONE_BANK_SIZE) ||
        WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, banks) + offsetof(bionz_cc_bank_t, generation), &gen, 4u)) {
        slog("wr-fail", 2u);
        return -1;
    }
#ifdef SCINETONE_CH_MASK
    if (WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, banks) + offsetof(bionz_cc_bank_t, ch_mask), &ch_mask, 4u)) {
        slog("wr-fail", 5u);
        return -1;
    }
    slog("ch-mask", ch_mask);
#endif
    uint32_t hdr[5] = { BIONZ_CC_SHM_MAGIC, BIONZ_CC_PROTO_VER, BIONZ_CC_MODE_BYPASS, 0u, 0u };
    if (WR(fd, SHM_PA + 4u, hdr + 1, 16u) || WR(fd, SHM_PA, hdr, 4u)) { slog("wr-fail", 3u); return -1; }
    uint32_t rb[5];
    for (uint32_t i = 0u; i < 5u; i++) rb[i] = 0u;
    if (RD(fd, SHM_PA, rb, sizeof(rb)) || !eq(rb, hdr, sizeof(hdr))) { slog("verify-shm", rb[0]); return -1; }

    /* Patch VTable A & B to the installed thunks; read back, roll back to stock on mismatch. */
    uint32_t na[8], nb[24];
    for (uint32_t i = 0u; i < 8u; i++) na[i] = vt_a[i];
    for (uint32_t i = 0u; i < 24u; i++) nb[i] = vt_b[i];
    uint32_t cap0  = FW_BASE + CODE_PA + BIONZ_CC_CAP_THUNK0_OFF + 1u;
    uint32_t live0 = FW_BASE + CODE_PA + BIONZ_CC_LIVE_THUNK0_OFF + 1u;
    na[0] = cap0 + 0u * 8u; na[1] = cap0 + 1u * 8u; na[2] = cap0 + 2u * 8u; na[3] = cap0 + 3u * 8u;
    na[5] = cap0 + 4u * 8u; na[6] = cap0 + 5u * 8u; na[7] = cap0 + 6u * 8u;
    nb[1]  = live0 + 10u * 8u; nb[2]  = live0 + 0u * 8u; nb[3]  = live0 + 1u * 8u;
    nb[4]  = live0 + 2u * 8u;  nb[5]  = live0 + 2u * 8u; nb[6]  = live0 + 3u * 8u;
    nb[7]  = live0 + 2u * 8u;  nb[8]  = live0 + 4u * 8u; nb[9]  = live0 + 4u * 8u;
    nb[10] = live0 + 5u * 8u;  nb[11] = live0 + 6u * 8u; nb[16] = live0 + 7u * 8u;
    nb[17] = live0 + 8u * 8u;  nb[18] = live0 + 5u * 8u; nb[19] = live0 + 1u * 8u;
    nb[21] = live0 + 2u * 8u;  nb[22] = live0 + 9u * 8u;
    uint32_t ra[8], rbv[24];
    int bad = WR(fd, VTA_PA, na, sizeof(na)) || WR(fd, VTB_PA, nb, sizeof(nb)) ||
              RD(fd, VTA_PA, ra, sizeof(ra)) || RD(fd, VTB_PA, rbv, sizeof(rbv)) ||
              !eq(ra, na, sizeof(na)) || !eq(rbv, nb, sizeof(nb));
    if (bad) {
        WR(fd, VTA_PA, vt_a, sizeof(vt_a));
        WR(fd, VTB_PA, vt_b, sizeof(vt_b));
        slog("verify-vt", 0u);
        return -1;
    }

    /* Go ACTIVE: mode, active_bank, generation. */
    uint32_t ctrl[3] = { BIONZ_CC_MODE_ACTIVE, 0u, 1u };
    if (WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, mode), ctrl, sizeof(ctrl))) { slog("wr-fail", 4u); return -1; }
    slog("on-ok", na[0]);
    return 0;
}

/* ---- OFF: full software revert (restore vtables + ec_dir, neutralize SHM) ---- */
static int uninstall(long fd) {
    uint32_t magic = 0u;
    if (RD(fd, SHM_PA, &magic, 4u)) { slog("rd-fail", 9u); return -1; }
    if (magic != BIONZ_CC_SHM_MAGIC) { slog("off-none", magic); return 0; }

    uint32_t orig_cap[7], orig_live[11], orig_ec[72];
    if (RD(fd, SHM_PA + offsetof(bionz_cc_shm_t, orig_cap_fn), orig_cap, sizeof(orig_cap)) ||
        RD(fd, SHM_PA + offsetof(bionz_cc_shm_t, orig_live_fn), orig_live, sizeof(orig_live)) ||
        RD(fd, SHM_PA + offsetof(bionz_cc_shm_t, orig_ec_dir), orig_ec, sizeof(orig_ec))) {
        slog("rd-fail", 10u);
        return -1;
    }

    /* Stop applying, restore the gamma directory. */
    uint32_t mode = BIONZ_CC_MODE_BYPASS;
    WR(fd, SHM_PA + offsetof(bionz_cc_shm_t, mode), &mode, 4u);
    WR(fd, EC_DIR_PA, orig_ec, sizeof(orig_ec));

    /* Restore VTable A (patched 0,1,2,3,5,6,7). */
    uint32_t vt_a[8];
    for (uint32_t i = 0u; i < 8u; i++) vt_a[i] = 0u;
    if (!RD(fd, VTA_PA, vt_a, sizeof(vt_a))) {
        vt_a[0] = orig_cap[0]; vt_a[1] = orig_cap[1]; vt_a[2] = orig_cap[2]; vt_a[3] = orig_cap[3];
        vt_a[5] = orig_cap[4]; vt_a[6] = orig_cap[5]; vt_a[7] = orig_cap[6];
        WR(fd, VTA_PA, vt_a, sizeof(vt_a));
    }

    /* Restore VTable B (collapsed duplicates to their thunk class's saved original). */
    uint32_t vt_b[24];
    if (!RD(fd, VTB_PA, vt_b, sizeof(vt_b))) {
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
        WR(fd, VTB_PA, vt_b, sizeof(vt_b));
    }

    /* Neutralize SHM so any stale thunk early-returns. Code stays (nothing points at it). */
    uint32_t z = 0u;
    WR(fd, SHM_PA, &z, 4u);
    slog("off-ok", vt_a[0]);
    return 0;
}

/* SMOD v2 lifecycle entry: reason 1 = after ON, reason 0 = before OFF. */
__attribute__((used)) int scine_life(int on) {
    long fd = sc3(SYS_OPEN, (long)"/dev/mem", 0x101002 /* O_RDWR | O_SYNC */, 0);
    if (fd < 0) { slog("open-fail", (uint32_t)fd); return -1; }
    slog(on ? "life-on" : "life-off", 0u);
    int r = on ? install(fd) : uninstall(fd);
    sc3(SYS_CLOSE, fd, 0, 0);
    return r;
}
