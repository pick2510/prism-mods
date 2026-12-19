#!/usr/bin/env python3
"""Generate scinetone_bank_data.h for the S-Cinetone liro_cc colour mod (ILCE-7RM4A).

Byte-free MODEL build: the look is reconstructed from committable analytic fits
(no Sony firmware look bytes), mirroring mods/arri_isp/arrivederci/make_data.py.

  gamma  <- scinetone_gamma_fit.json  (8-param monotone saturating fit of row 39)
            evaluated at the structural EC 96-knot grid (scinetone_gamma_grid.json),
            emitted as a native a7R IVA u32 EC record (16-bit scale, record-31 grid metadata)
  3D LUT <- scinetone_lut_fit.json     (225-coeff degree-4 per-luma polynomial)
  matrix <- single-3x3 approximation of the a7R V 16-axis hue matrix (Lmat index 1,
            base illuminant set; prism-research E2000003). Q10, rows sum 1024. The
            earlier slot m=15 matrix was retracted (E2000003).

The hardware LUT packing permutation perm[405] is read from the a7R IVA av-cam
firmware input (verified identity in AlphaPrism-dev/devices); set PRISM_AVCAM or
pass --avcam. It is a structural interleave order, not look content, and is not
committed. The generated header is committed so the mod builds without it.

Usage: make_scinetone_data.py OUTPUT.h [--avcam PATH]
Dependencies: Python stdlib only (math, json, struct).
"""
import json, struct, math, os, sys, pathlib

HERE = pathlib.Path(__file__).resolve().parent
PERM_OFF = 0x91b604
MATRIX_LMAT_APPROX = [1023, -94, 95, -37, 1121, -60, 120, -122, 1026]
EXPONENTS = (3, 3, 4, 4, 3, 3, 3, 4, 3)
METADATA = tuple(EXPONENTS[i] for i in (1, 0, 3, 2, 5, 4, 7, 6, 8))
CH_MATRIX, CH_GAMMA96, CH_LUT3D = 1, 4, 8

def load_perm(avcam):
    if not avcam or not os.path.exists(avcam):
        sys.exit("error: av-cam firmware input not found. Set PRISM_AVCAM or pass --avcam PATH\n"
                 "       (ILCE-7RM4A av-cam.bin; verified identity in AlphaPrism-dev/devices).")
    with open(avcam, "rb") as f:
        f.seek(PERM_OFF); perm = struct.unpack("<405H", f.read(405 * 2))
    assert sorted(perm) == list(range(405)), "perm at 0x91b604 is not a permutation of 0..404"
    return perm

def gamma_fit(fitspec):
    ymax, xclip, terms = fitspec["ymax"], fitspec["x_clip"], fitspec["terms"]
    def f(x):
        if x >= xclip:
            return ymax
        t = sum(tm["a"] * (1.0 - math.exp(-((max(x, 0.0) / tm["s"]) ** tm["p"]))) for tm in terms)
        return min(max(ymax * t, 0.0), ymax)
    return f

def build_gamma(fitspec, grid):
    f = gamma_fit(fitspec)
    g16 = [min(int(round(f(x) * 65536)), 65472) for x in grid]
    g10 = [max(0, min(1023, int(round(v / 64)))) for v in g16]
    return g16, g10

def build_refadr(lutspec):
    terms, co = lutspec["term_order_ij"], lutspec["coeffs"]
    planes = {"dY": [0] * 405, "dCb": [0] * 405, "dCr": [0] * 405}
    clipped = 0
    for ch, dst in planes.items():
        for L in range(5):
            c = co[ch][L]
            for iCb in range(9):
                for iCr in range(9):
                    cb, cr = iCb - 4, iCr - 4
                    v = int(round(sum(c[k] * (cb ** i) * (cr ** j) for k, (i, j) in enumerate(terms))))
                    if v < -64 or v > 63:
                        v = max(-64, min(63, v)); clipped += 1
                    dst[81 * L + 9 * iCb + iCr] = v & 0xFF
    return planes["dY"] + planes["dCb"] + planes["dCr"], clipped

def pack_lut(refadr, perm):
    def s8(b): return b - 256 if b >= 128 else b
    hw = [0] * 405
    for n in range(405):
        y, cb, cr = s8(refadr[n]), s8(refadr[405 + n]), s8(refadr[810 + n])
        hw[perm[n]] = ((y & 0x7F) << 16) | ((cb & 0x7F) << 8) | (cr & 0x7F)
    return hw

# ILCE-7RM4A EC records are u32 (E0894: ec_is_u16 = false), 109 words = 436 B:
#   y[96] on the 16-bit scale (stock whites 51392..65504), exps[9], bit_depth = 10,
#   tail[3] = (record id, variant, mode).
# The curve is resampled onto the record-31 (S-Log3) knot grid (E2000001), so the record carries
# record 31's structural grid metadata. Checked against av-cam when it is given (check_rec31).
# The 10-bit u16 record of other bodies (2 x 218 B) was wrong here: read as u32 it overflows
# (first word 0 | 11 << 16) and the tone curve wraps; first hardware movie run, 2026-12-19.
REC31_PA, AVCAM_PA_BASE = 0x03EB41FC, 0x035C6000
REC31_EXPS = (3, 3, 4, 4, 3, 3, 3, 4, 3)
REC31_TAIL = (31, 0, 1)

def check_rec31(avcam):
    with open(avcam, "rb") as f:
        f.seek(REC31_PA - AVCAM_PA_BASE); w = struct.unpack("<109I", f.read(436))
    assert w[96:105] == REC31_EXPS and w[105] == 10 and w[106:109] == REC31_TAIL, w[96:109]

def build_ec_u32(g16):
    assert all(0 <= v <= 65535 for v in g16) and all(g16[i] <= g16[i + 1] for i in range(95))
    ec = struct.pack("<96I", *g16) + struct.pack("<9I", *REC31_EXPS) + struct.pack("<I", 10)
    ec += struct.pack("<3I", *REC31_TAIL)
    assert len(ec) == 436  # occupies the bank's ec_sub0 + ec_sub1 (2 x 218 B), 4-aligned
    return ec

def build_bank(mat, hw, g16):
    ec = build_ec_u32(g16)
    # Default stages: matrix + gamma. On the ILCE-7RM4A, Picture Profiles run with the CC 3D LUT off
    # (stock cc_out LutMode 0xFF, lut_en 0, E0894 QEMU dumps); forcing it on with the liro_cc
    # fields gave a strong magenta cast on hardware (2026-12-19). The LUT stays in the bank and can
    # be re-enabled for diagnosis with SCINETONE_CH_MASK=13 (build_scinetone_mod.sh).
    b = struct.pack("<III", 0, CH_MATRIX | CH_GAMMA96, 0)
    b += struct.pack("<9h", *mat) + struct.pack("<9h", *mat)
    b += struct.pack("<8h", *([0] * 8)) + struct.pack("<8h", *([0] * 8))
    b += struct.pack("<4B", 0, 0, 0, 0) + struct.pack("<405I", *hw)
    assert len(b) % 4 == 0
    b += ec
    assert len(b) == 2140, len(b)
    return b

def emit_header(bank):
    out = ["/* Generated by make_scinetone_data.py from the committable S-Cinetone model",
           " * (8-param gamma fit + 225-coeff degree-4 LUT fit + Lmat-approx matrix). NO firmware",
           " * look bytes. Regenerate: make_scinetone_data.py scinetone_bank_data.h --avcam <av-cam.bin> */",
           "#ifndef SCINETONE_BANK_DATA_H", "#define SCINETONE_BANK_DATA_H", "#include <stdint.h>",
           "#define SCINETONE_BANK_SIZE 2140u", "static const uint8_t SCINETONE_BANK[2140] = {"]
    for i in range(0, 2140, 16):
        out.append("  " + ",".join("0x%02x" % x for x in bank[i:i + 16]) + ",")
    out += ["};", "#endif", ""]
    return "\n".join(out)

def main():
    args = sys.argv[1:]
    avcam = os.environ.get("PRISM_AVCAM")
    if "--avcam" in args:
        i = args.index("--avcam"); avcam = args[i + 1]; del args[i:i + 2]
    if not args:
        sys.exit("usage: make_scinetone_data.py OUTPUT.h [--avcam PATH]")
    outpath = args[0]
    gfit = json.load(open(HERE / "scinetone_gamma_fit.json"))
    lfit = json.load(open(HERE / "scinetone_lut_fit.json"))
    grid = json.load(open(HERE / "scinetone_gamma_grid.json"))["x"]
    perm = load_perm(avcam)
    check_rec31(avcam)
    g16, g10 = build_gamma(gfit, grid)
    refadr, clipped = build_refadr(lfit)
    hw = pack_lut(refadr, perm)
    bank = build_bank(MATRIX_LMAT_APPROX, hw, g16)
    pathlib.Path(outpath).write_text(emit_header(bank))
    print(f"wrote {outpath}  (2140 B bank)")
    print(f"  matrix Lmat-approx rows sum {[sum(MATRIX_LMAT_APPROX[i:i+3]) for i in (0,3,6)]}; "
          f"gamma u32 white={g16[-1]} active={sum(1 for i in range(1,96) if g16[i]!=g16[i-1])+1}; "
          f"LUT nonzero_hw={sum(1 for w in hw if w)} clamped={clipped}/1215")

if __name__ == "__main__":
    main()
