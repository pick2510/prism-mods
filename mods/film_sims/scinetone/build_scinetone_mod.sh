#!/bin/bash
# Build S-Cinetone (model, byte-free) as an SMOD v2 relocatable mod for Mod Loader v2
# on the ILCE-7RM4A (a7rm4a_113). Mirrors mods/arri_isp/arrivederci/build_v2_wsl.sh.
#
# Diagnostic: SCINETONE_CH_MASK=<n> overrides the applied stages (1 matrix, 4 gamma, 8 3D LUT;
# default 0x5 = matrix + gamma). Example: SCINETONE_CH_MASK=4 build_scinetone_mod.sh OUT (gamma only).
# Run from a workspace where the AlphaPrism-dev sibling repos are checked out
# (prism-research supplies tools/native_camera/mlv2/mod_v2.ld and tools.research.pack_mod_v2,
# per repos.lock). Usage: build_scinetone_mod.sh OUTPUT_DIR
set -euo pipefail
cd "$(dirname "$0")/../../.."
OUT=${1:?usage: build_scinetone_mod.sh OUTPUT_DIR}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
# prism-research supplies the linker script and the packer: PRISM_RESEARCH_ROOT, else the sibling checkout.
RES=${PRISM_RESEARCH_ROOT:-$(pwd)/../prism-research}
[ -f "$RES/tools/native_camera/mlv2/mod_v2.ld" ] || {
  echo "prism-research not found at $RES: set PRISM_RESEARCH_ROOT to its checkout" >&2; exit 2; }
SRC=mods/film_sims/scinetone
CC=${CC:-arm-none-eabi-gcc}      # arm-linux-gnueabi-gcc (softfp) also works; both yield a
PFX=${CC%-gcc}                   # freestanding -nostdlib PIE Thumb payload.
mkdir -p "$OUT"

# The committed scinetone_bank_data.h is the build input (byte-free model look).
# To regenerate it after changing the fits (needs the av-cam firmware input for perm[405]):
#   python3 "$SRC/make_scinetone_data.py" "$SRC/scinetone_bank_data.h" --avcam <path/to/av-cam.bin>

"$CC" -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -mgeneral-regs-only -Os -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns \
  -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror \
  -fpie -fvisibility=hidden ${SCINETONE_CH_MASK:+-DSCINETONE_CH_MASK=$SCINETONE_CH_MASK} \
  -I"$SRC" -c "$SRC/scinetone_mod.c" -o "$OUT/scinetone_mod.o"

# No NEON/VFP in the lifecycle code (same guard as build_blob.sh): -mgeneral-regs-only above.
if "${PFX}-objdump" -d --no-addresses --no-show-raw-insn "$OUT/scinetone_mod.o" |
    grep -E $'\t(vld[1-4]|vst[1-4]|vdup|vmov|vorr|veor|vadd|vstr|vldr|vpush|vpop)|[[:space:],{]q[0-9]+\b'; then
  echo "NEON/VFP instruction in scinetone_mod.o" >&2; exit 1
fi

if "${PFX}-readelf" -rW "$OUT/scinetone_mod.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32)"; then
  echo "absolute relocations: not position-independent" >&2; exit 1
fi

"${PFX}-ld" --build-id=none -T "$RES/tools/native_camera/mlv2/mod_v2.ld" "$OUT/scinetone_mod.o" -o "$OUT/scinetone_mod.elf"

(cd "$RES" && python3 -m tools.research.pack_mod_v2 --elf "$OUT/scinetone_mod.elf" --name "S-Cinetone" \
  --on scine_life --off scine_life --data-symbol SCINETONE_BANK --data-symbol BIONZ_CC_BLOB \
  --out "$OUT/SCineTone.mod")
echo "built $OUT/SCineTone.mod"
