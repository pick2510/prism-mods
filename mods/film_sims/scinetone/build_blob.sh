#!/usr/bin/env bash
# Build the PP-gated liro_cc resident blob and regenerate bionz_cc_blob.h (committed format).
# Freestanding Thumb-2; arm-none-eabi stands in for arm-linux-gnueabi for a -nostdlib blob.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$HERE/build"
mkdir -p "$OUT"
CC=arm-none-eabi-gcc
CFLAGS="-mthumb -mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin -nostdlib"

"$CC" $CFLAGS -Wall -Wextra -Werror -fpie -I"$HERE" -c "$HERE/bionz_cc_hook.c" -o "$OUT/bionz_cc_hook.o"
"$CC" $CFLAGS -c "$HERE/bionz_cc_trampoline.S" -o "$OUT/bionz_cc_trampoline.o"
arm-none-eabi-ld -Ttext=0x0 -e _start "$OUT/bionz_cc_trampoline.o" "$OUT/bionz_cc_hook.o" -o "$OUT/bionz_cc_hook.elf"
arm-none-eabi-objcopy -O binary "$OUT/bionz_cc_hook.elf" "$OUT/bionz_cc_hook.bin"

# Reject NEON/Advanced-SIMD (same guard as build_wsl.sh).
dis=$(arm-none-eabi-objdump -d --no-addresses --no-show-raw-insn "$OUT/bionz_cc_hook.elf")
if grep -E $'\t(vld[1-4]|vst[1-4]|vdup|vmov\.i|vorr|veor|vadd\.i)|[[:space:],{]q[0-9]+|[[:space:],{]d(1[6-9]|2[0-9]|3[01])\b' <<< "$dis"; then
  echo "NEON instruction in blob" >&2; exit 1
fi

python3 - "$OUT/bionz_cc_hook.bin" "$OUT/bionz_cc_hook.elf" "$HERE/bionz_cc_blob.h" <<'PY'
import sys, subprocess, re
binp, elfp, outp = sys.argv[1:4]
blob = open(binp, "rb").read()
nm = subprocess.check_output(["arm-none-eabi-nm", elfp]).decode()
syms = {}
for line in nm.splitlines():
    m = re.match(r"([0-9a-fA-F]+)\s+\S+\s+(\S+)", line)
    if m: syms[m.group(2)] = int(m.group(1), 16)
cap0 = syms["cap_thunk_0"]; cap1 = syms["cap_thunk_1"]; live0 = syms["live_thunk_0"]
stride = cap1 - cap0
assert stride == live0 - syms.get("live_thunk_0", live0) or stride > 0
lines = [
    "#ifndef BIONZ_CC_BLOB_H", "#define BIONZ_CC_BLOB_H", "#include <stdint.h>",
    f"#define BIONZ_CC_BLOB_SIZE {len(blob)}u",
    f"#define BIONZ_CC_CAP_THUNK0_OFF 0x{cap0:x}u",
    f"#define BIONZ_CC_LIVE_THUNK0_OFF 0x{live0:x}u",
    f"#define BIONZ_CC_THUNK_STRIDE {stride}u",
    f"static const uint8_t BIONZ_CC_BLOB[{len(blob)}] = {{ "
    + ", ".join(f"0x{b:02x}" for b in blob) + " };",
    "#endif", "",
]
open(outp, "w").write("\n".join(lines))
print(f"blob {len(blob)} B  cap0=0x{cap0:x} live0=0x{live0:x} stride={stride}")
PY
echo "wrote $HERE/bionz_cc_blob.h"
