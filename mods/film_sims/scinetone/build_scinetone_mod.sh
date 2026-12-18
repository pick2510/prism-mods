#!/bin/bash
# Build S-Cinetone (model, byte-free) as an SMOD v2 relocatable mod for Mod Loader v2
# on the ILCE-7RM4A (a7rm4a_113). Mirrors mods/arri_isp/arrivederci/build_v2_wsl.sh.
#
# Run from a workspace where the AlphaPrism-dev sibling repos are checked out
# (prism-research supplies tools/native_camera/mlv2/mod_v2.ld and tools.research.pack_mod_v2,
# per repos.lock). Usage: build_scinetone_mod.sh OUTPUT_DIR
set -euo pipefail
cd "$(dirname "$0")/../../.."
OUT=${1:?usage: build_scinetone_mod.sh OUTPUT_DIR}
SRC=mods/film_sims/scinetone
CC=${CC:-arm-none-eabi-gcc}      # arm-linux-gnueabi-gcc (softfp) also works; both yield a
PFX=${CC%-gcc}                   # freestanding -nostdlib PIE Thumb payload.
mkdir -p "$OUT"

# The committed scinetone_bank_data.h is the build input (byte-free model look).
# To regenerate it after changing the fits (needs the av-cam firmware input for perm[405]):
#   python3 "$SRC/make_scinetone_data.py" "$SRC/scinetone_bank_data.h" --avcam <path/to/av-cam.bin>

"$CC" -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin \
  -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror \
  -fpie -fvisibility=hidden -I"$SRC" -c "$SRC/scinetone_mod.c" -o "$OUT/scinetone_mod.o"

if "${PFX}-readelf" -rW "$OUT/scinetone_mod.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32)"; then
  echo "absolute relocations: not position-independent" >&2; exit 1
fi

"${PFX}-ld" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/scinetone_mod.o" -o "$OUT/scinetone_mod.elf"

python3 -m tools.research.pack_mod_v2 --elf "$OUT/scinetone_mod.elf" --name "S-Cinetone" \
  --on scine_life --off scine_life --data-symbol SCINETONE_BANK --data-symbol BIONZ_CC_BLOB \
  --out "$OUT/SCineTone.mod"
echo "built $OUT/SCineTone.mod"
