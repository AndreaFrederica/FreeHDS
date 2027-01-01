"""Trace SPI1 access up to the Stage 1 entry, using the actual linked Stage 0."""
from pathlib import Path
import sys
from struct import pack, unpack_from
from zlib import crc32
from unicorn import UC_HOOK_CODE

sim, build = map(Path, sys.argv[1:])
sys.path.insert(0, str(sim))
from machine import Machine, FPGA_BASE
from ubl_lab import install
from test_ubl_upgrade import wait


class Board(Machine):
    ready_reads = spi = 0

    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        if base == FPGA_BASE and off >> 17 == 0x49:
            self.ready_reads += 1
            return int(self.ready_reads in (2, 3) or self.ready_reads >= 12)
        return super().read(cpu, off, size, base)

    def write(self, cpu, off, size, value, base):
        if base + off == 0x4000380c:
            assert self.ready_reads >= 17
            self.spi += 1
        super().write(cpu, off, size, value, base)


loader = (build / 'loader.ubl').read_bytes()
crc = crc32(loader[:-4])
normal = pack('<II', crc, crc ^ 0xffffffff) + bytes([255])*8
for mode in ('normal', 'blank', 'pending', 'torn', 'wrong'):
    b = Board('freehds', build / 'app.bin', bytes([255])*0x800000, bytes([255])*0x200000)
    install(b, build)
    b.cpu.mem_protect(0x08001000, 4096, 7)
    record = {'normal': normal, 'blank': b'', 'pending': normal[:8]+bytes(4),
              'torn': normal[:8]+bytes(2), 'wrong': pack('<II', 0, 0xffffffff)}[mode]
    b.cpu.mem_write(0x08001800, record.ljust(2048, bytes([255])))
    entry = unpack_from('<I', loader, 4)[0] & ~1
    b.cpu.hook_add(UC_HOOK_CODE, lambda uc, *args: uc.emu_stop(), begin=entry, end=entry)
    wait(b, lambda: b.pc == entry, 5000)
    assert not any(b.cpu.mem_read(0x2000fff0, 16)[:4])
    if mode == 'normal':
        assert not b.spi and not b.ready_reads
    else:
        assert b.spi and b.ready_reads >= 17
    offset = 0 if mode in ('normal', 'blank') else 16
    assert b.cpu.mem_read(0x08001800+offset, 16) == normal
    print(mode, 'SPI1 bytes', b.spi, 'READY reads', b.ready_reads, flush=True)
