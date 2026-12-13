#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Write minimal, original test ROMs (valid headers and an idle loop, no game content)
for the core smoke test:  python3 Scripts/make-smoke-roms.py OUT_DIR"""
import pathlib, struct, sys
out = pathlib.Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)

# NES: iNES mapper 0, 16 KiB PRG ($8000 JMP $8000), 8 KiB CHR.
prg = bytearray(16384); prg[0:3] = b"\x4c\x00\x80"; prg[0x3FFA:0x4000] = b"\x00\x80" * 3
(out / "smoke.nes").write_bytes(b"NES\x1a\x01\x01\x00\x00" + bytes(8) + prg + bytes(8192))

# Famicom Disk System: one side (fwNES header, no CRCs) with two boot files: code at
# $6000 that blanks rendering and sets the backdrop white, and the vectors at $DFF6
# (reset $6000, NMI/IRQ at an RTI). Boots on any compatible Disk System BIOS.
code = bytes.fromhex("78a9008d00208d0120a93f8d0620a9008d0620a9308d0720a9008d06208d06204c206040")
vectors = (b"\x23\x60" * 3) + b"\x00\x60" + b"\x23\x60"
def fds_file(number, name, address, data):
    return (bytes([3, number, 0]) + name.ljust(8).encode() + struct.pack("<HH", address, len(data)) + b"\x00"
            + b"\x04" + data)
side = (b"\x01*NINTENDO-HVC*" + bytes([0]) + b"SMK " + bytes([0, 0, 0, 0, 0, 0]) + b"\xff" * 5
        + bytes([0x61, 0x01, 0x01, 0x49, 0x61, 0x00, 0x00, 0x02]) + bytes(5)
        + bytes([0x61, 0x01, 0x01, 0x00, 0x80, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00]))
assert len(side) == 56
side += b"\x02\x02" + fds_file(0, "SMOKE", 0x6000, code) + fds_file(1, "VECTORS", 0xDFF6, vectors)
(out / "smoke.fds").write_bytes(b"FDS\x1a\x01" + bytes(11) + side.ljust(65500, b"\x00"))

# Game Boy: 32 KiB, entry jumps to an idle loop, header checksum set.
gb = bytearray(32768); gb[0x100:0x104] = b"\x00\xc3\x50\x01"; gb[0x150:0x152] = b"\x18\xfe"
gb[0x134:0x13d] = b"SMOKETEST"; gb[0x147] = 0; gb[0x148] = 0; gb[0x149] = 0
gb[0x14D] = (-sum(gb[0x134:0x14D]) - 25) & 0xFF
(out / "smoke.gb").write_bytes(gb)

# SNES: 32 KiB LoROM, BRA -2 at reset, internal header with checksum pair.
sfc = bytearray(32768); sfc[0:2] = b"\x80\xfe"
sfc[0x7FC0:0x7FD5] = b"SMOKE TEST           "; sfc[0x7FD5] = 0x20; sfc[0x7FD7] = 0x08; sfc[0x7FD9] = 0x01
sfc[0x7FFC:0x7FFE] = b"\x00\x80"; sfc[0x7FEA:0x7FEC] = b"\x00\x80"
checksum = (sum(sfc) + 0x1FE) & 0xFFFF
sfc[0x7FDC:0x7FE0] = struct.pack("<HH", checksum ^ 0xFFFF, checksum)
(out / "smoke.sfc").write_bytes(sfc)

# Mega Drive: 128 KiB, vectors to $200 (BRA.S -2), SEGA header.
md = bytearray(131072); md[0:8] = struct.pack(">II", 0x00FFFE00, 0x00000200)
md[0x100:0x110] = b"SEGA MEGA DRIVE "; md[0x1A0:0x1A8] = struct.pack(">II", 0, len(md) - 1)
md[0x200:0x202] = b"\x60\xfe"
(out / "smoke.md").write_bytes(md)

# Master System: 32 KiB, JR -2 at reset, TMR SEGA header (export, 32 KiB).
sms = bytearray(32768); sms[0:2] = b"\x18\xfe"; sms[0x7FF0:0x7FF8] = b"TMR SEGA"; sms[0x7FFF] = 0x4C
(out / "smoke.sms").write_bytes(sms)
# Game Gear: the same, with the Game Gear international region code.
gg = bytearray(sms); gg[0x7FFF] = 0x7C
(out / "smoke.gg").write_bytes(gg)

# Atari 2600: 4 KiB, JMP $F000, vectors.
a26 = bytearray(4096); a26[0:3] = b"\x4c\x00\xf0"; a26[0xFFC:0x1000] = b"\x00\xf0\x00\xf0"
(out / "smoke.a26").write_bytes(a26)

# PC Engine: 8 KiB bank mapped at $E000, JMP $E000, reset vector.
pce = bytearray(8192); pce[0:3] = b"\x4c\x00\xe0"; pce[0x1FFE:0x2000] = b"\x00\xe0"
(out / "smoke.pce").write_bytes(pce)
# Nintendo 64: big-endian (.z64) header. The boot stage a cartridge carries at 0x40
# (run from RSP DMEM by the emulated boot ROM) is our own, not Nintendo's: it sets the
# VI interrupt and sync lines (525, NTSC) so frames are paced, then idles. Entry
# 0x80000400 also idles, for emulators that skip the stage.
n64 = bytearray(0x1000 + 0x100000)
n64[0:16] = struct.pack(">IIII", 0x80371240, 0x0000000F, 0x80000400, 0x00001444)
n64[0x20:0x34] = b"SMOKE TEST".ljust(20)
n64[0x3B:0x40] = b"NSTE\x00"
n64[0x40:0x5C] = struct.pack(">7I",
    0x3C08A440,  # lui  t0, 0xA440        VI registers
    0x34090002,  # ori  t1, zero, 2
    0xAD09000C,  # sw   t1, 0x0C(t0)      VI_V_INTR
    0x3409020D,  # ori  t1, zero, 525
    0xAD090018,  # sw   t1, 0x18(t0)      VI_V_SYNC
    0x1000FFFF,  # b    .
    0)           # nop
n64[0x1000:0x1008] = struct.pack(">II", 0x08000100, 0)
(out / "smoke.z64").write_bytes(n64)

# Atari 5200: 32 KiB cart at $4000, JMP $4000; $BFFD=$FF skips the title, $BFFE start.
a52 = bytearray(32768); a52[0:3] = b"\x4c\x00\x40"; a52[0x7FFD:0x8000] = b"\xff\x00\x40"
(out / "smoke.a52").write_bytes(a52)
# Atari 8-bit: a binary load file, JMP $2000 at $2000 and RUNAD pointing there.
(out / "smoke.xex").write_bytes(b"\xff\xff\x00\x20\x02\x20\x4c\x00\x20\xe0\x02\xe1\x02\x00\x20")
# Jaguar: 1 MiB cart, entry $802000 in the universal header at $404, BRA.S -2 there.
j64 = bytearray(1048576); j64[0x404:0x408] = struct.pack(">I", 0x802000); j64[0x2000:0x2002] = b"\x60\xfe"
(out / "smoke.j64").write_bytes(j64)
# Watara Supervision: 32 KiB, the last 16 KiB fixed at $C000: JMP $C000 and the vectors.
sv = bytearray(32768); sv[0x4000:0x4003] = b"\x4c\x00\xc0"; sv[0x7FFA:0x8000] = b"\x00\xc0" * 3
(out / "smoke.sv").write_bytes(sv)
# ColecoVision: 8 KiB cart, 55 AA header (no title screen), start $8024: JR -2.
col = bytearray(8192); col[0:2] = b"\x55\xaa"; col[0x0A:0x0C] = b"\x24\x80"; col[0x24:0x26] = b"\x18\xfe"
(out / "smoke.col").write_bytes(col)
# Odyssey 2 (2 KiB), Intellivision (8 KiB) and Vectrex (4 KiB) carts: blank; the stand-in
# system ROMs below never jump to them.
(out / "smoke.o2").write_bytes(bytes(2048))
(out / "smoke.int").write_bytes(bytes(8192))
(out / "smoke.vec").write_bytes(bytes(4096))

# Stand-in system ROMs (our own idle loops, not the consoles' firmware) under the names
# the engines open, one folder per core, so the BIOS-only cores boot in the smoke test.
def system_file(core, name, data):
    folder = out / "system" / core; folder.mkdir(parents=True, exist_ok=True)
    (folder / name).write_bytes(data)
system_file("o2em", "o2rom.bin", b"\x04\x00".ljust(1024, b"\x00"))          # 8048: JMP 0
system_file("gearcoleco", "coleco.rom", b"\x18\xfe".ljust(8192, b"\x00"))   # Z80: JR -2
# CP1610 Executive at $1000 (16-bit big-endian words): B $1000 (backwards, displacement 1).
system_file("freeintv", "exec.bin", b"\x02\x20\x00\x01".ljust(8192, b"\x00"))
system_file("freeintv", "grom.bin", bytes(2048))
vectrex = bytearray(8192); vectrex[0:2] = b"\x20\xfe"; vectrex[0x1FF2:0x2000] = b"\xe0\x00" * 7
system_file("vecx", "vectrex.bin", vectrex)                                  # 6809: BRA -2

# Nintendo DS: homebrew header (game code ####), direct-booted. ARM9 at 0x02000000 puts
# engine A on the top screen, turns its display on and paints the backdrop red, then
# B .; ARM7 at 0x02380000 is B . alone. Header CRC-16 (MODBUS) at 0x15E.
arm9 = struct.pack("<13I",
    0xE59F0020,  # ldr r0, =0x04000304 (POWCNT1)
    0xE59F1020,  # ldr r1, =0x8003 (LCDs, 2D engine A, A on the top screen)
    0xE5801000,  # str r1, [r0]
    0xE3A00301,  # mov r0, #0x04000000 (DISPCNT A)
    0xE3A01801,  # mov r1, #0x10000 (graphics display, no layers: backdrop)
    0xE5801000,  # str r1, [r0]
    0xE3A00405,  # mov r0, #0x05000000 (BG palette 0 = backdrop)
    0xE59F100C,  # ldr r1, =0x001F (red)
    0xE1C010B0,  # strh r1, [r0]
    0xEAFFFFFE,  # b .
    0x04000304, 0x00008003, 0x0000001F)
nds = bytearray(8192)
nds[0:12] = b"OPENLATOR".ljust(12, b"\0"); nds[0x0C:0x12] = b"####00"
nds[0x20:0x40] = struct.pack("<8I", 0x200, 0x02000000, 0x02000000, 0x200,
                             0x400, 0x02380000, 0x02380000, 0x200)
nds[0x80:0x88] = struct.pack("<II", 0x600, 0x4000)
nds[0x200:0x200 + len(arm9)] = arm9
nds[0x400:0x404] = struct.pack("<I", 0xEAFFFFFE)
crc = 0xFFFF
for byte in nds[:0x15E]:
    crc ^= byte
    for _ in range(8):
        crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
nds[0x15E:0x160] = struct.pack("<H", crc)
(out / "smoke.nds").write_bytes(nds)

# Saturn: a blank single-track data disc (the stand-in BIOS below never reads it).
(out / "smoke.bin").write_bytes(bytes(2048 * 300))
(out / "smoke.cue").write_text('FILE "smoke.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n')
# Saturn stand-in BIOS, 512 KiB big-endian SH-2: reset PC $100, SP $06100000; BRA . at $100.
saturn = bytearray(524288); saturn[0:8] = struct.pack(">II", 0x100, 0x06100000)
saturn[0x100:0x104] = b"\xaf\xfe\x00\x09"                                       # bra . ; nop
system_file("mednafen_saturn", "sega_101.bin", saturn)
system_file("mednafen_saturn", "mpr-17933.bin", saturn)
print("roms written")
