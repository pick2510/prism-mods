"""Offline Unicorn test of SCineTone.mod (ILCE-7RM4A SMOD v2 colour mod).

Executes the real lifecycle entry scine_life with Linux syscalls emulated: /dev/mem open + one-page
mmap2/munmap over an emulated physical RAM, the log file, nanosleep. The RTOS-side window
VA 0x60000000+PA is deliberately NOT mapped: im.elf cannot reach it, and a mod that dereferences it
directly (the first hardware run, 2026-12-19) must fail this test instead of rebooting a camera.

Cases:
  1. ON over a boot-fill window: hook installed (vtables -> CODE thunks, SHM header + S-Cinetone bank,
     ACTIVE, pp gate), every access through /dev/mem.
  2. OFF: vtables + ec_dir restored to stock, SHM magic zeroed.
  3. ON again (same boot): the window holds our code -> accepted ("win-ours").
  4. ON over a window holding foreign data: refused, nothing written to the vtables.
  5. ON with a non-stock vtable signature: refused, nothing written.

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
EC_DIR_PA = 0x04648DC4
ORIG_CAP0, ORIG_LIVE0, ORIG_EC0 = 0x63B3C331, 0x63DF63C5, 0x63EB7BE4
OFF_BANKS = 0x1b8     # offsetof(bionz_cc_shm_t, banks)
OFF_PP_GATE = 0x1510  # offsetof(bionz_cc_shm_t, pp_gate_va)
PP_MODE_VA = 0x644E1E10
MAGIC = 0x42434353

CODEBASE, STACK, STOP = 0x00010000, 0x20000000, 0x0001F000
# Emulated physical RAM: PA p is reachable only through mmap2 of /dev/mem, which returns a
# per-call alias page in MAPPOOL (copy-in on map, copy-back on munmap).
PHYS_LO, PHYS_HI = 0x04600000, 0x04800000
MAPPOOL, MAPPOOL_SIZE = 0x30000000, 0x00400000
FD_MEM, FD_LOG = 3, 4
O_RDWR_SYNC = 0x101002


class Cam:
    def __init__(self, window_word=0xAAAAAAAA):
        self.phys = bytearray(PHYS_HI - PHYS_LO)
        self.maps = {}
        self.next_map = MAPPOOL
        self.log = b""
        self.m = m = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        m.mem_map(CODEBASE, 0x10000)
        m.mem_map(STACK - 0x10000, 0x20000)
        m.mem_map(MAPPOOL, MAPPOOL_SIZE)
        m.mem_write(CODEBASE, code)
        m.mem_write(STOP & ~1, b"\x00\xbf")
        m.hook_add(uc.UC_HOOK_INTR, self._intr)
        # Kit window + 64 KiB guards and the cold-stride span above: boot fill (or test data).
        lo, hi = SHM_PA - 0x10000, CODE_PA + 0x1000 + 0x20000
        self.phys[lo - PHYS_LO:hi - PHYS_LO] = struct.pack("<I", window_word) * ((hi - lo) // 4)
        # Stock firmware state.
        vt_a = [ORIG_CAP0] + [0x63B30000 + 2 * i + 1 for i in range(7)]
        vt_b = [0x63DF0000 + 2 * i + 1 for i in range(24)]
        vt_b[2] = ORIG_LIVE0
        # Real CC_MonLV tables share one function across these slots (cf. the 7M3 stock table);
        # the OFF path restores each duplicate to its class's saved original.
        for dup, src in ((5, 4), (7, 4), (21, 4), (9, 8), (18, 10), (19, 3)):
            vt_b[dup] = vt_b[src]
        ec = [ORIG_EC0] + [0x63EB0000 + 4 * i for i in range(71)]
        self.stock_a, self.stock_b, self.stock_ec = vt_a, vt_b, ec
        self.pw(VTA_PA, vt_a)
        self.pw(VTB_PA, vt_b)
        self.pw(EC_DIR_PA, ec)

    def pw(self, pa, words):
        self.phys[pa - PHYS_LO:pa - PHYS_LO + 4 * len(words)] = struct.pack("<%dI" % len(words), *words)

    def pr(self, pa, n):
        return list(struct.unpack_from("<%dI" % n, self.phys, pa - PHYS_LO))

    def cstr(self, va):
        return bytes(self.m.mem_read(va, 64)).split(b"\0", 1)[0].decode()

    def _intr(self, mu, intno, _):
        assert intno == 2, intno  # svc
        r = lambda i: mu.reg_read(getattr(A, "UC_ARM_REG_R%d" % i))
        nr = r(7)
        if nr == 5:  # open
            path = self.cstr(r(0))
            if path == "/dev/mem":
                assert r(1) == O_RDWR_SYNC, hex(r(1))
                ret = FD_MEM
            elif path == "/tmp_bt/mods/scinetone.log":
                ret = FD_LOG
            else:
                raise AssertionError("unexpected open " + path)
        elif nr == 4:  # write
            assert r(0) == FD_LOG
            self.log += bytes(mu.mem_read(r(1), r(2)))
            ret = r(2)
        elif nr == 6:  # close
            ret = 0
        elif nr == 192:  # mmap2(addr, len, prot, flags, fd, pgoff)
            assert r(1) == 4096 and r(3) == 1 and r(4) == FD_MEM, (r(1), r(3), r(4))
            pa = r(5) << 12
            assert PHYS_LO <= pa < PHYS_HI, hex(pa)
            va = self.next_map
            self.next_map = MAPPOOL + ((self.next_map - MAPPOOL + 0x1000) % MAPPOOL_SIZE)
            mu.mem_write(va, bytes(self.phys[pa - PHYS_LO:pa - PHYS_LO + 4096]))
            self.maps[va] = (pa, r(2) & 2)
            ret = va
        elif nr == 91:  # munmap
            pa, writable = self.maps.pop(r(0))
            if writable:
                self.phys[pa - PHYS_LO:pa - PHYS_LO + 4096] = bytes(mu.mem_read(r(0), 4096))
            ret = 0
        elif nr == 162:  # nanosleep
            ret = 0
        else:
            raise AssertionError("unexpected syscall %d" % nr)
        mu.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)

    def call(self, reason):
        m = self.m
        m.reg_write(A.UC_ARM_REG_SP, STACK)
        m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        m.reg_write(A.UC_ARM_REG_R0, reason)
        m.emu_start(CODEBASE + on_off | 1, STOP & ~1)  # faults if 0x6xxxxxxx is touched
        assert not self.maps, "leaked /dev/mem mappings"
        return m.reg_read(A.UC_ARM_REG_R0)

    def tags(self):
        return [l.split()[1] for l in self.log.decode().splitlines()]


# ---- 1. ON over boot fill ----
cam = Cam()
assert cam.call(1) == 0, cam.log
hdr = cam.pr(SHM_PA, 5)
assert hdr[0] == MAGIC and hdr[2] == 1, [hex(x) for x in hdr]
o = SHM_PA - PHYS_LO + OFF_BANKS
gen, chm, flg = struct.unpack_from("<III", cam.phys, o)
mat = struct.unpack_from("<9h", cam.phys, o + 12)
assert gen == 1 and chm == 0x5, (gen, hex(chm))  # matrix + gamma; 3D LUT off by default
assert list(mat) == [1023, -94, 95, -37, 1121, -60, 120, -122, 1026], mat
# EC record: native ILCE-7RM4A u32 layout (E0894), not the 10-bit u16 record of other bodies.
ec = struct.unpack_from("<109I", cam.phys, o + 1704)
assert all(ec[i] <= ec[i + 1] for i in range(95)) and ec[95] <= 65535 and ec[95] > 32768, ec[:96]
assert ec[96:105] == (3, 3, 4, 4, 3, 3, 3, 4, 3) and ec[105] == 10 and ec[106:] == (31, 0, 1), ec[96:]
va = cam.pr(VTA_PA, 8)
assert FW + CODE_PA <= va[0] < FW + CODE_PA + 0x1000, hex(va[0])
assert cam.pr(VTB_PA, 24)[2] != ORIG_LIVE0
assert bytes(cam.phys[CODE_PA - PHYS_LO:CODE_PA - PHYS_LO + 4]) == b"HCCB"
assert cam.pr(CODE_PA + 8, 2) == [FW + CODE_PA, FW + SHM_PA]
assert cam.pr(SHM_PA + OFF_PP_GATE, 1)[0] == PP_MODE_VA
assert "win-fill" in cam.tags() and cam.tags()[-1] == "on-ok", cam.log
print("ON    ok: /dev/mem only; magic, ACTIVE, bank gen=1 ch=0x5 lmat-approx, EC u32 16-bit, vtables->CODE, "
      "blob=HCCB, pp_gate_va=0x%08x" % PP_MODE_VA)

# ---- 2. OFF ----
assert cam.call(0) == 0, cam.log
assert cam.pr(VTA_PA, 8) == cam.stock_a and cam.pr(VTB_PA, 24) == cam.stock_b
assert cam.pr(EC_DIR_PA, 72) == cam.stock_ec
assert cam.pr(SHM_PA, 1)[0] == 0
assert cam.tags()[-1] == "off-ok", cam.log
print("OFF   ok: VTable A/B + ec_dir restored to stock, SHM magic zeroed")

# ---- 3. ON again, same boot ----
assert cam.call(1) == 0, cam.log
assert "win-ours" in cam.tags() and cam.tags()[-1] == "on-ok", cam.log
assert cam.call(0) == 0
print("RE-ON ok: window holding our code accepted, OFF again clean")

# ---- 4. busy window ----
cam = Cam(window_word=0x12345678)
assert cam.call(1) != 0
assert cam.pr(VTA_PA, 8) == cam.stock_a and cam.pr(VTB_PA, 24) == cam.stock_b
assert cam.pr(SHM_PA, 1)[0] == 0x12345678
assert cam.tags()[-1] == "refuse-busy", cam.log
print("BUSY  ok: foreign data in the kit window -> refused, nothing written")

# ---- 5. wrong signature ----
cam = Cam()
cam.pw(VTA_PA, [0x63B3C333])
assert cam.call(1) != 0
assert cam.pr(VTB_PA, 24) == cam.stock_b and cam.pr(SHM_PA, 1)[0] == 0xAAAAAAAA
assert cam.tags()[-1] == "refuse-sig", cam.log
print("SIG   ok: non-stock vtable -> refused, nothing written")
print("PASS")
