"""Offline Unicorn test of the PP-gate added to the liro_cc resident hook.

Drives the real gated bionz_cc_post against emulated firmware RAM and checks:
  - gate OPEN   (pp_gate_va set, *gate != 0): bank is applied,
  - gate CLOSED (pp_gate_va set, *gate == 0): bank NOT applied; a live look is restored to stock,
  - gate ABSENT (pp_gate_va == 0): original always-active behaviour (backward compatible).

Run: python test_gate_unicorn.py   (from this directory, with the venv python that has unicorn)
"""
import struct, subprocess, re, sys
from pathlib import Path
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB
from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R1,
                               UC_ARM_REG_R2, UC_ARM_REG_SP)

HERE = Path(__file__).resolve().parent
BIN = HERE / "build" / "bionz_cc_hook.bin"
ELF = HERE / "build" / "bionz_cc_hook.elf"

CODE_BASE = 0x04864000
SHM_BASE = 0x04860000
PARAM2_BASE = 0x04900000
COORD_BASE = 0x04910000
EC_DIR_BASE = 0x04920000
STACK_TOP = 0x04940000
STOP_ADDR = 0x0486FFF0
GATE_VA = 0x04901000  # a spare byte in the param2 map; stands in for a7rm4a pp_mode

OFF_MAGIC, OFF_MODE, OFF_DESC = 0x00, 0x08, 0x14
OFF_ORIG_EC_DIR = OFF_DESC + 28 + 7 * 4 + 11 * 4
OFF_COUNTERS = OFF_ORIG_EC_DIR + 72 * 4
OFF_BANKS = OFF_COUNTERS + 8 * 4          # 0x1b8
OFF_PP_GATE = 0x1510                      # gcc-verified offsetof(pp_gate_va)
BANK_OFF_GEN, BANK_OFF_LIVE_MAT = 0, 30


def syms():
    out = subprocess.check_output(["arm-none-eabi-nm", str(ELF)]).decode()
    d = {}
    for ln in out.splitlines():
        m = re.match(r"([0-9a-fA-F]+)\s+\S+\s+(\S+)", ln)
        if m:
            d[m.group(2)] = int(m.group(1), 16)
    return d


def setup():
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    for base in (0x04860000, 0x04900000, 0x04910000, 0x04920000, 0x04930000):
        uc.mem_map(base, 0x10000)
    uc.mem_write(CODE_BASE, BIN.read_bytes())
    uc.mem_write(STOP_ADDR, b"\x00\xbf\x00\xbf")
    uc.mem_write(SHM_BASE + OFF_MAGIC, struct.pack("<5I", 0x42434353, 1, 1, 0, 1))
    desc = struct.pack("<I10HI", 0x64, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x14, 0x18, 0x36, 0x50, 4, EC_DIR_BASE)
    uc.mem_write(SHM_BASE + OFF_DESC, desc)
    orig_ec = struct.pack("<4I", 0x63001000, 0x63001100, 0x63001200, 0x63001300)
    uc.mem_write(EC_DIR_BASE, orig_ec)
    uc.mem_write(SHM_BASE + OFF_ORIG_EC_DIR, orig_ec)
    uc.mem_write(PARAM2_BASE + 0x64, struct.pack("<I", COORD_BASE))
    uc.mem_write(COORD_BASE + 0x50, struct.pack("<9h", 1024, 0, 0, 0, 1024, 0, 0, 0, 1024))
    uc.mem_write(COORD_BASE + 0x36, struct.pack("<8h", *([0] * 8)))
    uc.mem_write(COORD_BASE + 0x14, struct.pack("<I", 0x11223344))
    # bank 0: MATRIX replace only
    uc.mem_write(SHM_BASE + OFF_BANKS + BANK_OFF_GEN, struct.pack("<3I", 1, 0x01, 0x00))
    uc.mem_write(SHM_BASE + OFF_BANKS + BANK_OFF_LIVE_MAT, struct.pack("<9h", 1536, 0, 0, 0, 1024, 0, 0, 0, 512))
    return uc


def call(uc, addr, r0, r1, r2=0):
    uc.reg_write(UC_ARM_REG_SP, STACK_TOP)
    uc.reg_write(UC_ARM_REG_LR, STOP_ADDR | 1)
    uc.reg_write(UC_ARM_REG_R0, r0)
    uc.reg_write(UC_ARM_REG_R1, r1)
    uc.reg_write(UC_ARM_REG_R2, r2)
    uc.emu_start((CODE_BASE + addr) | 1, STOP_ADDR)


def mat(uc):
    return struct.unpack("<9h", uc.mem_read(COORD_BASE + 0x50, 18))


BANK = (1536, 0, 0, 0, 1024, 0, 0, 0, 512)
STOCK = (1024, 0, 0, 0, 1024, 0, 0, 0, 1024)
S = syms()
post = S["bionz_cc_post"]

# --- gate OPEN: pp_gate_va set, *gate = 1 -> bank applied ---
uc = setup()
uc.mem_write(SHM_BASE + OFF_PP_GATE, struct.pack("<I", GATE_VA))
uc.mem_write(GATE_VA, b"\x01")
call(uc, post, SHM_BASE, PARAM2_BASE, 1)
assert mat(uc) == BANK, ("gate OPEN should apply bank", mat(uc))
print("gate OPEN   (pp_mode=1): bank applied", BANK)

# --- gate CLOSED from start: pp_gate_va set, *gate = 0 -> bank NOT applied ---
uc = setup()
uc.mem_write(SHM_BASE + OFF_PP_GATE, struct.pack("<I", GATE_VA))
uc.mem_write(GATE_VA, b"\x00")
call(uc, post, SHM_BASE, PARAM2_BASE, 1)
assert mat(uc) == STOCK, ("gate CLOSED should leave stock", mat(uc))
print("gate CLOSED  (pp_mode=0): bank NOT applied, stock preserved", STOCK)

# --- transition: apply with gate open, then close -> restored to stock over RESTORE_FRAMES ---
uc = setup()
uc.mem_write(SHM_BASE + OFF_PP_GATE, struct.pack("<I", GATE_VA))
uc.mem_write(GATE_VA, b"\x01")
call(uc, post, SHM_BASE, PARAM2_BASE, 1)
assert mat(uc) == BANK, ("should be applied before close", mat(uc))
uc.mem_write(GATE_VA, b"\x00")  # user switches PP -> Off
for _ in range(3):
    call(uc, post, SHM_BASE, PARAM2_BASE, 1)
assert mat(uc) == STOCK, ("should restore stock after PP Off", mat(uc))
ec0 = struct.unpack("<I", uc.mem_read(EC_DIR_BASE, 4))[0]
assert ec0 == 0x63001000, ("ec_dir should be restored", hex(ec0))
print("transition  (PP on->off): look restored to stock + ec_dir un-redirected")

# --- gate ABSENT: pp_gate_va = 0 -> original always-active behaviour ---
uc = setup()  # leaves pp_gate_va zero
call(uc, post, SHM_BASE, PARAM2_BASE, 1)
assert mat(uc) == BANK, ("pp_gate_va=0 must stay always-active", mat(uc))
print("gate ABSENT (pp_gate_va=0): always-active, bank applied (backward compatible)")

print("PASS")
