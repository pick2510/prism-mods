"""Offline Unicorn test of SCineTone.mod (ILCE-7RM4A SMOD v2 colour mod).

Executes the real lifecycle entry scine_life against emulated firmware RAM at VA=0x60000000+PA:
ON must install the hook (patch vtables into CODE, write SHM header + S-Cinetone bank, go ACTIVE);
OFF must restore the original vtables + ec_dir and zero the SHM magic.

Usage: python test_scinetone_mod_unicorn.py BUILD_DIR
"""
import struct, sys
from pathlib import Path
import unicorn as uc
from unicorn import arm_const as A

B = Path(sys.argv[1] if len(sys.argv) > 1 else "build")
mod = (B / "SCineTone.mod").read_bytes()
magic, ver, flags, name, code_size, fnv, bss, on_off, off_off, hooks = struct.unpack_from("<III32s6I", mod)
assert magic == 0x444F4D53 and ver == 2 and name.rstrip(b"\0") == b"S-Cinetone", (hex(magic), ver, name)
assert on_off == off_off and hooks == 0
code = mod[68:68 + code_size]

FW = 0x60000000
SHM_PA, CODE_PA = 0x04780000, 0x04784000
VTA_PA, VTB_PA = 0x04643A88, 0x04643AA8
EC_DIR_VA = 0x64648DC4
ORIG_CAP0, ORIG_LIVE0, ORIG_EC0 = 0x63B3C331, 0x63DF63C5, 0x63EB7BE4
OFF_BANKS = 0x1b8     # offsetof(bionz_cc_shm_t, banks)
OFF_PP_GATE = 0x1510  # offsetof(bionz_cc_shm_t, pp_gate_va), appended at struct end (gcc-verified)
PP_MODE_VA = 0x644E1E10  # a7rm4a pp_mode VA; nonzero => a Picture Profile active
MAGIC = 0x42434353

CODEBASE, STACK, STOP = 0x00010000, 0x20000000, 0x0001C000  # STOP inside the mapped code region
FWBASE, FWSIZE = 0x64600000, 0x00200000

def seed_words(mu, pa, words):
    mu.mem_write(FW + pa, struct.pack("<%dI" % len(words), *words))

def rdw(mu, va, n):
    return list(struct.unpack("<%dI" % n, mu.mem_read(va, 4 * n)))

mu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
mu.mem_map(CODEBASE, 0x10000)
mu.mem_map(STACK - 0x8000, 0x10000)
mu.mem_map(FWBASE, FWSIZE)
mu.mem_write(CODEBASE, code)
mu.mem_write(STOP & ~1, b"\x00\xbf")  # a nop to land on

# Seed stock firmware state.
vt_a = [ORIG_CAP0] + [0x63B30000 + i for i in range(7)]
vt_b = [0x63DF0000 + i for i in range(24)]; vt_b[2] = ORIG_LIVE0
ec = [ORIG_EC0] + [0x63EB0000 + i for i in range(71)]
seed_words(mu, VTA_PA, vt_a)
seed_words(mu, VTB_PA, vt_b)
mu.mem_write(EC_DIR_VA, struct.pack("<72I", *ec))

def call(reason):
    mu.reg_write(A.UC_ARM_REG_SP, STACK)
    mu.reg_write(A.UC_ARM_REG_LR, STOP | 1)
    mu.reg_write(A.UC_ARM_REG_R0, reason)
    mu.emu_start(CODEBASE + on_off | 1, STOP & ~1)

# ---- ON ----
call(1)
hdr = rdw(mu, FW + SHM_PA, 5)
assert hdr[0] == MAGIC, hex(hdr[0])
assert hdr[2] == 1, ("mode not ACTIVE", hdr[2])        # BIONZ_CC_MODE_ACTIVE
bank = mu.mem_read(FW + SHM_PA + OFF_BANKS, 60)
gen, chm, flg = struct.unpack_from("<III", bank, 0)
mat = struct.unpack_from("<9h", bank, 12)
assert gen == 1 and chm == 0xD, (gen, hex(chm))
assert list(mat) == [1023, -94, 95, -37, 1121, -60, 120, -122, 1026], mat
va = rdw(mu, FW + VTA_PA, 8)
assert FW + CODE_PA <= va[0] < FW + CODE_PA + 0x1000, ("vtable not patched into CODE", hex(va[0]))
blob = mu.mem_read(FW + CODE_PA, 4)
assert blob == b"HCCB", blob  # hook blob installed
pp = rdw(mu, FW + SHM_PA + OFF_PP_GATE, 1)
assert pp[0] == PP_MODE_VA, ("pp_gate_va not set to pp_mode VA", hex(pp[0]))
print("ON  ok: magic set, mode=ACTIVE, bank gen=1 ch=0xD matrix=lmat-approx, vtable->CODE, blob=HCCB, "
      "pp_gate_va=0x%08x" % pp[0])

# ---- OFF ----
call(0)
va = rdw(mu, FW + VTA_PA, 8); vb = rdw(mu, FW + VTB_PA, 24)
ecd = rdw(mu, EC_DIR_VA, 1)
hdr = rdw(mu, FW + SHM_PA, 1)
assert va[0] == ORIG_CAP0, hex(va[0])
assert vb[2] == ORIG_LIVE0, hex(vb[2])
assert ecd[0] == ORIG_EC0, hex(ecd[0])
assert hdr[0] == 0, hex(hdr[0])
print("OFF ok: VTable A/B + ec_dir restored to stock, SHM magic zeroed")
print("PASS")
