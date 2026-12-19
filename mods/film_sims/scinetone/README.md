# S-Cinetone (model) — ILCE-7RM4A

A byte-free S-Cinetone picture-profile colour mod for the a7R IVA (`a7rm4a_113`),
built on the generic `liro_cc` CC/EC replacement engine (vendored here) and installed
over the USB-chunk Mod Loader v2 route. Toggle in the Mods tab; battery pull fully
reverts (RAM-only, nothing written to `/setting` or flash).

## What it reproduces

The BIONZ XR S-Cinetone look, as three components, reconstructed from **committable
analytic fits — no Sony firmware look bytes**:

| component | model | firmware reference (not shipped) |
| :--- | :--- | :--- |
| recording gamma | 8-parameter monotone saturating fit | CP base-curve row 39 |
| colour matrix | single 3×3 approximation of the 16-axis hue matrix, Q10 `[1023, -94, 95, -37, 1121, -60, 120, -122, 1026]` | a7R V `Lmat` index 1 (selector `0x15`), base illuminant set |
| 3D LUT | 225-coeff degree-4 per-luma polynomial | backup record `0x02a40005` (slot 1) |

Measured difference of this model from the firmware-exact look is **≤ 9/255 per
channel** at the most saturated colours and the highlight-clip knee, **~1/255 mean**
elsewhere — visually indistinguishable without amplification. The research evidence
is `AlphaPrism-dev/prism-research` E2000002 (and E2000001); the colour matrix is from
E2000003. The a7R V applies sixteen hue-dependent matrices; one 3×3 cannot represent
their hue-selective part (about 2–3 % RMS in linear RGB), so the matrix is an
approximation, and the ≤ 9/255 figure above was measured with the earlier, retracted
`m=15` matrix and does not cover the matrix.

## Picture-Profile gate

The hook reads the a7R IVA PP state each CC frame and applies S-Cinetone only while a
Picture Profile is active (PP1–PP10); at **PP Off** the camera's stock colour/gamma
passes through unchanged (`pp_gate_va = 0x644E1E10`, `A7RM4A_113_PP_MODE_VA`).

## Files

- `bionz_cc_*.{c,h,S}`, `targets/a7rm4a_113.h`, `build_blob.sh` — the gated `liro_cc`
  engine (our code) and its prebuilt resident hook blob.
- `scinetone_mod.c` — SMOD v2 lifecycle driver (`scine_life`: ON installs the hook +
  writes the bank + sets the PP gate; OFF restores stock and unhooks).
- `make_scinetone_data.py` — regenerates `scinetone_bank_data.h` from the fits; stdlib
  only. Needs the a7R IVA `av-cam` firmware input (verified identity in
  `AlphaPrism-dev/devices`) for the hardware packing permutation `perm[405]`; set
  `PRISM_AVCAM` or pass `--avcam`. The permutation is a structural interleave order,
  not look content, and is not committed.
- `scinetone_gamma_fit.json`, `scinetone_lut_fit.json` — the committable fit coefficients.
- `scinetone_gamma_grid.json` — the a7R IVA EC 96-knot grid abscissae (structural).
- `scinetone_bank_data.h` — the generated 2140-byte bank (committed; byte-free).
- `test_scinetone_mod_unicorn.py`, `test_gate_unicorn.py` — offline Unicorn checks.

## Build

```
./build_scinetone_mod.sh OUTPUT_DIR
```

prism-research supplies `mod_v2.ld` and `pack_mod_v2`: set `PRISM_RESEARCH_ROOT`, or keep it as the
sibling checkout `../prism-research`. Per repository policy the compiled `.mod` is **not** committed; it is a
release/CI asset.

## Status

**First hardware run (2026-12-19, ILCE-7RM4A 1.13, USB-chunk route):** install OK (Mods tab, S-Cinetone
listed), but switching it ON rebooted the camera. Cause: the lifecycle code dereferenced the RTOS-side
window `0x60000000 + PA` from inside `im.elf`, where it is not mapped. Fixed: every lifecycle access now
goes through `/dev/mem` single pages with a `dsb` (the route `film_sim_live.c` and the 7M3 Arrivederci
kit use on hardware), with a kit-window free check, readback and vtable rollback, and a step log in
`/tmp_bt/mods/scinetone.log`. The Unicorn test now leaves `0x6xxxxxxx` unmapped, so the old build fails
it. Second run: the clipped highlights and rainbow bands came from a 10-bit u16 EC record; the
ILCE-7RM4A EC records are u32 on the 16-bit scale (E0894), now emitted natively. Third run: a strong
magenta cast traced (via the E0894 QEMU `cc_out` dumps) to the hook forcing the CC 3D LUT on, which
Sony keeps off in Picture Profiles (`LutMode 0xFF`, `lut_en 0`). The default build therefore applies
**matrix + gamma only**; `SCINETONE_CH_MASK` overrides the stages for diagnosis. A correct LUT route
on this body would be the RefAdr tables FilmSimulations writes. The previous build was validated by emulation only — **its activation is not yet tested on a camera**.
Install at your own risk and keep a charged battery handy to pull for revert. a7R IVA
firmware 1.13 only; do not use on other bodies.
